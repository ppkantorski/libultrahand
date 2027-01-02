/********************************************************************************
 * File: vi2_backend.cpp
 * Author: ppkantorski
 * Description:
 *   Switch 2 host for the ULTRAHAND_OUNCE_BACKEND build: ovlmenu.ovl is loaded by
 *   kaiHEN's nx-ovlloader and shows itself through a VI2 overlay surface. Started
 *   from okaihen's overlay host (VI2 routing, HID, input blocking).
 *
 *   A host thread owns the surface, HID and the open combo. Tesla draws its 448x720
 *   RGBA4444 frames as on Switch 1 and hands each one over (uhBackendSubmitFrame);
 *   the host thread scales it to the surface and presents it.
 *     - The surface is 1920x1080 when the heap has room (the loader asks for 48 MiB),
 *       so the overlay is scaled smoothly here rather than by the overlay plane;
 *       else 1280x720.
 *     - Handheld, the frame is rotated: the overlay plane is scanned out on the
 *       portrait panel's own axes (vi does not rotate it as it does games).
 *     - Buffers are drawn only once VI2 has reclaimed them, and Tesla is paced by
 *       the presents (its vsync wait).
 *     - What is behind the overlay (the game or the Home Menu) is tracked from HOME
 *       presses, launches and the play-event log (read while shown, and as HOME is
 *       pressed), and kept across overlay restarts.
 *     - While the overlay holds input, the game's is taken again every 250 ms (a game
 *       launched or resumed meanwhile got it back), as Switch 1's re-asserts.
 *     - Handheld or docked is read from apm only while something is drawn (opened and
 *       closed per read, as Switch 1's consoleIsDocked).
 *     - The overlay is on screen2, and screen1 under it stays the system's compositor's:
 *       quick settings (a HOME hold), the power menu (power held for 3 s), GameChat and the
 *       lock screen. The first two keep the input while they are open (see kQsPanelLeft and
 *       kPowerMenuMs). With the overlay on screen1 (screen2 refused) they would be covered,
 *       so everything is off the screen meanwhile.
 *     - Everything is torn down before the NRO returns: nx-ovlloader reuses the heap.
 *
 *   config.ini [ultrahand], all optional:
 *     ounce_alpha_gamma  = 2.1 (1 = off)  (the frame background's alpha, see g_alphaGamma)
 *     ounce_chat_hold_ms = 500 (0 = off)  (holding C opens / closes as the combo, see kChatLifoOffset;
 *                                          Input Settings' Hold C to Open)
 *   Log: sdmc:/kaihen/vi2.log, kept across restarts (up to 64 KB); only in a build made with
 *   VI_LOGGING=1 (for debugging).
 *
 *   For the latest updates and contributions, visit the project's GitHub repository.
 *   (GitHub Repository: https://github.com/ppkantorski/Ultrahand-Overlay)
 *
 *   Note: Please be aware that this notice cannot be altered or removed. It is a part
 *   of the project's documentation and must remain intact.
 *
 *  Licensed under GPLv2
 *  Copyright (c) 2026-2027 ppkantorski
 ********************************************************************************/

#ifdef ULTRAHAND_OUNCE_BACKEND

#include <switch.h>
#include <arm_neon.h>
#if defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <utility>

#include "ounce_backend.h"
#include "plugin_cores.h"   // which cores the threads go on
#include "vi2_surface.hpp"
#include "global_vars.hpp"   // ult::ULTRAHAND_CONFIG_INI_PATH, ULTRAHAND_PROJECT_NAME
#include "ini_funcs.hpp"     // ult::getKeyValuePairsFromSection
#include "tsl_utils.hpp"     // ult::getFreeHeapSize

extern "C" void __libnx_init_time(void);

// The configured open combo (tesla.hpp; ZL+ZR+D-Down by default).
namespace tsl::cfg {
    extern u64 launchCombo;
    extern u16 LayerWidth, LayerHeight;   // the layer's size in vi's 1920x1080 space
}

namespace {

    using ult::Vi2Surface;

    // Tesla's framebuffer: 448x720 for menus, larger for overlays that draw their own window
    // (UltraGB's players: 608x640, windows up to 800x720), and up to vi's own 1920x1080 for a
    // frame shown pixel for pixel (HiDPI: 672x1080 menus, Status Monitor's 832x1080 Mini and
    // 1920x480 Micro). The copies below are sized to the frame in use; only the first pass's
    // line (s_lines, one frame row or column) is sized by these.
    constexpr u32 kFbMaxW = 1920;
    constexpr u32 kFbMaxH = 1080;

    //-----------------------------------------------------------------------------
    // Log (/kaihen/vi2.log, appended to, started over past 64 KB)
    //-----------------------------------------------------------------------------

#if VI_LOGGING
    constexpr char kLogDir[]  = "/kaihen";
    constexpr char kLogPath[] = "/kaihen/vi2.log";   // (kept across restarts, up to 64 KB)

    Mutex        g_logLock{};
    FsFileSystem g_logSd{};
    bool         g_logOk = false;
    s64          g_logSize = 0;
    
    // FS IPC always reads FS_MAX_PATH bytes from a path pointer.
    char         g_fsPath[FS_MAX_PATH];

    const char* fsPath(const char* path) {
        std::memset(g_fsPath, 0, sizeof(g_fsPath));
        std::strncpy(g_fsPath, path, sizeof(g_fsPath) - 1);
        return g_fsPath;
    }

    // Kept across overlay processes (the overlay restarts at every close, and what happened
    // before it is usually what matters): appended to, started over past 64 KB.
    void logOpen() {
        if (R_FAILED(fsOpenSdCardFileSystem(&g_logSd)))
            return;
        (void)fsFsCreateDirectory(&g_logSd, fsPath(kLogDir));
        s64 size = -1;
        FsFile f{};
        if (R_SUCCEEDED(fsFsOpenFile(&g_logSd, fsPath(kLogPath), FsOpenMode_Read, &f))) {
            if (R_FAILED(fsFileGetSize(&f, &size)))
                size = -1;
            fsFileClose(&f);
        }
        if (size < 0 || size > 256 * 1024) {
            (void)fsFsDeleteFile(&g_logSd, fsPath(kLogPath));
            (void)fsFsCreateFile(&g_logSd, fsPath(kLogPath), 0, 0);
            size = 0;
        }
        g_logSize = size;
        g_logOk = true;
    }

    void logClose() {
        mutexLock(&g_logLock);
        if (g_logOk) {
            fsFsClose(&g_logSd);
            g_logOk = false;
        }
        mutexUnlock(&g_logLock);
    }

    void viLogLine(const char* line) {
        if (!line)
            return;
        mutexLock(&g_logLock);
        if (g_logOk) {
            FsFile f{};
            if (R_SUCCEEDED(fsFsOpenFile(&g_logSd, fsPath(kLogPath),
                                         FsOpenMode_Write | FsOpenMode_Append, &f))) {
                const size_t len = std::strlen(line);
                if (R_SUCCEEDED(fsFileWrite(&f, g_logSize, line, len, FsWriteOption_Flush)))
                    g_logSize += static_cast<s64>(len);
                fsFileClose(&f);
            }
        }
        mutexUnlock(&g_logLock);
    }

    void surfaceLog(void*, const char* line) {
        viLogLine(line);
    }

    [[gnu::format(printf, 1, 2)]] void viLogf(const char* fmt, ...) {
        char line[256];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(line, sizeof(line), fmt, ap);
        va_end(ap);
        viLogLine(line);
    }

    #define VI_LOG(...)          viLogf(__VA_ARGS__)
    #define VI_LOG_LINE(line)    viLogLine(line)
    #define VI_SURFACE_LOG       surfaceLog
#else
    // (off: a log call, its arguments and whatever was kept only for it compile to nothing)
    #define VI_LOG(...)          ((void)0)
    #define VI_LOG_LINE(line)    ((void)0)
    #define VI_SURFACE_LOG       nullptr
#endif // VI_LOGGING

    //-----------------------------------------------------------------------------
    // State shared between Ultrahand's threads and the host thread
    //-----------------------------------------------------------------------------

    Mutex g_stateLock{};

    // The frame is not copied at submit: the host thread reads Tesla's own (block-linear)
    // buffer while copying out (prepareBlitFrame), and Tesla does not draw into it until then
    // (it waits after submitting: uhBackendWaitFrameTaken). g_frameHeld: the last submitted frame
    // is the host's to read; Tesla takes it back (uhBackendReclaimFrame) before drawing, and
    // after the wait times out (nothing presented). Without it the host reads nothing, and what
    // changed waits in g_dirty for the next frame. Saves the frame's linear copy (1.4 MB at
    // 672x1080). Under g_stateLock.
    const u16* g_src      = nullptr;    // the submitted frame (Tesla's buffer)
    const u32* g_src8     = nullptr;    // the same when it is RGBA8888 (g_src null then)
    u32        g_srcOwv   = 0;          // its block-linear stride (OWV)
    bool       g_frameHeld = false;
    
    // Change detection without the last frame: a hash per 8-pixel run of each row (the runs
    // the copy compared before). ((w + 7) / 8) x h, 363 KB at 672x1080.
    u32*   g_runHash    = nullptr;
    size_t g_runHashCap = 0;
    bool   g_hashOwed   = false;        // the submitted frame's are still to be made, by the host thread
    u32*   g_pm        = nullptr;       // the host thread's copy, RGBA8888 premultiplied, laid
    size_t g_pmCap     = 0;             // out with the lines its first pass reads contiguous
    u32   g_frameW = 0, g_frameH = 0;
    s32   g_layerX = 0, g_layerY = 0;    // the layer's position, vi's 1920x1080 space (as Tesla sets it)
    u32   g_layerW = 0, g_layerH = 0;    // its size there (0: the frame's size x 1.5, Tesla's usual scale)
    
    // A move waits for the next frame, so the frame and its position change together (as vi
    // does with a layer moved before the frame's present): UltraGB's 3x player moves the layer
    // between the screen's top and bottom halves and its window inside the frame at once. Taken
    // on its own if no frame follows within kLayerMoveWaitMs.
    struct LayerPlace { s32 x, y; u32 w, h; };

    LayerPlace g_nextLayer{};
    bool  g_layerPending = false;
    u64   g_layerPendingMs = 0;
    constexpr u64 kLayerMoveWaitMs = 100;

    void applyLayerPlace() {   // (g_stateLock held)
        g_layerX = g_nextLayer.x; g_layerY = g_nextLayer.y;
        g_layerW = g_nextLayer.w; g_layerH = g_nextLayer.h;
        g_layerPending = false;
    }

    bool  g_visible = false;
    bool  g_inputClaimed = false;        // the overlay holds input (hlp::requestForeground), see the host loop
    u64   g_promptUntilMs = 0;           // a notification is shown (hidden overlay) until then
    bool  g_promptOnSubmit = false;      // from the next frame handed over (the last one is older than it)
    bool  g_handheldNpad = false;        // Joy-Con attached to the console (handheld fallback)
#if VI_LOGGING
    u32   g_loggedTouches = 0;           // touch-downs logged (raw position), the first few
#endif
    bool  g_touch1080    = false;        // a position past 1280x720 was seen: 1920x1080 space
    bool  g_touchWasDown = false;
    u32   g_frameSeq = 0;                // bumped for each changed frame or layer move
#if VI_LOGGING
    u32   g_submitCount = 0;             // frames Tesla handed over (the 10 s statistics)
#endif
    UEvent g_frameTaken;                 // signalled once the host thread has copied a frame out
    UEvent g_frameSubmitted;             // signalled by each submit (the host thread takes it early)

    // Live glass: Tesla draws right after a refresh, not as soon as its last frame is taken, so
    // what is behind the overlay is as new as it can be on screen (see lateWait in hostMain).
    bool   g_drawHeld   = false;         // Tesla waits before its next frame (under g_stateLock)
    u64    g_drawFromNs = 0;             // when it was let go last
    u64    g_startNs = 0;                // when it started its last frame (uhBackendFrameStarted)
    // From the later of those to the submit (highAverage): the drawing of the frame submitted.
    // (A frame drawn before the glass's next picture changes nothing and isn't submitted: from
    // the let-go, the wait for that picture counted as drawing, up to 17 ms for 1 ms frames.)
    std::atomic<u32> g_drawNs{0};
    std::atomic<u64> g_pictureNs{0};     // the glass's newest picture (uhBackendGlassPicture)
    // The screen's refresh as the glass's pictures show it (uhBackendRefreshSeen: the median
    // time between them, each taken at the next composition): with VRR it follows the game
    // (~17 ms for one at 55-60 fps on a 120 Hz screen). 0: not known (16.7 ms is used).
    std::atomic<u32>  g_refreshSeenNs{0};
    std::atomic<bool> g_paceSteady{false};   // that pace even (uhBackendPaceSteady)
    std::atomic<u32>  g_pictureCount{0};     // the glass's pictures so far (one a composition while it moves)
    std::atomic<u64> g_glassMadeNs{0};   // the one in the frame being made (for the log)
    UEvent g_pictureNew, g_pictureUi;   // (the host thread's; uhBackendWaitGlassPicture's)

    // A high average: up by 1/8 of the way each time, down by 1/32 (one slow frame costs one
    // refresh, and is no reason to change the pace)
    inline u32 highAverage(u32 was, u64 now) {
        const u32 n = now > 60'000'000ULL ? 60'000'000u : static_cast<u32>(now);
        return !was ? n : n >= was ? was + (n - was) / 8u : was - (was - n) / 32u;
    }

    // Full-colour images in the frame: notification icons (uhBackendFrameImage) and images an
    // overlay keeps (uhBackendImageCreate: sys-tune's album art). The frame has them as RGBA4444,
    // as drawn. Where the frame still shows an image's pixel (fully opaque, each channel within
    // one 4-bit step of the image's: Tesla's blend of an opaque pixel may round a step down):
    //   - an icon's 8-bit colour goes into the frame as it is copied out (prepareBlit);
    //   - an image's larger version (hi) is drawn over the scaled surface at the surface's
    //     resolution (drawImages), resized once to the image's size there.
    // Anything drawn over it, or a fade, keeps the frame's pixel. The pixels are kept once per
    // image (ImgEntry, by key); the frames list where each is (FrameImage). Two lists that swap
    // at each frame handed over: the one Tesla fills while it draws, and the last frame's.
    // Under g_stateLock.
    constexpr u32 kMaxFrameImages = 9;
    constexpr u32 kMaxImageSide   = 512;    // an image's size in the frame (w, h)
    constexpr u32 kMaxIconHiSide  = 128;    // an icon's larger version
    constexpr u32 kMaxHiSide      = 1024;   // a kept image's larger version
    constexpr u32 kKeptKeyBit     = 0x80000000u;   // keys of kept images (icons' never have it)
    
    struct ImgEntry {
        u32    key = 0;            // 0: free
        bool   kept = false;       // made by uhBackendImageCreate: until uhBackendImageRelease
        u32    w = 0, h = 0;
        u32*   px = nullptr;  size_t pxCap = 0;    // icons: RGBA8888 straight, w x h (R low, as g_pm)
        u16*   ref = nullptr; size_t refCap = 0;   // kept images: RGBA4444 as drawn, w x h
        u32*   hi = nullptr;  size_t hiCap = 0;  u32 hiN = 0;   // the larger version, hiN x hiN
    };

    constexpr u32 kMaxEntries = 2 * kMaxFrameImages + 4;
    ImgEntry g_ent[kMaxEntries];
    u32      g_keptSeq = 0;
    
    struct FrameImage {
        s32 x = 0, y = 0;
        u32 w = 0, h = 0;
        u32 key = 0;
    };

    FrameImage g_imgBuild[kMaxFrameImages];   // the frame being drawn
    u32        g_imgBuildN = 0;
    FrameImage g_img[kMaxFrameImages];        // the last frame handed over
    u32        g_imgN = 0;

    // Rounded outlines drawn at the surface's resolution (uhBackendFrameOutline: the Switch 2
    // notifications' 1 px border, which scaled up 1.5x from the frame came out uneven: 1 px
    // here, 2 half-lit there). In frame pixels (fractions allowed), the colour straight
    // RGBA8888. Two lists that swap at each frame handed over, as the images'.
    constexpr u32 kMaxOutlines = 9;
    struct FrameOutline {
        float x = 0, y = 0, w = 0, h = 0, r = 0, t = 0;
        u32   rgba = 0;
        bool operator==(const FrameOutline& o) const {
            return x == o.x && y == o.y && w == o.w && h == o.h && r == o.r && t == o.t && rgba == o.rgba;
        }
    };
    FrameOutline g_olBuild[kMaxOutlines];
    u32          g_olBuildN = 0;
    FrameOutline g_ol[kMaxOutlines];
    u32          g_olN = 0;

    // Full colour: the 8-bit wallpaper under the frame (uhBackendFrameWallpaper), put under it
    // as it is copied out (prepareBlitFrame). The frame being drawn sets its own (g_wallBuild),
    // which becomes the current one as it is handed over (g_wall); a change of either redraws
    // the whole frame. Under g_stateLock.
    struct FrameWall {
        const u8* px = nullptr;   // pre-multiplied RGB, 3 B/px (null: none)
        u32 w = 0, h = 0;
        u8  op8 = 0, bgA8 = 0;
        bool planar = false;      // each row R, G, B w bytes each (else interleaved): at the frame's size only
        u64 key = 0;
        
        // Where it shows (UltrahandBackendWallRegion): rows [clipY0, clipY1), row offset,
        // the corners' coverage
        u32 clipY0 = 0, clipY1 = 0xFFFFu;
        s32 rowOff = 0;
        const u8* cutTop = nullptr; const u8* cutBot = nullptr;
        u32 cutTopN = 0, cutBotN = 0;

        // The window it belongs to, inside a whole-screen frame (uhBackendFrameWindow; winW 0:
        // the frame itself). Everything above is in the window's pixels.
        u32 winX = 0, winY = 0, winW = 0, winH = 0;
        bool sameWindow(const FrameWall& o) const {
            return winX == o.winX && winY == o.winY && winW == o.winW && winH == o.winH;
        }
        
        // Key changedFrom (0: none) with only the picture's [chgX0, chgX1) x [chgY0, chgY1)
        // changed (not compared: see sameButKey)
        u64 changedFrom = 0;
        u32 chgX0 = 0, chgX1 = 0, chgY0 = 0, chgY1 = 0;
        
        // The same wallpaper, place and fade as o except its picture (key)
        bool sameButKey(const FrameWall& o) const {
            return px == o.px && w == o.w && h == o.h && op8 == o.op8 && bgA8 == o.bgA8 && planar == o.planar && sameWindow(o) &&
                   clipY0 == o.clipY0 && clipY1 == o.clipY1 && rowOff == o.rowOff &&
                   cutTop == o.cutTop && cutBot == o.cutBot && cutTopN == o.cutTopN && cutBotN == o.cutBotN;
        }
        bool operator==(const FrameWall& o) const {
            return px == o.px && w == o.w && h == o.h && op8 == o.op8 && bgA8 == o.bgA8 && planar == o.planar && key == o.key && sameWindow(o) &&
                   clipY0 == o.clipY0 && clipY1 == o.clipY1 && rowOff == o.rowOff &&
                   cutTop == o.cutTop && cutBot == o.cutBot && cutTopN == o.cutTopN && cutBotN == o.cutBotN;
        }
    };
    FrameWall g_wallBuild{};
    FrameWall g_wall{};

    ImgEntry* findEntry(u32 key) {
        if (!key) return nullptr;
        for (ImgEntry& e : g_ent)
            if (e.key == key) return &e;
        return nullptr;
    }
    void dropEntry(ImgEntry& e) {
        std::free(e.px); std::free(e.ref); std::free(e.hi);
        e = ImgEntry{};
    }
    bool listed(u32 key) {
        for (u32 i = 0; i < g_imgN; ++i)      if (g_img[i].key == key)      return true;
        for (u32 i = 0; i < g_imgBuildN; ++i) if (g_imgBuild[i].key == key) return true;
        return false;
    }

    // A slot for a new entry: a free one, else an icon's that no frame lists
    ImgEntry* newEntry() {
        for (ImgEntry& e : g_ent)
            if (!e.key) return &e;
        for (ImgEntry& e : g_ent)
            if (!e.kept && !listed(e.key)) { dropEntry(e); return &e; }
        return nullptr;
    }

    // A rectangle [x0, x1) x [y0, y1); empty if x0 >= x1.
    struct Box {
        u32 x0, x1, y0, y1;
        bool empty() const { return x0 >= x1 || y0 >= y1; }
    };

    inline void boxAdd(Box& a, const Box& b) {
        if (b.empty()) return;
        if (a.empty()) { a = b; return; }
        if (b.x0 < a.x0) a.x0 = b.x0;
        if (b.x1 > a.x1) a.x1 = b.x1;
        if (b.y0 < a.y0) a.y0 = b.y0;
        if (b.y1 > a.y1) a.y1 = b.y1;
    }

    // A few separate rectangles: what moves in a menu at rest (the animated title at the top,
    // the highlight, the clock) is far apart, and one rectangle around all of it is nearly the
    // whole frame. Rectangles that touch or come within kBoxGap rows / columns are merged when
    // their union costs little more than the two (boxMergeCheap), and past kMaxBoxes the two
    // whose union grows least. (A table's moving border is a ring: its four sides touch, but one
    // rectangle around them is the whole table, redrawn every frame. Kept as four.)
    constexpr u32 kMaxBoxes = 16;
    constexpr u32 kBoxGap   = 8;
    struct BoxList {
        Box b[kMaxBoxes];
        u32 n = 0;
        void clear() { n = 0; }
    };
    inline u64 boxArea(const Box& a) { return static_cast<u64>(a.x1 - a.x0) * (a.y1 - a.y0); }
    // The union of two near rectangles is worth drawing instead of the two: at most a quarter
    // more than both (plus a little, for small ones), as when they overlap or sit side by side.
    inline bool boxMergeCheap(const Box& a, const Box& b) {
        Box u = a;
        boxAdd(u, b);
        const u64 both = boxArea(a) + boxArea(b);
        return boxArea(u) <= both + both / 4u + 16u * kBoxGap * kBoxGap;
    }

    void boxListAdd(BoxList& l, Box b) {
        if (b.empty()) return;

        // Merged with every rectangle it comes near, where the union is cheap (each merge can
        // bring it near another)
        for (bool merged = true; merged; ) {
            merged = false;
            for (u32 i = 0; i < l.n; ++i) {
                if (!boxMergeCheap(l.b[i], b)) continue;
                boxAdd(b, l.b[i]);
                l.b[i] = l.b[--l.n];
                merged = true;
                break;
            }
        }

        if (l.n < kMaxBoxes) { l.b[l.n++] = b; return; }

        // Full: of all the pairs, the new one included, the two whose union adds least area are
        // merged (not the new one into its best partner: that can join the two far sides of a
        // ring while two neighbours elsewhere cost nothing to join)
        u32 bi = 0, bj = kMaxBoxes;   // (index kMaxBoxes is b)
        s64 bestGrow = INT64_MAX;
        for (u32 i = 0; i < kMaxBoxes; ++i) {
            const Box& p = l.b[i];
            for (u32 j = i + 1; j <= kMaxBoxes; ++j) {
                const Box& q = j < kMaxBoxes ? l.b[j] : b;
                Box u = p;
                boxAdd(u, q);
                const s64 grow = static_cast<s64>(boxArea(u)) - static_cast<s64>(boxArea(p)) -
                                 static_cast<s64>(boxArea(q));   // (below 0 where they overlap)
                if (grow < bestGrow) { bestGrow = grow; bi = i; bj = j; }
            }
        }

        Box u = l.b[bi];
        boxAdd(u, bj < kMaxBoxes ? l.b[bj] : b);
        if (bj < kMaxBoxes) {
            // b takes the freed place of one of the pair; the union is added again
            l.b[bj] = b;
        }
        l.b[bi] = l.b[--l.n];
        boxListAdd(l, u);   // (may now merge cheaply with another)
    }
    inline void boxListAdd(BoxList& l, const BoxList& m) {
        for (u32 i = 0; i < m.n; ++i) boxListAdd(l, m.b[i]);
    }

    // a without what b covers (it may still have some of it, never less than a - b)
    BoxList boxListMinus(const BoxList& a, const BoxList& b) {
        BoxList out;
        for (u32 i = 0; i < a.n; ++i) {
            Box part[kMaxBoxes];
            u32 n = 0;
            if (!a.b[i].empty()) part[n++] = a.b[i];
            for (u32 j = 0; j < b.n; ++j) {
                const Box& c = b.b[j];
                if (c.empty()) continue;
                for (u32 k = n; k-- > 0;) {
                    const Box p = part[k];
                    if (c.x0 >= p.x1 || c.x1 <= p.x0 || c.y0 >= p.y1 || c.y1 <= p.y0) continue;
                    if (n + 3u > kMaxBoxes) continue;       // (no room for its pieces: left whole)
                    const u32 y0 = std::max(p.y0, c.y0), y1 = std::min(p.y1, c.y1);
                    part[k] = part[--n];
                    const auto put = [&](const Box& q) { if (!q.empty()) part[n++] = q; };
                    put(Box{ p.x0, p.x1, p.y0, y0 });
                    put(Box{ p.x0, p.x1, y1, p.y1 });
                    put(Box{ p.x0, std::max(p.x0, c.x0), y0, y1 });
                    put(Box{ std::min(p.x1, c.x1), p.x1, y0, y1 });
                }
            }
            for (u32 k = 0; k < n; ++k) boxListAdd(out, part[k]);
        }
        return out;
    }
    
    // The frame pixels that changed since the host thread last copied the frame out (Tesla
    // hands over every frame; a menu at rest changes only where something moves).
    BoxList g_dirty;
    bool g_contentSet = false;        // uhBackendFrameContent was called for the next frame
    Box  g_contentNext{}, g_contentLast{};   // where it, and the last submitted one, have pixels
    bool  g_submitUnseen = false;        // a frame was handed over and not taken yet
    // The wallpaper or glass under the last frame is gone (uhBackendWallpaperGone) and no frame
    // was handed over since: what is on screen stays. Drawn again, it would have no background.
    bool  g_wallLost = false;
    u32   g_wallLostGen = 0;             // counts these

    // Two buffers. A buffer is drawn into again only once VI2 has reclaimed its slot (the
    // display no longer reads it); drawing into one still on screen showed as specks and
    // flicker. Presents are also kept at least this far apart, and when the slot does not
    // come back in kSlotWaitMs (or availability can't be read) the frame goes anyway.
    constexpr u64 kMinPresentGapMs = 15;   // (up to one present per 60 Hz refresh)
    constexpr u64 kSlotWaitMs      = 100;

    // Docked or undocked while shown: how long the surface stays closed while the system makes
    // its displays again (see dockSettleUntilMs), and failed presents in a row that mean the
    // layer is gone (the surface is made again).
    constexpr u64 kDockSettleMs    = 2000;
    constexpr u64 kDockFailMs      = 5000;   // frames refused this soon after a change are the change's doing
    constexpr u32 kPresentFailLimit = 5;

    // Presents taken but no buffer given back (see kSlotWaitMs): this many timeouts in a row, over
    // at least this long, mean the layer is dead as well. The time is past the mode check (1 s), so
    // docking is seen first and closes the surface its own way. Made again at most every
    // kStuckRemakeGapMs. A gap between passes of kPassGapMs (the console slept) starts it over.
    constexpr u32 kStuckSlotLimit   = 5;
    constexpr u64 kStuckSlotMs      = 2000;
    constexpr u64 kStuckRemakeGapMs = 5000;
    constexpr u64 kPassGapMs        = 500;
    constexpr u64 kPromptShowMs     = 300;   // a notification stays this long after its last frame
    constexpr u64 kOpaqueMs         = 1500;  // the background solid for a screenshot, as on Switch 1
    constexpr u64 kCaptureOffMs    = 600;   // the overlay off the screen for a screenshot (see the host loop)
    constexpr u64 kFocusPollHomeMs = 250;   // the play-event log read while shown over the Home Menu,
    constexpr u64 kFocusPollMs     = 1000;  // and over the game (see the host loop)
    constexpr s64 kLogSettleSec    = 3;     // the log is the truth once the state is this old
    constexpr u64 kHoldRouteMaxMs  = 1000;  // screen0 kept after HOME while shown, at most (see the host loop)

    // Quick settings: the system opens it on a HOME hold of 500 ms, as a panel over the right
    // of the screen (the same size handheld and docked: from x 1196 of 1920 to the right edge,
    // full height; 797 in the 1280x720 space pollTouch reports). It closes on B, a HOME press,
    // power, or a touch put down and lifted outside the panel. No call says whether it is open,
    // so this follows those; with a game running, the play-event log also says when the game
    // has the focus again (kQsLogPollMs; it lags a second or two, so it only catches a close
    // the buttons missed). The open combo (or holding C) gives the input to the overlay.
    constexpr u32 kQsPanelLeft     = 797;
    constexpr u64 kQsLogPollMs     = 1000;

    // The power menu (Sleep Mode, Restart, Power Off, Close): the system opens it once power has
    // been held for 3 s. It closes on B, on A whatever is selected (Close closes it, the others
    // sleep, restart or shut down), and on a tap on Close (a touch anywhere else doesn't close
    // it). No call says whether it is open, so this follows those, as for quick settings, and the
    // console's sleep (sleptSince). After A it counts as open a little longer, until the console
    // sleeps. Close's row is from a docked screenshot, in pollTouch's 1280x720 space.
    constexpr u64 kPowerMenuMs     = 3000;
    constexpr u64 kPowerMenuEndMs  = 700;
    constexpr u32 kPowerCloseLeft  = 456, kPowerCloseRight  = 824;
    constexpr u32 kPowerCloseTop   = 483, kPowerCloseBottom = 558;

    // Going to sleep and as the lock screen is passed, the system fades the screen through its own
    // layers and waits for that: with an overlay that stays on the screen over them, the console
    // slept, or the lock screen went, only once it was hidden. So it is off the screen:
    //   - for kSleepOffMs from power let go (a hold is the power menu), A in the power menu, or the
    //     log's entry (sleepState). It is back before the console sleeps, so nothing blinks on waking.
    //   - for kUnlockOffMs, if the lock screen is still up kUnlockWaitMs after it was last pressed.
    // What is behind it from the sleep to the end of the unlock's animation is the compositor's
    // (Vi2Surface::setComposed).
    constexpr u64 kSleepOffMs      = 3000;
    constexpr u64 kUnlockWaitMs    = 3000;
    constexpr u64 kUnlockOffMs     = 2500;
    constexpr u64 kUnlockedMs      = 1500;   // (the log has it as the unlock's animation starts)
    constexpr u64 kWokenMs         = 300;    // power down this soon after: it woke the console

    constexpr u64 kChatCarryMs     = 200;   // C down this soon after the start: held since the previous overlay,
                                            // unless that one left word of it (see ChatHold)
    constexpr u64 kChatSlotMs      = 13;    // C's samples while it is down (see kChatLifoOffset)
    constexpr u64 kInputClaimMs    = 250;   // the game's input taken again while the overlay holds it
    bool  g_togglePending = false;
    bool  g_toggleFromChat = false;      // the pending toggle came from a C button hold
    bool  g_hidePending = false;         // HOME or power pressed, for Tesla (uhBackendGetInput)
    bool  g_homePending = false;         // of those, HOME
    bool  g_powerPending = false;        // of those, power
    bool  g_overlayStays = false;        // HOME left the overlay shown (uhBackendOverlayStays)
    bool  g_waitRelease = false;         // set on a combo press, until all buttons are up
    UltrahandBackendInput g_input{};

    bool isVisible() {
        mutexLock(&g_stateLock);
        const bool v = g_visible;
        mutexUnlock(&g_stateLock);
        return v;
    }

    void publishInput(u64 buttons, s32 lx, s32 ly, s32 rx, s32 ry, bool togglePressed,
                      bool toggleFromChat, bool touching, u32 tx, u32 ty) {
        mutexLock(&g_stateLock);
        if (touching && !g_input.touch_count) {   // a new touch: where and when it began
            g_input.touch_start_x    = static_cast<uint16_t>(tx);
            g_input.touch_start_y    = static_cast<uint16_t>(ty);
            g_input.touch_start_tick = armGetSystemTick();
        }
        g_input.touch_count = touching ? 1u : 0u;
        g_input.touch_x     = static_cast<uint16_t>(tx);
        g_input.touch_y     = static_cast<uint16_t>(ty);
        g_input.buttons     = buttons;
        g_input.lstick_x    = lx;
        g_input.lstick_y    = ly;
        g_input.rstick_x    = rx;
        g_input.rstick_y    = ry;

        // The combo is Tesla's to act on (open, hide, or an overlay's own use of it, as UltraGB's
        // players close with it): shown or hidden follows Tesla (uhBackendSetVisible). Opening,
        // its buttons are held back until released, so they don't act in the overlay; pressed
        // while it is shown, they go through, as on Switch 1.
        if (togglePressed) {
            g_togglePending = true;
            g_toggleFromChat = toggleFromChat;
            if (!g_visible)
                g_waitRelease = true;
        } else if (buttons == 0 && !touching) {
            g_waitRelease = false;
        }
        mutexUnlock(&g_stateLock);
    }

    // Ultrahand lays out on a 1280x720 landscape screen. rot is the angle (clockwise) by
    // which the panel turns the surface it is given: 0 docked; 90 handheld (the overlay
    // plane is scanned out on the portrait panel's own axes). The surface is surfW x surfH
    // (1280x720 or 1920x1080).
    //
    // Every surface pixel is resampled from the frame with a tent filter: bilinear where
    // the surface has more pixels than the frame (1080p: the 1.5x scale Switch 1's display
    // does in hardware, done here so the plane is not left to scale it), and wider where
    // it has fewer (handheld through landscape images), so thin strokes are averaged in
    // rather than dropped. 1:1 is an exact copy. Colours are filtered premultiplied, so
    // edges against transparent pixels keep their colour.

    // One axis of the filter: up to 4 frame pixels and their weights (sum 256). A pixel
    // outside the frame (index -1) counts as transparent.
    struct Taps {
        s16 idx[4];
        u16 w[4];
        u8  n;
    };

    // Taps at frame position p (pixel centres at whole numbers) for a filter radius r
    // (1 = bilinear, up to 2) on a frame axis of length len. n = 0 if none is inside.
    void makeTaps(Taps& t, float p, float r, s32 len) {
        if (r < 1.0f) r = 1.0f;
        if (r > 2.0f) r = 2.0f;
        t.n = 0;
        float wf[4];
        s32   ix[4];
        u32   k = 0;
        float sum = 0.0f;
        for (s32 i = static_cast<s32>(__builtin_floorf(p - r)) + 1; i < p + r && k < 4; ++i) {
            const float d = __builtin_fabsf(static_cast<float>(i) - p);
            const float w = 1.0f - d / r;
            if (w <= 0.0f) continue;
            wf[k] = w;
            ix[k] = i;
            sum += w;
            ++k;
        }

        // Drawn where its centre is on the frame (the layer's own bounds, as vi shows a layer),
        // edge pixels repeated past it: a surface pixel at the frame's edge had part of its
        // filter outside, taken as transparent, and the edge showed as a faint see-through line.
        const bool inside = p >= -0.5f && p < static_cast<float>(len) - 0.5f;
        u32 total = 0, big = 0;

        for (u32 j = 0; j < k; ++j) {
            const u16 w = static_cast<u16>(wf[j] * 256.0f / sum + 0.5f);
            t.w[j]   = w;
            t.idx[j] = static_cast<s16>(ix[j] < 0 ? 0 : (ix[j] >= len ? len - 1 : ix[j]));
            total   += w;
            if (w > t.w[big]) big = j;
        }

        if (k) t.w[big] = static_cast<u16>(t.w[big] + 256u - total);   // exactly 256
        t.n = (inside && k) ? static_cast<u8>(k) : 0;
    }

    // RGBA4444 (straight) -> RGBA8888 premultiplied: channel c (0..15) under alpha a (0..15)
    // is (c x 17 x a x 17 + 127) / 255, alpha a x 17. Computed (no table): with
    // n = c x a x 289 + 127 (at most 65152), n / 255 is exactly (n + 1 + (n >> 8)) >> 8 for
    // every c and a (checked for all 256).
    inline u32 premulDiv(u32 n) { return (n + 1u + (n >> 8)) >> 8; }

    inline u32 premul1(u16 p) {
        const u32 a4 = p >> 12, ta = a4 * 289u;
        return premulDiv((p & 0xFu) * ta + 127u) | (premulDiv(((p >> 4) & 0xFu) * ta + 127u) << 8) |
               (premulDiv(((p >> 8) & 0xFu) * ta + 127u) << 16) | ((a4 * 17u) << 24);
    }

    // The submitted frame's pixels (under g_stateLock, g_frameHeld): block-linear as Tesla
    // draws them (Renderer::getPixelOffset)
    inline u32 srcYPart(u32 y) {
        return ((((y & 127u) >> 4u) + ((y >> 7u) * g_srcOwv)) << 9u) +
               ((y & 8u) << 5u) + ((y & 6u) << 4u) + ((y & 1u) << 3u);
    }

    inline u32 srcXPart(u32 x) {
        return (((x >> 5u) << 3u) << 9u) + ((x & 16u) << 3u) + ((x & 8u) << 1u) + (x & 7u);
    }

    // Hash of run g (pixels 8g .. 8g + 7) of the frame row at yPart, the frame w wide.
    // CRC-32C where the CPU has it (two instructions a run, against three multiplies and the
    // mixing between them): a CRC never misses a change confined to 32 neighbouring bits, so
    // one or two changed pixels in a run are always seen.
    template <typename Px>
    inline u32 runHash(const Px* frame, u32 yPart, u32 g, u32 w) {
        constexpr u32 kRunWords = sizeof(Px);              // (a run's 16 bytes, or 32 of an RGBA8888 frame)
        const Px* const p = frame + yPart + ((g >> 2u) << 12u) + ((g & 2u) << 6u) + ((g & 1u) << 4u);
        u64 v[kRunWords] = {};
        static_assert(sizeof(v) == 8 * sizeof(Px));
        if (g * 8u + 8u <= w) std::memcpy(v, p, sizeof(v));
        else                  std::memcpy(v, p, (w - g * 8u) * sizeof(Px));   // (a last run shorter than 8)
    #if defined(__ARM_FEATURE_CRC32)
        u32 c = 0xFFFFFFFFu;
        for (u32 i = 0; i < kRunWords; ++i) c = __crc32cd(c, v[i]);
        return c;
    #else
        u64 m = 0;
        for (u32 i = 0; i < kRunWords; i += 2u)
            m = (m * 31u) ^ (v[i] * 0x9E3779B97F4A7C15ull) ^ ((v[i + 1u] ^ (v[i + 1u] >> 29)) * 0xC2B2AE3D27D4EB4Full);
        m ^= m >> 31;
        m *= 0xBF58476D1CE4E5B9ull;
        return static_cast<u32>(m ^ (m >> 32));
    #endif
    }

    // A pixel as RGBA8888 straight (an RGBA4444 one's channels x 17)
    inline u32 srcPx(u32 x, u32 y) {
        const u32 off = srcYPart(y) + srcXPart(x);
        if (g_src8) return g_src8[off];
        const u32 p = g_src[off];
        return ((p & 0xFu) | (p & 0xF0u) << 4 | (p & 0xF00u) << 8 | (p & 0xF000u) << 12) * 17u;
    }

    // The same for 8 pixels: the first four in *lo, the last four in *hi.
    inline void premul8(uint16x8_t p, uint32x4_t* lo, uint32x4_t* hi) {
        const uint16x8_t m  = vdupq_n_u16(0xF);
        const uint16x8_t k  = vdupq_n_u16(127);
        const uint16x8_t a4 = vshrq_n_u16(p, 12);
        const uint16x8_t ta = vmulq_n_u16(a4, 289);
        const auto div = [](uint16x8_t n) {
            return vshrq_n_u16(vaddq_u16(vaddq_u16(n, vdupq_n_u16(1)), vshrq_n_u16(n, 8)), 8);
        };
        const uint16x8_t r = div(vmlaq_u16(k, vandq_u16(p, m), ta));
        const uint16x8_t g = div(vmlaq_u16(k, vandq_u16(vshrq_n_u16(p, 4), m), ta));
        const uint16x8_t b = div(vmlaq_u16(k, vandq_u16(vshrq_n_u16(p, 8), m), ta));
        const uint16x8_t a = vmulq_n_u16(a4, 17);
        const uint16x8_t rg = vorrq_u16(r, vshlq_n_u16(g, 8));   // bytes r, g
        const uint16x8_t ba = vorrq_u16(b, vshlq_n_u16(a, 8));   // bytes b, a
        *lo = vreinterpretq_u32_u16(vzip1q_u16(rg, ba));
        *hi = vreinterpretq_u32_u16(vzip2q_u16(rg, ba));
    }

    // The same for an RGBA8888 frame (straight): the same rounding, so channels that are 4-bit
    // steps x 17 come out as premul1 / premul8 give them.
    inline u32 premul1(u32 p) {
        const u32 a = p >> 24;
        return premulDiv((p & 0xFFu) * a + 127u) | (premulDiv((p >> 8 & 0xFFu) * a + 127u) << 8) |
               (premulDiv((p >> 16 & 0xFFu) * a + 127u) << 16) | (a << 24);
    }
    inline void premul8(const u32* p, uint32x4_t* lo, uint32x4_t* hi) {
        uint8x8x4_t v = vld4_u8(reinterpret_cast<const u8*>(p));
        const auto mul = [&](uint8x8_t c) {
            const uint16x8_t t = vmull_u8(c, v.val[3]);
            return vrshrq_n_u16(vrsraq_n_u16(t, t, 8), 8);
        };
        const uint16x8_t rg = vorrq_u16(mul(v.val[0]), vshlq_n_u16(mul(v.val[1]), 8));
        const uint16x8_t ba = vorrq_u16(mul(v.val[2]), vshll_n_u8(v.val[3], 8));
        *lo = vreinterpretq_u32_u16(vzip1q_u16(rg, ba));
        *hi = vreinterpretq_u32_u16(vzip2q_u16(rg, ba));
    }

    // ---- Full colour: the frame over the 8-bit wallpaper (see g_wall) ----
    // The wallpaper as the copy reads it: its pixels at the frame's size, either the picture
    // itself (1:1) or rows of it upscaled 1.5x (kept below, a few at a time).
    struct WallSrc {
        const u8* px = nullptr;   // null: no wallpaper
        u32 w = 0, h = 0;
        bool up = false;          // upscaled 1.5x (w x h is 2/3 of the frame)
        u8  op8 = 255, bgA8 = 0;
        u32 fh = 0;               // the frame's height (the wallpaper's rows at its size)
        u32 clipY0 = 0, clipY1 = 0;
        s32 rowOff = 0;
        u32 x0 = 0, x1 = 0;       // the frame columns it shows in (its column 0 at x0)
        u32 ps = 0;               // its rows planar, each channel ps bytes (0: interleaved RGB)
    };

    // Frame row y: whether it shows the wallpaper, and which of its rows (at the frame's size)
    inline bool wallOnRow(const WallSrc& ws, u32 y) { return ws.px && y >= ws.clipY0 && y < ws.clipY1; }
    inline u32 wallRowIndex(const WallSrc& ws, u32 y) {
        const s32 r = static_cast<s32>(y) + ws.rowOff;
        return static_cast<u32>(r < 0 ? 0 : (r >= static_cast<s32>(ws.fh) ? static_cast<s32>(ws.fh) - 1 : r));
    }

    // Upscaled rows: planar (R, G, B each kWallUpStride bytes), the last four made, by frame row
    constexpr u32 kWallUpMaxW   = 1280;               // the picture's width at most (1920 upscaled)
    constexpr u32 kWallUpStride = kWallUpMaxW * 3u / 2u;
    // The threads that copy out and scale (shareRows), each with its own buffers here, s_lines and
    // s_blStrip: 0 the host thread, 1 the row worker, then the helpers
    constexpr u32 kRowHelpers = 2, kRowThreads = 2 + kRowHelpers;
    alignas(16) u8 s_wUp[kRowThreads][4][3 * kWallUpStride];
    s32            s_wUpTag[kRowThreads][4] = { { -1, -1, -1, -1 }, { -1, -1, -1, -1 }, { -1, -1, -1, -1 }, { -1, -1, -1, -1 } };
    FrameWall      s_wUpFor{};                        // the wallpaper the rows were made from

    // Rounded x / 255 for x <= 255 x 255
    inline uint16x8_t div255x8(uint16x8_t t) { return vrshrq_n_u16(vsraq_n_u16(t, t, 8), 8); }
    inline u32 div255(u32 t) { return (t + (t >> 8) + 128u) >> 8; }

    // One row of a picture upscaled 1.5x across, from the two source rows it is blended from
    // (kMid: their rounded average, else ~3/4 pa + 1/4 pb; interleaved RGB), w * 3 / 2 pixels
    // out, planar (R, G, B each stride bytes). w % 16 == 0. (A template, so the loops have no
    // branches and keep all in registers.)
    template <bool kMid>
    void upRow15T(const u8* pa, const u8* pb, u32 w, u8* out, u32 stride) {
        // Rows first, on the channels as they are loaded (the same per-byte arithmetic as on the
        // interleaved row): the rounded average of a and b for the middle phase, else ~3/4 a +
        // 1/4 b (the rounded average of a and the average of a and b). Then the columns.
        const auto rows16 = [](uint8x16_t a, uint8x16_t b) { return kMid ? vrhaddq_u8(a, b) : vrhaddq_u8(a, vhaddq_u8(a, b)); };
        const auto rows1 = [](u32 a, u32 b) { return static_cast<u8>(kMid ? (a + b + 1u) >> 1 : (a + ((a + b) >> 1) + 1u) >> 1); };
        const auto q8 = [](uint8x8_t a, uint8x8_t b) { return vrhadd_u8(a, vhadd_u8(a, b)); };
        const auto at = [](const u8* p, u32 i, u32 c) -> u32 { return p[i * 3u + c]; };
        uint8x8_t prevB[3] = { vdup_n_u8(rows1(at(pa, 0, 0), at(pb, 0, 0))), vdup_n_u8(rows1(at(pa, 0, 1), at(pb, 0, 1))),
                               vdup_n_u8(rows1(at(pa, 0, 2), at(pb, 0, 2))) };

        u32 x = 0;
        for (; x + 32u <= w; x += 32u) {          // 32 source pixels in, 48 out (16 lanes throughout)
            const uint8x16x3_t a0 = vld3q_u8(pa + x * 3u), a1 = vld3q_u8(pa + x * 3u + 48u);
            const uint8x16x3_t b0 = vld3q_u8(pb + x * 3u), b1 = vld3q_u8(pb + x * 3u + 48u);
            const u32 nx = (x + 32u < w) ? x + 32u : w - 1u;   // the pixel after (edge: the last)
            #pragma GCC unroll 3
            for (u32 c = 0; c < 3; ++c) {
                const uint8x16_t l0 = rows16(a0.val[c], b0.val[c]), l1 = rows16(a1.val[c], b1.val[c]);
                const uint8x16_t a = vuzp1q_u8(l0, l1);                                       // even pixels
                const uint8x16_t b = vuzp2q_u8(l0, l1);                                       // odd pixels
                const uint8x16_t l = vextq_u8(vcombine_u8(prevB[c], prevB[c]), b, 15);       // left of each even
                const uint8x16_t r = vextq_u8(a, vdupq_n_u8(rows1(at(pa, nx, c), at(pb, nx, c))), 1);   // right of each odd
                uint8x16x3_t o;
                o.val[0] = vrhaddq_u8(a, vhaddq_u8(a, l));
                o.val[1] = vrhaddq_u8(a, b);
                o.val[2] = vrhaddq_u8(b, vhaddq_u8(b, r));
                vst3q_u8(out + c * stride + (x / 2u) * 3u, o);
                prevB[c] = vget_high_u8(b);
            }
        }
        for (; x < w; x += 16u) {                 // (a last 16: w % 16 == 0)
            const uint8x16x3_t va = vld3q_u8(pa + x * 3u), vb = vld3q_u8(pb + x * 3u);
            const u32 nx = (x + 16u < w) ? x + 16u : w - 1u;
            for (u32 c = 0; c < 3; ++c) {
                const uint8x16_t line = rows16(va.val[c], vb.val[c]);
                const uint8x8_t a = vget_low_u8(vuzp1q_u8(line, line));
                const uint8x8_t b = vget_low_u8(vuzp2q_u8(line, line));
                const uint8x8_t l = vext_u8(prevB[c], b, 7);
                const uint8x8_t r = vext_u8(a, vdup_n_u8(rows1(at(pa, nx, c), at(pb, nx, c))), 1);
                uint8x8x3_t o;
                o.val[0] = q8(a, l);
                o.val[1] = vrhadd_u8(a, b);
                o.val[2] = q8(b, r);
                vst3_u8(out + c * stride + (x / 2u) * 3u, o);
                prevB[c] = b;
            }
        }
    }
    void upRow15(const u8* pa, const u8* pb, u32 w, bool mid, u8* out, u32 stride) {
        if (mid) upRow15T<true>(pa, pb, w, out, stride);
        else     upRow15T<false>(pa, pb, w, out, stride);
    }

    // Frame row Y of a picture upscaled 1.5x: every 2 source pixels become 3, weighted 3/4 + 1/4,
    // 1/2 + 1/2 and 1/4 + 3/4 (as Tesla's 4-bit upscale), rows first, then columns.
    const u8* wallUpRow(const WallSrc& ws, u32 Y, u32 worker) {
        const u32 slot = Y & 3u;
        if (s_wUpTag[worker][slot] == static_cast<s32>(Y)) return s_wUp[worker][slot];
        s_wUpTag[worker][slot] = static_cast<s32>(Y);
        const s32 k = static_cast<s32>(Y / 3u);
        const u32 phase = Y % 3u;

        const auto clampRow = [&](s32 r) -> u32 {
            return static_cast<u32>(r < 0 ? 0 : (r >= static_cast<s32>(ws.h) ? static_cast<s32>(ws.h) - 1 : r));
        };

        const u32 ra = clampRow(phase == 2u ? 2 * k + 1 : 2 * k);
        const u32 rb = clampRow(phase == 0u ? 2 * k - 1 : (phase == 1u ? 2 * k + 1 : 2 * k + 2));
        const u8* const pa = ws.px + static_cast<size_t>(ra) * ws.w * 3u;
        const u8* const pb = ws.px + static_cast<size_t>(rb) * ws.w * 3u;

        u8* const out = s_wUp[worker][slot];
        upRow15(pa, pb, ws.w, phase == 1u, out, kWallUpStride);
        return out;
    }

    // The wallpaper's row y at the frame's size: interleaved RGB (1:1) or planar (upscaled)
    inline const u8* wallRow(const WallSrc& ws, u32 y, u32 worker = 0) {
        return ws.up ? wallUpRow(ws, y, worker) : ws.px + static_cast<size_t>(y) * ws.w * 3u;
    }

    inline uint8x8x3_t wallLoad8(const WallSrc& ws, const u8* row, u32 x) {
        if (!ws.ps) return vld3_u8(row + x * 3u);
        uint8x8x3_t w;
        w.val[0] = vld1_u8(row + x);
        w.val[1] = vld1_u8(row + ws.ps + x);
        w.val[2] = vld1_u8(row + 2u * ws.ps + x);
        return w;
    }

    // 8 frame pixels (RGBA4444) over 8 wallpaper pixels -> RGBA8888 premultiplied, as premul8:
    // colour = frame x 17 + wallpaper x (255 - frame alpha x 17) / 255, alpha = frame alpha x 17
    // + bgA8 x (the same), each saturated (Switch 1's composeFullColor), then premultiplied.
    inline void bare8(uint8x8x3_t w, uint32x4_t* lo, uint32x4_t* hi) {   // nothing over an opaque wallpaper
        const uint8x8_t ff = vdup_n_u8(255);
        const uint8x16_t rg = vcombine_u8(vzip1_u8(w.val[0], w.val[1]), vzip2_u8(w.val[0], w.val[1]));
        const uint8x16_t ba = vcombine_u8(vzip1_u8(w.val[2], ff), vzip2_u8(w.val[2], ff));
        *lo = vreinterpretq_u32_u16(vzip1q_u16(vreinterpretq_u16_u8(rg), vreinterpretq_u16_u8(ba)));
        *hi = vreinterpretq_u32_u16(vzip2q_u16(vreinterpretq_u16_u8(rg), vreinterpretq_u16_u8(ba)));
    }
    // An opaque wallpaper (bgA8 255: the glass and the wallpaper as they are shown): the alpha
    // is then 255 whatever the frame's (a x 17 + div255(255 x (255 - a x 17))), and the
    // premultiply by it changes nothing (div255(c x 255) == c), so both are left out, in 8 bits:
    // the same values as below.
    inline void opaque8(uint8x8_t r8, uint8x8_t g8, uint8x8_t b8, uint32x4_t* lo, uint32x4_t* hi) {
        const uint8x8_t ff = vdup_n_u8(255);
        const uint8x16_t rg = vcombine_u8(vzip1_u8(r8, g8), vzip2_u8(r8, g8));
        const uint8x16_t ba = vcombine_u8(vzip1_u8(b8, ff), vzip2_u8(b8, ff));
        *lo = vreinterpretq_u32_u16(vzip1q_u16(vreinterpretq_u16_u8(rg), vreinterpretq_u16_u8(ba)));
        *hi = vreinterpretq_u32_u16(vzip2q_u16(vreinterpretq_u16_u8(rg), vreinterpretq_u16_u8(ba)));
    }
    inline void compose8(uint16x8_t p, uint8x8x3_t w, const WallSrc& ws, uint32x4_t* lo, uint32x4_t* hi) {
        if (ws.op8 == 255u && ws.bgA8 == 255u && !vmaxvq_u16(p)) { bare8(w, lo, hi); return; }
        if (ws.bgA8 == 255u) {
            // (the channels as bytes: the low byte is r | g << 4, the high one b | a << 4)
            const uint8x8_t lo8 = vmovn_u16(p), hi8 = vshrn_n_u16(p, 8), m = vdup_n_u8(0xF);
            const uint8x8_t v17 = vdup_n_u8(17);
            const uint8x8_t k   = vmul_u8(vsub_u8(vdup_n_u8(15), vshr_n_u8(hi8, 4)), v17);   // 255 - alpha
            if (ws.op8 < 255u) {                      // fading with the overlay
                const uint8x8_t op = vdup_n_u8(ws.op8);
                for (u32 c = 0; c < 3; ++c) w.val[c] = vmovn_u16(div255x8(vmull_u8(w.val[c], op)));
            }
            const auto over = [&](uint8x8_t uc, uint8x8_t wc) {
                return vqadd_u8(vmul_u8(uc, v17), vmovn_u16(div255x8(vmull_u8(wc, k))));
            };
            opaque8(over(vand_u8(lo8, m), w.val[0]), over(vshr_n_u8(lo8, 4), w.val[1]), over(vand_u8(hi8, m), w.val[2]), lo, hi);
            return;
        }
        const uint16x8_t m   = vdupq_n_u16(0xF);
        const uint16x8_t v17 = vdupq_n_u16(17);
        const uint16x8_t ua  = vshrq_n_u16(p, 12);
        const uint16x8_t k   = vmulq_u16(vsubq_u16(vdupq_n_u16(15), ua), v17);   // 255 - alpha
        uint16x8_t wr, wg, wb;
        if (ws.op8 < 255u) {                          // fading with the overlay
            const uint8x8_t op = vdup_n_u8(ws.op8);
            wr = div255x8(vmull_u8(w.val[0], op));
            wg = div255x8(vmull_u8(w.val[1], op));
            wb = div255x8(vmull_u8(w.val[2], op));
        } else {
            wr = vmovl_u8(w.val[0]); wg = vmovl_u8(w.val[1]); wb = vmovl_u8(w.val[2]);
        }
        const auto over = [&](uint16x8_t uc, uint16x8_t wc) {
            return vqmovn_u16(vaddq_u16(vmulq_u16(uc, v17), div255x8(vmulq_u16(wc, k))));
        };
        const uint8x8_t a8 = over(ua, vdupq_n_u16(ws.bgA8));
        const uint8x8_t r8 = over(vandq_u16(p, m), wr);
        const uint8x8_t g8 = over(vandq_u16(vshrq_n_u16(p, 4), m), wg);
        const uint8x8_t b8 = over(vandq_u16(vshrq_n_u16(p, 8), m), wb);
        const uint16x8_t r = div255x8(vmull_u8(r8, a8));
        const uint16x8_t g = div255x8(vmull_u8(g8, a8));
        const uint16x8_t b = div255x8(vmull_u8(b8, a8));
        const uint16x8_t rg = vorrq_u16(r, vshlq_n_u16(g, 8));                 // bytes r, g
        const uint16x8_t ba = vorrq_u16(b, vshll_n_u8(a8, 8));                 // bytes b, a
        *lo = vreinterpretq_u32_u16(vzip1q_u16(rg, ba));
        *hi = vreinterpretq_u32_u16(vzip2q_u16(rg, ba));
    }

    // The same for 8 RGBA8888 frame pixels
    inline void compose8(const u32* p, uint8x8x3_t w, const WallSrc& ws, uint32x4_t* lo, uint32x4_t* hi) {
        if (ws.op8 == 255u && ws.bgA8 == 255u && !vmaxvq_u32(vorrq_u32(vld1q_u32(p), vld1q_u32(p + 4)))) { bare8(w, lo, hi); return; }
        const uint8x8x4_t v = vld4_u8(reinterpret_cast<const u8*>(p));
        const uint8x8_t k = vmvn_u8(v.val[3]);        // 255 - alpha
        if (ws.op8 < 255u) {                          // fading with the overlay
            const uint8x8_t op = vdup_n_u8(ws.op8);
            for (u32 c = 0; c < 3; ++c) w.val[c] = vmovn_u16(div255x8(vmull_u8(w.val[c], op)));
        }
        const auto over = [&](uint8x8_t uc, uint8x8_t wc) { return vqadd_u8(uc, vmovn_u16(div255x8(vmull_u8(wc, k)))); };
        if (ws.bgA8 == 255u) {                        // (opaque: see opaque8)
            opaque8(over(v.val[0], w.val[0]), over(v.val[1], w.val[1]), over(v.val[2], w.val[2]), lo, hi);
            return;
        }
        const uint8x8_t a8 = over(v.val[3], vdup_n_u8(ws.bgA8));
        const uint16x8_t r = div255x8(vmull_u8(over(v.val[0], w.val[0]), a8));
        const uint16x8_t g = div255x8(vmull_u8(over(v.val[1], w.val[1]), a8));
        const uint16x8_t b = div255x8(vmull_u8(over(v.val[2], w.val[2]), a8));
        const uint16x8_t rg = vorrq_u16(r, vshlq_n_u16(g, 8));
        const uint16x8_t ba = vorrq_u16(b, vshll_n_u8(a8, 8));
        *lo = vreinterpretq_u32_u16(vzip1q_u16(rg, ba));
        *hi = vreinterpretq_u32_u16(vzip2q_u16(rg, ba));
    }

    // One pixel of the same (p: RGBA8888 straight, see srcPx); cov (255: whole) scales the wallpaper and its alpha (a rounded
    // corner's edge: the frame's pixel stays whole)
    inline u32 compose1(u32 p, const WallSrc& ws, const u8* row, u32 x, u32 cov = 255u) {
        const u32 f = cov < 255u ? div255(static_cast<u32>(ws.op8) * cov) : ws.op8;
        u32 wc[3];
        for (u32 c = 0; c < 3; ++c) {
            const u32 v = ws.ps ? row[c * ws.ps + x] : row[x * 3u + c];
            wc[c] = f < 255u ? div255(v * f) : v;
        }
        const u32 ua = p >> 24, k = 255u - ua;
        const auto over = [&](u32 uc, u32 g) { const u32 s = uc + div255(g * k); return s > 255u ? 255u : s; };
        const u32 a = over(ua, cov < 255u ? div255(static_cast<u32>(ws.bgA8) * cov) : ws.bgA8);
        const u32 r = over(p & 0xFFu, wc[0]), g = over(p >> 8 & 0xFFu, wc[1]), b = over(p >> 16 & 0xFFu, wc[2]);
        return div255(r * a) | (div255(g * a) << 8) | (div255(b * a) << 16) | (a << 24);
    }

    // v[i] lane j <-> v[j] lane i
    inline void transpose4(uint32x4_t* v) {
        const uint32x4_t t0 = vtrn1q_u32(v[0], v[1]), t1 = vtrn2q_u32(v[0], v[1]);
        const uint32x4_t t2 = vtrn1q_u32(v[2], v[3]), t3 = vtrn2q_u32(v[2], v[3]);
        v[0] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2)));
        v[1] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3)));
        v[2] = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2)));
        v[3] = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3)));
    }

    // Per alpha a, the four factors that turn a premultiplied pixel (r, g, b, a) into the
    // output in one multiply: (v x factor + 0x8000) >> 16. Colour: 255 / a; alpha:
    // s_alphaOut[a] / a. All 0 for a = 0, so a transparent pixel comes out 0. Rebuilt with
    // s_alphaOut (buildAlphaLut).
    alignas(16) u32 s_outFactor[256][4];
    bool s_lutReady = false;

    // The frame background's transparency (theme bg_alpha) as on Switch 1. The Switch 2 overlay
    // plane lets more of what is behind through at the same alpha. The theme's 4-bit steps are
    // too coarse to correct that where Tesla draws (13 -> 14 halves what shows through), so it is
    // done here at 8 bits, for the background alone:
    //   - the background's alpha A becomes T = 1 - (1 - A)^g (13 = 221 -> 251 at g = 2.1, what
    //     looked right on the console; 2.2 is the linear-light match);
    //   - anything drawn over the background (alpha above A: cursor, widget backdrop, text) keeps
    //     its own coverage over the new background: a' = T + (a - A) (255 - T) / (255 - A);
    //   - below A (the background fading in or out, its edges) scales with it: a' = a T / A.
    // So the background is the only thing that changes, and nothing else jumps or inverts.
    // config.ini [ultrahand] ounce_alpha_gamma = 2.1 (default); 1 = off.
    float g_alphaGamma = 2.1f;
    u8    s_alphaOut[256];     // a -> a' (identity unless a background alpha is set)
    std::atomic<u32> s_bgAlpha4{0};
    std::atomic<u32> s_lutGen{0};      // bumped when s_alphaOut changes

    // The surface in 16Bx2 block-linear order, premultiplied. The display turns such an image to
    // the handheld panel itself, as a game's, so handheld is drawn as docked is: upright, all of
    // 1920x1080. False only once the display has refused it (hostStart, the host loop): then
    // pitch-linear and straight, which has to be drawn turned in handheld, and gets 1080 rows for
    // the screen's width.
    std::atomic<bool> g_blockLinear{true};

    void buildAlphaLut(u32 a4) {
        const u32 A = a4 * 17u;
        u32 T = A;
        if (A > 0 && A < 255 && g_alphaGamma > 1.0f) {
            const float through = 1.0f - static_cast<float>(A) / 255.0f;
            T = static_cast<u32>((1.0f - __builtin_powf(through, g_alphaGamma)) * 255.0f + 0.5f);
            if (T < A) T = A;
            if (T > 254) T = 254;   // never opaque
        }
        if (T != A)
            VI_LOG("[vi2] background alpha %u (%u of 255) shown as %u of 255 (ounce_alpha_gamma %.2f)\n",
                 a4, A, T, static_cast<double>(g_alphaGamma));
        u8 lut[256];   // (built aside: the host thread reads the tables while it draws)
        for (u32 a = 0; a < 256; ++a) {
            u32 o = a;
            if (T != A) {
                if (a <= A) o = (a * T + A / 2) / A;
                else        o = T + ((a - A) * (255u - T) + (255u - A) / 2) / (255u - A);
            }
            lut[a] = static_cast<u8>(o);
        }
        const bool premul = g_blockLinear.load(std::memory_order_relaxed);   // (colours by lut[a] / a too)
        alignas(16) u32 factors[256][4];
        for (u32 a = 0; a < 256; ++a) {
            const u32 c = a ? (255u << 16) / a : 0u;
            // a x f3 is within a / 2 of lut[a] << 16, so the rounding shift gives lut[a] exactly
            const u32 f3 = a ? ((static_cast<u32>(lut[a]) << 16) + a / 2u) / a : 0u;
            factors[a][0] = factors[a][1] = factors[a][2] = premul ? f3 : c;
            factors[a][3] = f3;
        }
        std::memcpy(s_alphaOut, lut, sizeof(lut));
        std::memcpy(s_outFactor, factors, sizeof(factors));
        s_lutGen.fetch_add(1, std::memory_order_relaxed);   // (every pixel drawn again)
    }

    // One output pixel (RGBA8888, straight or premultiplied: s_outFactor) from blended premultiplied channels x 65536.
    inline uint32_t outPixel(uint32x4_t acc) {
        const uint32x4_t q = vrshrq_n_u32(acc, 16);   // premultiplied, 0..255
        const uint32x4_t u = vmulq_u32(q, vld1q_u32(s_outFactor[vgetq_lane_u32(q, 3)]));
        const uint16x4_t o = vrshrn_n_u32(u, 16);
        return vget_lane_u32(vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(o, o))), 0);
    }

    void buildLuts() {
        buildAlphaLut(s_bgAlpha4.load(std::memory_order_relaxed));
        s_lutReady = true;
    }

    // The surface rectangle a frame covers: [x0, x1) x [y0, y1). Empty if x0 >= x1.
    struct BlitRect {
        u32 x0, x1, y0, y1;
        bool operator==(const BlitRect& o) const { return x0 == o.x0 && x1 == o.x1 && y0 == o.y0 && y1 == o.y1; }
    };

    // Taps for the current layout (kept while it does not change: they cost ~3000 filter
    // setups) and the frame they read.
    //
    // The frame is copied out as premultiplied RGBA8888 (g_pm), as lines of the axis A
    // that surface columns step along (frame x docked, frame y when turned), one per
    // position on axis B (that surface rows step along). Each surface row is then made in
    // two passes: its B taps blend up to four of those lines into s_line (4 x u16 per A
    // position, NEON, 8 pixels at a time), and each surface pixel blends up to four
    // s_line entries by its A taps. Weights sum to 256 on each axis, so a pass's sums fit
    // (255 x 256 in u16, then x 256 in u32).
    Taps     s_colTaps[2048], s_rowTaps[2048];   // colTaps: axis A, rowTaps: axis B
    BlitRect s_rect{};

    // The columns' taps as two (the second may repeat the first): every layout but a frame
    // drawn smaller than it is, which keeps the general path.
    bool     s_twoTap = false;
    bool     s_oneToOne = false;   // ... each column one frame position, the next column the next
    u16      s_ci0[2048], s_ci1[2048], s_cw0[2048];

    // A run of the columns [s_perBeg, s_perEnd) whose taps repeat every 3 columns, 2 frame
    // positions on (Ultrahand's 1.5x scale, docked and handheld): group g (3 columns from
    // s_perBeg + 3g) reads positions k + s_perD0[j] and k + s_perD1[j] with weight s_perW[j],
    // k = s_ci0[s_perBeg] + 2g. Drawn without the per-column tables. Empty if none.
    u32      s_perBeg = 0, s_perEnd = 0;
    u32      s_perD0[3], s_perD1[3];
    u16      s_perW[3];
    u32      s_lenA = 0, s_lenB = 0;             // frame length along A / B
    u32      s_aMin = 0, s_aEnd = 0;             // A positions the rectangle reads
    u16      s_lines[kRowThreads][kFbMaxW * 4 + 32];   // the first pass's line (see drawRows)
    struct LayoutKey {
        u32 surfW, surfH, fw, fh;
        s32 lx, ly, rot;
        u32 lw, lh;
        bool operator==(const LayoutKey& o) const {
            return surfW == o.surfW && surfH == o.surfH && fw == o.fw && fh == o.fh &&
                   lx == o.lx && ly == o.ly && rot == o.rot && lw == o.lw && lh == o.lh;
        }
    };
    LayoutKey s_layout{};
    bool      s_layoutValid = false;
    u32       s_layoutGen = 0;           // bumped when the taps are made again
    u32       s_pmW = 0, s_pmH = 0;      // the frame g_pm holds, and how it is laid out
    bool      s_pmTurned = false;

    // The images as the host thread draws them over the surface (drawImages): taken from g_img
    // as each frame is copied out (only those with a larger version). mask: the box's frame
    // pixels that still show the image (see ImgEntry); tgt: the larger version resized to the
    // box's size on the surface, for the layout tgtGen was made for. Host thread only.
    struct HostImage {
        s32    x = 0, y = 0;
        u32    w = 0, h = 0;
        u32    key = 0;
        u8*    mask = nullptr; size_t maskCap = 0;
        u32*   tgt = nullptr; size_t tgtCap = 0;  u32 tw = 0, th = 0, tgtKey = 0, tgtGen = 0;
    };
    HostImage s_himg[kMaxFrameImages];
    u32       s_himgN = 0;
    FrameOutline s_hol[kMaxOutlines];   // the outlines, as the host thread draws them
    u32          s_holN = 0;

    // The current layout's mapping (prepareBlit): screen position = frame position x k + l;
    // screen pixels per surface pixel s (1280x720 screen, as there)
    struct SurfaceMap { float lx, ly, kx, ky, sx, sy; int rot; };
    SurfaceMap s_map{};

    // RGBA8888 (straight) resized: an area average where it shrinks, bilinear where it grows,
    // each axis on its own; blended premultiplied. (As tesla.cpp's, for the notification icons.)
    void resizeBitmap(const u32* src, u32 sw, u32 sh, u32* dst, u32 dw, u32 dh) {
        if (!sw || !sh || !dw || !dh) return;
        struct Tap { u32 i; float w; };
        constexpr u32 kMaxTaps = 20;
        const auto taps = [](u32 n, u32 m, u32 j, Tap* t) -> u32 {
            const float scale = static_cast<float>(n) / static_cast<float>(m);
            u32 c = 0;
            if (scale > 1.0f) {
                const float a = static_cast<float>(j) * scale, b = a + scale;
                for (u32 i = static_cast<u32>(a); i < n && static_cast<float>(i) < b && c < kMaxTaps; ++i) {
                    const float w = std::min(b, static_cast<float>(i + 1)) - std::max(a, static_cast<float>(i));
                    if (w > 0.0f) t[c++] = { i, w / scale };
                }
            } else {
                float p = (static_cast<float>(j) + 0.5f) * scale - 0.5f;
                if (p < 0.0f) p = 0.0f;
                u32 i0 = static_cast<u32>(p);
                if (i0 > n - 1) i0 = n - 1;
                const u32 i1 = i0 + 1 < n ? i0 + 1 : i0;
                const float f = p - static_cast<float>(i0);
                t[c++] = { i0, 1.0f - f };
                if (i1 != i0) t[c++] = { i1, f };
            }
            return c;
        };

        float* mid = static_cast<float*>(std::malloc(static_cast<size_t>(dw) * sh * 4 * sizeof(float)));
        if (!mid) return;

        Tap t[kMaxTaps];
        for (u32 x = 0; x < dw; ++x) {
            const u32 n = taps(sw, dw, x, t);
            for (u32 y = 0; y < sh; ++y) {
                float acc[4] = {};
                for (u32 k = 0; k < n; ++k) {
                    const u32 p = src[static_cast<size_t>(y) * sw + t[k].i];
                    const float a = static_cast<float>(p >> 24) * t[k].w;
                    acc[0] += static_cast<float>(p & 0xFFu) * a;
                    acc[1] += static_cast<float>((p >> 8) & 0xFFu) * a;
                    acc[2] += static_cast<float>((p >> 16) & 0xFFu) * a;
                    acc[3] += a;
                }
                std::memcpy(mid + (static_cast<size_t>(y) * dw + x) * 4, acc, sizeof(acc));
            }
        }
        for (u32 y = 0; y < dh; ++y) {
            const u32 n = taps(sh, dh, y, t);
            for (u32 x = 0; x < dw; ++x) {
                float acc[4] = {};
                for (u32 k = 0; k < n; ++k) {
                    const float* m = mid + (static_cast<size_t>(t[k].i) * dw + x) * 4;
                    for (u32 c = 0; c < 4; ++c) acc[c] += m[c] * t[k].w;
                }
                u32 out = 0;
                const float a = acc[3];
                for (u32 c = 0; c < 3; ++c) {
                    const float v = a > 0.0f ? acc[c] / a : 0.0f;
                    out |= static_cast<u32>(std::clamp(v + 0.5f, 0.0f, 255.0f)) << (8u * c);
                }
                out |= static_cast<u32>(std::clamp(a + 0.5f, 0.0f, 255.0f)) << 24;
                dst[static_cast<size_t>(y) * dw + x] = out;
            }
        }
        std::free(mid);
    }

    // Grows a buffer of T to n (kept when large enough). False: no memory.
    template<typename T> bool reserveBuf(T*& p, size_t& cap, size_t n) {
        if (n <= cap) return true;
        std::free(p);
        p = static_cast<T*>(std::malloc(n * sizeof(T)));
        cap = p ? n : 0;
        return p != nullptr;
    }

    // ---- What our frame is over, for the frosted glass (uhBackendCoveredCells) ----
    constexpr u32 kCells = UH_CELL_COLS * UH_CELL_ROWS, kCellPx = 8;
    Mutex    s_cellLock{};
    u8       s_cellOver[kCells];              // 1: our frame is over the cell, as last presented
    u32      s_cellSince[kCells];             // when that became so (ms)
    BlitRect s_cellRect{ 0, 0, 0, 0 };        // the frame's rectangle then
    u8       s_cellLuma[kCells];              // its brightness there (only while s_lumaOn: uhBackendOwnCells)
    u64      s_cellAskedMs = 0;               // when they were last asked for
    bool     s_lumaOn = false, s_lumaAll = false;   // (all: every cell is looked at with the next frame)
    std::atomic<bool> g_inShots{true};        // see uhBackendInScreenshots
    std::atomic<bool> g_isOutside{false};
    std::atomic<bool> g_outsideKnown{false};  // see uhBackendOutsideKnown
    std::atomic<u32>  g_displayHz{0};         // see uhBackendDisplayHz
    bool     s_outsideFailed = false;         // screen2 took no frames: not used again in this process

    inline void setCell(u32 i, bool over, u64 nowMs) {
        if (s_cellOver[i] == static_cast<u8>(over)) return;
        s_cellOver[i] = over;
        s_cellSince[i] = static_cast<u32>(nowMs);
    }

    // Nothing of ours on screen from now on
    void cellsAllOpen(u64 nowMs) {
        mutexLock(&s_cellLock);
        for (u32 i = 0; i < kCells; ++i) setCell(i, false, nowMs);
        s_cellRect = BlitRect{ 0, 0, 0, 0 };
        mutexUnlock(&s_cellLock);
    }

    // Copies what changed of the newest frame out (the lock is held for that copy only, so
    // Ultrahand can hand over its next frame while this one is scaled) and lets Ultrahand
    // draw the next. Then sets up the filter for this layout. Returns the rectangle the frame
    // covers, and in *changed the frame pixels that changed since the last call.
    // take: copy the submitted frame out (false: the layout only; the frame was taken early).
    // s_lastTook: this call read a frame; s_takenSeq: g_frameSeq when it did.
    bool s_lastTook = false;
    u32  s_takenSeq = 0;

    // Where the layer was for the frame in g_pm: the layout is made for it, not for the newest
    // submit. A frame taken early is presented while Tesla already draws the next one, and that
    // one's submit applies its move (g_layerX/Y): UltraGB's 3x player moves the layer between
    // the screen's top and bottom halves and its window inside the frame at once, and the frame
    // taken early was drawn at the old place with the window where the old place put it (for one
    // frame the window showed 80 rows off as it crossed the middle). Set as a frame is read, and
    // by a move with no new frame (the host loop); until a frame is read, the layer as set.
    LayerPlace s_pmPlace{};
    bool       s_pmPlaceSet = false;
    template <typename Fn> void shareRows(u32 y0, u32 y1, u32 px, const Fn& fn);   // (below, with its thread)

    BlitRect prepareBlitFrame(u32 surfW, u32 surfH, int rot, BoxList* changed, bool take = true) {
        constexpr float kScreenW = static_cast<float>(Vi2Surface::kWidth);    // 1280
        constexpr float kScreenH = static_cast<float>(Vi2Surface::kHeight);   // 720
        if (!s_lutReady)
            buildLuts();
        const bool turned = (rot != 0);

        mutexLock(&g_stateLock);
        if ((take && g_frameHeld && (g_src || g_src8)) || !s_pmPlaceSet) {   // (a frame read now, below)
            s_pmPlace    = LayerPlace{ g_layerX, g_layerY, g_layerW, g_layerH };
            s_pmPlaceSet = true;
        }
        const LayoutKey key{ surfW, surfH, g_frameW, g_frameH, s_pmPlace.x, s_pmPlace.y, rot, s_pmPlace.w, s_pmPlace.h };
        u32 fw = g_frameW, fh = g_frameH;
        if (fw && fh && static_cast<size_t>(fw) * fh > g_pmCap) {   // (host thread only: no one else reads it)
            std::free(g_pm);
            g_pmCap = 0;
            g_pm = static_cast<u32*>(std::malloc(static_cast<size_t>(fw) * fh * sizeof(u32)));
            if (g_pm) g_pmCap = static_cast<size_t>(fw) * fh;
            else      fw = fh = 0;   // no memory for it: nothing drawn (logged by the caller's empty rect)
        }
        
        // The frame's pixels are read only while it is held (see g_frameHeld). Taken back
        // before this (Tesla drawing again): nothing is copied, and what changed stays in g_dirty
        // for the next frame (presented again for it).
        const bool held = take && g_frameHeld && (g_src || g_src8);
        s_lastTook = held;
        BoxList dl;
        if (held) {
            dl = g_dirty;
            g_dirty.clear();
            s_takenSeq = g_frameSeq;
            g_submitUnseen = false;
        } else if (take && g_dirty.n) {
            ++g_frameSeq;
        }

        if (!held) {
            // (layout below as usual; no pixels, icons or masks this time.) If g_pm is laid out
            // for another size or rotation, the next frame read is copied whole.
            if (take && fw && fh && (fw != s_pmW || fh != s_pmH || turned != s_pmTurned)) {
                s_pmW = s_pmH = 0;
                ++g_frameSeq;
            }
        } else if (fw && fh) {
            // All of it when g_pm holds another frame size or layout (or none yet)
            if (fw != s_pmW || fh != s_pmH || turned != s_pmTurned) {
                dl.clear();
                boxListAdd(dl, Box{ 0, fw, 0, fh });
                s_pmW = fw; s_pmH = fh; s_pmTurned = turned;
            }
            for (u32 i = 0; i < dl.n; ++i) {   // whole 8-pixel runs (the frame is read 8 at a time)
                dl.b[i].x0 &= ~7u;
                dl.b[i].x1 = (dl.b[i].x1 + 7u) & ~7u;
                if (dl.b[i].x1 > fw) dl.b[i].x1 = fw;
                if (dl.b[i].y1 > fh) dl.b[i].y1 = fh;
            }
        } else {
            dl.clear();
            s_pmW = s_pmH = 0;
        }

        // The wallpaper under this frame (full colour): the picture at the frame's size, or 2/3
        // of it (upscaled here); any other size is not drawn.
        WallSrc ws{};
        if (held && fw && fh && g_wall.px) {
            const FrameWall& gw = g_wall;
            // (its window's size and place: the whole frame, or a part of it)
            const u32 ww = gw.winW ? gw.winW : fw, wh = gw.winW ? gw.winH : fh;
            const bool fits = gw.winX + ww <= fw && gw.winY + wh <= fh;
            const bool same = gw.w == ww && gw.h == wh;
            const bool up   = gw.w * 3u == ww * 2u && gw.h * 3u == wh * 2u &&
                              gw.w <= kWallUpMaxW && (gw.w % 16u) == 0;
            if (fits && (same || (up && !gw.planar))) {
                ws = WallSrc{ gw.px, gw.w, gw.h, up, gw.op8, gw.bgA8, wh,
                              gw.winY + std::min(gw.clipY0, wh), gw.winY + std::min(gw.clipY1, wh),
                              gw.rowOff - static_cast<s32>(gw.winY), gw.winX, gw.winX + ww,
                              up ? kWallUpStride : (gw.planar ? gw.w : 0u) };
                if (up && !(s_wUpFor == gw)) {   // other pixels: the upscaled rows made again
                    for (auto& tags : s_wUpTag) for (s32& t : tags) t = -1;
                    s_wUpFor = gw;
                }
            }
        }
        const bool owed = held && fw && fh && g_hashOwed;
        if (owed) {                                          // (such a frame is read whole)
            dl.clear();
            boxListAdd(dl, Box{ 0, fw, 0, fh });
            g_hashOwed = false;
        }
        // (one body for both frame formats; load8: 8 pixels as its premul8 / compose8 take them)
        const auto copyOut = [&](const auto* frame, const auto& load8) {
            const auto hashRows = [&](u32 ya, u32 yb) {      // (see g_hashOwed)
                const u32 gw = (fw + 7u) / 8u;
                for (u32 y = ya; y < yb; ++y) {
                    u32* const row = g_runHash + static_cast<size_t>(y) * gw;
                    const u32 yPart = srcYPart(y);
                    for (u32 g = 0; g < gw; ++g) row[g] = runHash(frame, yPart, g, fw);
                }
            };
            // 8 pixels of row y from x (a multiple of 8), the wallpaper's row wrow under those in
            // its columns; and one pixel
            const auto wall8 = [&](const auto* src, const u8* wrow, u32 x, u32 y, uint32x4_t* lo, uint32x4_t* hi) {
                if (x >= ws.x0 && x + 8u <= ws.x1) {
                    compose8(load8(src), wallLoad8(ws, wrow, x - ws.x0), ws, lo, hi);
                } else if (x >= ws.x1 || x + 8u <= ws.x0) {
                    premul8(load8(src), lo, hi);
                } else {                             // across the window's edge
                    u32 t[8];
                    for (u32 i = 0; i < 8; ++i)
                        t[i] = x + i >= ws.x0 && x + i < ws.x1 ? compose1(srcPx(x + i, y), ws, wrow, x + i - ws.x0)
                                                               : premul1(srcPx(x + i, y));
                    *lo = vld1q_u32(t);
                    *hi = vld1q_u32(t + 4);
                }
            };
            const auto wall1 = [&](const u8* wrow, u32 x, u32 y) {
                return x >= ws.x0 && x < ws.x1 ? compose1(srcPx(x, y), ws, wrow, x - ws.x0) : premul1(srcPx(x, y));
            };
            for (u32 bi = 0; bi < dl.n; ++bi) {
                const Box d = dl.b[bi];
                if (d.empty()) continue;
                if (!turned) {   // lines = frame rows: 8 pixels at a time
                    shareRows(d.y0, d.y1, (d.x1 - d.x0) * (d.y1 - d.y0), [&](u32 ya, u32 yb, u32 worker) {
                    for (u32 y = ya; y < yb; ++y) {
                        const auto* src = frame + srcYPart(y);
                        u32* dst = g_pm + static_cast<size_t>(y) * fw;
                        u32 x = d.x0;
                        if (wallOnRow(ws, y)) {
                            const u8* const wrow = wallRow(ws, wallRowIndex(ws, y), worker);
                            for (; x + 8u <= d.x1; x += 8u) {
                                uint32x4_t lo, hi;
                                wall8(src + srcXPart(x), wrow, x, y, &lo, &hi);
                                vst1q_u32(dst + x, lo);
                                vst1q_u32(dst + x + 4u, hi);
                            }
                            for (; x < d.x1; ++x)
                                dst[x] = wall1(wrow, x, y);
                            continue;
                        }
                        for (; x + 8u <= d.x1; x += 8u) {   // (x a multiple of 8: one contiguous run)
                            uint32x4_t lo, hi;
                            premul8(load8(src + srcXPart(x)), &lo, &hi);
                            vst1q_u32(dst + x, lo);
                            vst1q_u32(dst + x + 4u, hi);
                        }
                        for (; x < d.x1; ++x)
                            dst[x] = premul1(srcPx(x, y));
                    }
                    if (owed) hashRows(ya, yb);              // (while they are in the cache)
                    });
                } else {         // lines = frame columns: 4 rows x 8 columns at a time, turned
                    if (owed) hashRows(d.y0, d.y1);
                                 // (4x4 transposes) so each column gets 4 pixels in one store
                    for (u32 y0 = d.y0; y0 < d.y1; y0 += 4u) {
                        const u32 yn = d.y1 - y0 < 4u ? d.y1 - y0 : 4u;
                    
                        // (the wallpaper's rows for these 4: distinct slots of the upscaled rows)
                        const u8* wrows[4] = {};   // (null: no wallpaper on that row)
                        for (u32 i = 0; i < yn; ++i)
                            if (wallOnRow(ws, y0 + i)) wrows[i] = wallRow(ws, wallRowIndex(ws, y0 + i));
                        u32 x = d.x0;
                        if (yn == 4u) {
                            for (; x + 8u <= d.x1; x += 8u) {
                                uint32x4_t lo[4], hi[4];
                                for (u32 i = 0; i < 4; ++i) {
                                    const auto* const p = frame + srcYPart(y0 + i) + srcXPart(x);
                                    if (wrows[i]) wall8(p, wrows[i], x, y0 + i, &lo[i], &hi[i]);
                                    else          premul8(load8(p), &lo[i], &hi[i]);
                                }
                                transpose4(lo);
                                transpose4(hi);
                                for (u32 j = 0; j < 4; ++j) {
                                    vst1q_u32(g_pm + static_cast<size_t>(x + j) * fh + y0, lo[j]);
                                    vst1q_u32(g_pm + static_cast<size_t>(x + 4u + j) * fh + y0, hi[j]);
                                }
                            }
                        }
                        for (; x < d.x1; ++x) {
                            u32* dst = g_pm + static_cast<size_t>(x) * fh;
                            for (u32 i = 0; i < yn; ++i)
                                dst[y0 + i] = wrows[i] ? wall1(wrows[i], x, y0 + i)
                                                       : premul1(srcPx(x, y0 + i));
                        }
                    }
                }
            }
        };
        if (g_src8) copyOut(g_src8, [](const u32* p) { return p; });
        else        copyOut(g_src,  [](const u16* p) { return vld1q_u16(p); });

        // Rounded corners (the wallpaper's region): its first and last rows' edge pixels again,
        // the wallpaper under them scaled by their coverage
        if (ws.px && (g_wall.cutTopN || g_wall.cutBotN)) {
            const FrameWall& gw = g_wall;
            const auto cutRows = [&](const u8* cov, u32 n, bool top) {
                if (!cov || !n || ws.clipY1 <= ws.clipY0) return;
                const u32 nj = std::min(n, ws.clipY1 - ws.clipY0), ni = std::min(n, (ws.x1 - ws.x0) / 2u);
                for (u32 j = 0; j < nj; ++j) {
                    const u32 y = top ? ws.clipY0 + j : ws.clipY1 - 1u - j;
                    for (u32 bi = 0; bi < dl.n; ++bi) {
                        const Box d = dl.b[bi];
                        if (d.empty() || y < d.y0 || y >= d.y1) continue;
                        const u8* wrow = nullptr;
                        for (u32 i = 0; i < ni; ++i) {
                            const u32 c = cov[j * n + i];
                            if (c == 255u) continue;
                            for (const u32 x : { ws.x0 + i, ws.x1 - 1u - i }) {
                                if (x < d.x0 || x >= d.x1) continue;
                                if (!wrow) wrow = wallRow(ws, wallRowIndex(ws, y));
                                const u32 v = compose1(srcPx(x, y), ws, wrow, x - ws.x0, c);
                                if (!turned) g_pm[static_cast<size_t>(y) * fw + x] = v;
                                else         g_pm[static_cast<size_t>(x) * fh + y] = v;
                            }
                        }
                    }
                }
            };
            cutRows(gw.cutTop, gw.cutTopN, true);
            cutRows(gw.cutBot, gw.cutBotN, false);
        }

        // Where the frame still shows an image's pixel (see ImgEntry): px for icons (8888), ref
        // for kept images (the RGBA4444 drawn)
        const auto shows = [&](const ImgEntry& e, s32 x, s32 y, u32 lx, u32 ly) -> bool {
            if (x < 0 || y < 0 || x >= static_cast<s32>(fw) || y >= static_cast<s32>(fh)) return false;
            const u32 f = srcPx(static_cast<u32>(x), static_cast<u32>(y));

            if ((f >> 24) != 0xFFu) return false;
            
            for (u32 c = 0; c < 3; ++c) {
                const s32 fn = static_cast<s32>((f >> (8u * c + 4u)) & 0xFu);   // (its 4-bit step)
                s32 sn;
                if (e.px) {
                    const u32 sp = e.px[static_cast<size_t>(ly) * e.w + lx];
                    if ((sp >> 24) != 0xFFu) return false;
                    sn = static_cast<s32>((sp >> (8u * c)) & 0xFFu) >> 4;
                } else {
                    const u16 rp = e.ref[static_cast<size_t>(ly) * e.w + lx];
                    if ((rp >> 12) != 0xFu) return false;
                    sn = (rp >> (4u * c)) & 0xFu;
                }
                if (fn < sn - 1 || fn > sn) return false;
            }
            return true;
        };

        // Icons: their 8-bit colour over what was just copied out
        for (u32 ii = 0; ii < g_imgN && held && fw && fh; ++ii) {
            const FrameImage& im = g_img[ii];
            const ImgEntry* e = findEntry(im.key);

            if (!e || !e->px || e->w != im.w || e->h != im.h) continue;

            const s32 ix1 = im.x + static_cast<s32>(im.w), iy1 = im.y + static_cast<s32>(im.h);
            
            for (u32 bi = 0; bi < dl.n; ++bi) {
                const Box d = dl.b[bi];
                if (d.empty()) continue;
                const s32 x0 = std::max<s32>(static_cast<s32>(d.x0), std::max<s32>(im.x, 0));
                const s32 x1 = std::min<s32>(static_cast<s32>(d.x1), std::min<s32>(ix1, static_cast<s32>(fw)));
                const s32 y0 = std::max<s32>(static_cast<s32>(d.y0), std::max<s32>(im.y, 0));
                const s32 y1 = std::min<s32>(static_cast<s32>(d.y1), std::min<s32>(iy1, static_cast<s32>(fh)));
                for (s32 y = y0; y < y1; ++y) {
                    for (s32 x = x0; x < x1; ++x) {
                        const u32 lx = static_cast<u32>(x - im.x), ly = static_cast<u32>(y - im.y);
                        if (!shows(*e, x, y, lx, ly)) continue;
                        const u32 sp = e->px[static_cast<size_t>(ly) * e->w + lx];
                        if (!turned) g_pm[static_cast<size_t>(y) * fw + x] = sp;
                        else         g_pm[static_cast<size_t>(x) * fh + y] = sp;
                    }
                }
            }
        }
        // The images with a larger version, for drawImages: where the frame shows them
        s_holN = g_olN;
        for (u32 i = 0; i < g_olN; ++i) s_hol[i] = g_ol[i];
        if (held) s_himgN = 0;   // (not held: the last masks stay)
        for (u32 ii = 0; ii < g_imgN && held && fw && fh; ++ii) {
            const FrameImage& im = g_img[ii];
            const ImgEntry* e = findEntry(im.key);
            if (!e || !e->hi || !e->hiN || (!e->px && !e->ref) || e->w != im.w || e->h != im.h) continue;
            HostImage& hm = s_himg[s_himgN];
            
            // The mask again where the frame changed (an album art is ~140k pixels: not every
            // frame), or whole for another image or place
            const bool same = hm.mask && hm.key == im.key && hm.x == im.x && hm.y == im.y &&
                              hm.w == im.w && hm.h == im.h;
            if (!same && !reserveBuf(hm.mask, hm.maskCap, static_cast<size_t>(im.w) * im.h)) continue;
            if (hm.key != im.key) hm.tgtKey = 0;   // (another image in this slot: resized again)
            
            hm.key = im.key;
            hm.x = im.x; hm.y = im.y; hm.w = im.w; hm.h = im.h;
            
            const auto maskRect = [&](s32 x0, s32 y0, s32 x1, s32 y1) {
                x0 = std::max<s32>(x0, im.x); y0 = std::max<s32>(y0, im.y);
                x1 = std::min<s32>(x1, im.x + static_cast<s32>(im.w)); y1 = std::min<s32>(y1, im.y + static_cast<s32>(im.h));
                for (s32 y = y0; y < y1; ++y)
                    for (s32 x = x0; x < x1; ++x) {
                        const u32 lx = static_cast<u32>(x - im.x), ly = static_cast<u32>(y - im.y);
                        hm.mask[static_cast<size_t>(ly) * im.w + lx] = shows(*e, x, y, lx, ly) ? 1 : 0;
                    }
            };

            if (!same) {
                maskRect(im.x, im.y, im.x + static_cast<s32>(im.w), im.y + static_cast<s32>(im.h));
            } else {
                for (u32 bi = 0; bi < dl.n; ++bi)
                    if (!dl.b[bi].empty())
                        maskRect(static_cast<s32>(dl.b[bi].x0), static_cast<s32>(dl.b[bi].y0),
                                 static_cast<s32>(dl.b[bi].x1), static_cast<s32>(dl.b[bi].y1));
            }
            ++s_himgN;
        }
        if (held) g_frameHeld = false; // read: Tesla's again
        mutexUnlock(&g_stateLock);
        if (held) ueventSignal(&g_frameTaken);   // Tesla may draw its next frame now
        *changed = dl;

        if (s_layoutValid && key == s_layout)
            return s_rect;
        s_layout = key;
        s_layoutValid = true;
        ++s_layoutGen;
        s_rect = BlitRect{ 0, 0, 0, 0 };
        s_lenA = turned ? fh : fw;
        s_lenB = turned ? fw : fh;
        if (!fw || !fh || surfW > 2048 || surfH > 2048)
            return s_rect;

        const s32 ifw = static_cast<s32>(fw), ifh = static_cast<s32>(fh);
        
        // The layer on the 1280x720 screen: Tesla places and sizes it in vi's 1920x1080 space
        // (2/3 of that here), as on Switch 1; its frame fills it. Usually 1.5 vi pixels per
        // frame pixel (one here); 1 in UltraGB's pixel-perfect windows (2/3 here).
        const float lx = static_cast<float>(key.lx) * (2.0f / 3.0f);
        const float ly = static_cast<float>(key.ly) * (2.0f / 3.0f);
        const float kx = key.lw ? static_cast<float>(key.lw) * (2.0f / 3.0f) / static_cast<float>(fw) : 1.0f;
        const float ky = key.lh ? static_cast<float>(key.lh) * (2.0f / 3.0f) / static_cast<float>(fh) : 1.0f;
        
        // Screen pixels per surface pixel along the screen's x and y.
        const float sx = kScreenW / static_cast<float>(turned ? surfH : surfW);
        const float sy = kScreenH / static_cast<float>(turned ? surfW : surfH);
        
        // Frame position (pixel centres at whole numbers) of screen position s on each axis,
        // and frame pixels per surface pixel (the filter's radius).
        const auto fx = [&](float s) { return (s - lx) / kx - 0.5f; };
        const auto fy = [&](float s) { return (s - ly) / ky - 0.5f; };
        const float rx = sx / kx, ry = sy / ky;
        s_map = SurfaceMap{ lx, ly, kx, ky, sx, sy, rot };

        u32 cxFirst = surfW, cxEnd = 0, cyFirst = surfH, cyEnd = 0;
        for (u32 cx = 0; cx < surfW; ++cx) {
            const float c = static_cast<float>(cx) + 0.5f;
            if (!turned)        makeTaps(s_colTaps[cx], fx(c * sx), rx, ifw);              // frame x
            else if (rot == 90) makeTaps(s_colTaps[cx], fy(c * sy), ry, ifh);              // frame y
            else                makeTaps(s_colTaps[cx], fy(kScreenH - c * sy), ry, ifh);   // frame y
            if (s_colTaps[cx].n) { if (cx < cxFirst) cxFirst = cx; cxEnd = cx + 1u; }
        }
        for (u32 cy = 0; cy < surfH; ++cy) {
            const float c = static_cast<float>(cy) + 0.5f;
            if (!turned)        makeTaps(s_rowTaps[cy], fy(c * sy), ry, ifh);              // frame y
            else if (rot == 90) makeTaps(s_rowTaps[cy], fx(kScreenW - c * sx), rx, ifw);   // frame x
            else                makeTaps(s_rowTaps[cy], fx(c * sx), rx, ifw);              // frame x
            if (s_rowTaps[cy].n) { if (cy < cyFirst) cyFirst = cy; cyEnd = cy + 1u; }
        }
        if (cxFirst >= cxEnd || cyFirst >= cyEnd)
            return s_rect;

        // A positions the rectangle's columns read
        u32 aMin = s_lenA, aMax = 0;
        for (u32 cx = cxFirst; cx < cxEnd; ++cx) {
            const Taps& t = s_colTaps[cx];
            for (u32 i = 0; i < t.n; ++i) {
                if (t.idx[i] < 0) continue;
                const u32 a = static_cast<u32>(t.idx[i]);
                if (a < aMin) aMin = a;
                if (a > aMax) aMax = a;
            }
        }
        s_aMin = aMin;
        s_aEnd = (aMin <= aMax) ? aMax + 1u : aMin;
        s_rect = BlitRect{ cxFirst, cxEnd, cyFirst, cyEnd };
        s_twoTap = true;
        for (u32 cx = cxFirst; cx < cxEnd && s_twoTap; ++cx) {
            const Taps& t = s_colTaps[cx];
            if (t.n == 0) { s_ci0[cx] = s_ci1[cx] = static_cast<u16>(aMin); s_cw0[cx] = 0; continue; }   // (none: transparent)
            if (t.n > 2) { s_twoTap = false; break; }
            s_ci0[cx] = static_cast<u16>(t.idx[0]);
            s_ci1[cx] = static_cast<u16>(t.n == 2 ? t.idx[1] : t.idx[0]);
            s_cw0[cx] = t.n == 2 ? t.w[0] : 256;
        }
        s_oneToOne = s_twoTap;
        for (u32 cx = cxFirst; cx < cxEnd && s_oneToOne; ++cx) {
            const Taps& t = s_colTaps[cx];
            s_oneToOne = t.n && (s_cw0[cx] == 256u || s_cw0[cx] == 0u) &&
                         (s_cw0[cx] ? s_ci0[cx] : s_ci1[cx]) == aMin + (cx - cxFirst);
        }
        // The repeating run, if any: from the first column whose next 3 columns repeat its
        // group 2 positions on, for as long as every column keeps the pattern (the frame's
        // edges, where taps are clamped, fall outside it).
        s_perBeg = s_perEnd = 0;
        if (s_twoTap) {
            const auto sameAs = [](u32 c, u32 ref, u32 shift) {
                return s_ci0[c] == s_ci0[ref] + shift && s_ci1[c] == s_ci1[ref] + shift && s_cw0[c] == s_cw0[ref];
            };
            for (u32 cx = cxFirst; cx + 6u <= cxEnd; ++cx) {
                if (!(sameAs(cx + 3u, cx, 2u) && sameAs(cx + 4u, cx + 1u, 2u) && sameAs(cx + 5u, cx + 2u, 2u)))
                    continue;

                const u32 k = s_ci0[cx];
                bool ok = true;

                for (u32 j = 0; j < 3 && ok; ++j)
                    ok = s_ci0[cx + j] >= k && s_ci1[cx + j] >= k && s_ci0[cx + j] <= k + 3u && s_ci1[cx + j] <= k + 3u &&
                         s_colTaps[cx + j].n != 0;

                if (!ok) continue;

                for (u32 j = 0; j < 3; ++j) {
                    s_perD0[j] = s_ci0[cx + j] - k;
                    s_perD1[j] = s_ci1[cx + j] - k;
                    s_perW[j]  = s_cw0[cx + j];
                }

                u32 g = cx + 3u;
                while (g + 3u <= cxEnd && sameAs(g, g - 3u, 2u) && sameAs(g + 1u, g - 2u, 2u) && sameAs(g + 2u, g - 1u, 2u) &&
                       s_colTaps[g].n && s_colTaps[g + 1u].n && s_colTaps[g + 2u].n)
                    g += 3u;
                s_perBeg = cx;
                s_perEnd = g;

                break;
            }
        }
        return s_rect;
    }

    // First pass: s_line[a] = sum over the row's B taps of weight x line(b)[a], for a in
    // [a0, a1), premultiplied channels x 256.
    void blendLines(const Taps& rt, u16* s_line, u32 a0, u32 a1) {
        bool first = true;
        for (u32 j = 0; j < rt.n; ++j) {
            if (rt.idx[j] < 0) continue;
            const u8* src = reinterpret_cast<const u8*>(g_pm + static_cast<size_t>(rt.idx[j]) * s_lenA);
            const u16 w = rt.w[j];
            u32 a = a0;
            
            for (; a + 4u <= a1; a += 4u) {
                const uint8x16_t v  = vld1q_u8(src + a * 4u);
                const uint16x8_t lo = vmovl_u8(vget_low_u8(v));
                const uint16x8_t hi = vmovl_u8(vget_high_u8(v));
                u16* t = s_line + a * 4u;
                if (first) {
                    vst1q_u16(t,     vmulq_n_u16(lo, w));
                    vst1q_u16(t + 8, vmulq_n_u16(hi, w));
                } else {
                    vst1q_u16(t,     vmlaq_n_u16(vld1q_u16(t),     lo, w));
                    vst1q_u16(t + 8, vmlaq_n_u16(vld1q_u16(t + 8), hi, w));
                }
            }
            
            for (; a < a1; ++a) {
                u16* t = s_line + a * 4u;
                for (u32 c = 0; c < 4; ++c) {
                    const u16 v = static_cast<u16>(src[a * 4u + c] * w);
                    t[c] = first ? v : static_cast<u16>(t[c] + v);
                }
            }
            first = false;
        }
        if (first)   // no tap inside the frame (a row at its edge): transparent
            std::memset(s_line + a0 * 4u, 0, (a1 - a0) * 4u * sizeof(u16));
    }

    // Draws the surface rectangle r (inside s_rect) into dst, every pixel of it (transparent
    // ones as 0), so nothing needs clearing there first. [a0, a1): the A positions its
    // columns read. s_line: the first pass's line.
    void drawRows(uint32_t* dst, uint32_t strideP, const BlitRect& r, u32 a0, u32 a1, u16* s_line) {
        if (r.x0 >= r.x1 || r.y0 >= r.y1 || a0 >= a1)
            return;
        for (u32 cy = r.y0; cy < r.y1; ++cy) {
            uint32_t* drow = dst + static_cast<size_t>(cy) * strideP;
            const Taps& rt = s_rowTaps[cy];
            if (!rt.n) {
                std::memset(drow + r.x0, 0, (r.x1 - r.x0) * sizeof(uint32_t));
                continue;
            }
            if (s_oneToOne && rt.n <= 2 && (rt.w[0] == 256u || (rt.n == 2 && rt.w[1] == 256u))) {
                // One frame pixel each: as it is where opaque or clear (s_outFactor leaves both so)
                const u32* src = g_pm + static_cast<size_t>(rt.w[0] == 256u ? rt.idx[0] : rt.idx[1]) * s_lenA + s_aMin - s_rect.x0;
                u32 cx = r.x0;
                const auto some = [&](u32 n) {
                    for (u32 e = cx + n; cx < e; ++cx)
                        drow[cx] = outPixel(vshll_n_u16(vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(src[cx])))), 16));
                };
                for (; cx + 4u <= r.x1;) {
                    const uint32x4_t v = vld1q_u32(src + cx);
                    const uint32x4_t al = vshrq_n_u32(v, 24);
                    if (vminvq_u32(al) == 255u || !vmaxvq_u32(v)) { vst1q_u32(drow + cx, v); cx += 4u; continue; }
                    // (outPixel for four)
                    const uint16x8_t lo = vmovl_u8(vget_low_u8(vreinterpretq_u8_u32(v))), hi = vmovl_high_u8(vreinterpretq_u8_u32(v));
                    const auto out = [](uint16x4_t p, u32 a) { return vmulq_u32(vmovl_u16(p), vld1q_u32(s_outFactor[a])); };
                    const uint16x8_t o0 = vcombine_u16(vrshrn_n_u32(out(vget_low_u16(lo), vgetq_lane_u32(al, 0)), 16),
                                                       vrshrn_n_u32(out(vget_high_u16(lo), vgetq_lane_u32(al, 1)), 16));
                    const uint16x8_t o1 = vcombine_u16(vrshrn_n_u32(out(vget_low_u16(hi), vgetq_lane_u32(al, 2)), 16),
                                                       vrshrn_n_u32(out(vget_high_u16(hi), vgetq_lane_u32(al, 3)), 16));
                    vst1q_u8(reinterpret_cast<u8*>(drow + cx), vcombine_u8(vqmovn_u16(o0), vqmovn_u16(o1)));
                    cx += 4u;
                }
                some(r.x1 - cx);
                continue;
            }
            blendLines(rt, s_line, a0, a1);
            if (s_twoTap) {
                // Each pixel: its two positions blended, then its channels times its alpha's four
                // output factors (s_outFactor: straight colour, the output alpha, or 0). The same
                // arithmetic in every path below, so a pixel comes out the same in any of them.
                const auto px2 = [](const u16* a0p, const u16* a1p, u16 wa, const u16* b0p, const u16* b1p, u16 wb,
                                    uint32_t* out) {
                    uint32x4_t pa = vmull_n_u16(vld1_u16(a0p), wa);
                    pa = vmlal_n_u16(pa, vld1_u16(a1p), static_cast<u16>(256u - wa));
                    uint32x4_t pb = vmull_n_u16(vld1_u16(b0p), wb);
                    pb = vmlal_n_u16(pb, vld1_u16(b1p), static_cast<u16>(256u - wb));
                    // premultiplied, 0..255 (each channel at most its alpha)
                    const uint32x4_t qa = vrshrq_n_u32(pa, 16), qb = vrshrq_n_u32(pb, 16);
                    const uint32x4_t ua = vmulq_u32(qa, vld1q_u32(s_outFactor[vgetq_lane_u32(qa, 3)]));
                    const uint32x4_t ub = vmulq_u32(qb, vld1q_u32(s_outFactor[vgetq_lane_u32(qb, 3)]));
                    const uint16x8_t o = vcombine_u16(vrshrn_n_u32(ua, 16), vrshrn_n_u32(ub, 16));
                    vst1_u8(reinterpret_cast<u8*>(out), vqmovn_u16(o));
                };
                const auto px1 = [&](u32 cx) {
                    const u16 w0 = s_cw0[cx];
                    uint32x4_t p = vmull_n_u16(vld1_u16(s_line + s_ci0[cx] * 4u), w0);
                    p = vmlal_n_u16(p, vld1_u16(s_line + s_ci1[cx] * 4u), static_cast<u16>(256u - w0));
                    drow[cx] = outPixel(p);
                };
                
                // Columns [c0, c1) from the per-column tables, two at a time
                const auto span = [&](u32 c0, u32 c1) {
                    u32 cx = c0;
                    for (; cx + 2u <= c1; cx += 2u)
                        px2(s_line + s_ci0[cx] * 4u, s_line + s_ci1[cx] * 4u, s_cw0[cx],
                            s_line + s_ci0[cx + 1] * 4u, s_line + s_ci1[cx + 1] * 4u, s_cw0[cx + 1], drow + cx);
                    if (cx < c1) px1(cx);
                };
                
                // The repeating run's whole groups inside [r.x0, r.x1): 6 columns (two groups)
                // at a time from the positions alone, then the rest from the tables.
                u32 gBeg = r.x1, gEnd = r.x1;
                if (s_perEnd > s_perBeg && r.x1 > s_perBeg && r.x0 < s_perEnd) {
                    gBeg = r.x0 <= s_perBeg ? s_perBeg : s_perBeg + ((r.x0 - s_perBeg + 2u) / 3u) * 3u;
                    const u32 lim = r.x1 < s_perEnd ? r.x1 : s_perEnd;
                    gEnd = gBeg + ((lim > gBeg ? lim - gBeg : 0u) / 6u) * 6u;
                    if (gEnd <= gBeg) gBeg = gEnd = r.x1;
                }
                span(r.x0, gBeg < r.x1 ? gBeg : r.x1);
                if (gEnd > gBeg) {
                    const u32 d00 = s_perD0[0] * 4u, d01 = s_perD0[1] * 4u, d02 = s_perD0[2] * 4u;
                    const u32 d10 = s_perD1[0] * 4u, d11 = s_perD1[1] * 4u, d12 = s_perD1[2] * 4u;
                    const u16 w0 = s_perW[0], w1 = s_perW[1], w2 = s_perW[2];
                    const u16* base = s_line + (s_ci0[s_perBeg] + 2u * ((gBeg - s_perBeg) / 3u)) * 4u;
                    for (u32 cx = gBeg; cx < gEnd; cx += 6u, base += 16u) {   // (two groups: 4 positions on)
                        const u16* nb = base + 8u;                              // the second group's
                        px2(base + d00, base + d10, w0, base + d01, base + d11, w1, drow + cx);
                        px2(base + d02, base + d12, w2, nb + d00, nb + d10, w0, drow + cx + 2u);
                        px2(nb + d01, nb + d11, w1, nb + d02, nb + d12, w2, drow + cx + 4u);
                    }
                    span(gEnd, r.x1);
                }
                continue;
            }
            for (u32 cx = r.x0; cx < r.x1; ++cx) {
                const Taps& ct = s_colTaps[cx];
                uint32x4_t acc = vdupq_n_u32(0);
                for (u32 i = 0; i < ct.n; ++i) {
                    if (ct.idx[i] < 0) continue;
                    acc = vmlal_n_u16(acc, vld1_u16(s_line + static_cast<u32>(ct.idx[i]) * 4u), ct.w[i]);
                }
                drow[cx] = outPixel(acc);
            }
        }
    }

    //-----------------------------------------------------------------------------
    // Block-linear surface (g_blockLinear)
    //-----------------------------------------------------------------------------
    // Everything above and below draws rows of pixels. For a block-linear surface they go to a
    // strip of up to 16 rows (one per drawing thread), and from it to their places: blocks of
    // 16 x 16 pixels (two 512-byte GOBs), each made of 16-byte pieces of 4 pixels.

    constexpr u32 kBlStripW = 1920, kBlRows = 16;
    u32* s_blStrip[kRowThreads] = {};   // (kBlStripW x kBlRows each; hostStart, the helpers' in rowHelpersStart)

    // A piece's place in its block, in pixels: by its row, and by its column (0..3). Not the order
    // of Tesla's own frame (Renderer::getPixelOffset): this one is the display's.
    constexpr u32 blRow(u32 y) { return ((y >> 3) * 512u + ((y & 4u) << 5) + ((y & 3u) << 4)) / 4u; }
    constexpr u32 blPiece(u32 i) { return ((i >> 1) * 0x100u + (i & 1u) * 0x40u) / 4u; }

    // Pixel (0, y)'s block row, at y's place in its blocks (add 256 per 16 pixels, and the piece's)
    inline size_t blRowStart(u32 y, u32 strideP) {
        return static_cast<size_t>(y / kBlRows) * strideP * kBlRows + blRow(y % kBlRows);
    }

    // Rows r of the surface from (put) or to linear rows, row r.y0 at lin
    template <bool PUT>
    void blMove(uint32_t* surf, u32* lin, uint32_t strideP, const BlitRect& r) {
        for (u32 y = r.y0; y < r.y1; ++y, lin += kBlStripW) {
            u32* const base = surf + blRowStart(y, strideP);
            const auto at = [&](u32 x) { return base + (x >> 4) * 256u + blPiece((x >> 2) & 3u); };
            const auto one = [&](u32 x) {
                if constexpr (PUT) at(x)[x & 3u] = lin[x];
                else               lin[x] = at(x)[x & 3u];
            };
            u32 x = r.x0;
            for (; x < r.x1 && (x & 3u); ++x) one(x);
            for (; x < r.x1 && (x & 15u) && x + 4u <= r.x1; x += 4u) {
                if constexpr (PUT) vst1q_u32(at(x), vld1q_u32(lin + x));
                else               vst1q_u32(lin + x, vld1q_u32(at(x)));
            }
            if (!(x & 15u)) {
                constexpr u32 p1 = blPiece(1), p2 = blPiece(2), p3 = blPiece(3);
                u32* b = base + (x >> 4) * 256u;
                for (; x + 16u <= r.x1; x += 16u, b += 256u) {
                    if constexpr (PUT) {
                        vst1q_u32(b, vld1q_u32(lin + x));           vst1q_u32(b + p1, vld1q_u32(lin + x + 4u));
                        vst1q_u32(b + p2, vld1q_u32(lin + x + 8u)); vst1q_u32(b + p3, vld1q_u32(lin + x + 12u));
                    } else {
                        vst1q_u32(lin + x, vld1q_u32(b));           vst1q_u32(lin + x + 4u, vld1q_u32(b + p1));
                        vst1q_u32(lin + x + 8u, vld1q_u32(b + p2)); vst1q_u32(lin + x + 12u, vld1q_u32(b + p3));
                    }
                }
            }
            for (; x + 4u <= r.x1; x += 4u) {
                if constexpr (PUT) vst1q_u32(at(x), vld1q_u32(lin + x));
                else               vst1q_u32(lin + x, vld1q_u32(at(x)));
            }
            for (; x < r.x1; ++x) one(x);
        }
    }

    // fn(part, dst) for r in strips within one row of blocks, dst such that rows are drawn in the
    // strip as on a linear surface kBlStripW wide
    template <typename Fn>
    void blStrips(const BlitRect& r, u32* strip, Fn&& fn) {
        for (u32 y = r.y0; y < r.y1;) {
            BlitRect part = r;
            part.y0 = y;
            part.y1 = std::min((y / kBlRows + 1u) * kBlRows, r.y1);
            fn(part, reinterpret_cast<uint32_t*>(reinterpret_cast<uintptr_t>(strip) -
                                                 static_cast<uintptr_t>(y) * kBlStripW * sizeof(u32)));
            y = part.y1;
        }
    }

    // drawRows to the surface in its format (worker: which thread, see kRowThreads)
    void drawRowsTo(uint32_t* dst, uint32_t strideP, const BlitRect& r, u32 a0, u32 a1, u32 worker) {
        if (!g_blockLinear.load(std::memory_order_relaxed)) {
            drawRows(dst, strideP, r, a0, a1, s_lines[worker]);
            return;
        }
        if (r.x0 >= r.x1 || a0 >= a1) return;
        blStrips(r, s_blStrip[worker], [&](const BlitRect& part, uint32_t* lin) {
            drawRows(lin, kBlStripW, part, a0, a1, s_lines[worker]);
            blMove<true>(dst, s_blStrip[worker], strideP, part);
        });
    }

    // Rectangle r from the other buffer (whole 4-pixel pieces: around r both hold the same)
    void copySurfaceRect(uint32_t* dst, const uint32_t* src, uint32_t strideP, const BlitRect& r) {
        if (!g_blockLinear.load(std::memory_order_relaxed)) {
            const size_t rowBytes = static_cast<size_t>(r.x1 - r.x0) * 4u;
            for (u32 y = r.y0; y < r.y1; ++y) {
                const size_t off = static_cast<size_t>(y) * strideP + r.x0;
                std::memcpy(dst + off, src + off, rowBytes);
            }
            return;
        }
        for (u32 y = r.y0; y < r.y1; ++y) {
            const size_t base = blRowStart(y, strideP);
            for (u32 x = r.x0 & ~3u; x < r.x1; x += 4u) {
                const size_t off = base + (x >> 4) * 256u + blPiece((x >> 2) & 3u);
                vst1q_u32(dst + off, vld1q_u32(src + off));
            }
        }
    }

    // Rectangle r out of the data cache
    void flushSurfaceRect(uint32_t* dst, uint32_t strideP, const BlitRect& r) {
        if (r.x0 >= r.x1) return;
        if (!g_blockLinear.load(std::memory_order_relaxed)) {
            for (u32 y = r.y0; y < r.y1; ++y)
                armDCacheFlush(dst + static_cast<size_t>(y) * strideP + r.x0, (r.x1 - r.x0) * 4u);
            return;
        }
        const u32 b0 = r.x0 >> 4, b1 = (r.x1 + 15u) >> 4;   // (a row of blocks: one run of memory)
        for (u32 y = r.y0 / kBlRows; y * kBlRows < r.y1; ++y)
            armDCacheFlush(dst + static_cast<size_t>(y) * strideP * kBlRows + b0 * 256u, (b1 - b0) * 1024u);
    }

    void drawImagesTo(uint32_t* dst, uint32_t strideP, const BlitRect& r);

    // The cells a frame just drawn into fb is over: only those in the parts of it drawn or copied
    // now are looked at again (all: every one of them).
    void noteCells(const uint32_t* fb, u32 strideP, const BlitRect& r, const BlitRect* drawn, u32 nDrawn, bool all, u64 nowMs) {
        mutexLock(&s_cellLock);
        // (the pictures leave the overlay out: nobody asks, see uhBackendCoveredCells)
        if (!s_lumaOn && g_isOutside.load(std::memory_order_relaxed) && nowMs > s_cellAskedMs + 1000u) {
            s_lumaAll = true;                               // (every cell again, should they)
            mutexUnlock(&s_cellLock);
            return;
        }
        if (!g_blockLinear.load(std::memory_order_relaxed) || s_layout.surfW != 1920u || s_layout.surfH != 1080u) {
            for (u32 i = 0; i < kCells; ++i) setCell(i, true, nowMs);   // (not known: read while hidden only)
            s_cellRect = BlitRect{ 0, 0, 0, 0 };
            mutexUnlock(&s_cellLock);
            return;
        }
        const auto look = [&](const BlitRect& d) {
            if (d.x0 >= d.x1 || d.y0 >= d.y1) return;
            const u32 c1 = std::min((d.x1 - 1u) / kCellPx + 1u, UH_CELL_COLS), w1 = std::min((d.y1 - 1u) / kCellPx + 1u, UH_CELL_ROWS);
            for (u32 row = d.y0 / kCellPx; row < w1; ++row)
                for (u32 col = d.x0 / kCellPx; col < c1; ++col) {
                    // (5 places of it: only panels matter, and they are larger than a cell)
                    static constexpr u8 kAt[5][2] = { { 4, 4 }, { 1, 1 }, { 6, 1 }, { 1, 6 }, { 6, 6 } };
                    bool over = false;
                    for (u32 k = 0; k < 5 && !over; ++k) {
                        const u32 x = col * kCellPx + kAt[k][0], y = row * kCellPx + kAt[k][1];
                        over = x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1 &&
                               (fb[blRowStart(y, strideP) + (x >> 4) * 256u + blPiece((x >> 2) & 3u) + (x & 3u)] >> 24);
                    }
                    setCell(row * UH_CELL_COLS + col, over, nowMs);
                    if (s_lumaOn) {
                        u32 sum = 0;
                        for (u32 y = row * kCellPx + 1; y < (row + 1) * kCellPx; y += 3)
                            for (u32 x = col * kCellPx + 1; x < (col + 1) * kCellPx; x += 3) {
                                if (x < r.x0 || x >= r.x1 || y < r.y0 || y >= r.y1) continue;
                                const u32 c = fb[blRowStart(y, strideP) + (x >> 4) * 256u + blPiece((x >> 2) & 3u) + (x & 3u)];
                                sum += (c & 0xFF) * 54u + ((c >> 8) & 0xFF) * 183u + ((c >> 16) & 0xFF) * 19u;
                            }
                        s_cellLuma[row * UH_CELL_COLS + col] = static_cast<u8>(sum / (9u * 256u));
                    }
                }
        };
        if (all || std::exchange(s_lumaAll, false) || !(s_cellRect == r)) {
            look(s_cellRect);        // (where it was)
            look(r);
            s_cellRect = r;
        } else {
            for (u32 k = 0; k < nDrawn; ++k) look(drawn[k]);
        }
        mutexUnlock(&s_cellLock);
    }

    void blFree() {
        for (u32*& p : s_blStrip) { std::free(p); p = nullptr; }
    }

    // A thread on one of the system's cores (6 and 7; never the game's), other than avoid where
    // there is another; the process's default (-2) under a policy with no real core (migration's:
    // core 63 only, where threads take turns). See plugin_cores.h.
    Result createOnSystemCore(Thread* t, ThreadFunc fn, size_t stack, int prio, s32* outCore, s32 avoid) {
        const u32 cores = pluginCores() & PLUGIN_SYSTEM_CORES;
        VI_LOG("[vi2] process cores 0x%x (this thread on core %d)\n", pluginCores(),
             static_cast<int>(svcGetCurrentProcessorNumber()));
        prio = pluginPriority(prio);
        for (s32 core = PLUGIN_CORE_COUNT - 1; core >= 0; --core) {
            if (core == avoid || !((cores >> core) & 1)) continue;
            const Result rc = threadCreate(t, fn, nullptr, nullptr, stack, prio, core);
            if (R_SUCCEEDED(rc)) { if (outCore) *outCore = core; return rc; }
        }
        const s32 core = pluginSystemCore();
        const Result rc = threadCreate(t, fn, nullptr, nullptr, stack, prio, core);
        if (R_SUCCEEDED(rc) && outCore) *outCore = core;
        return rc;
    }

    // Row worker: shares the host thread's copying out and scaling, on the system's other core
    // (made in hostStart only when there are two, joined in hostStop). And helpers at the render
    // threads' priority on any core, so the game comes first on its own. All take kSplitRows rows at a
    // time until none are left, so one held up by something else only leaves more to the others.
    // (Measured in games and at HOME: 4.0 -> 2.3 ms a frame with the glass, 4.1 -> 2.7 with an
    // animated wallpaper, the slowest frames as much.)
    constexpr u32 kSplitRows  = 16;
    constexpr u32 kSplitMinPx = 256 * 256;   // smaller rectangles cost less than the hand-over
    struct RowJob {
        void (*run)(const void* fn, u32 y0, u32 y1, u32 worker);
        const void* fn;
        u32 y0, y1;
    };
    Thread            s_rowThread{};
    bool              s_rowUp = false;
    bool              s_rowQuit = false;     // (set before s_rowGo is signalled)
    RowJob            s_rowJob{};
    std::atomic<u32>  s_rowNext{0};
    Semaphore         s_rowGo, s_rowDone;
    // The helpers join a job only while it is open, and are waited for only once they have: one
    // that gets no core in time holds nothing up.
    constexpr u32     kJobShut = 1u << 31;
    Thread            s_helperThread[kRowHelpers]{};
    bool              s_helperUp[kRowHelpers] = {};
    UEvent            s_helperGo[kRowHelpers];
    std::atomic<u32>  s_helpersIn{kJobShut}; // how many are in the job; kJobShut: not open (any more)
    std::atomic<bool> s_helperQuit{false};
    Semaphore         s_helpersOut;          // the last one in left after it was shut

    void takeRows(u32 worker) {
        const RowJob& j = s_rowJob;
        for (;;) {
            const u32 y = s_rowNext.fetch_add(kSplitRows, std::memory_order_relaxed);
            if (y >= j.y1) return;
            j.run(j.fn, std::max(y, j.y0), std::min(y + kSplitRows, j.y1), worker);
        }
    }

    // fn(from, to, worker) for the rows [y0, y1) in parts of kSplitRows, each starting at a multiple
    // of it (block-linear: a row of blocks, so the threads share no cache line). px: how much
    // it is; little: all at once here. Host thread only.
    template <typename Fn>
    void shareRows(u32 y0, u32 y1, u32 px, const Fn& fn) {
        if (y0 >= y1) return;
        if (!s_rowUp || px < kSplitMinPx) { fn(y0, y1, 0u); return; }
        s_rowJob = RowJob{ [](const void* f, u32 a, u32 b, u32 w) { (*static_cast<const Fn*>(f))(a, b, w); }, &fn, y0, y1 };
        s_rowNext.store(y0 & ~(kSplitRows - 1u), std::memory_order_relaxed);
        s_helpersIn.store(0, std::memory_order_release);
        for (u32 i = 0; i < kRowHelpers; ++i)
            if (s_helperUp[i]) ueventSignal(&s_helperGo[i]);
        semaphoreSignal(&s_rowGo);
        takeRows(0);
        semaphoreWait(&s_rowDone);
        if (s_helpersIn.fetch_or(kJobShut, std::memory_order_acq_rel)) semaphoreWait(&s_helpersOut);
    }

    void rowWorkerMain(void*) {
        for (;;) {
            semaphoreWait(&s_rowGo);
            if (s_rowQuit) return;
            takeRows(1);
            semaphoreSignal(&s_rowDone);
        }
    }

    void rowHelperMain(void* arg) {
        const u32 i = static_cast<u32>(reinterpret_cast<uintptr_t>(arg));
        for (;;) {
            waitSingle(waiterForUEvent(&s_helperGo[i]), UINT64_MAX);
            if (s_helperQuit.load(std::memory_order_acquire)) return;
            u32 in = s_helpersIn.load(std::memory_order_acquire);
            while (!(in & kJobShut) && !s_helpersIn.compare_exchange_weak(in, in + 1, std::memory_order_acq_rel)) {}
            if (in & kJobShut) continue;             // (too late for it)
            takeRows(2 + i);
            if (s_helpersIn.fetch_sub(1, std::memory_order_acq_rel) == (kJobShut | 1u)) semaphoreSignal(&s_helpersOut);
        }
    }

    // Only where the process may use the game's cores, and with memory to spare for their strips
    // (120 KB each; the surfaces have theirs already): what is free sets the overlay's features next
    // (getCurrentHeapSize), and is not to drop a step for these.
    void rowHelpersStart() {
        constexpr u64 kKeepFree = 12u * 1024u * 1024u;
        semaphoreInit(&s_helpersOut, 0);
        s_helperQuit.store(false, std::memory_order_release);
        s_helpersIn.store(kJobShut, std::memory_order_release);
        for (u32 i = 0; i < kRowHelpers; ++i) {
            constexpr size_t kStripBytes = kBlStripW * kBlRows * sizeof(u32);
            const s32 core = pluginOtherCore(-1, 2 + static_cast<int>(i));   // (past the system's two)
            u32*& strip = s_blStrip[2 + i];
            if (core < 0) return;
            if (!strip && ult::getFreeHeapSize() >= kStripBytes + kKeepFree)
                strip = static_cast<u32*>(std::aligned_alloc(64, kStripBytes));
            if (!strip) return;
            ueventCreate(&s_helperGo[i], true);
            if (R_FAILED(threadCreate(&s_helperThread[i], rowHelperMain, reinterpret_cast<void*>(static_cast<uintptr_t>(i)),
                                      nullptr, 0x2000, pluginPriority(0x3B), core))) return;
            pluginThreadFloat(s_helperThread[i].handle, PLUGIN_ALL_CORES);
            if (R_FAILED(threadStart(&s_helperThread[i]))) { threadClose(&s_helperThread[i]); return; }
            s_helperUp[i] = true;
        }
    }

    void rowHelpersStop() {
        s_helperQuit.store(true, std::memory_order_release);
        for (u32 i = 0; i < kRowHelpers; ++i) {
            if (!s_helperUp[i]) continue;
            ueventSignal(&s_helperGo[i]);
            threadWaitForExit(&s_helperThread[i]);
            threadClose(&s_helperThread[i]);
            s_helperUp[i] = false;
        }
    }

    void rowWorkerStart(s32 hostCore) {
        const u32 cores = pluginCores() & PLUGIN_SYSTEM_CORES;
        if (s_rowUp || hostCore < 0 || !(cores & ~(1u << hostCore))) return;
        semaphoreInit(&s_rowGo, 0);
        semaphoreInit(&s_rowDone, 0);
        s_rowQuit = false;
        s32 core = -2;
        if (R_FAILED(createOnSystemCore(&s_rowThread, rowWorkerMain, 0x2000, 0x2C, &core, hostCore))) return;
        if (core == hostCore || R_FAILED(threadStart(&s_rowThread))) {
            threadClose(&s_rowThread);
            return;
        }
        s_rowUp = true;
        rowHelpersStart();
        VI_LOG("[vi2] row worker on core %d, helpers: %d\n", core, s_helperUp[0] + s_helperUp[1]);
    }

    // After the host thread has ended
    void rowWorkerStop() {
        if (!s_rowUp) return;
        s_rowQuit = true;
        semaphoreSignal(&s_rowGo);
        threadWaitForExit(&s_rowThread);
        threadClose(&s_rowThread);
        s_rowUp = false;
        rowHelpersStop();
    }

    // drawRows, shared with the row worker and the helpers when there are and the rectangle is worth it
    void drawRowsShared(uint32_t* dst, uint32_t strideP, const BlitRect& r, u32 a0, u32 a1) {
        if (r.x0 >= r.x1) return;
        shareRows(r.y0, r.y1, (r.x1 - r.x0) * (r.y1 - r.y0), [&](u32 y0, u32 y1, u32 worker) {
            BlitRect part = r;
            part.y0 = y0;
            part.y1 = y1;
            drawRowsTo(dst, strideP, part, a0, a1, worker);
        });
    }

    // prepareBlitFrame, then the images' larger versions resized to their size on the surface
    // for this layout (once per image and layout; under the lock, from their entries)
    // Whether g_pm holds a frame of the current size and layout (rotated or not). Not so before
    // Tesla's first frame of a size or layout has been read: g_pm is then new memory (whatever
    // the heap held) or the previous layout's frame, and drawn from it shows garbage lines.
    bool pmHoldsFrame(int rot) {
        mutexLock(&g_stateLock);
        const u32 fw = g_frameW, fh = g_frameH;
        mutexUnlock(&g_stateLock);
        return g_pm && fw && fh && s_pmW == fw && s_pmH == fh && s_pmTurned == (rot != 0);
    }

    BlitRect prepareBlit(u32 surfW, u32 surfH, int rot, BoxList* changed, bool take = true) {
        const BlitRect r = prepareBlitFrame(surfW, surfH, rot, changed, take);
        if (!s_himgN || !s_layoutValid || r.x0 >= r.x1)
            return r;
        for (u32 ii = 0; ii < s_himgN; ++ii) {
            HostImage& hm = s_himg[ii];
            
            // Its size on the surface: frame pixels x screen pixels per frame pixel / screen
            // pixels per surface pixel, along the frame's x (screen x) and y (screen y)
            const u32 tw = std::max<u32>(1u, static_cast<u32>(static_cast<float>(hm.w) * s_map.kx / s_map.sx + 0.5f));
            const u32 th = std::max<u32>(1u, static_cast<u32>(static_cast<float>(hm.h) * s_map.ky / s_map.sy + 0.5f));
            if (hm.tgtKey == hm.key && hm.tgtGen == s_layoutGen && hm.tw == tw && hm.th == th)
                continue;
            hm.tgtKey = 0;
            if (tw > 2u * kMaxHiSide || th > 2u * kMaxHiSide ||
                !reserveBuf(hm.tgt, hm.tgtCap, static_cast<size_t>(tw) * th))
                continue;
            mutexLock(&g_stateLock);
            if (const ImgEntry* e = findEntry(hm.key); e && e->hi && e->hiN) {
                resizeBitmap(e->hi, e->hiN, e->hiN, hm.tgt, tw, th);
                hm.tw = tw; hm.th = th; hm.tgtKey = hm.key; hm.tgtGen = s_layoutGen;
            }
            mutexUnlock(&g_stateLock);
        }
        return r;
    }

    // The outlines over the surface (see FrameOutline), inside r: each surface pixel covered by
    // the ring between the rounded rectangle's edge and t frame pixels in from it, by its
    // signed distance there (anti-aliased over one surface pixel), blended over what is there.
    void drawOutlines(uint32_t* dst, uint32_t strideP, const BlitRect& r) {
        if (!s_holN) return;
        constexpr float kScreenW = static_cast<float>(Vi2Surface::kWidth);
        constexpr float kScreenH = static_cast<float>(Vi2Surface::kHeight);
        const SurfaceMap& m = s_map;
        const bool turned = m.rot != 0;
        const bool premul = g_blockLinear.load(std::memory_order_relaxed);
        
        // Surface pixels per frame pixel along the frame's x and y, and their mean (the ring's
        // edges are smoothed over one surface pixel)
        const float px = m.kx / m.sx, py = m.ky / m.sy, pmean = 0.5f * (px + py);
        static float s_cA[2048], s_rA[2048];   // the frame position of each column / row
        for (u32 oi = 0; oi < s_holN; ++oi) {
            const FrameOutline& o = s_hol[oi];
            const u32 ca = o.rgba >> 24;
            if (!ca || o.w <= 0 || o.h <= 0 || o.t <= 0) continue;
            
            // The box (1 frame pixel around it) on the screen, then on the surface
            const float fx0 = o.x - 1.0f, fx1 = o.x + o.w + 1.0f, fy0 = o.y - 1.0f, fy1 = o.y + o.h + 1.0f;
            const float sx0 = fx0 * m.kx + m.lx, sx1 = fx1 * m.kx + m.lx;
            const float sy0 = fy0 * m.ky + m.ly, sy1 = fy1 * m.ky + m.ly;
            float cx0, cx1, cy0, cy1;

            if (m.rot == 0)       { cx0 = sx0 / m.sx;              cx1 = sx1 / m.sx;              cy0 = sy0 / m.sy; cy1 = sy1 / m.sy; }
            else if (m.rot == 90) { cx0 = sy0 / m.sy;              cx1 = sy1 / m.sy;              cy0 = (kScreenW - sx1) / m.sx; cy1 = (kScreenW - sx0) / m.sx; }
            else                  { cx0 = (kScreenH - sy1) / m.sy; cx1 = (kScreenH - sy0) / m.sy; cy0 = sx0 / m.sx; cy1 = sx1 / m.sx; }
            
            const s32 bx0 = std::max<s32>(static_cast<s32>(r.x0), static_cast<s32>(__builtin_floorf(cx0)));
            const s32 bx1 = std::min<s32>(std::min<s32>(static_cast<s32>(r.x1), static_cast<s32>(__builtin_ceilf(cx1))), 2048);
            const s32 by0 = std::max<s32>(static_cast<s32>(r.y0), static_cast<s32>(__builtin_floorf(cy0)));
            const s32 by1 = std::min<s32>(std::min<s32>(static_cast<s32>(r.y1), static_cast<s32>(__builtin_ceilf(cy1))), 2048);
            
            if (bx0 >= bx1 || by0 >= by1) continue;
            
            for (s32 cx = bx0; cx < bx1; ++cx) {
                const float pc = static_cast<float>(cx) + 0.5f;
                if (!turned)          s_cA[cx] = (pc * m.sx - m.lx) / m.kx;               // frame x
                else if (m.rot == 90) s_cA[cx] = (pc * m.sy - m.ly) / m.ky;               // frame y
                else                  s_cA[cx] = (kScreenH - pc * m.sy - m.ly) / m.ky;
            }
            for (s32 cy = by0; cy < by1; ++cy) {
                const float pr = static_cast<float>(cy) + 0.5f;
                if (!turned)          s_rA[cy] = (pr * m.sy - m.ly) / m.ky;               // frame y
                else if (m.rot == 90) s_rA[cy] = (kScreenW - pr * m.sx - m.lx) / m.kx;    // frame x
                else                  s_rA[cy] = (pr * m.sx - m.lx) / m.kx;
            }
            const float hw = 0.5f * o.w, hh = 0.5f * o.h, ccx = o.x + hw, ccy = o.y + hh;
            const float rad = std::min(o.r, std::min(hw, hh));
            const float cr = static_cast<float>(o.rgba & 0xFFu), cg = static_cast<float>((o.rgba >> 8) & 0xFFu);
            const float cb = static_cast<float>((o.rgba >> 16) & 0xFFu), cam = static_cast<float>(s_alphaOut[ca]) / 255.0f;   // (as the frame's alpha shows)
            for (s32 cy = by0; cy < by1; ++cy) {
                uint32_t* row = dst + static_cast<size_t>(cy) * strideP;
                for (s32 cx = bx0; cx < bx1; ++cx) {
                    const float u = turned ? s_rA[cy] : s_cA[cx], v = turned ? s_cA[cx] : s_rA[cy];
                    
                    // Signed distance to the rounded rectangle, frame pixels (negative inside)
                    const float qx = __builtin_fabsf(u - ccx) - (hw - rad), qy = __builtin_fabsf(v - ccy) - (hh - rad);
                    const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
                    const float d = __builtin_sqrtf(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rad;
                    if (d > 1.0f || d < -o.t - 1.0f) continue;
                    
                    // In the ring [-t, 0], smoothed over one surface pixel at each edge
                    const float cov = std::clamp(std::min(-d, d + o.t) * pmean + 0.5f, 0.0f, 1.0f);
                    const float a = cov * cam;
                    if (a <= 0.0f) continue;
                    
                    // Over the pixel there (RGBA8888, straight or premultiplied), premultiplied
                    const u32 p = row[cx];
                    const float pa = static_cast<float>(p >> 24) / 255.0f;
                    const float oa = a + pa * (1.0f - a);
                    if (oa <= 0.0f) continue;
                    const auto ch = [&](float c, u32 sh) {
                        const float pcv = static_cast<float>((p >> sh) & 0xFFu);
                        const float v8 = premul ? c * a + pcv * (1.0f - a) : (c * a + pcv * pa * (1.0f - a)) / oa;
                        return static_cast<u32>(std::clamp(v8 + 0.5f, 0.0f, 255.0f));
                    };
                    row[cx] = ch(cr, 0) | (ch(cg, 8) << 8) | (ch(cb, 16) << 16) |
                              (static_cast<u32>(std::clamp(oa * 255.0f + 0.5f, 0.0f, 255.0f)) << 24);
                }
            }
        }
    }

    // The images' larger versions over the surface (see ImgEntry), inside r (what was just
    // drawn there): each surface pixel whose frame position falls on a frame pixel that still
    // shows the image takes the larger version's pixel there (opaque ones only), resized once
    // to the box's size on the surface.
    void drawImages(uint32_t* dst, uint32_t strideP, const BlitRect& r) {
        if ((!s_himgN && !s_holN) || !s_layoutValid || r.x0 >= r.x1 || r.y0 >= r.y1)
            return;
        constexpr float kScreenW = static_cast<float>(Vi2Surface::kWidth);    // 1280
        constexpr float kScreenH = static_cast<float>(Vi2Surface::kHeight);   // 720
        const SurfaceMap& m = s_map;
        const bool turned = m.rot != 0;
        const u32 aOut = s_alphaOut[255];
        drawOutlines(dst, strideP, r);

        // Per surface column and row: the image pixel (frame, in the box) and the resized
        // pixel it falls on, -1 outside (columns step along the frame's x docked, y turned)
        static s32 s_cF[2048], s_cT[2048], s_rF[2048], s_rT[2048];
        for (u32 ii = 0; ii < s_himgN; ++ii) {
            const HostImage& hm = s_himg[ii];
            if (hm.tgtKey != hm.key || !hm.tgt) continue;

            // The box on the screen, then on the surface
            const float sx0 = static_cast<float>(hm.x) * m.kx + m.lx, sx1 = sx0 + static_cast<float>(hm.w) * m.kx;
            const float sy0 = static_cast<float>(hm.y) * m.ky + m.ly, sy1 = sy0 + static_cast<float>(hm.h) * m.ky;
            float cx0, cx1, cy0, cy1;
            
            if (m.rot == 0)       { cx0 = sx0 / m.sx;              cx1 = sx1 / m.sx;              cy0 = sy0 / m.sy; cy1 = sy1 / m.sy; }
            else if (m.rot == 90) { cx0 = sy0 / m.sy;              cx1 = sy1 / m.sy;              cy0 = (kScreenW - sx1) / m.sx; cy1 = (kScreenW - sx0) / m.sx; }
            else                  { cx0 = (kScreenH - sy1) / m.sy; cx1 = (kScreenH - sy0) / m.sy; cy0 = sx0 / m.sx; cy1 = sx1 / m.sx; }
            
            const s32 bx0 = std::max<s32>(static_cast<s32>(r.x0), static_cast<s32>(__builtin_floorf(cx0)));
            const s32 bx1 = std::min<s32>(std::min<s32>(static_cast<s32>(r.x1), static_cast<s32>(__builtin_ceilf(cx1))), 2048);
            const s32 by0 = std::max<s32>(static_cast<s32>(r.y0), static_cast<s32>(__builtin_floorf(cy0)));
            const s32 by1 = std::min<s32>(std::min<s32>(static_cast<s32>(r.y1), static_cast<s32>(__builtin_ceilf(cy1))), 2048);
            
            if (bx0 >= bx1 || by0 >= by1) continue;

            // A position along one of the frame's axes: its pixel in the box and in the resized image
            const auto place = [](float a, u32 len, u32 tlen, s32* f, s32* t) {
                if (a < 0.0f || a >= static_cast<float>(len)) { *f = *t = -1; return; }
                *f = static_cast<s32>(a);
                *t = std::min<s32>(static_cast<s32>(a / static_cast<float>(len) * static_cast<float>(tlen)), static_cast<s32>(tlen) - 1);
            };

            for (s32 cx = bx0; cx < bx1; ++cx) {
                const float pc = static_cast<float>(cx) + 0.5f;
                if (!turned)          place((pc * m.sx - m.lx) / m.kx - static_cast<float>(hm.x), hm.w, hm.tw, &s_cF[cx], &s_cT[cx]);
                else if (m.rot == 90) place((pc * m.sy - m.ly) / m.ky - static_cast<float>(hm.y), hm.h, hm.th, &s_cF[cx], &s_cT[cx]);
                else                  place((kScreenH - pc * m.sy - m.ly) / m.ky - static_cast<float>(hm.y), hm.h, hm.th, &s_cF[cx], &s_cT[cx]);
            }

            for (s32 cy = by0; cy < by1; ++cy) {
                const float pr = static_cast<float>(cy) + 0.5f;
                if (!turned)          place((pr * m.sy - m.ly) / m.ky - static_cast<float>(hm.y), hm.h, hm.th, &s_rF[cy], &s_rT[cy]);
                else if (m.rot == 90) place((kScreenW - pr * m.sx - m.lx) / m.kx - static_cast<float>(hm.x), hm.w, hm.tw, &s_rF[cy], &s_rT[cy]);
                else                  place((pr * m.sx - m.lx) / m.kx - static_cast<float>(hm.x), hm.w, hm.tw, &s_rF[cy], &s_rT[cy]);
            }

            for (s32 cy = by0; cy < by1; ++cy) {
                if (s_rF[cy] < 0) continue;
                uint32_t* row = dst + static_cast<size_t>(cy) * strideP;
                for (s32 cx = bx0; cx < bx1; ++cx) {
                    if (s_cF[cx] < 0) continue;
                    // (u: along the frame's x; v: along its y)
                    const s32 fu = turned ? s_rF[cy] : s_cF[cx], fv = turned ? s_cF[cx] : s_rF[cy];
                    if (!hm.mask[static_cast<size_t>(fv) * hm.w + static_cast<u32>(fu)]) continue;
                    const s32 tu = turned ? s_rT[cy] : s_cT[cx], tv = turned ? s_cT[cx] : s_rT[cy];
                    const u32 p = hm.tgt[static_cast<size_t>(tv) * hm.tw + static_cast<u32>(tu)];
                    if ((p >> 24) != 0xFFu) continue;   // (the frame's pixel where it isn't opaque)
                    row[cx] = (p & 0x00FFFFFFu) | (aOut << 24);
                }
            }
        }
    }

    // Where the images and outlines are on the surface, inside r (empty: x0 >= x1)
    BlitRect imagesRect(const BlitRect& r) {
        constexpr float kScreenW = static_cast<float>(Vi2Surface::kWidth);
        constexpr float kScreenH = static_cast<float>(Vi2Surface::kHeight);
        const SurfaceMap& m = s_map;
        BlitRect u{ r.x1, r.x0, r.y1, r.y0 };
        const auto add = [&](float fx0, float fy0, float fx1, float fy1) {
            const float sx0 = fx0 * m.kx + m.lx, sx1 = fx1 * m.kx + m.lx, sy0 = fy0 * m.ky + m.ly, sy1 = fy1 * m.ky + m.ly;
            float c[4];   // x0, x1, y0, y1
            if (m.rot == 0)       { c[0] = sx0 / m.sx; c[1] = sx1 / m.sx; c[2] = sy0 / m.sy; c[3] = sy1 / m.sy; }
            else if (m.rot == 90) { c[0] = sy0 / m.sy; c[1] = sy1 / m.sy; c[2] = (kScreenW - sx1) / m.sx; c[3] = (kScreenW - sx0) / m.sx; }
            else                  { c[0] = (kScreenH - sy1) / m.sy; c[1] = (kScreenH - sy0) / m.sy; c[2] = sx0 / m.sx; c[3] = sx1 / m.sx; }
            const auto in = [](float v, u32 lo, u32 hi) {
                return static_cast<u32>(std::clamp(v, static_cast<float>(lo), static_cast<float>(hi)));
            };
            u.x0 = std::min(u.x0, in(__builtin_floorf(c[0]), r.x0, r.x1)); u.x1 = std::max(u.x1, in(__builtin_ceilf(c[1]), r.x0, r.x1));
            u.y0 = std::min(u.y0, in(__builtin_floorf(c[2]), r.y0, r.y1)); u.y1 = std::max(u.y1, in(__builtin_ceilf(c[3]), r.y0, r.y1));
        };
        for (u32 i = 0; i < s_himgN; ++i) {
            const HostImage& h = s_himg[i];
            add(static_cast<float>(h.x), static_cast<float>(h.y), static_cast<float>(h.x) + static_cast<float>(h.w),
                static_cast<float>(h.y) + static_cast<float>(h.h));
        }
        for (u32 i = 0; i < s_holN; ++i) {
            const FrameOutline& o = s_hol[i];
            add(o.x - 1.0f, o.y - 1.0f, o.x + o.w + 1.0f, o.y + o.h + 1.0f);
        }
        return u;
    }

    // drawImages on the surface in its format (block-linear: its rows there read into the strip,
    // drawn over and put back)
    void drawImagesTo(uint32_t* dst, uint32_t strideP, const BlitRect& r) {
        if (!g_blockLinear.load(std::memory_order_relaxed)) {
            drawImages(dst, strideP, r);
            return;
        }
        if ((!s_himgN && !s_holN) || !s_layoutValid || r.x0 >= r.x1 || r.y0 >= r.y1)
            return;
        const BlitRect u = imagesRect(r);
        if (u.x0 >= u.x1) return;
        blStrips(u, s_blStrip[0], [&](const BlitRect& part, uint32_t* lin) {
            blMove<false>(dst, s_blStrip[0], strideP, part);
            drawImages(lin, kBlStripW, part);
            blMove<true>(dst, s_blStrip[0], strideP, part);
        });
    }

    // The whole of s_rect
    void drawBlit(uint32_t* dst, uint32_t strideP) {
        drawRowsShared(dst, strideP, s_rect, s_aMin, s_aEnd);
    }

    // The part of s_rect that frame pixels in d (frame coordinates) reach through the taps,
    // and the A positions its columns read. False if none.
    bool changedRect(const Box& d, BlitRect* out, u32* aLo, u32* aHi) {
        const BlitRect r = s_rect;
        if (d.empty() || r.x0 >= r.x1 || r.y0 >= r.y1)
            return false;
        const bool turned = s_layout.rot != 0;
        const u32 a0 = turned ? d.y0 : d.x0, a1 = turned ? d.y1 : d.x1;   // along A (columns)
        const u32 b0 = turned ? d.x0 : d.y0, b1 = turned ? d.x1 : d.y1;   // along B (rows)
        const auto reaches = [](const Taps& t, u32 lo, u32 hi) {
            for (u32 i = 0; i < t.n; ++i) {
                const s32 v = t.idx[i];
                if (v >= 0 && static_cast<u32>(v) >= lo && static_cast<u32>(v) < hi) return true;
            }
            return false;
        };
        u32 y0 = r.y1, y1 = r.y0;
        for (u32 cy = r.y0; cy < r.y1; ++cy)
            if (reaches(s_rowTaps[cy], b0, b1)) { if (cy < y0) y0 = cy; y1 = cy + 1u; }
        u32 x0 = r.x1, x1 = r.x0;
        for (u32 cx = r.x0; cx < r.x1; ++cx)
            if (reaches(s_colTaps[cx], a0, a1)) { if (cx < x0) x0 = cx; x1 = cx + 1u; }
        if (y0 >= y1 || x0 >= x1)
            return false;
        
        // Columns in the same pairs as the whole rectangle's (drawRows takes two at a time
        // from its first column; every path computes a pixel the same way, so this only keeps
        // the pairs whole).
        x0 = r.x0 + ((x0 - r.x0) & ~1u);
        if (((x1 - r.x0) & 1u) && x1 < r.x1)
            ++x1;
        
        // The A positions those columns read (a column with no taps reads s_aMin, weight 0)
        u32 lo = s_aEnd, hi = 0;
        for (u32 cx = x0; cx < x1; ++cx) {
            const Taps& t = s_colTaps[cx];
            if (!t.n) { if (s_aMin < lo) lo = s_aMin; if (s_aMin + 1u > hi) hi = s_aMin + 1u; continue; }
            for (u32 i = 0; i < t.n; ++i) {
                if (t.idx[i] < 0) continue;
                const u32 a = static_cast<u32>(t.idx[i]);
                if (a < lo) lo = a;
                if (a + 1u > hi) hi = a + 1u;
            }
        }
        if (lo >= hi)
            return false;
        *out = BlitRect{ x0, x1, y0, y1 };
        *aLo = lo;
        *aHi = hi;
        return true;
    }

    //-----------------------------------------------------------------------------
    // Orientation
    //-----------------------------------------------------------------------------

    std::atomic<u32> g_chatHoldMs{500};   // config.ini ounce_chat_hold_ms (default 500; 0 = off, see kChatLifoOffset)
    u32  g_chatOnMs = 500;           // the time it has when switched on (uhBackendSetChatHold)
    bool g_hiRes = false;            // 1080p chosen at start (else 720p, for good)

    // The image for a rotation: 1080x1080 handheld (the panel's own 1080 across the overlay's
    // height), 1920x1080 docked; 1280x720 when 1080p does not fit.
    // (Handheld, the screen's width gets the image's 1080 rows, so the overlay's width has 378
    // image pixels for its 672 on the panel. A 1080x1920 image, tried for 1920 rows, is not taken
    // that way: the display fits buffers in its own landscape orientation, and it came out
    // stretched and off the screen. A block-linear image has no rotation: 1920x1080 in both.)
    void imageSizeFor(int rot, u32* w, u32* h) {
        if (!g_hiRes)      { *w = Vi2Surface::kWidth; *h = Vi2Surface::kHeight; }
        else if (rot != 0) { *w = 1080; *h = 1080; }
        else               { *w = 1920; *h = 1080; }
    }

    // The angle to draw at (mode: 1 handheld, 0 docked)
    int rotationFor(int mode) {
        return mode == 1 && !g_blockLinear.load(std::memory_order_relaxed) ? 90 : 0;
    }

    // 1 handheld, 0 docked, -1 unknown. apm's performance mode, as consoleIsDocked().
    int detectHandheld() {
        Service apm;
        if (R_FAILED(smGetService(&apm, "apm")))
            return -1;
        u32 mode = 0;
        const Result rc = serviceDispatchOut(&apm, 1, mode);   // GetPerformanceMode
        serviceClose(&apm);
        if (R_FAILED(rc))
            return -1;
        return mode == ApmPerformanceMode_Normal ? 1 : 0;
    }

    // The [ultrahand] settings above from sdmc:/config/ultrahand/config.ini (read once, at
    // start, with libultra's reader: that one section, kept as text). A missing key keeps its
    // default.
    void readSettings() {
        const auto section = ult::getKeyValuePairsFromSection(ult::ULTRAHAND_CONFIG_INI_PATH, ult::ULTRAHAND_PROJECT_NAME);
        const auto value = [&section](const char* key) -> const char* {
            const auto it = section.find(key);
            return it == section.end() ? nullptr : it->second.c_str();
        };
        const char* v = nullptr;
        if ((v = value("ounce_alpha_gamma"))) {
            float gm = std::strtof(v, nullptr);
            if (gm < 1.0f) gm = 1.0f;
            if (gm > 3.0f) gm = 3.0f;
            g_alphaGamma = gm;
        }
        if ((v = value("ounce_chat_hold_ms"))) {
            const long ms = std::strtol(v, nullptr, 10);
            g_chatHoldMs = ms <= 0 ? 0u : static_cast<u32>(std::clamp<long>(ms, 200, 3000));
            if (ms > 0) g_chatOnMs = g_chatHoldMs;
        }
    }

    //-----------------------------------------------------------------------------
    // HID
    //-----------------------------------------------------------------------------

    bool  g_hidOk = false;
    bool  g_hidsysOk = false;
    Event g_homeEvent{};
    bool  g_homeEventOk = false;
    Event g_powerEvent{};                // power (sleep) button: Tesla hides, as on Switch 1
    bool  g_powerEventOk = false;
    
    // The C (GameChat) button: holding it for g_chatHoldMs opens or closes the overlay, as the
    // open combo does; a shorter press is left to the system (GameChat).
    //
    // Where: Switch 2's HID shared memory keeps C in a block at 0x3E000, past the end of Switch
    // 1's layout (found on FW 23.0.1). It is laid out as HOME's lifo: a 0x20 header,
    // then 17 entries of 0x18, and C is bit 0 of the word 0x10 into each entry (0x3E030 + n x
    // 0x18). Only those words are relied on: its header and sampling fields do not behave as
    // HOME's (reading the entry at the header's tail never saw a press). While C is down the
    // system writes a sample into the slots in turn, ~13 ms apart, all 17 within ~225 ms; so all
    // 17 set means down (a tap shorter than that never is), and any back at 0 means let go.
    //
    // Why shared memory: hid:sys 171 (AcquireCButtonEventHandle, as Moonlight-Switch reads C)
    // gives an event that is granted to this process but never signalled: it goes to the
    // foreground application only. hid:sys 181 is called first, taken to be C's Activate (171 /
    // 181 are Switch 2's new pair after HOME's 101 / 111, sleep's 121 / 131, capture's 141 / 151),
    // as HOME's state is read after 111.
    //
    // A header that does not say 17 entries (another firmware's layout) turns the hold off.
    constexpr size_t kChatLifoOffset = 0x3E000;

    // How many of the C block's 17 entries have C set (0 to 17), or -2 when its header does not
    // say 17 entries
    int chatSlotsDown() {
        const u8* mem = static_cast<const u8*>(hidGetSharedmemAddr());
        if (!mem) return 0;
        static_assert(kChatLifoOffset + sizeof(HidHomeButtonLifo) <= 0x40000, "inside the mapped memory");
        
        // (HOME's lifo struct, used for its layout: storage at +0x20, 0x18 an entry, buttons 0x10 in)
        static_assert(offsetof(HidHomeButtonLifo, storage) == 0x20, "lifo header");
        static_assert(sizeof(HidHomeButtonStateAtomicStorage) == 0x18, "entry size");
        static_assert(offsetof(HidHomeButtonStateAtomicStorage, state) + offsetof(HidHomeButtonState, buttons) == 0x10,
                      "buttons in the entry");
        const auto* lifo = reinterpret_cast<const HidHomeButtonLifo*>(mem + kChatLifoOffset);
        if (__atomic_load_n(&lifo->header.buffer_count, __ATOMIC_ACQUIRE) != 17) return -2;
        int n = 0;
        for (const auto& e : lifo->storage)
            n += (__atomic_load_n(&e.state.buttons, __ATOMIC_ACQUIRE) & 1u) ? 1 : 0;
        return n;
    }

    // hid:sys 181, C's Activate (see kChatLifoOffset): the same input as HOME's 111
    Result activateChatButton() {
        const u64 aruid = appletGetAppletResourceUserId();
        return serviceDispatchIn(hidsysGetServiceSession(), 181, aruid, .in_send_pid = true);
    }

    // A hold of C, on the system's clock: it goes on through the end of one overlay and the start of
    // the next (see g_carry), so the time in between counts.
    struct ChatHold {
        u64  downMs = 0;
        bool down   = false;
        bool fired  = false;   // has opened / closed the overlay, or let go
        bool all    = false;   // all 17 slots were set during this press
        bool early  = false;   // begun before this overlay
        int  slots  = 0;       // set at the last look

        // n: chatSlotsDown. True once per hold, when it has lasted holdMs.
        bool look(int n, u64 nowMs, u64 holdMs, bool spent) {
            const int before = std::exchange(slots, std::max(n, 0));
            if (n <= 0) { *this = ChatHold{}; return false; }
            if (!down) { down = true; downMs = nowMs; fired = spent; all = early = false; }
            if (n == 17) all = true;
            else if (all) fired = true;                       // (releasing: this press is over)
            // (filling up again after the start, a hold known from before needn't wait for all 17)
            const bool isDown = n == 17 || (early && before && n > before);
            if (!isDown || fired || nowMs - downMs < holdMs) return false;
            return fired = true;
        }
    };

    // Once, as the overlay starts or when Hold C to Open is first switched on
    void setupChatButton() {
        static bool s_done = false;
        if (s_done) return;
        s_done = true;
        const Result arc = activateChatButton();
        if (R_FAILED(arc))
            VI_LOG("[vi2] C button activate: 0x%x\n", arc);
        if (g_hidOk && chatSlotsDown() == -2) {
            VI_LOG("[vi2] C button: no lifo at 0x%zx (another layout): holding C does nothing\n", kChatLifoOffset);
            g_chatHoldMs = 0;
        }
    }

    u64    g_blockedAruids[32];
    size_t g_blockedAruidCount = 0;

    Result hidsysSetAruidInput(bool permit, u64 aruid) {
        const struct {
            u8  permit;
            u8  pad[7];
            u64 aruid;
        } in = { static_cast<u8>(permit ? 1 : 0), {0, 0, 0, 0, 0, 0, 0}, aruid };
        return serviceDispatchIn(hidsysGetServiceSession(), 503, in);
    }

    void setBackgroundInputBlocked(bool block) {
        if (!g_hidsysOk)
            return;
        if (!block) {
            for (size_t i = 0; i < g_blockedAruidCount; ++i) {
                if (g_blockedAruids[i] != 0)
                    (void)hidsysSetAruidInput(true, g_blockedAruids[i]);
            }
            
            // Only what the claim took (the application and the Home Menu among them). Giving
            // input to the application and Home Menu regardless gave the Home Menu input the
            // system had taken from it (quick settings open): a press reached both.
            g_blockedAruidCount = 0;
            (void)hidsysSetAruidInput(true, 0);
            return;
        }

        g_blockedAruidCount = 0;
        auto blockPid = [](u64 pid) {
            if (pid == 0)
                return;
            for (size_t i = 0; i < g_blockedAruidCount; ++i) {
                if (g_blockedAruids[i] == pid)
                    return;
            }
            if (g_blockedAruidCount < (sizeof(g_blockedAruids) / sizeof(g_blockedAruids[0])))
                g_blockedAruids[g_blockedAruidCount++] = pid;
            (void)hidsysSetAruidInput(false, pid);
        };

        if (R_SUCCEEDED(pmdmntInitialize())) {
            u64 appPid = 0;
            if (R_SUCCEEDED(pmdmntGetApplicationProcessId(&appPid)) && appPid != 0)
                blockPid(appPid);

            // Switch 2 native system/library applets (0400000000001000..1025 + 1042)
            for (u64 tid = 0x0400000000001000ULL; tid <= 0x0400000000001025ULL; ++tid) {
                u64 pid = 0;
                if (R_SUCCEEDED(pmdmntGetProcessId(&pid, tid)) && pid != 0)
                    blockPid(pid);
            }
            {
                u64 pid = 0;
                if (R_SUCCEEDED(pmdmntGetProcessId(&pid, 0x0400000000001042ULL)) && pid != 0)
                    blockPid(pid);
            }
            // Switch 1 compat applets (0100000000001000..1020)
            for (u64 tid = 0x0100000000001000ULL; tid <= 0x0100000000001020ULL; ++tid) {
                u64 pid = 0;
                if (R_SUCCEEDED(pmdmntGetProcessId(&pid, tid)) && pid != 0)
                    blockPid(pid);
            }
            pmdmntExit();
        }

        // Keep ARUID 0 (overlay) enabled for HID input.
        (void)hidsysSetAruidInput(true, 0);
    }

    bool initOverlayHid() {
        if (R_FAILED(hidInitialize()))
            return false;
        constexpr u32 kNativeNpadRevision = 5;
        const u32 styles = HidNpadStyleSet_NpadStandard | HidNpadStyleTag_NpadSystemExt;
        const HidNpadIdType ids[] = {
            HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3,
            HidNpadIdType_No4, HidNpadIdType_No5, HidNpadIdType_No6,
            HidNpadIdType_No7, HidNpadIdType_No8, HidNpadIdType_Handheld,
        };
        if (R_FAILED(hidActivateNpadWithRevision(kNativeNpadRevision)) ||
            R_FAILED(hidSetSupportedNpadStyleSet(styles)) ||
            R_FAILED(hidSetSupportedNpadIdType(ids, sizeof(ids) / sizeof(ids[0])))) {
            hidExit();
            return false;
        }
        hidInitializeTouchScreen();   // (positions come in 1920x1080: see pollTouch)
        return true;
    }

    // First touch, in 1280x720 screen space. False when nothing touches the screen.
    // The space HID reports in is not certain on Switch 2: one session showed 1920x1080
    // positions (23,783), and scaling everything from 1920x1080 then misplaced touches in
    // another. So it is taken as 1280x720 until a position past that is seen.
    bool pollTouch(u32* outX, u32* outY) {
        if (!g_hidOk)
            return false;
        HidTouchScreenState ts{};
        if (hidGetTouchScreenStates(&ts, 1) < 1 || ts.count < 1) {
            g_touchWasDown = false;
            return false;
        }
        u32 x = ts.touches[0].x, y = ts.touches[0].y;
    #if VI_LOGGING
        if (!g_touchWasDown && g_loggedTouches < 6) {   // where the first touches land, raw
            ++g_loggedTouches;
            VI_LOG("[vi2] touch down at %u,%u (raw)\n", x, y);
        }
    #endif
        g_touchWasDown = true;
        if (!g_touch1080 && (x >= Vi2Surface::kWidth || y >= Vi2Surface::kHeight)) {
            g_touch1080 = true;
            VI_LOG("[vi2] touch at %u,%u is past 1280x720: scaling from 1920x1080 from now on\n", x, y);
        }
        if (g_touch1080) {
            x = x * 2u / 3u;
            y = y * 2u / 3u;
        }
        if (x >= Vi2Surface::kWidth)  x = Vi2Surface::kWidth - 1u;
        if (y >= Vi2Surface::kHeight) y = Vi2Surface::kHeight - 1u;
        *outX = x;
        *outY = y;
        return true;
    }

    u64 g_padSample[2] = {};   // the newest sample read of each (see g_carry)

    // True when a connected controller was read (none may be for a moment after the start)
    bool pollHid(u64* outBtns, s32* outLx, s32* outLy, s32* outRx, s32* outRy) {
        u64 btns = 0;
        bool padRead = false;
        s32 lx = 0, ly = 0, rx = 0, ry = 0;
        bool handheldSeen = false;
        auto merge = [&](const auto& st) {
            padRead = true;
            btns |= st.buttons;
            if (st.analog_stick_l.x || st.analog_stick_l.y) { lx = st.analog_stick_l.x; ly = st.analog_stick_l.y; }
            if (st.analog_stick_r.x || st.analog_stick_r.y) { rx = st.analog_stick_r.x; ry = st.analog_stick_r.y; }
        };
        if (g_hidOk) {
            // Player 1 and handheld only, as on Switch 1 (Tesla's pad_p1 / pad_handheld): with
            // several people playing, another player's buttons don't reach the overlay or make
            // its open combo. (All IDs stay supported in initOverlayHid: HEN shares that set.)
            constexpr HidNpadIdType ids[] = { HidNpadIdType_No1, HidNpadIdType_Handheld };
            for (HidNpadIdType id : ids) {
                u64& sample = g_padSample[id == HidNpadIdType_Handheld];
                HidNpadSystemExtState st{};
                if (hidGetNpadStatesSystemExt(id, &st, 1) == 1 &&
                    (st.attributes & HidNpadAttribute_IsConnected)) {
                    merge(st);
                    sample = st.sampling_number;
                    if (id == HidNpadIdType_Handheld) handheldSeen = true;
                    continue;
                }
                if (id == HidNpadIdType_Handheld) {
                    HidNpadHandheldState hh{};
                    if (hidGetNpadStatesHandheld(id, &hh, 1) == 1 &&
                        (hh.attributes & HidNpadAttribute_IsConnected)) {
                        merge(hh);
                        sample = hh.sampling_number;
                        handheldSeen = true;
                    }
                } else {
                    HidNpadFullKeyState fk{};
                    if (hidGetNpadStatesFullKey(id, &fk, 1) == 1 &&
                        (fk.attributes & HidNpadAttribute_IsConnected)) {
                        merge(fk);
                        sample = fk.sampling_number;
                    } else {
                        HidNpadJoyDualState jd{};
                        if (hidGetNpadStatesJoyDual(id, &jd, 1) == 1 &&
                            (jd.attributes & HidNpadAttribute_IsConnected)) {
                            merge(jd);
                            sample = jd.sampling_number;
                        }
                    }
                }
            }
        }
        g_handheldNpad = handheldSeen;
        *outBtns = btns;
        *outLx = lx;
        *outLy = ly;
        *outRx = rx;
        *outRy = ry;
        return padRead;
    }

    //-----------------------------------------------------------------------------
    // Host thread: the only user of the VI2 surface once it has started
    //-----------------------------------------------------------------------------

    Vi2Surface        g_surface;

    // Back to the pitch-linear image for the rest of the session (the surface closed; the caller
    // sets the size again and makes it)
    void blockLinearOff(const char* why) {
        VI_LOG("[vi2] block-linear image given up (%s): pitch-linear from here on\n", why);
        (void)why;
        g_blockLinear.store(false, std::memory_order_relaxed);
        g_surface.setBlockLinear(false);
        buildAlphaLut(s_bgAlpha4.load(std::memory_order_relaxed));   // (straight colours again)
    }
    Thread            g_hostThread{};
    bool              g_hostRunning = false;
    std::atomic<bool> g_hostStop{false};

    // Is the running game in front? As Ultrahand's glass (and sys-tune): pm:dmnt only knows
    // it exists, HOME suspends it but it stays the application, so the play-event log
    // (pdm:qry) is read for the title's latest InFocus / OutOfFocus. 1 in front, 0 not
    // (HOME or an applet), -1 unknown.
    // quiet: asked again and again while shown (the host loop), so nothing is logged.
    int appInFocus(u64 pid, s64* outEventSec, bool quiet = false) {
        *outEventSec = 0;
        
        // The game's program id from pm:dmnt (which this process has; pm:info is refused on
        // Switch 2 with 0x615, and the play-event log was never reached through it). Kept for
        // the process it was asked for.
        static u64 s_tidPid = 0, s_tid = 0;
        u64 tid = (pid == s_tidPid) ? s_tid : 0;
        if (!tid) {
            const Result irc = pmdmntInitialize();
            if (R_FAILED(irc)) {
                if (!quiet) VI_LOG("[vi2] focus: pm:dmnt rc=0x%08x\n", irc);
                return -1;
            }
            const Result prc = pmdmntGetProgramId(&tid, pid);
            pmdmntExit();
            if (prc == 0x20f) return 0;
            if (R_FAILED(prc)) {
                if (!quiet)
                    VI_LOG("[vi2] focus: program id of pid %llu rc=0x%08x\n", static_cast<unsigned long long>(pid), prc);
                return -1;
            }
            s_tidPid = pid;
            s_tid    = tid;
        }

        const Result qrc = pdmqryInitialize();
        if (R_FAILED(qrc)) {
            if (!quiet) VI_LOG("[vi2] focus: pdm:qry rc=0x%08x\n", qrc);
            return -1;
        }
        static PdmPlayEvent ev[16];
        int result = -1;
        s32 total = 0, first = 0, last = 0;
    #if VI_LOGGING
        u32 appletEvents = 0;
        u64 seenTid[3] = {};
        u32 seenType[3] = {};
    #else
        (void)quiet;
    #endif
        const Result rrc = pdmqryGetAvailablePlayEventRange(&total, &first, &last);
        if (R_SUCCEEDED(rrc) && total > 0) {
            for (s32 page = 0; page < 4 && result < 0; ++page) {
                const s32 back = page * 16;

                if (last - back < first) break;

                s32 n = 0;
                const s32 from = (last - back - 15 < first) ? first : last - back - 15;

                if (R_FAILED(pdmqryQueryPlayEvent(from, ev, 16, &n)) || n <= 0) break;

                for (s32 i = n - 1; i >= 0; --i) {
                    if (ev[i].play_event_type != PdmPlayEventType_Applet) continue;
                    const u64 t = (static_cast<u64>(ev[i].event_data.applet.program_id[0]) << 32) |
                                  ev[i].event_data.applet.program_id[1];
                #if VI_LOGGING
                    if (appletEvents < 3) {   // (for the log, if nothing matches)
                        seenTid[appletEvents]  = t;
                        seenType[appletEvents] = (static_cast<u32>(ev[i].event_data.applet.applet_id) << 8) |
                                                 ev[i].event_data.applet.event_type;
                    }
                    ++appletEvents;
                #endif
                    if (ev[i].event_data.applet.applet_id != AppletId_application) continue;
                    if (t != tid && t != (tid & ~0xFFFULL)) continue;
                    const u8 et = ev[i].event_data.applet.event_type;
                    result = (et == PdmAppletEventType_OutOfFocus || et == PdmAppletEventType_OutOfFocus4) ? 0 : 1;
                    *outEventSec = static_cast<s64>(ev[i].timestamp_user);
                    break;
                }
            }
        }
        pdmqryExit();
    #if VI_LOGGING
        if (result < 0 && !quiet)
            VI_LOG("[vi2] focus: no event for %016llx (range rc=0x%08x, %d events, %u applet events; newest %016llx/%04x %016llx/%04x %016llx/%04x)\n",
                 static_cast<unsigned long long>(tid), rrc, total, appletEvents,
                 static_cast<unsigned long long>(seenTid[0]), seenType[0],
                 static_cast<unsigned long long>(seenTid[1]), seenType[1],
                 static_cast<unsigned long long>(seenTid[2]), seenType[2]);
    #endif
        return result;
    }

    // Whether the Home Menu itself is in front at HOME, not another applet (the Album, System Settings):
    // the applet last in focus by the play-event log. Nothing to be had from it: the Home Menu. It is
    // read again only once it has new entries.
    s64 g_homeSec = 0;   // HOME was pressed then: the Home Menu, until the log has something newer

    bool homeMenuInFront() {
        static PdmPlayEvent ev[16];
        static s32 s_last    = -1;
        static bool s_home   = true;
        static s64 s_sec     = 0;
        if (R_FAILED(pdmqryInitialize())) return true;
        s32 total = 0, first = 0, last = 0, n = 0;
        if (R_SUCCEEDED(pdmqryGetAvailablePlayEventRange(&total, &first, &last)) && total > 0 && last != s_last &&
            R_SUCCEEDED(pdmqryQueryPlayEvent(last - 15 < first ? first : last - 15, ev, 16, &n))) {
            s_last = last;
            for (s32 i = n - 1; i >= 0; --i) {
                const auto& a = ev[i].event_data.applet;
                if (ev[i].play_event_type != PdmPlayEventType_Applet || a.event_type != PdmAppletEventType_InFocus ||
                    a.applet_id == AppletId_application) continue;
                s_sec     = static_cast<s64>(ev[i].timestamp_user);
                s_home    = a.applet_id == AppletId_SystemAppletMenu;
                VI_LOG("[vi2] applet in front: %02x (%lld s)\n", static_cast<unsigned>(a.applet_id), static_cast<long long>(s_sec));
                break;
            }
        }
        pdmqryExit();
        return s_home || s_sec < g_homeSec;
    }

    // What is in front while a game runs: 1 the game, 0 the Home Menu (or an applet), -1
    // unknown. Kept from what this process sees (HOME presses flip it, a launch sets it),
    // and from the play-event log when its newest event is newer. The overlay process
    // ends at every close, so the state is saved to the SD card and taken back at start
    // when the same game is still running.
    int g_front      = -1;
    s64 g_frontSec   = 0;      // wall-clock seconds of the last change
    u64 g_frontPid   = 0;      // the game it is about

    constexpr char kFrontPath[] = "/config/ultrahand/cache/ounce_front.bin";
    struct FrontFile { u64 magic, pid; s64 sec; s32 front, pad; };
    constexpr u64 kFrontMagic = 0x544E4F5246534F55ull;   // 'UOSFRONT'

    FrontFile g_frontSaved{};   // what the file holds, as far as this process knows

    s64 wallSec() {
        const time_t t = time(nullptr);
        return t == static_cast<time_t>(-1) ? 0 : static_cast<s64>(t);
    }

    // The SD card: sdmc:'s filesystem (mounted with the process, see __appInit) when it is
    // there, else one opened for the call (*opened: closed by the caller).
    FsFileSystem* sdFileSystem(FsFileSystem* own, bool* opened) {
        *opened = false;
        if (FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc"))
            return fs;
        if (R_FAILED(fsOpenSdCardFileSystem(own)))
            return nullptr;
        *opened = true;
        return own;
    }

    void saveFront() {
        if (!g_frontPid || g_front < 0)
            return;
        FsFileSystem own{};
        bool opened = false;
        FsFileSystem* const sd = sdFileSystem(&own, &opened);
        if (!sd)
            return;
        char path[FS_MAX_PATH] = {};
        std::strncpy(path, "/config/ultrahand/cache", sizeof(path) - 1);
        (void)fsFsCreateDirectory(sd, path);
        std::memset(path, 0, sizeof(path));
        std::strncpy(path, kFrontPath, sizeof(path) - 1);
        const FrontFile ff{ kFrontMagic, g_frontPid, g_frontSec, g_front, 0 };
        g_frontSaved = ff;
        (void)fsFsCreateFile(sd, path, sizeof(ff), 0);
        FsFile f{};

        if (R_SUCCEEDED(fsFsOpenFile(sd, path, FsOpenMode_Write, &f))) {
            (void)fsFileWrite(&f, 0, &ff, sizeof(ff), FsWriteOption_Flush);
            fsFileClose(&f);
        }
        if (opened)
            fsFsClose(&own);
    }

    FrontFile loadFront() {
        FrontFile ff{};
        FsFileSystem own{};
        bool opened = false;
        FsFileSystem* const sd = sdFileSystem(&own, &opened);
        if (!sd)
            return ff;
        char path[FS_MAX_PATH] = {};
        std::strncpy(path, kFrontPath, sizeof(path) - 1);
        FsFile f{};
        if (R_SUCCEEDED(fsFsOpenFile(sd, path, FsOpenMode_Read, &f))) {
            u64 got = 0;
            if (R_FAILED(fsFileRead(&f, 0, &ff, sizeof(ff), FsReadOption_None, &got)) || got != sizeof(ff) ||
                ff.magic != kFrontMagic)
                ff = FrontFile{};
            fsFileClose(&f);
        }
        if (opened)
            fsFsClose(&own);
        return ff;
    }

    //-----------------------------------------------------------------------------
    // The open combo between two overlays: this process ends with every close, and for a moment
    // nobody reads the controller. A press made then was lost, and one still held as the next
    // overlay started was taken for the one that had closed this one. So each leaves the next
    // what it knew: how far it had read, whether the combo was down, a press not acted on. HID
    // keeps the last 17 samples, so the next one also sees a press from before its first look.
    //-----------------------------------------------------------------------------
    constexpr char kCarryPath[] = "/config/ultrahand/cache/ounce_input.bin";
    constexpr u64  kCarryMagic  = 0x5455504E49534F55ull;   // 'UOSINPUT'
    constexpr u64  kCarryMaxNs  = 1'500'000'000ull;        // (older: not from the overlay just closed)
    struct CarryFile { u64 magic, tick, combo, sample[2]; u32 held, pressed; u64 chatDownMs; u32 chatDown, chatFired; };

    CarryFile g_carry{};                       // (host thread, and main while that one doesn't run)
    bool      g_carryValid = false;            // from the overlay before: until the first read here
    ChatHold  g_chat{};                        // C, likewise
    bool      g_chatCarried = false;           // what the overlay before knew of it is in g_chat
    std::atomic<bool> g_carryPress{false};     // see uhBackendCarryPress

    // Goes through the samples since the last look, oldest first: a press of the combo is noted
    void readCarry() {
        if (!g_hidOk || !g_carry.combo) return;
        constexpr HidNpadIdType ids[] = { HidNpadIdType_No1, HidNpadIdType_Handheld };
        bool held = false, read = false;
        for (u32 i = 0; i < 2; ++i) {
            const auto look = [&](auto&& get, auto& st) {
                const size_t n = get(ids[i], st, std::size(st));
                if (!n || n > std::size(st) || !(st[0].attributes & HidNpadAttribute_IsConnected)) return false;
                if (st[0].sampling_number < g_carry.sample[i]) g_carry.sample[i] = 0;   // (counted anew)
                bool down = g_carry.held;
                for (size_t k = n; k-- > 0;) {
                    if (st[k].sampling_number <= g_carry.sample[i]) continue;
                    const bool now = (st[k].buttons & g_carry.combo) == g_carry.combo;
                    if (now && !down) g_carry.pressed = 1;
                    down = now;
                }
                g_carry.sample[i] = st[0].sampling_number;
                held = held || down;
                return read = true;
            };
            HidNpadSystemExtState ext[17];
            HidNpadCommonState common[17];
            if (look(hidGetNpadStatesSystemExt, ext)) continue;
            if (ids[i] == HidNpadIdType_Handheld) (void)look(hidGetNpadStatesHandheld, common);
            else if (!look(hidGetNpadStatesFullKey, common)) (void)look(hidGetNpadStatesJoyDual, common);
        }
        if (read) g_carry.held = held;
    }

    // What the host thread last saw (once the overlay before's share is used up)
    void notePads(u64 combo, bool down) {
        g_carry.combo = combo;
        g_carry.held = down;
        g_carry.pressed = 0;
        g_carry.sample[0] = g_padSample[0];
        g_carry.sample[1] = g_padSample[1];
    }

    void saveCarry() {
        FsFileSystem own{};
        bool opened = false;
        FsFileSystem* const sd = sdFileSystem(&own, &opened);
        if (!sd) return;
        char path[FS_MAX_PATH] = {};
        std::strncpy(path, kCarryPath, sizeof(path) - 1);
        FsFile f{};
        Result rc = fsFsOpenFile(sd, path, FsOpenMode_Write | FsOpenMode_Append, &f);
        if (R_FAILED(rc)) {
            char dir[FS_MAX_PATH] = "/config/ultrahand/cache";
            (void)fsFsCreateDirectory(sd, dir);
            (void)fsFsCreateFile(sd, path, sizeof(g_carry), 0);
            rc = fsFsOpenFile(sd, path, FsOpenMode_Write | FsOpenMode_Append, &f);
        }
        if (R_SUCCEEDED(rc)) {
            g_carry.chatDownMs = g_chat.downMs;
            g_carry.chatDown   = g_chat.down;
            g_carry.chatFired  = g_chat.fired;
            g_carry.magic = kCarryMagic;
            g_carry.tick  = armGetSystemTick();
            (void)fsFileWrite(&f, 0, &g_carry, sizeof(g_carry), FsWriteOption_Flush);
            fsFileClose(&f);
        }
        if (opened) fsFsClose(&own);
    }

    void loadCarry() {
        FsFileSystem own{};
        bool opened = false;
        FsFileSystem* const sd = sdFileSystem(&own, &opened);
        if (!sd) return;
        char path[FS_MAX_PATH] = {};
        std::strncpy(path, kCarryPath, sizeof(path) - 1);
        CarryFile c{};
        FsFile f{};
        if (R_SUCCEEDED(fsFsOpenFile(sd, path, FsOpenMode_Read, &f))) {
            u64 got = 0;
            const u64 now = armGetSystemTick();
            g_carryValid = R_SUCCEEDED(fsFileRead(&f, 0, &c, sizeof(c), FsReadOption_None, &got)) && got == sizeof(c) &&
                           c.magic == kCarryMagic && c.combo && c.tick <= now && armTicksToNs(now - c.tick) < kCarryMaxNs;
            fsFileClose(&f);
        }
        if (opened) fsFsClose(&own);
        if (!g_carryValid) return;
        g_carry = c;
        g_chatCarried = true;
        g_chat.down   = g_chat.early = c.chatDown;
        g_chat.fired  = c.chatFired;
        g_chat.downMs = c.chatDownMs;
        tsl::cfg::launchCombo = c.combo;      // (Tesla reads it from config.ini a little later)
        VI_LOG("[vi2] the overlay before ended %llu ms ago: combo %s%s\n",
             static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - c.tick) / 1000000ull),
             c.held ? "held" : "up", c.pressed ? ", pressed as it closed" : "");
    }

    void setFront(int front, s64 sec) {
        const bool changed = (front != g_front);
        if (changed)
            VI_LOG("[vi2] in front: %s\n", front == 1 ? "game" : (front == 0 ? "Home Menu" : "unknown"));
        g_front    = front;
        g_frontSec = sec;
        if (changed)
            saveFront();   // at once: this process can end any moment (HOME and B close it)
    }

    // The play-event log's word on what is in front, taken when its event is from the state's
    // second or newer (the change just made) or the state has settled. True if it changed.
    bool frontFromLog() {
        if (!g_surface.hasActiveApp())
            return false;
        s64 evSec = 0;
        const int f = appInFocus(g_surface.activeAppPid(), &evSec, true);
        const bool stateSettled = wallSec() - g_frontSec >= kLogSettleSec;
        if (f < 0 || f == g_front || !(g_front < 0 || evSec >= g_frontSec || stateSettled))
            return false;
        VI_LOG("[vi2] play-event log: %s in front\n", f == 1 ? "game" : "Home Menu");
        setFront(f, evSec > 0 ? evSec : wallSec());
        return true;
    }

    constexpr u8 kPowerStateSleep = 2;
    constexpr u8 kPowerStateAwake = 3;

    // Where the console is between sleep and the unlock, from the play-event log: a power state of
    // 2 is written as it goes to sleep (from the power button, a menu or by itself), 3 as it wakes,
    // and the applet that comes to the front is logged in focus once the lock screen is passed.
    // Read only while something is on the screen or kept off it for the sleep, every 100 ms, and
    // its entries only when there are new ones.
    enum class Sleep { Awake, Asleep, Locked };
    bool  g_sleepPdmOpen  = false;
    u64   g_sleepNextMs   = 0;
    s32   g_sleepLastSeen = -1;
    Sleep g_sleepState    = Sleep::Awake;

    void sleepStateClose() {
        if (!std::exchange(g_sleepPdmOpen, false)) return;
        pdmqryExit();
        g_sleepNextMs = 0;
    }

    Sleep sleepState(u64 tMs) {
        if (tMs < g_sleepNextMs) return g_sleepState;
        g_sleepNextMs = tMs + 100;
        if (!g_sleepPdmOpen && !(g_sleepPdmOpen = R_SUCCEEDED(pdmqryInitialize()))) return g_sleepState;
        s32 total = 0, first = 0, last = 0;
        if (R_FAILED(pdmqryGetAvailablePlayEventRange(&total, &first, &last)) || total <= 0 || last == g_sleepLastSeen)
            return g_sleepState;
        static PdmPlayEvent ev[16];
        s32 n = 0;
        const s32 from = std::max(first, last - 15);
        if (R_FAILED(pdmqryQueryPlayEvent(from, ev, 16, &n)) || n <= 0) return g_sleepState;
        n = std::min(n, last - from + 1);
        g_sleepLastSeen = from + n - 1;
        // (the newest entry that says decides; none of them: as it was)
        for (s32 i = n - 1; i >= 0; --i) {
            const PdmPlayEvent& e = ev[i];
            Sleep now;
            if (e.play_event_type == PdmPlayEventType_PowerStateChange && e.event_data.power_state_change.value == kPowerStateSleep)
                now = Sleep::Asleep;
            else if (e.play_event_type == PdmPlayEventType_PowerStateChange && e.event_data.power_state_change.value == kPowerStateAwake)
                now = Sleep::Locked;
            else if (e.play_event_type == PdmPlayEventType_Applet && e.event_data.applet.event_type == PdmAppletEventType_InFocus)
                now = Sleep::Awake;
            else
                continue;
            if (now != g_sleepState)
                VI_LOG("[vi2] %s\n", now == Sleep::Asleep ? "going to sleep" : now == Sleep::Locked ? "awake: lock screen up" : "lock screen passed");
            g_sleepState = now;
            break;
        }
        return g_sleepState;
    }

    // Whether the console went to sleep or woke after sec (wall clock), from the same log. Read
    // only while the power menu is taken to be open.
    bool sleptSince(s64 sec) {
        if (R_FAILED(pdmqryInitialize()))
            return false;
        static PdmPlayEvent ev[16];
        bool slept = false;
        s32 total = 0, first = 0, last = 0, n = 0;
        if (R_SUCCEEDED(pdmqryGetAvailablePlayEventRange(&total, &first, &last)) && total > 0 &&
            R_SUCCEEDED(pdmqryQueryPlayEvent(std::max(first, last - 15), ev, 16, &n))) {
            for (s32 i = 0; i < n && !slept; ++i)
                slept = ev[i].play_event_type == PdmPlayEventType_PowerStateChange &&
                        (ev[i].event_data.power_state_change.value == kPowerStateSleep ||
                         ev[i].event_data.power_state_change.value == kPowerStateAwake) &&
                        static_cast<s64>(ev[i].timestamp_user) > sec;
        }
        pdmqryExit();
        return slept;
    }

    void hostThreadEntry(void*) {
        u64  nextViRetryMs       = 0;
        u64  nextScreen0Ms       = 0;
        u64  nextHidRetryMs      = 0;
        u64  appLaunchGraceUntil = 0;
        u64  lastAppPid          = 0;
        bool prevCombo           = false;
        bool comboSeeded         = false;   // prevCombo was set from the first read of a controller
        bool chatOff             = g_chatHoldMs == 0;
        const u64 hostStartMs    = armTicksToNs(armGetSystemTick()) / 1000000ULL;
        bool prevHomeDown        = false;
        bool prevPowerDown       = false;
        bool prevCaptureDown     = false;
        bool homeCounted         = true;   // the last HOME press switched between game and Home Menu
        u64  opaqueUntilMs       = 0;      // the background solid until then (Opaque Screenshots)
        g_surface.setHomeInFront(homeMenuInFront);
        u64  captureUntilMs      = 0;      // the overlay is taken off the screen until then (capture)
    #if VI_LOGGING
        bool loggedCapture       = false;
    #endif
        u64  homeDownMs          = 0;
        u64  nextFocusPollMs     = 0;
        bool homeHoldUndone      = false;
        
        // Quick settings open (see kQsPanelLeft): the input is its own meanwhile
        bool qsOpen              = false;
        s64  qsOpenSec           = 0;       // (wall clock, for the play-event log)
        u64  qsNextLogMs         = 0;
        bool qsTouchDown         = false;   // a touch since it opened
        bool qsTouchOutside      = false;   //   put down outside the panel, and not in it since
        bool qsPrevB             = false;
        
        // The power menu instead of quick settings (see kPowerMenuMs): qsOpen is set for both
        bool powerMenu           = false;
        u64  powerDownMs         = 0;       // 0 once this hold has opened it
        u64  powerMenuEndMs      = 0;       // A pressed: over at this time
        u64  sleepOffUntilMs     = 0;       // off the screen until then (see kSleepOffMs)
        u64  unlockOffMs         = 0;       // the lock screen pressed: off the screen then, if still up
        Sleep sleepBefore        = Sleep::Awake;
        bool  composedBefore     = false;
    #if VI_LOGGING
        bool sleepOffLogged      = false;
    #endif
        bool powerTouchClose     = false;   // a touch put down on Close, and not off it since
        bool powerPrevA          = false;
        const auto closeQs = [&](const char* why) {
            if (!qsOpen) return;
            qsOpen = false;
            VI_LOG("[vi2] %s closed (%s)\n", powerMenu ? "power menu" : "quick settings", why);
            powerMenu = false;
        };
        bool holdRoute           = false;   // HOME while shown: screen0 kept until the route is off,
        u64  holdRouteUntilMs    = 0;       // or the overlay stays shown (uhBackendOverlayStays), or then
        bool preferHome          = false;
        bool firstAppCheck       = true;
        bool wasDisplaying       = false;
        bool inputBlocked        = false;
        
        // HOME or power pressed (they hide the overlay): input goes back as soon as it is hidden,
        // not when every button is up, so the system's own routing after them (quick settings
        // on a HOME hold, the power menu) is not undone by a late release. Cleared when no
        // button or touch is down.
        bool systemButtonHide    = false;
        u64  blockedAppPid       = 0;       // the application when input was last taken from it
        u64  nextInputClaimMs    = 0;
        int  rotation            = 0;
        int  lastMode            = -2;
        u64  nextModeMs          = 0;
        bool modeStale           = false;   // not checked while nothing was drawn
        
        // Docked or undocked: a block-linear image is the same in both (1920x1080, turned by the
        // display), so it stays on the screen, drawn whole once more at redrawAtMs. Only when its size
        // changes (pitch-linear), or the display stops taking it, is the route turned off and the
        // surface closed, and made again after dockSettleUntilMs.
        u64  dockChangedMs       = 0;       // when the last change was seen (0: none yet)
        u64  redrawAtMs          = 0;
        u64  dockSettleUntilMs   = 0;
        bool dockRemake          = false;   // the surface is closed for docking and made again then
        u32  presentFails        = 0;       // presents failed in a row (the layer gone: made again)
        u32  stuckSlots          = 0;       // buffers not given back in a row (see kStuckSlotLimit)
        u64  stuckSinceMs        = 0;       //   since the first of them
        u64  nextStuckRemakeMs   = 0;
        u64  nextHzMs            = 0;     // when the display's refresh rate is read again
        u64  lastPassMs          = 0;
        u64  wokeMs              = 0;
        bool wakePress           = false;
        u64  composedUntilMs     = 0;       // the unlock's animation
        bool layerRemake         = false;   // the surface was closed for either, and is not back yet
        
    #if VI_LOGGING
        // One-time diagnostics
        bool loggedInput         = false;
        bool loggedPresent       = false;
        bool loggedRoute         = false;
    #endif
        u64  lastPresentMs       = 0;
        u64  slotWaitSinceMs     = 0;
        bool waitingSlot         = false;
        BlitRect bufRect[Vi2Surface::kNumBufs] = {};   // what each buffer was last drawn over
        bool     bufClean[Vi2Surface::kNumBufs] = {};  // the rest of it is known transparent
        int      bufRot[Vi2Surface::kNumBufs]   = {};  // and the rotation (surface shape) it had
        BoxList  bufStale[Vi2Surface::kNumBufs] = {};  // frame pixels changed since it was drawn
        u32      bufLayoutGen[Vi2Surface::kNumBufs] = {};   // the taps and alpha table it was
        u32      bufLutGen[Vi2Surface::kNumBufs]    = {};   // drawn with
        u32      bufFrame[Vi2Surface::kNumBufs]     = {};   // and the present it was drawn for
        u32      presentNo           = 1;      // (counts presents; 0 is never a buffer's)
    #if VI_LOGGING
        u64      statCopiedPx        = 0;      // surface pixels copied from the other buffer
        u64      statDrawnPx         = 0;      // surface pixels drawn (the 10 s statistics)
        u64      statAreaPx          = 0;      // and the frames' whole rectangles
        u32  slotTimeouts        = 0;
    #endif
        bool prevOvlVisible      = false;
        u32  presentedSeq        = 0;
    #if VI_LOGGING
        u32  statFrames          = 0;      // (the 10 s frame statistics)
        u64  statDrawNs          = 0;
        u64  statSinceMs         = 0;
        u32  statSubmitBase      = 0;
        u64  statScaleNs         = 0;
        u64  statPresentNs       = 0;
    #endif
        int  presentedRot        = -1;
        bool pmPending           = false;   // the last present had no frame to draw: try again
        
        // A frame taken early (copied into g_pm as soon as Tesla submits it, once the frame
        // before is on screen), presented at the next refresh: Tesla draws the one after it in
        // the meantime, a frame ahead as when the submit copied the frame. One at a time, so
        // the presents still pace Tesla. (See g_frameHeld.)
        bool     earlyTaken          = false;
        BoxList  earlyChanged        = {};
        u32      earlySeq            = 0;
        u32      earlyLostGen        = 0;   // (g_wallLostGen then)
        u64      wallLostMs          = 0;   // g_wallLost seen since
        int      earlyRot            = 0;

        // Live glass: one frame at a time, all of it between two refreshes. The screen has changed
        // (the buffer before is free) -> the newest picture of what is behind -> Tesla draws ->
        // drawn here and presented for the next refresh. Taken early as above, a frame waited a
        // refresh, and its glass showed the screen of 2 to 3 refreshes ago. Only while Tesla's
        // drawing and ours fit well inside a refresh, and given up for a while when refreshes
        // are missed all the same.
        //
        // The refresh the timing below is measured against: the one the glass's pictures show
        // (VRR: the game's pace), never under 16 ms (no more than one present every 16 ms, see
        // lateWait) nor over 34; 16.7 ms until known. On a fixed 60 Hz screen this is 16.7 ms and
        // the budgets are the ones they always were (13, 14.5 and 14.5 ms).
        const auto refreshNs = [] {
            const u32 seen = g_refreshSeenNs.load(std::memory_order_relaxed);
            return !seen ? u32{16'666'667u} : std::clamp<u32>(seen, 16'000'000u, 34'000'000u);
        };
        u32 lateRefreshNs = 16'666'667u;
        u32 lateFitsNs    = 13'000'000u, lateKeepsNs = 14'500'000u;   // (both drawings together)
        u32 lateLastNs    = 14'500'000u;                              // (with the wait for a picture)
        const auto lateBudgets = [&] {
            lateRefreshNs = refreshNs();
            lateFitsNs    = lateRefreshNs - 3'666'667u;
            lateKeepsNs   = lateLastNs = lateRefreshNs - 2'166'667u;
        };
        // Off only once over budget this many passes in a row (one slow frame raises the high
        // average at once: it switched off and on again every second or two right at the edge)
        constexpr u32 kLateOverPasses = 8;
        u32  lateOver = 0;
        enum class Late : u8 { Off, Shown, Free, Drawing };   // presented; the buffer is free; Tesla draws
        Late late           = Late::Off;
        u32  hostNs         = 0;            // a pass that presents (highAverage)
        u32  lateSpareNs    = 5'000'000u;   // the longest wait for a picture
        u32  lateMissed     = 0, lateMet = 0;
        u64  lateOffUntilMs = 0, lateOffMs = 5000;
        u64  lateOnMs       = 0;            // on since
        u64  lateUnevenMs   = 0;            // how long it was left off for an uneven pace last
        u64  lateFreeNs     = 0;            // when the buffer was free last
        u64  lateBeforeNs   = 0;            // ... and the time before that
        u64  lateSeenNs     = 0;            // the newest picture then
        u64  latePhaseNs    = 0;            // how long after it the pictures come (averaged)
        bool lateWaited     = false;        // this frame waited for one
        u32  lateGrowAt     = 1024u;        // refreshes met in a row before that wait may grow again
        bool latePresented  = false;        // (since then)
        u32  lateFreePics   = 0;            // the glass's pictures by the last free buffer (g_pictureCount)
    #if VI_LOGGING
        u32  statLate = 0;
        u64  statAgeNs = 0;
        // The display's pace as the late wait sees it (VRR: refreshes follow the game): the time
        // from one free buffer to the next after a present, in buckets (ms) <7 7-9.5 9.5-12
        // 12-15.5 15.5-17.5 17.5-19.5 19.5-22 22-26 26-34 >=34
        static constexpr u32 kIvEdgeUs[9] = { 7000, 9500, 12000, 15500, 17500, 19500, 22000, 26000, 34000 };
        u32  statIv[10] = {}, statIvN = 0, statIvMinUs = ~0u, statIvMaxUs = 0;
        u64  statIvSumUs = 0;
        u32  statLongGaps = 0;                    // of them over 1.5 refreshes
        u32  statMissed = 0;                      // ... with two or more glass pictures in them: a refresh missed
        u32  statPhaseIn = 0, statPhaseOut = 0;   // pictures within a refresh of a free buffer (used) / later (left out)
        u32  statWaits = 0, statWaitGot = 0;      // frames that waited for a picture / got one by then
        u32  statOffFrames = 0;                   // presented with the late wait off
        u64  statOffAgeNs = 0;                    // ... the glass's picture's age as they were
        const auto ivNote = [&](u64 ns) {
            const u32 us = ns > 4'000'000'000ULL ? 4'000'000'000u : static_cast<u32>(ns / 1000u);
            u32 b = 0;
            while (b < 9 && us >= kIvEdgeUs[b]) ++b;
            ++statIv[b]; ++statIvN; statIvSumUs += us;
            statIvMinUs = std::min(statIvMinUs, us); statIvMaxUs = std::max(statIvMaxUs, us);
        };
    #endif
        const auto holdDraw = [](bool on) {
            mutexLock(&g_stateLock);
            const bool was = std::exchange(g_drawHeld, on);
            mutexUnlock(&g_stateLock);
            if (was && !on) ueventSignal(&g_frameTaken);
        };
        const auto lateSettle = [&](u64 tMs, bool shown) {
            lateBudgets();
            const u32 both = g_drawNs.load(std::memory_order_relaxed) + hostNs;
            mutexLock(&g_stateLock);
            const bool glass = g_wall.px && (g_wall.key >> 63);
            mutexUnlock(&g_stateLock);
            // On a 120 Hz screen (handheld, VRR) the compositions follow the game's frames: only while
            // they come evenly (uhBackendPaceSteady). A steady game: on every frame, the glass ~8-10
            // ms old as presented. Frames 12-22 ms apart: the shorter gaps weren't reliably met, a
            // refresh missed every few frames until it was given up (a hitch each time it tried
            // again); without it every composition is met, the glass ~18-21 ms old.
            const bool can = shown && glass && g_isOutside.load(std::memory_order_relaxed) && hostNs && tMs >= lateOffUntilMs &&
                             (g_displayHz.load(std::memory_order_relaxed) != 120 || g_paceSteady.load(std::memory_order_relaxed));
            bool on = can && both <= (late == Late::Off ? lateFitsNs : lateKeepsNs);
            if (late != Late::Off) {                     // (on: off at once only when it can't be)
                lateOver = can && !on ? lateOver + 1 : 0;
                if (can && !on && lateOver < kLateOverPasses) on = true;
            }
            if (on == (late != Late::Off)) return;
            lateOver = 0;
        #if VI_LOGGING
            VI_LOG("[vi2] late wait %s at %llu ms (shown %d, glass %d, left out %d, drawing %.1f + %.1f ms of %.1f / %.1f, refresh %.1f, off until %llu)\n",
                   on ? "ON" : "OFF", static_cast<unsigned long long>(tMs), shown ? 1 : 0, glass ? 1 : 0,
                   g_isOutside.load(std::memory_order_relaxed) ? 1 : 0,
                   g_drawNs.load(std::memory_order_relaxed) / 1e6, hostNs / 1e6, lateFitsNs / 1e6, lateKeepsNs / 1e6, lateRefreshNs / 1e6,
                   static_cast<unsigned long long>(lateOffUntilMs));
        #endif
            if (on) {
                lateOnMs = tMs;
            } else if (shown && glass && tMs >= lateOffUntilMs) {
                // In a game only just steady enough it is the late wait itself that makes the pace
                // uneven, within ~0.4 s, with refreshes missed: tried again a second later each time,
                // that was twice the frames lost. Longer after each short try: 5, 10, then 20 s.
                u64 off = 1000;
                if (g_displayHz.load(std::memory_order_relaxed) == 120 && !g_paceSteady.load(std::memory_order_relaxed))
                    off = lateUnevenMs = tMs - lateOnMs >= 5000 ? 5000 : std::clamp<u64>(lateUnevenMs * 2, 5000, 20000);
                lateOffUntilMs = tMs + off;
            }
            late = on ? Late::Shown : Late::Off;
            lateMissed = lateMet = 0;
            lateFreeNs = 0;
            latePresented = false;
            if (!on) holdDraw(false);
        };
        // The wait at the end of a pass
        const auto lateWait = [&](u64 tMs) {
            const auto now = [] { return armTicksToNs(armGetSystemTick()); };
            if (late == Late::Shown) {
                // (nothing presented, so nothing to wait for: the same pace)
                const u64 soonest = lateFreeNs + 16'000'000ULL, t0 = now();
                if (lateFreeNs && t0 < soonest) svcSleepThread(static_cast<s64>(soonest - t0));
                const u64 giveUp = now() + 40'000'000ULL;
                while (g_surface.nextBufferFree() == 0 && now() < giveUp && !g_hostStop.load(std::memory_order_acquire))
                    svcSleepThread(500'000);
                const u64 t = now();
                const u32 pics = g_pictureCount.load(std::memory_order_relaxed);
                if (latePresented && lateFreeNs) {
                    // A refresh was missed: a long gap with two or more of the glass's pictures in
                    // it (each a composition). A long gap with one is the game's long frame (VRR:
                    // the screen waited for it), not ours; with none, nothing moved to show it.
                    const bool longGap = t - lateFreeNs > lateRefreshNs * 3 / 2;
                    const bool missed = longGap && pics - lateFreePics >= 2u;
                #if VI_LOGGING
                    ivNote(t - lateFreeNs);
                    if (longGap) ++statLongGaps;
                    if (missed) ++statMissed;
                #endif
                    if (missed) {
                        lateMet = 0;
                        if (lateWaited) {                    // (waited too long: less, and longer before trying more)
                            lateSpareNs = lateSpareNs > 1'000'000u ? lateSpareNs - 1'000'000u : 0u;
                            lateGrowAt = std::min(lateGrowAt * 2u, 65536u);
                        }
                        if (++lateMissed > 12) {
                        #if VI_LOGGING
                            VI_LOG("[vi2] late wait given up for %llu ms at %llu ms: 12 refreshes missed (last gap %.1f ms)\n",
                                   static_cast<unsigned long long>(lateOffMs), static_cast<unsigned long long>(tMs), (t - lateFreeNs) / 1e6);
                        #endif
                            lateOffUntilMs = tMs + lateOffMs;
                            lateOffMs = std::min<u64>(lateOffMs * 2, 80000);
                        }
                    } else if (++lateMet % 64u == 0) {
                        lateMissed /= 2;
                        if (lateMet % lateGrowAt == 0 && lateSpareNs < 5'000'000u) lateSpareNs += 500'000u;
                    }
                }
                latePresented = false;
                lateWaited = false;
                lateBeforeNs = lateFreeNs;
                lateFreeNs = t;
                lateFreePics = pics;
                late = Late::Free;                          // (a pass first: the input as it is now)
                return;
            }
            if (late == Late::Free) {
                // A picture that comes while Tesla draws is still used (freshenGlass, before the
                // submit). One that comes a little later than that is waited for, if there is time.
                const u32 drawNs = g_drawNs.load(std::memory_order_relaxed), both = drawNs + hostNs;
                const u32 spare = std::min(both < lateLastNs ? lateLastNs - both : 0u, lateSpareNs);
                u64 pic = g_pictureNs.load(std::memory_order_acquire);
            #if VI_LOGGING
                if (pic != lateSeenNs && lateBeforeNs && pic > lateBeforeNs) ++(pic - lateBeforeNs < lateRefreshNs ? statPhaseIn : statPhaseOut);
            #endif
                if (pic != lateSeenNs && lateBeforeNs && pic > lateBeforeNs && pic - lateBeforeNs < lateRefreshNs) {
                    const u64 after = pic - lateBeforeNs;
                    latePhaseNs = latePhaseNs ? (latePhaseNs * 7u + after) / 8u : after;
                }
                lateSeenNs = pic;
                const u64 inTime = drawNs > 1'500'000u ? drawNs - 1'500'000u : 0u;   // (used when it comes by then)
                const u64 need = latePhaseNs + 700'000u > inTime ? latePhaseNs + 700'000u - inTime : 0u;
                if (need && need <= spare && now() - pic < 100'000'000ULL) {
                #if VI_LOGGING
                    ++statWaits;
                #endif
                    const u64 until = lateFreeNs + need;
                    for (u64 t = now(); pic < lateFreeNs && t < until; t = now()) {
                        lateWaited = true;
                        (void)waitSingle(waiterForUEvent(&g_pictureNew), until - t);
                        pic = g_pictureNs.load(std::memory_order_acquire);
                    }
                #if VI_LOGGING
                    if (pic >= lateFreeNs) ++statWaitGot;
                #endif
                }
                holdDraw(false);
                late = Late::Drawing;
            }
            const u64 until = now() + 10'000'000ULL;
            for (u64 t = now(); t < until; t = now()) {
                mutexLock(&g_stateLock);
                const bool ready = g_submitUnseen;
                mutexUnlock(&g_stateLock);
                if (ready || R_FAILED(waitSingle(waiterForUEvent(&g_frameSubmitted), until - t))) break;
            }
        };

        const auto takeEarly = [&]() {
            if (late != Late::Off) return;
            if (earlyTaken || !wasDisplaying || !g_surface.isReady()) return;
            mutexLock(&g_stateLock);
            const bool ready = g_frameHeld && g_frameSeq != presentedSeq;
            const u32 lostGen = g_wallLostGen;
            mutexUnlock(&g_stateLock);
            if (!ready) return;
            BoxList ch;
            (void)prepareBlit(g_surface.frameWidth(), g_surface.frameHeight(), rotation, &ch, true);
            if (!s_lastTook) return;
            earlyTaken   = true;
            earlyChanged = ch;
            earlySeq     = s_takenSeq;
            earlyLostGen = lostGen;
            earlyRot     = rotation;
        };

        while (!g_hostStop.load(std::memory_order_acquire)) {
            const u64 loopStartNs = armTicksToNs(armGetSystemTick());
            const u64 tMs = loopStartNs / 1000000ULL;
            waitingSlot = false;
            if (tMs - lastPassMs >= kPassGapMs) {   // (the console slept)
                stuckSlots = 0;
                if (lastPassMs) wokeMs = tMs;
            }
            lastPassMs = tMs;

            if (!g_hidOk && tMs >= nextHidRetryMs) {
                g_hidOk = initOverlayHid();
                nextHidRetryMs = tMs + 500;
            }

            if (!g_surface.isReady() && tMs >= nextViRetryMs && (!dockRemake || tMs >= dockSettleUntilMs)) {
                if (R_FAILED(g_surface.initialize(VI_SURFACE_LOG, nullptr)))
                    nextViRetryMs = tMs + 500;
                else if (dockRemake) {
                    dockRemake = false;
                    VI_LOG("[vi2] image now %ux%u (made again after docking or undocking)\n",
                         g_surface.frameWidth(), g_surface.frameHeight());
                }
            }
            if (g_surface.isReady()) layerRemake = false;

            g_surface.setInScreenshots(g_inShots.load(std::memory_order_acquire));
            g_isOutside.store(g_surface.outsideCaptures(), std::memory_order_release);
            g_outsideKnown.store(true, std::memory_order_release);

            // HOME while an app runs: switch screen0 between Home Menu and the app,
            // so the overlay stays visible over Home Menu.
            // A HOME press switches between the game and the Home Menu, counted when it is
            // released, and only if short: a long press opens quick settings, which changes
            // neither (counting it left the wrong layer behind the overlay until the game closed).
            bool homeEdge = false;
            bool homePress = false;
            
            // C held for g_chatHoldMs: one open / close, as the combo (once per hold)
            bool chatHoldEdge = false;

            const u32 chatHoldMs = g_chatHoldMs.load(std::memory_order_acquire);
            if (chatOff != (chatHoldMs == 0)) {
                chatOff = !chatOff;
                if (!chatOff) {   // switched on (Hold C to Open): a C already held doesn't count
                    if (g_hidsysOk) setupChatButton();
                    g_chat.down = g_chat.fired = true;
                }
            }
            if (chatHoldMs && g_hidOk) {
                // Idle until a slot is set: the press is timed from then. It fires once, when all 17
                // are set and g_chatHoldMs has passed. Slots clearing after all 17 were set is the
                // release: that press is over (ChatHold::down stays until none is set).
                const int n = chatSlotsDown();
                const bool starting = tMs - hostStartMs < kChatCarryMs;
                if (starting && g_chatCarried && n <= 0 && g_chat.down) {
                    // Held as the overlay before ended: HID may have yet to fill its samples again
                } else {
                    // Down as the overlay starts and no word of it: the hold that closed the one before
                    // (a Status Monitor mode, an UltraGB game), still held. It has fired already.
                    // Pressed since that one's last look: since as long as its samples go back.
                    const bool fresh = n > 0 && !g_chat.down;
                    chatHoldEdge = g_chat.look(n, tMs, chatHoldMs, starting && !g_chatCarried);
                    if (fresh && starting && g_chatCarried) {
                        g_chat.early  = true;
                        g_chat.downMs = tMs - static_cast<u64>(n) * kChatSlotMs;
                    }
                }
            }
            if (g_hidsysOk) {
                if (g_homeEventOk)
                    (void)eventWait(&g_homeEvent, 0);
                if (g_powerEventOk && R_SUCCEEDED(eventWait(&g_powerEvent, 0)))
                    eventClear(&g_powerEvent);   // (the state below decides)
                
                // Power: hidden as it goes down, as HOME, before a hold opens the power menu
                // (the event alone came too late, or not at all, and the menu stayed hidden
                // behind the overlay)
                HidSleepButtonState sb{};
                if (hidGetSleepButtonStates(&sb, 1) == 1) {
                    const bool down = (sb.buttons != 0);
                    if (down && !prevPowerDown) {
                        closeQs("power");
                        powerDownMs = tMs;
                        wakePress   = wokeMs && tMs - wokeMs < kWokenMs;
                        mutexLock(&g_stateLock);
                        g_hidePending  = true;
                        g_powerPending = true;
                        mutexUnlock(&g_stateLock);
                        systemButtonHide = true;
                    }
                    if (down && powerDownMs && tMs - powerDownMs >= kPowerMenuMs) {
                        powerDownMs = 0;
                        qsOpen = powerMenu = true;
                        powerMenuEndMs = 0;
                        qsOpenSec = wallSec();
                        qsNextLogMs = tMs + kQsLogPollMs;
                        qsTouchDown = false;
                        powerTouchClose = false;
                        qsPrevB = powerPrevA = true;    // (already down doesn't count)
                        VI_LOG("[vi2] power held (power menu)\n");
                    }
                    if (!down && prevPowerDown && powerDownMs && !wakePress && sleepBefore != Sleep::Asleep)
                        sleepOffUntilMs = tMs + kSleepOffMs;
                    prevPowerDown = down;
                }
                
                // Capture: nothing to do, the overlay is in the screenshot (Vi2Surface::openShot).
                // Without the route for it the system's screenshot fails ("Couldn't capture screen")
                // while the overlay is on screen (its route to screen0 in place; hidden, it works). So the
                // overlay is taken off the screen for kCaptureOffMs as the button goes down, as
                // when it is hidden, and put back after: the screenshot is of what is behind it.
                // The overlay stays open (and keeps the input) meanwhile.
                HidCaptureButtonState cb{};
                if (hidGetCaptureButtonStates(&cb, 1) == 1) {
                    const bool down = (cb.buttons != 0);
                    if (down && !prevCaptureDown && g_surface.isRouteEnabled() && !g_surface.screenshotsWork()) {
                        captureUntilMs = tMs + kCaptureOffMs;
                    #if VI_LOGGING
                        if (!loggedCapture) {
                            loggedCapture = true;
                            VI_LOG("[vi2] capture: overlay off the screen for %llu ms\n",
                                 static_cast<unsigned long long>(kCaptureOffMs));
                        }
                    #endif
                    }
                    // Opaque Screenshots: solid from now on, the picture is taken as the button is let go
                    if (down && !prevCaptureDown && ult::useOpaqueScreenshots && g_surface.isRouteEnabled() &&
                        g_surface.screenshotsWork() && g_inShots.load(std::memory_order_acquire)) {
                        ult::disableTransparency = true;
                        opaqueUntilMs = tMs + kOpaqueMs;
                    }
                    prevCaptureDown = down;
                }
                if (opaqueUntilMs && tMs >= opaqueUntilMs) {
                    ult::disableTransparency = false;
                    opaqueUntilMs = 0;
                }
                HidHomeButtonState hb{};
                if (hidGetHomeButtonStates(&hb, 1) == 1) {
                    const bool down = (hb.buttons != 0);
                    // Counted as it goes down (and saved): HOME also hides the overlay, and this
                    // process ends with that, often before the release came (the switch was then
                    // lost and the wrong layer stayed behind the overlay). A hold turns out to be
                    // quick settings, which changes nothing: taken back.
                    if (down && !prevHomeDown && qsOpen) {
                        // Closes quick settings: what is in front stays as it was (the log,
                        // read while shown, corrects it if not)
                        closeQs("HOME");
                        homeDownMs = tMs;
                        homeHoldUndone = true;   // (not counted, and no quick settings again)
                        systemButtonHide = true;
                    } else if (down && !prevHomeDown) {
                        homeDownMs = tMs;
                        homeHoldUndone = false;
                        homeEdge = true;
                        homePress = true;
                        mutexLock(&g_stateLock);
                        g_hidePending = true;   // Tesla hides the overlay at once, as on Switch 1
                        g_homePending = true;
                        mutexUnlock(&g_stateLock);
                        systemButtonHide = true;
                    }
                    if (down && prevHomeDown && !homeHoldUndone && tMs - homeDownMs >= 500) {
                        homeHoldUndone = true;
                        homeEdge = true;   // toggles it back
                        qsOpen = true;
                        qsOpenSec = wallSec();
                        qsNextLogMs = tMs + kQsLogPollMs;
                        qsTouchDown = qsTouchOutside = false;
                        qsPrevB = true;    // (a B already down doesn't count)
                        VI_LOG("[vi2] HOME held (quick settings): not counted\n");
                    }
                    prevHomeDown = down;
                }
            }
            if (homeEdge && g_surface.hasActiveApp()) {
                // HOME from the game goes to the Home Menu, and back again from there. Counted
                // from what the log says is in front as it is pressed: a state gone wrong (a
                // return to the game with A or touch, a press that changed nothing) turned
                // every press after it the wrong way.
                // From another applet (the Album, System Settings) it goes to the Home Menu too, not
                // to the game.
                if (homePress) {
                    (void)frontFromLog();
                    homeCounted = g_front != 0 || homeMenuInFront();
                    if (g_front != 0 || !homeCounted) g_homeSec = wallSec();
                    if (!homeCounted) VI_LOG("[vi2] HOME from an applet: the Home Menu\n");
                }
                if (homeCounted) setFront(g_front == 0 ? 1 : 0, wallSec());
                preferHome = (g_front == 0);
                
                // Shown: HOME hides the overlay, and screen0 stays as it is until the route is
                // off (routing it now showed the other layer through the overlay as it closed:
                // the game flashed before quick settings). Showing again routes it.
                // An overlay that stays shown (a game session: UltraGB's player) says so
                // (uhBackendOverlayStays), and screen0 follows at once; kHoldRouteMaxMs is the
                // most it is kept either way.
                if (g_surface.isRouteEnabled()) {
                    holdRoute = true;
                    holdRouteUntilMs = tMs + kHoldRouteMaxMs;
                } else {
                    g_surface.refreshScreen0(preferHome);
                }
                nextScreen0Ms = tMs + 250;
            }
            if (holdRoute) {
                mutexLock(&g_stateLock);
                const bool stays = g_overlayStays;
                g_overlayStays = false;
                mutexUnlock(&g_stateLock);
                if (!g_surface.isRouteEnabled()) {
                    holdRoute = false;           // hidden: routed when shown again
                } else if (stays || tMs >= holdRouteUntilMs) {
                    holdRoute = false;           // still shown: what is behind it follows now
                    g_surface.refreshScreen0(preferHome);
                    nextScreen0Ms = tMs + 250;
                }
            }

            // Shown, the play-event log is read as well: a return to the game from the Home Menu
            // with A or touch is no HOME press, and an overlay that stays shown through it
            // (UltraGB's player) kept the Home Menu behind it, which no longer draws (a black
            // frame until the next HOME). More often over the Home Menu, where that return is
            // made.
            if (g_surface.isRouteEnabled() && !holdRoute && g_surface.hasActiveApp() &&
                tMs >= appLaunchGraceUntil && tMs >= nextFocusPollMs) {
                nextFocusPollMs = tMs + (g_front == 0 ? kFocusPollHomeMs : kFocusPollMs);
                if (frontFromLog()) {
                    preferHome = (g_front == 0);
                    g_surface.refreshScreen0(preferHome);
                    nextScreen0Ms = tMs + 250;
                }
            }

            if (g_surface.isReady() && tMs >= nextScreen0Ms && !holdRoute) {
                g_surface.refreshScreen0(preferHome || (tMs < appLaunchGraceUntil));
                nextScreen0Ms = tMs + 250;
                const u64 curApp = g_surface.activeAppPid();
                if (curApp != lastAppPid || firstAppCheck) {
                    const u64 prevApp = lastAppPid;
                    lastAppPid = curApp;
                    g_frontPid = curApp;
                    if (firstAppCheck) {
                        // This process just started (the overlay restarts at every close): a game
                        // already running is not launching. Take the state saved at the last close.
                        firstAppCheck = false;
                        const FrontFile ff = g_frontSaved = loadFront();
                        if (curApp && ff.pid == curApp)
                            setFront(ff.front, ff.sec);
                        else
                            setFront(-1, 0);
                    } else if (prevApp == 0 && curApp != 0) {
                        // New app launching (none for a second before): it comes to the front.
                        // Leave the splash->first-frame handoff alone so screen0 never flashes black.
                        VI_LOG("[vi2] application launched (pid %llu)\n", static_cast<unsigned long long>(curApp));
                        setFront(1, wallSec());
                        appLaunchGraceUntil = tMs + 1200;
                    } else if (curApp == 0) {
                        VI_LOG("[vi2] application closed\n");
                        setFront(-1, wallSec());
                        appLaunchGraceUntil = 0;
                    } else {
                        // Another process for the application (homebrew restarts it): what is in
                        // front stays as it was
                        VI_LOG("[vi2] application process replaced (pid %llu)\n", static_cast<unsigned long long>(curApp));
                        if (g_front < 0) setFront(1, wallSec());
                        appLaunchGraceUntil = 0;
                    }
                    preferHome = (g_front == 0);
                    g_surface.refreshScreen0(preferHome || (tMs < appLaunchGraceUntil));
                }
            }

            // Handheld or docked, checked once a second (docking changes it) while something is
            // drawn, as Switch 1 checks its underscan: each check opens and closes apm, which is
            // served by AM, the applet manager (a session held on Switch 1 coincided with games
            // failing to launch, issue #350). Hidden, nothing is checked (touch does not depend
            // on it); the first pass that draws again checks at once. Also once at start, so the
            // image is made the right size before the first showing.
            bool modeWanted = (lastMode == -2) || isVisible();
            if (!modeWanted) {
                mutexLock(&g_stateLock);
                modeWanted = tMs < g_promptUntilMs;
                mutexUnlock(&g_stateLock);
            }
            if (!modeWanted)
                modeStale = true;
            else if (modeStale || tMs >= nextModeMs) {
                const bool checkedLate = modeStale;   // (nothing was shown meanwhile)
                modeStale  = false;
                nextModeMs = tMs + 1000;
                int mode = detectHandheld();
                const bool fromApm = mode >= 0;
                if (!fromApm)
                    mode = g_handheldNpad ? 1 : 0;
                const int rot = rotationFor(mode);
                if (mode != lastMode || rot != rotation) {
                    const int lastModeBefore = lastMode;

                    VI_LOG("[vi2] %s (%s), rotation %d\n", mode == 1 ? "handheld" : "docked",
                         fromApm ? "apm" : "hid", rot);

                    lastMode = mode;
                    rotation = rot;
                    
                    // The image to match (square handheld, 1920x1080 docked), made again in the
                    // memory set aside for it (setReserve).
                    u32 wantW = 0, wantH = 0;
                    imageSizeFor(rot, &wantW, &wantH);
                    const bool firstCheck = (lastModeBefore == -2);
                    if (!firstCheck) {
                        dockChangedMs = tMs;
                        nextHzMs      = 0;         // (another screen's refresh rate)
                    }
                    if (!firstCheck && g_surface.isReady() && g_blockLinear.load(std::memory_order_relaxed) &&
                        wantW == g_surface.frameWidth() && wantH == g_surface.frameHeight()) {
                        // Docked or undocked while running: the image fits both, and stays
                        presentFails = 0;
                        stuckSlots   = 0;
                        redrawAtMs   = tMs + kDockSettleMs;
                        VI_LOG("[vi2] display changed: surface kept\n");
                    } else if (!firstCheck) {
                        // The same with an image of another size. The system makes its displays again
                        // (the panel or the TV) and gives screen0 to the new one: a surface made again
                        // in the middle of that, the route on, kept the game off the TV (blank, and
                        // black behind every overlay until the game was restarted) or was left on the
                        // old display (nothing shown until Ultrahand reloaded). So the route goes off
                        // and the surface is closed now, and made again once the system is done
                        // (dockSettleUntilMs).
                        if (g_surface.isRouteEnabled())
                            g_surface.setRouteEnabled(false);
                        if (g_surface.isReady())
                            g_surface.shutdown();
                        g_surface.setResolution(wantW, wantH);
                        dockRemake        = true;
                        dockSettleUntilMs = tMs + (checkedLate ? 0 : kDockSettleMs);
                        nextViRetryMs     = 0;
                        presentFails      = 0;
                        stuckSlots        = 0;

                        VI_LOG("[vi2] display changed: surface closed, made again in %llu ms at %ux%u\n",
                             static_cast<unsigned long long>(dockSettleUntilMs - tMs), wantW, wantH);

                        bufClean[0] = bufClean[1] = false;
                        wasDisplaying = false;     // drawn whole again, and the route enabled after it
                        s_layoutValid = false;
                    } else if (g_surface.isReady() &&
                        (wantW != g_surface.frameWidth() || wantH != g_surface.frameHeight())) {
                        g_surface.shutdown();
                        g_surface.setResolution(wantW, wantH);

                        if (R_FAILED(g_surface.initialize(VI_SURFACE_LOG, nullptr))) {   // (not expected: same memory)
                            g_surface.setResolution(Vi2Surface::kWidth, Vi2Surface::kHeight);
                            (void)g_surface.initialize(VI_SURFACE_LOG, nullptr);
                        }

                        VI_LOG("[vi2] image now %ux%u (%s)\n", g_surface.frameWidth(), g_surface.frameHeight(),
                             g_surface.isReady() ? "ready" : "failed: retried every 500 ms");
                        bufClean[0] = bufClean[1] = false;
                        wasDisplaying = false;     // drawn whole again, and the route enabled after it
                        s_layoutValid = false;
                    } else if (!g_surface.isReady()) {
                        g_surface.setResolution(wantW, wantH);   // (the retry makes it this size)
                    }
                }
            }
            
            if (g_surface.isReady()) {
                u64 btns = 0;
                s32 lx = 0, ly = 0, rx = 0, ry = 0;
                const bool padRead = pollHid(&btns, &lx, &ly, &rx, &ry);
                
                // Ultrahand's configured open combo (okaihen's own two, L+Down+R3 and
                // Right+ZR, are not: Right+ZR fired in games)
                const u64 userCombo = tsl::cfg::launchCombo;
                const bool comboNow = userCombo && (btns & userCombo) == userCombo;
                
                // Held since before the overlay started (it closed the previous one: a Status
                // Monitor mode, an UltraGB game): not a new press, as on Switch 1, where the
                // poller clears it. Its buttons are held back until released.
                // Pressed since that one closed (see g_carry), it is one.
                bool carried = false;
                if (!comboSeeded && padRead) {
                    comboSeeded = true;
                    if (std::exchange(g_carryValid, false)) {
                        readCarry();
                        carried = g_carry.pressed;
                        VI_LOG("[vi2] first look at the controller: combo %s, %s\n", comboNow ? "down" : "up",
                             carried ? "pressed between the overlays: taken" : "no press between the overlays");
                    }
                    prevCombo = comboNow;
                    if (comboNow) {
                        mutexLock(&g_stateLock);
                        g_waitRelease = true;
                        mutexUnlock(&g_stateLock);
                    }
                }
                const bool comboEdge = carried || (comboNow && !prevCombo);
                const bool toggleEdge = comboEdge || chatHoldEdge;
                prevCombo = comboNow;
                if (padRead) notePads(userCombo, comboNow);
                u32 tx = 0, ty = 0;
                const bool touching = pollTouch(&tx, &ty);
                if (toggleEdge)
                    sleepOffUntilMs = 0;
                if (toggleEdge || inputBlocked)   // (the overlay's own presses don't unlock)
                    unlockOffMs = 0;
                else if (sleepBefore == Sleep::Locked && (btns || touching))
                    unlockOffMs = tMs + kUnlockWaitMs;
                if (powerMenu) {
                    const bool aDown = (btns & HidNpadButton_A) != 0;
                    const bool bDown = (btns & HidNpadButton_B) != 0;
                    const char* over = nullptr;
                    if (bDown && !qsPrevB)
                        over = "B";
                    if (aDown && !powerPrevA && !powerMenuEndMs) {
                        powerMenuEndMs  = tMs + kPowerMenuEndMs;
                        sleepOffUntilMs = tMs + kSleepOffMs;
                    }
                    
                    // A tap on Close: put down and lifted on it
                    if (touching) {
                        const bool onClose = tx >= kPowerCloseLeft && tx <= kPowerCloseRight &&
                                             ty >= kPowerCloseTop  && ty <= kPowerCloseBottom;
                        if (!qsTouchDown) { qsTouchDown = true; powerTouchClose = onClose; }
                        else if (!onClose) powerTouchClose = false;
                    } else if (qsTouchDown) {
                        qsTouchDown = false;
                        if (powerTouchClose)
                            over = "Close tapped";
                    }
                    qsPrevB    = bDown;
                    powerPrevA = aDown;
                    if (powerMenuEndMs && tMs >= powerMenuEndMs)
                        over = "A";
                    if (toggleEdge) {
                        closeQs(chatHoldEdge ? "C held" : "open combo");
                    } else if (over) {
                        closeQs(over);
                        mutexLock(&g_stateLock);
                        g_waitRelease = true;   // (the B that closed it doesn't act in the overlay)
                        mutexUnlock(&g_stateLock);
                    }
                } else if (qsOpen) {
                    const bool bDown = (btns & HidNpadButton_B) != 0;
                    if (bDown && !qsPrevB)
                        closeQs("B");
                    qsPrevB = bDown;
                    
                    // A touch closes it only when it is put down and lifted outside the panel
                    if (touching) {
                        if (!qsTouchDown) { qsTouchDown = true; qsTouchOutside = tx < kQsPanelLeft; }
                        else if (tx >= kQsPanelLeft) qsTouchOutside = false;
                    } else if (qsTouchDown) {
                        qsTouchDown = false;
                        if (qsTouchOutside)
                            closeQs("touch outside");
                    }
                    if (toggleEdge)
                        closeQs(chatHoldEdge ? "C held" : "open combo");
                }
                
                if (powerMenu)   // (its buttons and touches are the menu's)
                    publishInput(0, 0, 0, 0, 0, false, false, false, 0, 0);
                else
                    publishInput(btns, lx, ly, rx, ry, toggleEdge, chatHoldEdge && !comboEdge, touching, tx, ty);
            #if VI_LOGGING
                if (btns && !loggedInput) {
                    loggedInput = true;
                    VI_LOG("[vi2] first input: buttons=0x%llx, open combo=0x%llx\n",
                         static_cast<unsigned long long>(btns),
                         static_cast<unsigned long long>(userCombo));
                }
            #endif
                if (toggleEdge)
                    VI_LOG("[vi2] %s, visible=%d\n", chatHoldEdge ? "C held" : "combo pressed", isVisible() ? 1 : 0);
            } else {
                prevCombo = false;
                if (layerRemake)
                    comboSeeded = false;   // (a combo held until the surface is back is no new press)
                if (dockRemake || layerRemake)   // (closed: no button left held for the overlay)
                    publishInput(0, 0, 0, 0, 0, false, false, false, 0, 0);
            }

            // Never take input away from the app without a surface to show. A notification
            // while hidden is shown as well, but the input stays with the game.
            const bool ovlVisible  = g_surface.isReady() && isVisible();
            mutexLock(&g_stateLock);
            const bool promptShown = g_surface.isReady() && tMs < g_promptUntilMs;
            mutexUnlock(&g_stateLock);
            
            // Quick settings over a game: the game back in focus after it opened closes it too
            if (qsOpen && tMs >= qsNextLogMs) {
                qsNextLogMs = tMs + kQsLogPollMs;
                if (g_surface.hasActiveApp()) {
                    s64 evSec = 0;
                    if (appInFocus(g_surface.activeAppPid(), &evSec, true) == 1 && evSec > qsOpenSec)
                        closeQs("game in focus again");
                }
                if (powerMenu && sleptSince(qsOpenSec))
                    closeQs("sleep");
            }
            const bool wanted = ovlVisible || promptShown;
            Sleep sleep = Sleep::Awake;
            if (wanted) sleep = sleepState(tMs);
            else        sleepStateClose();
            if (sleep != sleepBefore) {
                if (sleep == Sleep::Asleep && tMs >= sleepOffUntilMs) sleepOffUntilMs = tMs + kSleepOffMs;
                if (sleep == Sleep::Locked) sleepOffUntilMs = 0;
                if (sleep == Sleep::Awake && sleepBefore == Sleep::Locked && wanted) {
                    composedUntilMs = tMs + kUnlockedMs;
                    sleepOffUntilMs = 0;
                }
                unlockOffMs = 0;
                sleepBefore = sleep;
            }
            if (unlockOffMs && tMs >= unlockOffMs) {
                unlockOffMs     = 0;
                sleepOffUntilMs = tMs + kUnlockOffMs;
            }
            // (from the sleep on: back on the screen a moment before the log says awake, the game behind
            // the overlay flashed before the lock screen)
            if (composedBefore != (sleep != Sleep::Awake || tMs < composedUntilMs)) {
                composedBefore = !composedBefore;
                g_surface.setComposed(composedBefore);
                nextScreen0Ms = 0;
            }
        #if VI_LOGGING
            if (wanted && sleepOffLogged != (tMs < sleepOffUntilMs)) {
                sleepOffLogged = !sleepOffLogged;
                VI_LOG("[vi2] sleep or unlock: %s the screen at %llu ms\n", sleepOffLogged ? "off" : "back on", static_cast<unsigned long long>(tMs));
            }
        #endif
            const bool needDisplay = wanted && (!qsOpen || g_surface.systemUnder()) &&
                                     tMs >= sleepOffUntilMs && tMs >= appLaunchGraceUntil && tMs >= captureUntilMs;

            // Shown: put whatever is really in front behind the overlay. Counting HOME presses
            // alone (preferHome) is wrong after a restart of the overlay (every close) or a
            // return to the game from the Home Menu; the play-event log says.
            if (ovlVisible && !prevOvlVisible && !g_surface.hasActiveApp())
                VI_LOG("[vi2] shown: no application\n");
            if (ovlVisible && !prevOvlVisible && g_surface.hasActiveApp()) {
                // The log decides only when it knows something newer than this process (a
                // return to the game from the Home Menu, which is no HOME press).
                s64 evSec = 0;
                const int f = appInFocus(g_surface.activeAppPid(), &evSec);
                
                // The log has every change of focus within a second or two of it (seen in the
                // logs), so it is the truth once that long has passed since the state was last set:
                // a HOME press counted that changed nothing (on the lock screen after sleep, in
                // quick settings) left the state wrong until the next change of focus, and a
                // frozen game frame behind the overlay with it. Within those seconds a HOME press
                // just made stands (the log may not have it yet).
                const bool stateSettled = wallSec() - g_frontSec >= kLogSettleSec;
                const bool useLog = f >= 0 && f != g_front &&
                                    (g_front < 0 || evSec > g_frontSec || stateSettled);
                VI_LOG("[vi2] shown: log says game in focus = %d (event %lld s, state %d from %lld s)%s\n",
                     f, static_cast<long long>(evSec), g_front, static_cast<long long>(g_frontSec),
                     useLog ? ": taken" : "");
                if (useLog)
                    setFront(f, evSec);
                preferHome = (g_front == 0);
                g_surface.refreshScreen0(preferHome);
                nextScreen0Ms = tMs + 250;
            }
            if (ovlVisible && !prevOvlVisible) {
                holdRoute = false;   // (shown again before the route went off: routed above)
            #if VI_LOGGING
                const u64 s0 = g_surface.screen0Pid(), app = g_surface.activeAppPid();
                VI_LOG("[vi2] shown over %s (screen0 -> pid %llu, application pid %llu)\n",
                     s0 == 0 ? "nothing yet" : (s0 == app ? "the application" : "the Home Menu"),
                     static_cast<unsigned long long>(s0), static_cast<unsigned long long>(app));
                mutexLock(&g_stateLock);
                statSubmitBase = g_submitCount;   // (the statistics count from the showing)
                mutexUnlock(&g_stateLock);
            #endif
            }
            if (!ovlVisible && prevOvlVisible)
                VI_LOG("[vi2] hidden\n");
            prevOvlVisible = ovlVisible;

            // The game and the system get no input while the overlay is shown and holds it
            // (hlp::requestForeground: an overlay can give it back while it stays on screen, as
            // UltraGB's ZL pass-through does). It stays away after that until every button and
            // touch is released: the B that closed it reached whatever came to the front (it
            // closed the power menu at once).
            {
                mutexLock(&g_stateLock);
                const bool anyHeld = g_input.buttons != 0 || g_input.touch_count != 0;
                const bool claimed = g_inputClaimed;
                mutexUnlock(&g_stateLock);
                if (!anyHeld) systemButtonHide = false;
                
                // (never while quick settings is open: it has the input)
                const bool block = !qsOpen && ((ovlVisible && claimed) || (inputBlocked && anyHeld && !systemButtonHide));
                if (block != inputBlocked) {
                    setBackgroundInputBlocked(block);
                    inputBlocked = block;
                    blockedAppPid = g_surface.activeAppPid();
                    nextInputClaimMs = tMs + kInputClaimMs;
                } else if (block && tMs >= nextInputClaimMs) {
                    
                    // Kept while it lasts, as Switch 1 does (the title-ID one-shot, the launch
                    // window, the re-assert burst): a game launched with the overlay shown was
                    // never blocked (it got the input underneath once loaded), and am gives the
                    // game its input back as it comes to the front. A new application is taken
                    // in full; the same one is asked again (one call).
                    nextInputClaimMs = tMs + kInputClaimMs;
                    const u64 app = g_surface.activeAppPid();
                    if (app != blockedAppPid) {
                        setBackgroundInputBlocked(true);
                        blockedAppPid = app;
                    } else if (app != 0 && g_hidsysOk) {
                        (void)hidsysSetAruidInput(false, app);
                    }
                }
            }

            // The layer no longer takes frames (its display was made again under it), or takes them
            // and gives no buffer back: made again. The second on the next pass, before the input
            // is read, so nothing held is let go or counted twice.
            const bool layerStuck = needDisplay && stuckSlots >= kStuckSlotLimit &&
                                    tMs - stuckSinceMs >= kStuckSlotMs && tMs >= nextStuckRemakeMs;
            if (g_surface.isReady() && sleep != Sleep::Asleep && (presentFails >= kPresentFailLimit || layerStuck)) {
                VI_LOG("[vi2] %u presents failed, %u buffers not given back in a row: surface made again\n",
                     presentFails, stuckSlots);
                if (g_surface.isRouteEnabled())
                    g_surface.setRouteEnabled(false);
                const bool wasOutside = g_surface.outsideCaptures();
                g_surface.shutdown();
                // While docking or undocking (the mode check may not have seen it yet): only the
                // display being made again, nothing wrong with the screen or the image it was given
                const int modeNow = detectHandheld();
                const bool docking = (dockChangedMs && tMs - dockChangedMs < kDockFailMs) ||
                                     (modeNow >= 0 && modeNow != lastMode);
                if (docking) {
                    VI_LOG("[vi2] docking or undocking: made again in %llu ms\n", static_cast<unsigned long long>(kDockSettleMs));
                    dockRemake        = true;
                    dockSettleUntilMs = tMs + kDockSettleMs;
                } else if (wasOutside) {         // (first the usual layer, before anything else is given up)
                    VI_LOG("[vi2] screen2 takes no frames: back to screen1\n");
                    s_outsideFailed = true;
                    g_surface.setOutsideCaptures(false);
                    g_isOutside.store(false, std::memory_order_release);
                } else if (presentFails >= kPresentFailLimit && g_blockLinear.load(std::memory_order_relaxed)) {
                    blockLinearOff("the display refuses it");
                    rotation = rotationFor(lastMode);
                    u32 w = 0, h = 0;
                    imageSizeFor(rotation, &w, &h);
                    g_surface.setResolution(w, h);
                }
                nextViRetryMs = !docking && presentFails >= kPresentFailLimit ? tMs + 500 : 0;
                nextStuckRemakeMs = tMs + kStuckRemakeGapMs;
                presentFails    = 0;
                stuckSlots      = 0;
                slotWaitSinceMs = 0;
                layerRemake     = true;
                bufClean[0] = bufClean[1] = false;
                cellsAllOpen(tMs);
                wasDisplaying = false;
                s_layoutValid = false;
            }

            if (g_surface.isReady()) {
                if (needDisplay) {
                    mutexLock(&g_stateLock);
                    if (g_layerPending && tMs - g_layerPendingMs >= kLayerMoveWaitMs) {
                        applyLayerPlace();   // moved with no new frame: the frame in g_pm goes there
                        s_pmPlace    = LayerPlace{ g_layerX, g_layerY, g_layerW, g_layerH };
                        s_pmPlaceSet = true;
                        ++g_frameSeq;
                    }
                    if (redrawAtMs && tMs >= redrawAtMs) {   // (docked or undocked: an unchanged frame too)
                        redrawAtMs = 0;
                        bufClean[0] = bufClean[1] = false;
                        ++g_frameSeq;
                    }
                    const u32 seq = g_frameSeq;
                    const bool unseen = g_submitUnseen;
                    const bool wallLost = g_wallLost;
                    if (earlyLostGen != g_wallLostGen) earlyTaken = false;   // (its background is gone)
                    mutexUnlock(&g_stateLock);
                    
                    // Only a changed frame is presented, and never sooner than kMinPresentGapMs
                    // after the last present. An unchanged menu stays on screen as it is.
                    const bool changed = !wasDisplaying || pmPending || seq != presentedSeq || rotation != presentedRot;
                    
                    // A frame handed over unchanged is taken at the pace presents would have
                    // (Tesla draws its next one after each is taken), and not drawn.
                    const u64 minGapMs = late != Late::Off ? 4 : kMinPresentGapMs;   // (late: lateWait keeps the pace)
                    if (!changed && unseen && tMs - lastPresentMs < (late != Late::Off ? 4 : 16)) {
                        waitingSlot = true;    // (a moment more)
                    } else if (!changed && unseen) {
                        mutexLock(&g_stateLock);
                        g_submitUnseen = false;
                        g_frameHeld = false;   // (unchanged: nothing to read)
                        g_drawHeld  = late != Late::Off;
                        mutexUnlock(&g_stateLock);
                        ueventSignal(&g_frameTaken);
                        lastPresentMs = tMs;
                        if (late != Late::Off) late = Late::Shown;
                    }
                    bool due = changed && (tMs - lastPresentMs >= minGapMs);
                    if (!wallLost) {
                        wallLostMs = 0;
                    } else {                     // (1.5 s at most: the glass's first picture takes far less)
                        if (!wallLostMs) wallLostMs = tMs;
                        if (tMs - wallLostMs < 1500) due = false;
                    }
                    if (due) {
                        // Still on screen: wait for VI2 to reclaim it (checked again next pass)
                        if (!slotWaitSinceMs) slotWaitSinceMs = tMs;
                        if (g_surface.nextBufferFree() != 0) {
                            stuckSlots = 0;
                        } else if (tMs - slotWaitSinceMs < kSlotWaitMs) {
                            due = false;
                            waitingSlot = true;
                        } else {
                            if (stuckSlots++ == 0) stuckSinceMs = tMs;
                        #if VI_LOGGING
                            if (slotTimeouts++ < 3) {   // (the first few: what VI2 said)
                                VI_LOG("[vi2] buffer %u not reclaimed after %llu ms (slots 0x%llx, %u presents), presenting anyway\n",
                                     g_surface.nextBufferIndex(), static_cast<unsigned long long>(kSlotWaitMs),
                                     static_cast<unsigned long long>(g_surface.lastSlots()), g_surface.presentCount());
                            }
                        #endif
                        }
                    }
                    uint32_t stridePx = 0;
                    uint32_t* fb = due ? g_surface.beginFrame(&stridePx) : nullptr;
                    if (fb) {
                        slotWaitSinceMs = 0;
                        lastPresentMs = tMs;
                        presentedSeq  = seq;
                        presentedRot  = rotation;
                        wasDisplaying = true;

                        // Only the frame's rectangle is drawn and flushed. The buffer is cleared
                        // whole only when the frame moved (or the size or rotation changed) since
                        // this buffer was last drawn.
                        // Of the rectangle, only what changed since this buffer was last drawn is
                        // drawn again (a menu at rest: the moving highlight), unless the layout
                        // or the alpha table changed since.
                        const u32 bi = g_surface.nextBufferIndex() & 1u;
                    #if VI_LOGGING
                        const u64 drawStartNs = armTicksToNs(armGetSystemTick());
                    #endif

                        BoxList changedPx;
                        BlitRect r;
                        const bool tookEarly = earlyTaken;
                        if (late != Late::Off) holdDraw(true);   // (its next frame: once lateWait says so)

                        if (earlyTaken && earlyRot == rotation) {   // in g_pm already (takeEarly)
                            r = prepareBlit(g_surface.frameWidth(), g_surface.frameHeight(), rotation, &changedPx, false);
                            changedPx    = earlyChanged;
                            presentedSeq = earlySeq;   // (a newer frame may be waiting: presented next)
                        } else {
                            r = prepareBlit(g_surface.frameWidth(), g_surface.frameHeight(), rotation, &changedPx);
                        }

                        earlyTaken = false;

                        // (what this buffer lacks of the frames before this one)
                        const BoxList lacks = boxListMinus(bufStale[bi], changedPx);
                        for (u32 k = 0; k < Vi2Surface::kNumBufs; ++k)
                            boxListAdd(bufStale[k], changedPx);

                        const u32 lutGen = s_lutGen.load(std::memory_order_relaxed);

                        // No frame of this size and layout read yet (the first showing, or a new
                        // size or rotation, before Tesla's frame was handed over): presented
                        // transparent, not drawn from g_pm, and tried again on the next pass.
                        const bool havePm = pmHoldsFrame(rotation);
                        pmPending = !havePm;
                        const bool fullClear = !havePm || !bufClean[bi] || !(bufRect[bi] == r) || bufRot[bi] != rotation;
                        const bool fullDraw  = fullClear || bufLayoutGen[bi] != s_layoutGen || bufLutGen[bi] != lutGen;
                        if (fullClear)
                            std::memset(fb, 0, g_surface.bufferBytes());

                        // Each changed rectangle's part of the surface (they may overlap a little
                        // there: drawn twice, the same pixels)
                        BlitRect drawn[2 * kMaxBoxes];
                        u32 nDrawn = 0;
                    #if VI_LOGGING
                        u32 firstScaled = 0;   // drawn[0, firstScaled): copied from the other buffer
                    #endif
                        if (!havePm) {
                            // (transparent: nothing drawn)
                        } else if (fullDraw) {
                            drawBlit(fb, stridePx);
                            drawImagesTo(fb, stridePx, r);
                            drawn[nDrawn++] = r;
                        } else {
                            // The other buffer holds the frame presented just before this one, drawn
                            // the same way: what changed in that frame is copied from it, and only
                            // what changed in this one is scaled. (Otherwise each change was scaled
                            // twice, once into each buffer: an animated wallpaper at 30 fps or less
                            // changes every other frame, and both buffers redrew it every frame.)
                            const u32 ob = bi ^ 1u;
                            const uint32_t* other = g_surface.bufferAt(ob);
                            const bool fromOther = other && bufClean[ob] && bufFrame[ob] + 1u == presentNo &&
                                                   bufRect[ob] == r && bufRot[ob] == rotation &&
                                                   bufLayoutGen[ob] == s_layoutGen && bufLutGen[ob] == lutGen;
                            const BoxList& scale = fromOther ? changedPx : bufStale[bi];
                            if (fromOther) {
                                for (u32 i = 0; i < lacks.n; ++i) {   // (what is drawn below isn't copied first)
                                    BlitRect cr;
                                    u32 a0 = 0, a1 = 0;
                                    if (!changedRect(lacks.b[i], &cr, &a0, &a1)) continue;
                                    copySurfaceRect(fb, other, stridePx, cr);
                                #if VI_LOGGING
                                    statCopiedPx += static_cast<u64>(cr.x1 - cr.x0) * (cr.y1 - cr.y0);
                                #endif
                                    drawn[nDrawn++] = cr;   // (flushed below; not counted as scaled)
                                }
                            }
                        #if VI_LOGGING
                            const u32 nCopied = nDrawn;
                        #endif
                            for (u32 i = 0; i < scale.n; ++i) {
                                u32 a0 = 0, a1 = 0;
                                if (changedRect(scale.b[i], &drawn[nDrawn], &a0, &a1)) {
                                    drawRowsShared(fb, stridePx, drawn[nDrawn], a0, a1);
                                    drawImagesTo(fb, stridePx, drawn[nDrawn]);
                                    ++nDrawn;
                                }
                            }
                        #if VI_LOGGING
                            firstScaled = nCopied;   // (copied rectangles are flushed, not counted as redrawn)
                        #endif
                        }
                    #if VI_LOGGING
                        const u64 drawEndNs = armTicksToNs(armGetSystemTick());
                    #endif
                        noteCells(fb, stridePx, r, drawn, nDrawn, fullDraw, tMs);
                        bufRect[bi]      = r;
                        bufClean[bi]     = havePm;   // (transparent: drawn whole next time)
                        bufRot[bi]       = rotation;
                        bufStale[bi].clear();
                        bufLayoutGen[bi] = s_layoutGen;
                        bufLutGen[bi]    = lutGen;
                        bufFrame[bi]     = presentNo++;

                        for (u32 i = 0; i < nDrawn; ++i) {
                            const BlitRect& dr = drawn[i];
                            if (!fullClear)
                                flushSurfaceRect(fb, stridePx, dr);
                        #if VI_LOGGING
                            if (i >= firstScaled)
                                statDrawnPx += static_cast<u64>(dr.x1 - dr.x0) * (dr.y1 - dr.y0);
                        #endif
                        }
                    #if VI_LOGGING
                        statAreaPx += static_cast<u64>(r.x1 > r.x0 ? r.x1 - r.x0 : 0) * (r.y1 > r.y0 ? r.y1 - r.y0 : 0);
                        if (!loggedPresent)
                            VI_LOG("[vi2] presenting first frame (surface %ux%u)\n",
                                 g_surface.frameWidth(), g_surface.frameHeight());
                        const u64 presentStartNs = armTicksToNs(armGetSystemTick());
                    #endif
                        const Result rc = g_surface.presentFrame(fullClear);
                        if (R_FAILED(rc)) {
                            if (presentFails++ == 0)
                                VI_LOG("[vi2] present failed rc=0x%08x\n", rc);
                        } else {
                            presentFails = 0;
                        }
                        // (a frame taken early was copied out before this pass)
                        hostNs = highAverage(hostNs, armTicksToNs(armGetSystemTick()) - loopStartNs + (tookEarly ? 1'500'000u : 0u));
                        if (late != Late::Off) {
                            late = Late::Shown;
                            latePresented = true;
                        }
                    #if VI_LOGGING
                        if (const u64 made = g_glassMadeNs.load(std::memory_order_relaxed); late != Late::Off && made) {
                            ++statLate;
                            statAgeNs += armTicksToNs(armGetSystemTick()) - made;
                        } else if (late == Late::Off) {
                            ++statOffFrames;
                            if (made) statOffAgeNs += armTicksToNs(armGetSystemTick()) - made;
                        }
                        // Frames shown and the time each took here, every 10 s while shown
                        const u64 doneNs = armTicksToNs(armGetSystemTick());
                        statDrawNs    += doneNs - drawStartNs;
                        statScaleNs   += drawEndNs - drawStartNs;
                        statPresentNs += doneNs - presentStartNs;
                        ++statFrames;
                        if (!statSinceMs) statSinceMs = tMs;
                        if (tMs - statSinceMs >= 10000) {
                            mutexLock(&g_stateLock);
                            const u32 submits = g_submitCount - statSubmitBase;
                            statSubmitBase = g_submitCount;
                            mutexUnlock(&g_stateLock);
                            
                            // presented: what reached the screen; drawn by the overlay: its own frame
                            // rate (lower than presented: the overlay is the slow part; higher: frames
                            // were dropped here)
                            VI_LOG("[vi2] %u frames presented in %llu ms (%.1f/s), %.1f ms each here (scaling %.1f, present %.1f; %.0f%% of the frame redrawn, %.0f%% copied from the other buffer); %u drawn by the overlay; frame %ux%u -> %ux%u\n",
                                 statFrames, static_cast<unsigned long long>(tMs - statSinceMs),
                                 statFrames * 1000.0 / static_cast<double>(tMs - statSinceMs),
                                 statDrawNs / 1e6 / statFrames, statScaleNs / 1e6 / statFrames,
                                 statPresentNs / 1e6 / statFrames,
                                 statAreaPx ? 100.0 * static_cast<double>(statDrawnPx) / static_cast<double>(statAreaPx) : 0.0,
                                 statAreaPx ? 100.0 * static_cast<double>(statCopiedPx) / static_cast<double>(statAreaPx) : 0.0,
                                 submits, g_frameW, g_frameH, r.x1 - r.x0, r.y1 - r.y0);
                            statFrames = 0; statDrawNs = 0; statScaleNs = 0; statPresentNs = 0; statSinceMs = tMs;
                            VI_LOG("[vi2] drawn within the refresh: %u of them, the glass's picture %.1f ms old as presented (drawing takes %.1f + %.1f ms, pictures %.1f ms after a refresh, up to %.1f to wait for one, %u refreshes missed)\n",
                                 statLate, statLate ? statAgeNs / 1e6 / statLate : 0.0,
                                 g_drawNs.load(std::memory_order_relaxed) / 1e6, hostNs / 1e6, latePhaseNs / 1e6, lateSpareNs / 1e6, lateMissed);
                            VI_LOG("[vi2] display %u Hz: buffer free every %.1f ms (%u, %.1f..%.1f); ms <7:%u 7-9.5:%u 9.5-12:%u 12-15.5:%u 15.5-17.5:%u 17.5-19.5:%u 19.5-22:%u 22-26:%u 26-34:%u >=34:%u\n",
                                 g_displayHz.load(std::memory_order_relaxed),
                                 statIvN ? statIvSumUs / 1000.0 / statIvN : 0.0, statIvN,
                                 statIvN ? statIvMinUs / 1000.0 : 0.0, statIvMaxUs / 1000.0,
                                 statIv[0], statIv[1], statIv[2], statIv[3], statIv[4], statIv[5], statIv[6], statIv[7], statIv[8], statIv[9]);
                            VI_LOG("[vi2] late wait: refresh %.1f ms (seen %.1f); %u gaps over 1.5 refreshes (%u of them missed ones); pictures after a free buffer %u within a refresh, %u later; %u waits for one (%u got it), up to %.1f ms\n",
                                 lateRefreshNs / 1e6, g_refreshSeenNs.load(std::memory_order_relaxed) / 1e6,
                                 statLongGaps, statMissed, statPhaseIn, statPhaseOut, statWaits, statWaitGot, lateSpareNs / 1e6);
                            VI_LOG("[vi2] with the late wait off: %u frames, the glass's picture %.1f ms old as presented\n",
                                 statOffFrames, statOffFrames ? statOffAgeNs / 1e6 / statOffFrames : 0.0);
                            statOffAgeNs = 0;
                            for (u32& b : statIv) b = 0;
                            statIvN = 0; statIvSumUs = 0; statIvMinUs = ~0u; statIvMaxUs = 0;
                            statLongGaps = statMissed = statPhaseIn = statPhaseOut = statWaits = statWaitGot = statOffFrames = 0;
                            statLate = 0; statAgeNs = 0;
                            statDrawnPx = 0; statAreaPx = 0; statCopiedPx = 0;
                        }
                        if (!loggedPresent) {
                            loggedPresent = true;
                            VI_LOG("[vi2] first present rc=0x%08x frame=%ux%u at %d,%d, surface %ux%u rot %d\n", rc,
                                 g_frameW, g_frameH, g_layerX, g_layerY,
                                 g_surface.frameWidth(), g_surface.frameHeight(), rotation);
                        }
                    #endif
                    }
                    if (wasDisplaying && !g_surface.isRouteEnabled()) {
                        g_surface.setRouteEnabled(true, preferHome);
                    #if VI_LOGGING
                        if (!loggedRoute) {
                            loggedRoute = true;
                            VI_LOG("[vi2] route enabled=%d\n", g_surface.isRouteEnabled() ? 1 : 0);
                        }
                    #endif
                    }
                } else if (wasDisplaying) {
                    stuckSlots      = 0;   // (counted afresh when shown again)
                    slotWaitSinceMs = 0;
                    // A transparent frame, then the route off: at once for a screenshot, which fails
                    // while it is on.
                    g_surface.clearAndHide(tMs < captureUntilMs);
                    bufClean[0] = bufClean[1] = false;   // (the next showing clears both again)
                #if VI_LOGGING
                    statFrames = 0; statDrawNs = 0; statScaleNs = 0; statPresentNs = 0; statSinceMs = 0;
                    statDrawnPx = 0; statAreaPx = 0; statCopiedPx = 0;
                #endif
                    cellsAllOpen(tMs);
                    wasDisplaying = false;
                    earlyTaken    = false;   // (not presented: the next showing starts from the newest frame)
                }
            }

            if (wasDisplaying && tMs >= nextHzMs && g_surface.isReady()) {
                nextHzMs = tMs + 500;
                g_displayHz.store(g_surface.refreshHz(), std::memory_order_relaxed);
            }

            // While shown, a pass a little sooner than the next 60 Hz refresh, its own work included,
            // then every ms until the buffer on screen is given back: in step with the display (a
            // period of its own drifted against it, and a refresh was missed each time it had
            // gone all the way round: ~55 frames a second).
            // Hidden: 60 Hz, 125 Hz while touched (a swipe from the edge has to be seen as it
            // starts, within its first ~16 px).
            u64 sleepNs = g_input.touch_count ? 8'000'000ULL : 16'000'000ULL;
            if (needDisplay) {
                constexpr u64 kTickNs = 15'600'000ULL;
                const u64 spent = armTicksToNs(armGetSystemTick()) - loopStartNs;
                sleepNs = waitingSlot ? 1'000'000ULL : (spent + 1'000'000ULL < kTickNs ? kTickNs - spent : 1'000'000ULL);
            }
            
            // The sleep, woken by each submit to take the frame early (takeEarly). Its end is
            // fixed before the take, so the take's time comes out of the sleep and the passes
            // keep their 60 Hz period (counted after it, they drifted to ~50 presents a second).
            lateSettle(tMs, needDisplay && wasDisplaying && g_surface.isReady());
            if (late != Late::Off && !waitingSlot) {
                lateWait(tMs);
            } else {
                const u64 until = armTicksToNs(armGetSystemTick()) + sleepNs;
                if (needDisplay) takeEarly();
                for (;;) {
                    const u64 now = armTicksToNs(armGetSystemTick());
                    if (now >= until) break;
                    if (R_FAILED(waitSingle(waiterForUEvent(&g_frameSubmitted), until - now))) break;
                    if (g_hostStop.load(std::memory_order_acquire)) break;
                    if (needDisplay) takeEarly();
                }
            }
        }

        holdDraw(false);
        if (inputBlocked)
            setBackgroundInputBlocked(false);

        // Told to stop with a frame still on screen: an overlay that closes quickly (a Status
        // Monitor mode left by another overlay's combo) gets here before the pass that would have
        // seen it hidden. The same goodbye as there.
        if (wasDisplaying && g_surface.isReady())
            g_surface.clearAndHide();
    }

    // Screen2 would not let go of the overlay's surface once (Vi2Surface::leftBehind): remembered
    // on the card, with when the console started, so the later overlays stay on screen1 (their
    // glass is then worked out from around them) until it restarts. That frees screen2, and the
    // file goes.
    constexpr const char* kNoScreen2Path = "sdmc:/config/ultrahand/cache/screen2_unused";

    // When the console started, in seconds (0: the clock can't be read). A clock set anew, or a
    // tick that stood still in sleep, looks like a restart: screen2 is only tried again.
    s64 consoleStartSec() {
        const time_t t = time(nullptr);
        if (t <= 0) return 0;
        return static_cast<s64>(t) - static_cast<s64>(armTicksToNs(armGetSystemTick()) / 1000000000ULL);
    }

    bool screen2Refused() {
        FILE* const f = std::fopen(kNoScreen2Path, "rb");
        if (!f) return false;
        s64 was = 0;
        const bool read = std::fread(&was, sizeof(was), 1, f) == 1;
        std::fclose(f);
        constexpr s64 kSameStartSec = 20;   // (the clock corrected a little meanwhile)
        const s64 start = consoleStartSec();
        if (read && was && start && std::llabs(start - was) <= kSameStartSec) return true;
        std::remove(kNoScreen2Path);
        VI_LOG_LINE("[vi2] the console was restarted: screen2 is used again\n");
        return false;
    }

    // The old surface holds part of this process' memory: the loader is asked for a fresh one.
    void noteLeftBehind() {
        s_outsideFailed = true;
        if (FILE* const f = std::fopen(kNoScreen2Path, "wb")) {
            const s64 start = consoleStartSec();
            std::fwrite(&start, sizeof(start), 1, f);
            std::fclose(f);
        }
        if (FILE* const f = std::fopen(ult::OVL_RELOAD_FLAG_PATH.c_str(), "wb")) {
            std::fputc(1, f);
            std::fclose(f);
        }
        VI_LOG_LINE("[vi2] screen2 kept the surface: screen1 until the console restarts, and a fresh process next\n");
    }

    void hostStart() {
        s_outsideFailed = screen2Refused();
        cellsAllOpen(armTicksToNs(armGetSystemTick()) / 1000000ULL);
        readSettings();
        g_surface.setOutsideCaptures(!s_outsideFailed);
        VI_LOG("[vi2] ounce_alpha_gamma = %.2f, ounce_chat_hold_ms = %u\n",
             static_cast<double>(g_alphaGamma), g_chatHoldMs.load());

        // Block-linear: the strips it is drawn through
        for (u32 i = 0; i < 2; ++i)
            if (!s_blStrip[i]) s_blStrip[i] = static_cast<u32*>(std::aligned_alloc(64, kBlStripW * kBlRows * sizeof(u32)));
        if (s_blStrip[0] && s_blStrip[1]) {
            g_surface.setBlockLinear(true);
        } else {
            blFree();
            blockLinearOff("no memory");
        }

        // 1080p surface when the heap has room for it and still leaves Ultrahand its share
        // (the loader gives 48 MiB when the system allows it), else 720p.
        {
            constexpr u64 kKeepForUltrahand = 10ull * 1024 * 1024;
            const u64 heap = envHasHeapOverride() ? envGetHeapOverrideSize() : 0;
            const u64 hiBytes = Vi2Surface::bufferBytesFor(1920, 1080, g_surface.blockLinear());
            const bool hiRes = heap >= hiBytes + kKeepForUltrahand;
            g_hiRes = hiRes;
            if (hiRes) {
                g_surface.setResolution(1920, 1080);
                
                // The docked size set aside in every mode, as on Switch 1 where handheld and
                // docked leave an overlay the same memory: predictable, and docking or undocking
                // only makes the image again in place, never falling back to 720p.
                g_surface.setReserve(hiBytes);
            }
            VI_LOG("[vi2] heap %llu KiB, 1080p buffers %llu KiB: %s\n",
                 static_cast<unsigned long long>(heap / 1024), static_cast<unsigned long long>(hiBytes / 1024),
                 hiRes ? "1080p" : "720p");
            
            // Pitch-linear only (block-linear, the display turns the image itself, all 1920x1080):
            // handheld, the plane is scanned out on the portrait panel's own axes: a 1920x1080
            // image goes to its 1080 x 1920, the overlay's height drawn 2.7x over in 1920 columns
            // that the panel then takes 1080 of. A 1080x1080 image gives that axis the panel's
            // own 1080 (1.5 per overlay pixel, as docked) and leaves the other as it is: the
            // same look (better, tried on the console) for 44% less to draw (in the memory set
            // aside for 1920x1080 all the same). Docked (the TV's own landscape 1920x1080, nothing
            // turned) at the start: 1920x1080.
            // (Docking or undocking later makes the image again: the host thread's mode check.)
            if (hiRes && !g_surface.blockLinear() && detectHandheld() == 1) {
                u32 w = 0, h = 0;
                imageSizeFor(90, &w, &h);
                g_surface.setResolution(w, h);
                VI_LOG("[vi2] handheld: %ux%u image\n", w, h);
            }
        }
        ueventCreate(&g_frameTaken, true);
        ueventCreate(&g_frameSubmitted, true);
        ueventCreate(&g_pictureNew, true);
        ueventCreate(&g_pictureUi, true);
        g_hidOk = initOverlayHid();
        loadCarry();
        if (g_carryValid) readCarry();   // (HID's samples don't wait for the surface)
        if (R_SUCCEEDED(hidsysInitialize())) {
            g_hidsysOk = true;
            (void)hidsysActivateHomeButton();
            g_homeEventOk = R_SUCCEEDED(hidsysAcquireHomeButtonEventHandle(&g_homeEvent, true));
            (void)hidsysActivateSleepButton();
            g_powerEventOk = R_SUCCEEDED(hidsysAcquireSleepButtonEventHandle(&g_powerEvent, false));
            if (g_powerEventOk)
                eventClear(&g_powerEvent);   // (a press from before the overlay started)
            if (g_chatHoldMs)
                setupChatButton();
            VI_LOG("[vi2] HOME event %d, power event %d, C hold %u ms\n", g_homeEventOk ? 1 : 0,
                 g_powerEventOk ? 1 : 0, g_chatHoldMs.load());
        }

        // Before Ultrahand starts, so its allocations cannot fragment the heap
        // ahead of the framebuffers. The host thread retries on failure (at 720p).
        Result surfaceRc = g_surface.initialize(VI_SURFACE_LOG, nullptr);
        if (R_FAILED(surfaceRc) && g_surface.blockLinear()) {
            blockLinearOff("not made");
            u32 w = 0, h = 0;
            imageSizeFor(rotationFor(detectHandheld()), &w, &h);
            g_surface.setResolution(w, h);
            surfaceRc = g_surface.initialize(VI_SURFACE_LOG, nullptr);
        }
        if (R_FAILED(surfaceRc)) {
            g_surface.setResolution(Vi2Surface::kWidth, Vi2Surface::kHeight);
            g_surface.setReserve(0);
            g_hiRes = false;
            VI_LOG_LINE("[vi2] falling back to 720p buffers\n");
            (void)g_surface.initialize(VI_SURFACE_LOG, nullptr);
        }

        g_hostStop.store(false, std::memory_order_release);

        // Off the core Tesla (the overlay) draws on when the process has the system's other core,
        // so the two need not take turns (migration's policy: none, the same one).
        s32 hostCore = -2;
        Result rc = createOnSystemCore(&g_hostThread, hostThreadEntry, 0x4000, 0x2C, &hostCore,
                                       static_cast<s32>(svcGetCurrentProcessorNumber()));
        if (R_SUCCEEDED(rc)) {
            VI_LOG("[vi2] host thread on core %d\n", hostCore);
            rowWorkerStart(hostCore);   // (before the host thread runs: it reads s_rowUp)
        }
        if (R_SUCCEEDED(rc)) {
            rc = threadStart(&g_hostThread);
            if (R_SUCCEEDED(rc))
                g_hostRunning = true;
            else {
                threadClose(&g_hostThread);
                rowWorkerStop();
            }
        }
    #if VI_LOGGING
        if (R_FAILED(rc))
            VI_LOG("[vi2] host thread failed rc=0x%08x\n", rc);
    #endif
    }

    // Safe to call twice. Nothing may stay behind: nx-ovlloader keeps this process
    // and hands the same heap to the next overlay.
    void hostStop() {
        bool ended = false;
        if (g_hostRunning) {
            VI_LOG("[vi2] closing at %llu ms\n", static_cast<unsigned long long>(armTicksToNs(armGetSystemTick()) / 1000000ull));
            g_hostStop.store(true, std::memory_order_release);
            ueventSignal(&g_frameSubmitted);   // (it may be asleep)
            threadWaitForExit(&g_hostThread);
            threadClose(&g_hostThread);
            rowWorkerStop();
            g_hostRunning = false;
            if (g_frontSaved.pid != g_frontPid || g_frontSaved.sec != g_frontSec || g_frontSaved.front != g_front)
                saveFront();   // for the next overlay process (this one ends with the close)
            ended = true;
        }
        // The buffers go back to the heap below, and the heap to the next overlay: not while the
        // display can still read them (a white frame, now and then, between two overlays)
        g_surface.waitRouteOff();
        g_surface.shutdown();
        if (g_surface.leftBehind())
            noteLeftBehind();
        g_surface.releaseMemory();
        if (ended) {
            if (std::exchange(g_togglePending, false) || g_carryPress.exchange(false)) g_carry.pressed = 1;
            readCarry();                 // (and what was pressed since the host thread's last look)
            if (g_hidOk && g_chatHoldMs) {
                const u64 nowMs = armTicksToNs(armGetSystemTick()) / 1000000ull;
                const int n = chatSlotsDown();
                const bool fresh = n > 0 && !g_chat.down;
                if (g_chat.look(n, nowMs, g_chatHoldMs, false)) g_carry.pressed = 1;   // (held long enough by now)
                if (fresh) g_chat.downMs = nowMs - static_cast<u64>(n) * kChatSlotMs;
            }
            saveCarry();
            VI_LOG("[vi2] closed at %llu ms\n", static_cast<unsigned long long>(armTicksToNs(armGetSystemTick()) / 1000000ull));
        }
        blFree();
        if (g_homeEventOk) {
            eventClose(&g_homeEvent);
            g_homeEventOk = false;
        }
        if (g_powerEventOk) {
            eventClose(&g_powerEvent);
            g_powerEventOk = false;
        }
        sleepStateClose();
        if (g_hidsysOk) {
            hidsysExit();
            g_hidsysOk = false;
        }
        if (g_hidOk) {
            hidExit();
            g_hidOk = false;
        }
    }

} // namespace

//-----------------------------------------------------------------------------
// Backend interface used by tesla.hpp / tesla.cpp
//-----------------------------------------------------------------------------

// Px: u16 (RGBA4444) or u32 (RGBA8888)
template<typename Px>
static void submitFrame(const Px* swizzled, uint16_t width, uint16_t height) {
    if (!swizzled || width == 0 || height == 0)
        return;

    const u32 w = width  > kFbMaxW ? kFbMaxW : width;
    const u32 h = height > kFbMaxH ? kFbMaxH : height;

    // Tesla draws in 16Bx2 block-linear order (Renderer::getPixelOffset).
    const u32 owv = ((static_cast<u32>(width) / 2u) >> 4u) << 3u;

    mutexLock(&g_stateLock);

    // Every pixel counts as changed when the frame size changes (or is new)
    bool whole = (w != g_frameW || h != g_frameH || (sizeof(Px) == 4) != (g_src8 != nullptr));
    const u32 gw = (w + 7u) / 8u;   // 8-pixel runs per row
    if (static_cast<size_t>(gw) * h > g_runHashCap) {   // a larger frame than before
        whole = true;
        std::free(g_runHash);
        g_runHashCap = 0;
        g_runHash = static_cast<u32*>(std::malloc(static_cast<size_t>(gw) * h * sizeof(u32)));
        if (!g_runHash) {
            g_frameW = g_frameH = 0;
            g_frameHeld = false;
            mutexUnlock(&g_stateLock);
            VI_LOG("[vi2] no memory for a %ux%u frame\n", w, h);
            return;
        }
        g_runHashCap = static_cast<size_t>(gw) * h;
    }

    // Compared with the last frame run by run through a 32-bit hash of each run's 8 pixels
    // (the frame itself is read later, by the host thread): the runs that changed are all the
    // host thread draws again. Changed rows close together make a band, and each band a
    // rectangle. (A changed run with the same hash, 1 in 2^32, would wait for its next change.)
    // (see runHash)
    // The wallpaper or glass under it is new everywhere: all of it is drawn again, whatever changed
    // in it, and the host thread notes the hashes as it reads the frame. (Until it has, the next
    // frame counts as changed too.)
    {
        const FrameWall& nw = g_wallBuild;
        const bool part = g_wall.px && nw.changedFrom && nw.changedFrom == g_wall.key && nw.sameButKey(g_wall) &&
                          nw.chgY0 < nw.chgY1 && nw.chgX0 < nw.chgX1 && nw.h;
        const bool windows = (!nw.px || nw.winW) && (!g_wall.px || g_wall.winW);
        if (g_hashOwed || (!(nw == g_wall) && !part && !windows)) whole = true;
    }
    g_hashOwed = whole;

    // Where it can differ from the last one (see uhBackendFrameContent)
    Box scan{ 0, w, 0, h };
    if (std::exchange(g_contentSet, false)) {
        Box next = g_contentNext;
        next.x1 = std::min(next.x1, w);
        next.y1 = std::min(next.y1, h);
        if (next.empty()) {
            scan = next;                                     // (nowhere)
        } else {
            scan = Box{ std::min(next.x0, g_contentLast.x0), std::max(next.x1, std::min(g_contentLast.x1, w)),
                        std::min(next.y0, g_contentLast.y0), std::max(next.y1, std::min(g_contentLast.y1, h)) };
            g_contentLast = next;
        }
    } else {
        g_contentLast = scan;
    }
    const u32 scanG0 = scan.x0 / 8u, scanG1 = (scan.x1 + 7u) / 8u;

    // A row's changed runs make spans, split where kSpanGapRuns or more unchanged runs lie
    // between them. A span carries on an open band (a rectangle growing down) that it overlaps
    // and is about as wide as (neither more than twice the other); else it opens one. So a
    // table's moving border gives a top bar, two side strips and a bottom bar rather than one
    // rectangle around the table, and a menu's highlight and its scroll bar stay apart.
    // A band is closed after kBoxGap rows with no span for it. Where a border's pixels change
    // only here and there (a slowly turning gradient, dithered), the bits of one side come
    // together again in boxListAdd, which merges any two whose union costs little.
    constexpr u32 kSpanGapRuns = 4;      // 32 pixels
    constexpr u32 kMaxSpans    = 16;     // a row's spans (past it, the last one takes the rest)
    constexpr u32 kMaxOpen     = 12;     // open bands (past it, the one left longest is closed)
    BoxList changed;
    Box open[kMaxOpen];
    u32 nOpen = 0;
    const auto closeBand = [&](u32 i) {
        boxListAdd(changed, open[i]);
        open[i] = open[--nOpen];
    };
    for (u32 y = scan.y0; !whole && y < scan.y1; ++y) {
        u32* const hrow = g_runHash + static_cast<size_t>(y) * gw;
        const u32 yHi = ((((y & 127u) >> 4u) + ((y >> 7u) * owv)) << 9u) +
                        ((y & 8u) << 5u) + ((y & 6u) << 4u) + ((y & 1u) << 3u);
        u32 sx0[kMaxSpans], sx1[kMaxSpans];
        u32 ns = 0;
        for (u32 g = scanG0; g < scanG1; ++g) {
            const u32 x = g * 8u;
            const u32 hv = runHash(swizzled, yHi, g, w);
            if (hrow[g] != hv) {
                hrow[g] = hv;
                const u32 xe = std::min(x + 8u, w);
                if (ns && (x < sx1[ns - 1] + kSpanGapRuns * 8u || ns == kMaxSpans))
                    sx1[ns - 1] = xe;                        // (the span goes on)
                else {
                    sx0[ns] = x;
                    sx1[ns] = xe;
                    ++ns;
                }
            }
        }

        for (u32 k = 0; k < ns; ++k) {
            const u32 x0 = sx0[k], x1 = sx1[k], sw = x1 - x0;
            u32 j = 0;
            for (; j < nOpen; ++j) {
                const Box& b = open[j];
                const u32 bw = b.x1 - b.x0;
                if (b.x0 <= x1 + kBoxGap && x0 <= b.x1 + kBoxGap && sw <= 2u * bw && bw <= 2u * sw)
                    break;
            }
            if (j < nOpen) {
                Box& b = open[j];
                if (x0 < b.x0) b.x0 = x0;
                if (x1 > b.x1) b.x1 = x1;
                b.y1 = y + 1u;
            } else {
                if (nOpen == kMaxOpen) {                     // the one left longest
                    u32 old = 0;
                    for (u32 i = 1; i < nOpen; ++i)
                        if (open[i].y1 < open[old].y1) old = i;
                    closeBand(old);
                }
                open[nOpen++] = Box{ x0, x1, y, y + 1u };
            }
        }
        for (u32 i = 0; i < nOpen; )                         // bands left behind: done
            if (y + 1u - open[i].y1 > kBoxGap) closeBand(i);
            else ++i;
    }
    while (nOpen) closeBand(nOpen - 1);

    // The host thread reads this frame from Tesla's buffer (see g_frameHeld)
    if constexpr (sizeof(Px) == 4) { g_src8 = swizzled; g_src = nullptr; }
    else                           { g_src = swizzled; g_src8 = nullptr; }
    g_srcOwv    = owv;
    g_frameHeld = true;

    // The full-colour images: this frame's become the current ones. Where they differ from
    // the last frame's (another image, or moved) their pixels are copied out again, even if
    // the frame's RGBA4444 pixels there did not change.
    {
        const auto sameImage = [](const FrameImage& a, const FrameImage& b) {
            return a.key == b.key && a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
        };
        const auto rectOf = [w, h](const FrameImage& im) {
            const s32 x0 = std::max<s32>(im.x, 0), y0 = std::max<s32>(im.y, 0);
            const s32 x1 = std::min<s32>(im.x + static_cast<s32>(im.w), static_cast<s32>(w));
            const s32 y1 = std::min<s32>(im.y + static_cast<s32>(im.h), static_cast<s32>(h));
            return (x0 < x1 && y0 < y1) ? Box{ static_cast<u32>(x0), static_cast<u32>(x1),
                                               static_cast<u32>(y0), static_cast<u32>(y1) }
                                        : Box{ 1, 0, 1, 0 };
        };

        for (u32 i = 0; i < kMaxFrameImages; ++i) {
            const bool inNew = i < g_imgBuildN, inOld = i < g_imgN;
            if (inNew && inOld && sameImage(g_imgBuild[i], g_img[i])) continue;
            if (inNew) boxListAdd(changed, rectOf(g_imgBuild[i]));
            if (inOld) boxListAdd(changed, rectOf(g_img[i]));
        }

        for (u32 i = 0; i < kMaxFrameImages; ++i)
            std::swap(g_img[i], g_imgBuild[i]);

        g_imgN = g_imgBuildN;
        g_imgBuildN = 0;

        for (ImgEntry& e : g_ent)   // icons no frame shows any more: their memory back
            if (e.key && !e.kept && !listed(e.key)) dropEntry(e);
        
        // The outlines likewise: where they changed, drawn again
        const auto olRect = [w, h](const FrameOutline& o) {
            const s32 x0 = std::max<s32>(static_cast<s32>(__builtin_floorf(o.x)) - 2, 0);
            const s32 y0 = std::max<s32>(static_cast<s32>(__builtin_floorf(o.y)) - 2, 0);
            const s32 x1 = std::min<s32>(static_cast<s32>(__builtin_ceilf(o.x + o.w)) + 2, static_cast<s32>(w));
            const s32 y1 = std::min<s32>(static_cast<s32>(__builtin_ceilf(o.y + o.h)) + 2, static_cast<s32>(h));
            return (x0 < x1 && y0 < y1) ? Box{ static_cast<u32>(x0), static_cast<u32>(x1),
                                               static_cast<u32>(y0), static_cast<u32>(y1) }
                                        : Box{ 1, 0, 1, 0 };
        };

        for (u32 i = 0; i < kMaxOutlines; ++i) {
            const bool inNew = i < g_olBuildN, inOld = i < g_olN;
            if (inNew && inOld && g_olBuild[i] == g_ol[i]) continue;
            if (inNew) boxListAdd(changed, olRect(g_olBuild[i]));
            if (inOld) boxListAdd(changed, olRect(g_ol[i]));
        }

        for (u32 i = 0; i < kMaxOutlines; ++i)
            std::swap(g_ol[i], g_olBuild[i]);

        g_olN = g_olBuildN;
        g_olBuildN = 0;
    }

    // The wallpaper under the frame (full colour): another one, or another picture, fade or
    // alpha, is under every pixel. An animated wallpaper's next frame (the picture last shown
    // with some of its rows changed): only the frame rows that show those.
    if (!(g_wallBuild == g_wall)) {
        const FrameWall& nw = g_wallBuild;
        // (its window's size and place: the whole frame, or a part of it)
        const s32 winX = nw.winW ? static_cast<s32>(nw.winX) : 0, winY = nw.winW ? static_cast<s32>(nw.winY) : 0;
        const s32 winW = static_cast<s32>(nw.winW ? nw.winW : w), winH = static_cast<s32>(nw.winW ? nw.winH : h);
        const auto addWindow = [&](const FrameWall& o) {   // where o shows
            const u32 x1 = std::min(o.winX + o.winW, w), y1 = std::min(o.winY + o.winH, h);
            if (o.px && o.winX < x1 && o.winY < y1) boxListAdd(changed, Box{ o.winX, x1, o.winY, y1 });
        };
        if (!whole && g_wall.px && nw.changedFrom && nw.changedFrom == g_wall.key && nw.sameButKey(g_wall) &&
            nw.chgY0 < nw.chgY1 && nw.chgX0 < nw.chgX1 && nw.h) {
            
            // Picture rows -> its rows at the frame's size (1.5x: blended with the next one,
            // so a row either side) -> frame rows (less the row offset; clamped rows repeat the
            // first / last: to the frame's edge there). Columns likewise (no offset; past the
            // picture's last column the frame repeats it).
            const bool up = static_cast<s32>(nw.h) != winH;
            const s32 fh = static_cast<s32>(up ? nw.h * 3u / 2u : nw.h);
            const s32 fw = static_cast<s32>(up ? nw.w * 3u / 2u : nw.w);
            const auto scaled = [up](u32 a, u32 b, s32& o0, s32& o1) {
                o0 = up ? static_cast<s32>(a * 3u / 2u) - 2 : static_cast<s32>(a);
                o1 = up ? static_cast<s32>((b * 3u + 1u) / 2u) + 2 : static_cast<s32>(b);
            };
            s32 r0, r1, c0, c1;
            scaled(nw.chgY0, nw.chgY1, r0, r1);
            scaled(nw.chgX0, nw.chgX1, c0, c1);
            s32 y0 = r0 <= 0  ? 0 : r0 - nw.rowOff;
            s32 y1 = r1 >= fh ? winH : r1 - nw.rowOff;
            if (y0 < 0) y0 = 0;
            if (y1 > winH) y1 = winH;
            s32 x0 = c0 <= 0  ? 0 : c0;
            s32 x1 = c1 >= fw ? winW : c1;
            if (x1 > winW) x1 = winW;
            x0 += winX; y0 += winY;
            x1 = std::min(x1 + winX, static_cast<s32>(w));
            y1 = std::min(y1 + winY, static_cast<s32>(h));
            if (y0 < y1 && x0 < x1)
                boxListAdd(changed, Box{ static_cast<u32>(x0), static_cast<u32>(x1), static_cast<u32>(y0), static_cast<u32>(y1) });
        } else if ((!nw.px || nw.winW) && (!g_wall.px || g_wall.winW)) {
            addWindow(g_wall);   // in a window: only there, where it was and where it is
            addWindow(nw);
        } else {
            whole = true;
        }
    }
    g_wall = g_wallBuild;
    g_wallBuild = FrameWall{};

    if (whole) {
        changed.clear();
        boxListAdd(changed, Box{ 0, w, 0, h });
    }

    g_frameW = w;
    g_frameH = h;
    bool news = changed.n != 0;
    boxListAdd(g_dirty, changed);
    if (g_layerPending) {
        applyLayerPlace();   // the position this frame was drawn for
        news = true;
    }

    if (g_promptOnSubmit) {
        g_promptOnSubmit = false;
        g_promptUntilMs = armTicksToNs(armGetSystemTick()) / 1000000ULL + kPromptShowMs;
    }

    if (news)
        ++g_frameSeq;   // (an unchanged frame is only taken: see the host loop)

    g_submitUnseen = true;
    g_wallLost = false;
#if VI_LOGGING
    ++g_submitCount;
#endif
    if (g_drawFromNs) {
        const u64 nowNs = armTicksToNs(armGetSystemTick());
        const u64 d = nowNs - g_drawFromNs;
        const u64 drawn = nowNs - std::max(g_drawFromNs, g_startNs);
        if (d < 50'000'000ULL) g_drawNs.store(highAverage(g_drawNs.load(std::memory_order_relaxed), drawn), std::memory_order_relaxed);
        g_drawFromNs = 0;
    }
    mutexUnlock(&g_stateLock);
    ueventSignal(&g_frameSubmitted);
}

extern "C" {

void uhBackendSubmitFrame(const uint16_t* rgba4444, uint16_t width, uint16_t height) {
    submitFrame(rgba4444, width, height);
}

void uhBackendSubmitFrame8888(const uint32_t* rgba8888, uint16_t width, uint16_t height) {
    submitFrame(rgba8888, width, height);
}

// (under g_stateLock) This frame shows image key at x, y
static void listFrameImage(s32 x, s32 y, const ImgEntry& e) {
    if (g_imgBuildN >= kMaxFrameImages) return;
    FrameImage& im = g_imgBuild[g_imgBuildN++];
    im.x = x; im.y = y; im.w = e.w; im.h = e.h; im.key = e.key;
}

void uhBackendFrameImage(int16_t x, int16_t y, uint16_t w, uint16_t h, const uint8_t* rgba8888,
                         const uint8_t* hires, uint16_t hiresSide, uint32_t key) {
    if (!rgba8888 || !w || !h || w > kMaxImageSide || h > kMaxImageSide || !key || (key & kKeptKeyBit))
        return;
    if (!hires || hiresSide > kMaxIconHiSide)
        hiresSide = 0;
    const size_t n = static_cast<size_t>(w) * h, hn = static_cast<size_t>(hiresSide) * hiresSide;
    mutexLock(&g_stateLock);
    ImgEntry* e = findEntry(key);
    if (!e && (e = newEntry())) {   // the pixels once per icon
        const bool ok = reserveBuf(e->px, e->pxCap, n) && (!hn || reserveBuf(e->hi, e->hiCap, hn));
        if (ok) {
            std::memcpy(e->px, rgba8888, n * sizeof(u32));   // (R, G, B, A bytes: R low)
            if (hn) std::memcpy(e->hi, hires, hn * sizeof(u32));
            e->key = key; e->kept = false; e->w = w; e->h = h; e->hiN = hiresSide;
        } else {
            dropEntry(*e);
            e = nullptr;
        }
    }
    if (e && e->w == w && e->h == h)
        listFrameImage(x, y, *e);
    mutexUnlock(&g_stateLock);
}

uint32_t uhBackendImageCreate(uint16_t w, uint16_t h, uint16_t hiresSide, uint16_t** ref4444, uint8_t** hires8888) {
    if (ref4444) *ref4444 = nullptr;
    if (hires8888) *hires8888 = nullptr;
    if (!ref4444 || !hires8888 || !w || !h || w > kMaxImageSide || h > kMaxImageSide ||
        !hiresSide || hiresSide > kMaxHiSide)
        return 0;
    mutexLock(&g_stateLock);
    u32 key = 0;
    if (ImgEntry* e = newEntry()) {
        e->ref = static_cast<u16*>(std::malloc(static_cast<size_t>(w) * h * sizeof(u16)));
        e->hi  = static_cast<u32*>(std::malloc(static_cast<size_t>(hiresSide) * hiresSide * sizeof(u32)));
        if (e->ref && e->hi) {
            e->refCap = static_cast<size_t>(w) * h;
            e->hiCap  = static_cast<size_t>(hiresSide) * hiresSide;
            e->w = w; e->h = h; e->hiN = hiresSide; e->kept = true;
            g_keptSeq = (g_keptSeq + 1u) & ~kKeptKeyBit;
            if (!g_keptSeq) g_keptSeq = 1;
            e->key = key = kKeptKeyBit | g_keptSeq;
            *ref4444   = e->ref;
            *hires8888 = reinterpret_cast<uint8_t*>(e->hi);
        } else {
            dropEntry(*e);
        }
    }
    mutexUnlock(&g_stateLock);
    return key;
}

void uhBackendFrameOutline(float x, float y, float w, float h, float radius, float width, uint32_t rgba8888) {
    mutexLock(&g_stateLock);
    if (g_olBuildN < kMaxOutlines)
        g_olBuild[g_olBuildN++] = FrameOutline{ x, y, w, h, radius, width, rgba8888 };
    mutexUnlock(&g_stateLock);
}

void uhBackendImageRelease(uint32_t key) {
    if (!(key & kKeptKeyBit)) return;
    mutexLock(&g_stateLock);
    if (ImgEntry* e = findEntry(key))
        dropEntry(*e);
    mutexUnlock(&g_stateLock);
}

void uhBackendFrameImageRef(int16_t x, int16_t y, uint32_t key) {
    mutexLock(&g_stateLock);
    if (const ImgEntry* e = findEntry(key); e && e->kept)
        listFrameImage(x, y, *e);
    mutexUnlock(&g_stateLock);
}

void uhBackendFrameWallpaper(const uint8_t* rgb, uint16_t w, uint16_t h, uint8_t op8, uint8_t bgA8, uint64_t key,
                             const UltrahandBackendWallRegion* region) {
    FrameWall fw{};
    if (rgb && w && h) {
        fw.px = rgb; fw.w = w; fw.h = h; fw.op8 = op8; fw.bgA8 = bgA8; fw.key = key;
        if (region) {
            fw.planar = region->planar != 0;
            fw.clipY0 = region->clip_y0;
            fw.clipY1 = region->clip_y1;
            fw.rowOff = region->row_off;
            fw.cutTop = region->cut_top_n ? region->cut_top : nullptr;
            fw.cutBot = region->cut_bot_n ? region->cut_bot : nullptr;
            fw.cutTopN = fw.cutTop ? region->cut_top_n : 0u;
            fw.cutBotN = fw.cutBot ? region->cut_bot_n : 0u;
            fw.changedFrom = region->changed_from;
            fw.chgX0 = region->changed_x0;
            fw.chgX1 = region->changed_x1;
            fw.chgY0 = region->changed_y0;
            fw.chgY1 = region->changed_y1;
        }
    }
#if VI_LOGGING
    if (fw.key >> 63) g_glassMadeNs.store(g_pictureNs.load(std::memory_order_relaxed), std::memory_order_relaxed);
#endif
    mutexLock(&g_stateLock);
    g_wallBuild = fw;
    mutexUnlock(&g_stateLock);
}

void uhBackendFrameWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    mutexLock(&g_stateLock);
    if (g_wallBuild.px && g_wallBuild.winW) {   // (in a window of its own already, a glass panel: that window's place)
        g_wallBuild.winX += x; g_wallBuild.winY += y;
    } else if (g_wallBuild.px) {
        g_wallBuild.winX = x; g_wallBuild.winY = y;
        g_wallBuild.winW = w; g_wallBuild.winH = h;
    }
    mutexUnlock(&g_stateLock);
}

void uhBackendFrameContent(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    mutexLock(&g_stateLock);
    g_contentNext = Box{ x0, x1, y0, y1 };
    g_contentSet = true;
    mutexUnlock(&g_stateLock);
}

void uhBackendCoveredCells(uint8_t* covered, uint32_t* sinceMs) {
    mutexLock(&s_cellLock);
    s_cellAskedMs = armTicksToNs(armGetSystemTick()) / 1000000ULL;
    std::memcpy(covered, s_cellOver, sizeof(s_cellOver));
    std::memcpy(sinceMs, s_cellSince, sizeof(s_cellSince));
    mutexUnlock(&s_cellLock);
}

void uhBackendInScreenshots(bool on) { g_inShots.store(on, std::memory_order_release); }

bool uhBackendOutsideCaptures(void) { return g_isOutside.load(std::memory_order_acquire); }

bool uhBackendOutsideKnown(void) { return g_outsideKnown.load(std::memory_order_acquire); }

uint32_t uhBackendDisplayHz(void) { return g_displayHz.load(std::memory_order_relaxed); }

bool uhBackendOwnCells(bool on, uint8_t* luma) {
    mutexLock(&s_cellLock);
    const bool have = s_lumaOn && !s_lumaAll;
    if (on && !s_lumaOn) s_lumaAll = true;
    s_lumaOn = on;
    if (have && luma) std::memcpy(luma, s_cellLuma, sizeof(s_cellLuma));
    mutexUnlock(&s_cellLock);
    return have && luma;
}

void uhBackendWallpaperGone(void) {
    bool taken = false;
    mutexLock(&g_stateLock);   // (waits for a copy in progress: none reads it after this)
    if (g_wall.px || g_wallBuild.px) {
        g_wall = FrameWall{};
        g_wallBuild = FrameWall{};
        s_wUpFor = FrameWall{};   // (host thread's: only read under this lock)
        if (g_frameW && g_frameH) {
            boxListAdd(g_dirty, Box{ 0, g_frameW, 0, g_frameH });   // (all of the next frame is drawn)
            g_wallLost = true;
            ++g_wallLostGen;
            g_frameHeld = g_submitUnseen = false;   // (a frame drawn over it: not shown any more)
            taken = true;
        }
    }
    mutexUnlock(&g_stateLock);
    if (taken) ueventSignal(&g_frameTaken);
}

void uhBackendOverlayStays(void) {
    mutexLock(&g_stateLock);
    g_overlayStays = true;
    mutexUnlock(&g_stateLock);
}

void uhBackendWaitFrameTaken(uint64_t timeout_ns) {
    // Until the host thread has read the frame (g_frameHeld cleared), or the time is up: then
    // the frame is taken back, so Tesla can draw into its buffer again (see g_frameHeld).
    // Live glass: and until its next frame is due (g_drawHeld).
    const u64 start = armTicksToNs(armGetSystemTick());
    for (;;) {
        mutexLock(&g_stateLock);
        const bool held = g_frameHeld || g_drawHeld;
        if (!held) g_drawFromNs = armTicksToNs(armGetSystemTick());
        mutexUnlock(&g_stateLock);
        if (!held) return;
        const u64 now = armTicksToNs(armGetSystemTick());
        if (now - start >= timeout_ns) break;
        (void)waitSingle(waiterForUEvent(&g_frameTaken), timeout_ns - (now - start));
    }
    uhBackendReclaimFrame();
}

void uhBackendReclaimFrame(void) {
    mutexLock(&g_stateLock);   // (waits for a copy in progress)
    g_frameHeld = false;
    g_drawHeld  = false;
    mutexUnlock(&g_stateLock);
}

void uhBackendFrameStarted(void) {
    const u64 now = armTicksToNs(armGetSystemTick());
    mutexLock(&g_stateLock);
    g_startNs = now;
    mutexUnlock(&g_stateLock);
}

void uhBackendRefreshSeen(uint32_t ns) {
    g_refreshSeenNs.store(ns, std::memory_order_relaxed);
}

void uhBackendPaceSteady(bool steady) {
    g_paceSteady.store(steady, std::memory_order_relaxed);
    VI_LOG("[vi2] the game's pace: %s\n", steady ? "steady" : "uneven");
}

void uhBackendGlassPicture(void) {
    g_pictureCount.fetch_add(1, std::memory_order_relaxed);
    g_pictureNs.store(armTicksToNs(armGetSystemTick()), std::memory_order_release);
    ueventSignal(&g_pictureNew);
    ueventSignal(&g_pictureUi);
}

bool uhBackendWaitGlassPicture(uint64_t timeout_ns) {
    return R_SUCCEEDED(waitSingle(waiterForUEvent(&g_pictureUi), timeout_ns));
}

void uhBackendSetBackgroundAlpha(uint8_t alpha4) {
    if (alpha4 > 15) alpha4 = 15;
    if (s_bgAlpha4.exchange(alpha4, std::memory_order_relaxed) != alpha4 && s_lutReady) {
        buildAlphaLut(alpha4);
        mutexLock(&g_stateLock);
        ++g_frameSeq;   // drawn again with it, changed pixels or not
        mutexUnlock(&g_stateLock);
    }
}

void uhBackendSetPromptVisible(bool visible) {
    // Told just before the frame that has it is handed over. Nothing on screen yet: shown from that
    // frame on, as the last one read can be the overlay as it closed (seen again for a moment).
    const u64 nowMs = armTicksToNs(armGetSystemTick()) / 1000000ULL;
    mutexLock(&g_stateLock);
    const bool shown = g_visible || nowMs < g_promptUntilMs;
    g_promptOnSubmit = visible && !shown;
    if (!visible)   g_promptUntilMs = 0;
    else if (shown) g_promptUntilMs = nowMs + kPromptShowMs;
    mutexUnlock(&g_stateLock);
}

void uhBackendHoldPrompt(uint32_t ms) {
    const u64 nowMs = armTicksToNs(armGetSystemTick()) / 1000000ULL;
    mutexLock(&g_stateLock);
    if (nowMs < g_promptUntilMs)
        g_promptUntilMs = std::max(g_promptUntilMs, nowMs + ms);
    mutexUnlock(&g_stateLock);
}

void uhBackendSetVisible(bool visible) {
    mutexLock(&g_stateLock);
    g_visible = visible;
    mutexUnlock(&g_stateLock);
}

void uhBackendSetInputClaimed(bool claimed) {
    mutexLock(&g_stateLock);
    g_inputClaimed = claimed;
    mutexUnlock(&g_stateLock);
}

void uhBackendSetLayerPos(int16_t x, int16_t y) {
    uhBackendSetLayerPlace(x, y, tsl::cfg::LayerWidth, tsl::cfg::LayerHeight);
}

void uhBackendSetLayerPlace(int16_t x, int16_t y, uint16_t w, uint16_t h) {
    // Tesla positions layers in vi's 1920x1080 space; the surface is 1280x720.
    mutexLock(&g_stateLock);
    if (w != g_nextLayer.w || h != g_nextLayer.h)
        VI_LOG("[vi2] layer %ux%u at %d,%d (vi 1920x1080)\n", w, h, x, y);
    g_nextLayer = LayerPlace{ static_cast<s32>(x), static_cast<s32>(y), w, h };
    if (!g_frameW) {   // nothing shown yet: at once
        applyLayerPlace();
    } else {
        g_layerPending   = true;
        g_layerPendingMs = armTicksToNs(armGetSystemTick()) / 1000000ULL;
    }
    mutexUnlock(&g_stateLock);
}

void uhBackendGetInput(UltrahandBackendInput* out) {
    if (!out)
        return;
    mutexLock(&g_stateLock);
    *out = g_input;

    // Buttons go to Tesla shown or hidden (an overlay's launch combo is checked while hidden,
    // as on Switch 1; nothing acts on them in a hidden overlay), not while the open combo
    // that showed it is still held.
    if (g_waitRelease) {
        out->buttons  = 0;
        out->lstick_x = out->lstick_y = 0;
        out->rstick_x = out->rstick_y = 0;
    }

    // Touch is passed on while hidden too, as on Switch 1: swipe-to-open, and tapping a
    // notification away. (The game gets it as well then: nothing is blocked while hidden.)
    if (g_waitRelease)
        out->touch_count = 0;

    out->toggle_requested = g_togglePending ? 1u : 0u;
    out->toggle_from_chat = (g_togglePending && g_toggleFromChat) ? 1u : 0u;
    g_togglePending = false;
    g_toggleFromChat = false;
    out->hide_pressed = g_hidePending ? 1u : 0u;
    out->home_pressed  = g_homePending ? 1u : 0u;
    out->power_pressed = g_powerPending ? 1u : 0u;
    g_hidePending  = false;
    g_homePending  = false;
    g_powerPending = false;
    mutexUnlock(&g_stateLock);
}

bool uhBackendHidReady(void) {
    return g_hidOk;
}

uint32_t uhBackendSetChatHold(bool on) {
    const u32 ms = on ? g_chatOnMs : 0;
    g_chatHoldMs.store(ms, std::memory_order_release);
    return ms;
}

#if VI_LOGGING
void uhBackendLog(const char* msg) {
    viLogLine(msg);
}
#endif

void uhBackendCarryPress(void) { g_carryPress.store(true, std::memory_order_release); }

void uhBackendSetNextOverlay(const char* path, const char* args) {
    // nx-ovlloader supports chainloading natively.
    VI_LOG("[vi2] next: %s (%s)\n", path ? path : "?", args ? args : "");
    envSetNextLoad(path, args);
}

//-----------------------------------------------------------------------------
// Process setup (replaces libtesla's __appInit in the backend build)
//-----------------------------------------------------------------------------

u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc))
        diagAbortWithResult(rc);
    rc = fsInitialize();
    if (R_FAILED(rc))
        diagAbortWithResult(rc);
    (void)fsdevMountSdmc();   // sdmc: for libultra's config reads at hostStart (Tesla's mount later is a no-op)

    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw{};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }
    if (R_SUCCEEDED(timeInitialize())) {
        __libnx_init_time();
        timeExit();
    }
    (void)pmdmntInitialize();
}

void __appExit(void) {
    hostStop(); // in case something called exit() instead of returning from main
#if VI_LOGGING
    logClose();
#endif
    pmdmntExit();
    fsdevUnmountAll();
    fsExit();
    smExit();
}

} // extern "C"

int main(int argc, char* argv[]) {
#if VI_LOGGING
    logOpen();
    {
        const time_t t = time(nullptr);
        struct tm tmv{};
        char when[32] = "?";
        if (t != static_cast<time_t>(-1) && localtime_r(&t, &tmv))
            std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tmv);
        VI_LOG("\n========== [vi2] overlay start %s ==========\n", when);
    }
#endif
    hostStart();

    const int rc = ultrahandOunceMain(argc, argv);

    VI_LOG_LINE("[vi2] ultrahand returned, releasing VI2\n");
    hostStop();
#if VI_LOGGING
    logClose();
#endif
    return rc;
}

#endif // ULTRAHAND_OUNCE_BACKEND
