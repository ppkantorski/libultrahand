/********************************************************************************
 * File: glass.hpp
 * Author: ppkantorski
 * Description: 
 *   'glass.hpp' declares the frosted glass backdrop for the Ultrahand Overlay
 *   project: a blurred, tinted view of whatever is behind the overlay frame,
 *   live in games (read from the game's own frames) and from the system capture
 *   service elsewhere (HOME, applets). This header exposes the small interface
 *   the renderer (tesla.hpp) uses: the published blur strips, session and
 *   frame state, the screenshot-stack handshake and the worker controls.
 *   The implementation lives in 'glass.cpp'.
 *
 *   For the latest updates and contributions, visit the project's GitHub repository:
 *   GitHub Repository: https://github.com/ppkantorski/Ultrahand-Overlay
 *
 *   Note: This notice is integral to the project's documentation and must not be 
 *   altered or removed.
 *
 *  Licensed under both GPLv2 and CC-BY-4.0
 *  Copyright (c) 2026-2027 ppkantorski
 ********************************************************************************/

#pragma once

#include <switch.h>
#include <algorithm>
#include <atomic>

namespace ult::glass {
    // A small request to a service through one copy of libnx's request code (inlined at every
    // serviceDispatch* otherwise, a few hundred bytes each). At most one out buffer (mapped
    // alias) and one copied out handle.
    Result request(Service* srv, u32 cmd, const void* in, u32 inSize, void* out = nullptr, u32 outSize = 0,
                   void* buf = nullptr, size_t bufSize = 0, Handle* outHandle = nullptr);

    // Geometry: the glass works on the screen as cells. Switch 1: 160x90, each 8x8 px of 1280x720.
    // Switch 2: 240x135, each 8x8 px of its 1920x1080 (5 1/3 of 1280x720), out of a 960x540 picture.
#ifdef __SWITCH2__
    inline constexpr u32 kGridW   = 240, kGridH = 135;
#else
    inline constexpr u32 kGridW   = 160, kGridH = 90;
#endif
    inline constexpr u32 kScale   = 8;                      // (Switch 1's reads of the game's frame: px across a cell)
    // The overlay framebuffer is 448x720: 56x90 cells (84x135)
    inline constexpr u32 kStripW  = 448 * kGridW / 1280;
    inline constexpr u32 kStripH  = kGridH;
    inline constexpr float kCellPx = 1280.0f / kGridW;       // screen px (1280x720) across a cell
    // Screen px (1280x720) <-> cells. A cell's px is the first one that is in it.
    inline constexpr u32 cellOf(u32 px)   { return px * kGridW / 1280u; }
    inline constexpr u32 cellAt(u32 cell) { return (cell * 1280u + kGridW - 1u) / kGridW; }
    inline constexpr u32 kStripCells = kStripW * kStripH;

// Panel glass (Renderer::drawGlassPanel): Status Monitor's, or an overlay that asks for it with
// USING_GLASS_PANEL_DIRECTIVE (and GLASS_PANEL_MAX_W / _H, its largest panel in 8x8 px, when
// that is more than the menus' column). Nothing of it is built otherwise.
#if IS_STATUS_MONITOR_DIRECTIVE || USING_GLASS_PANEL_DIRECTIVE
    #define ULT_GLASS_REGIONS 1
#else
    #define ULT_GLASS_REGIONS 0
#endif
// One buffer for the capture service's screenshot and the live game reads (480 KB less; the
// live reads' tile-row cache is dropped after each screenshot): Status Monitor's, or an overlay
// that asks for it with USING_GLASS_ONE_BUFFER_DIRECTIVE.
#if IS_STATUS_MONITOR_DIRECTIVE || USING_GLASS_ONE_BUFFER_DIRECTIVE
    #define ULT_GLASS_ONE_BUFFER 1
#else
    #define ULT_GLASS_ONE_BUFFER 0
#endif
#if ULT_GLASS_REGIONS
    // A panel's glass is the area behind it: any place and size up to kRegionCells cells (a
    // region, see regionKey). Status Monitor's Full mode draws the menus' column, so its panels
    // (Mini, Micro, FPS Counter / Graph, Resolutions) get the menus' strip size too.
  #if defined(GLASS_PANEL_MAX_W) && defined(GLASS_PANEL_MAX_H)
    inline constexpr u32 kPanelMaxW = (GLASS_PANEL_MAX_W * kGridW + 159) / 160;
    inline constexpr u32 kPanelMaxH = (GLASS_PANEL_MAX_H * kGridH + 89) / 90;
  #else
    inline constexpr u32 kPanelMaxW = 0, kPanelMaxH = 0;
  #endif
    inline constexpr u32 kRegionCells = kPanelMaxW * kPanelMaxH > kStripCells ? kPanelMaxW * kPanelMaxH : kStripCells;
    // A strip holds the largest of them
    inline constexpr u32 kStripCap = (kRegionCells + 7) & ~7u;   // (rounded up: the colour mix works in 8s)
#else
    inline constexpr u32 kStripCap = (kStripCells + 7) & ~7u;
#endif
    // One blurred strip (the area behind the frame, in cells), RGB888, row-major.
    struct Strip { u8 rgb[kStripCap * 3]; };

#if ULT_GLASS_REGIONS
    // ── Regions (Status Monitor) ─────────────────────────────────────────────────
    // The area of the screen a strip covers: x, y in 1280x720 screen pixels, w, h in cells. A
    // menu's strip is the 448x720 column at the layer (s_stripX = its x); a monitoring mode's
    // panel is a region, keyed with bit 31 set: its cell x and y, width and height in cells,
    // width x height <= kRegionCells.
    struct Geo { u32 x, y, w, h; };
    // A region is blurred with kRegionMargin cells of the screen around it on all four sides;
    // it and its margins must fit kRegionWorkCells: the menus' column work size (76x90, Switch 2: 114x135; a
    // full-width bar, as Micro's: up to 18 cells = 144 px tall), or the largest panel's.
    inline constexpr u32 kRegionMargin    = kGridW / 16;
    inline constexpr u32 kColumnWorkCells = (kStripW + 2 * kRegionMargin) * kStripH;
    inline constexpr u32 kPanelWorkCells  = kPanelMaxW ? (kPanelMaxW + 2 * kRegionMargin) * (kPanelMaxH + 2 * kRegionMargin) : 0;
    inline constexpr u32 kRegionWorkCells = kPanelWorkCells > kColumnWorkCells ? kPanelWorkCells : kColumnWorkCells;
    inline constexpr bool regionFits(u32 cw, u32 ch) {
        return cw >= 1 && ch >= 1 && cw <= kGridW && ch <= kGridH && cw * ch <= kRegionCells &&
               (cw + 2 * kRegionMargin) * (ch + 2 * kRegionMargin) <= kRegionWorkCells;
    }
    inline constexpr u32 regionKey(u32 cx, u32 cy, u32 cw, u32 ch) {
    #ifdef __SWITCH2__
        return (1u << 31) | ((((ch - 1) * kGridH + cy) * kGridW + (cw - 1)) * kGridW + cx);   // (below 2^31)
    #else
        return (1u << 31) | cx | (cy << 8) | (cw << 15) | (ch << 23);
    #endif
    }
    inline constexpr bool isRegion(u32 key) { return (key >> 31) != 0; }
    inline constexpr Geo geoOf(u32 key) {
    #ifdef __SWITCH2__
        const u32 k = key & 0x7FFFFFFFu, yh = k / (kGridW * kGridW);
        return isRegion(key) ? Geo{ cellAt(k % kGridW), cellAt(yh % kGridH), k / kGridW % kGridW + 1, yh / kGridH + 1 }
    #else
        return isRegion(key) ? Geo{ (key & 255u) * kScale, ((key >> 8) & 127u) * kScale, (key >> 15) & 255u, (key >> 23) & 127u }
    #endif
                             : Geo{ key, 0, kStripW, kStripH };
    }
    // Set by the panel draw (Renderer::drawGlassPanel) on every frame it draws glass: the
    // overlay loop asks the worker for this region instead of the layer's column while it is
    // recent (s_regionNs, 0.5 s).
    extern std::atomic<u32> s_regionKey;
    extern std::atomic<u64> s_regionNs;
#endif
    // The overlay set its own glass settings (a monitoring mode, a player): the worker doesn't
    // re-read Ultrahand's from config.ini (pollLiveSettings) meanwhile.
    extern std::atomic<bool> s_keepSettings;

    // 64x64 blue-noise ranks (0..4095, each once): frozen sub-step dither.
    extern const u16 kBlueNoise64[64 * 64];

    // ── State shared with the renderer ───────────────────────────────────────────
    extern std::atomic<bool> s_running;           // worker thread alive
    extern std::atomic<bool> s_failed;            // capture service unavailable
    extern std::atomic<bool> s_wantCapture;       // set by the render loop: visible + enabled
    extern std::atomic<bool> s_needExclude;       // worker needs our layer out of the screenshot stacks
    extern std::atomic<int>  s_exclState;         // 0 in stacks, 1 removal issued, 2 confirmed
    extern std::atomic<u32>  s_stripX;            // screen x of the overlay layer
    extern std::atomic<u32>  s_session;           // bumps on every show
    extern std::atomic<u64>  s_periodNs;          // smoothed time between new frames
    extern std::atomic<bool> s_curLive;           // newest frame was read live (game, or the HOME menu via vi)
    extern std::atomic<bool> s_drewLastSession;   // previous showing drew glass (open-hold)
    extern std::atomic<bool> s_gameInFront;       // a game is in front this showing (else HOME / applet)
    // What is in front: the AppletId of the newest "in focus" applet event of the play-event log
    // (AppletId_application, AppletId_SystemAppletMenu for HOME, or a library applet), -1 unknown.
    int frontApplet();
    extern std::atomic<bool> s_holding;           // overlay held invisible (fully transparent) for the first frame

    // ── Frame usage ──────────────────────────────────────────────────────────────
    void markUsed(u64 nowNs);                      // a frame draws (or waits for) glass now
    void markDrawn();                              // a frame drew glass this showing
    bool inUse(u64 nowNs);                         // a frame drew glass in the last 0.5 s

    // ── Worker control / frames ──────────────────────────────────────────────────
    void ensureRunning();
    bool freshFor(u64 sinceTick, u32 x);
    void systemSleep(bool sleeping);               // the console goes to sleep / wakes (tesla's PSC module; see glass.cpp)           // a strip for x published at or after sinceTick (armGetSystemTick)
    bool reserve();                                // allocate all glass memory now (kept until release())
    bool reserved();                               // ... already allocated
    // Stops the worker and frees all glass memory (glass off): a wallpaper about to load takes
    // the shared block. reserve() / ensureRunning() allocate it again when glass is back.
    void release();
    extern void (*s_onRelease)();                  // renderer hook: frees its glass drawing buffers

    // ── Shared block ─────────────────────────────────────────────────────────────
    // The glass memory and the wallpaper (picture + animation ring) never coexist, so they take
    // turns in one block, allocated on first use and kept: switching between them allocates and
    // frees nothing, and can't fragment the heap. Overlay loop thread only.
    enum class PoolUser : u8 { None, Glass, Wallpaper };
    // From the block when it can serve this user now, else malloc (4 MB, Status Monitor, the
    // other user still holding it, too large). nullptr: no memory.
    void* sharedAlloc(PoolUser user, size_t bytes);
    void  sharedFree(void* p);                     // anything from sharedAlloc (nullptr is fine)
    extern size_t s_drawBytes;                     // renderer's glass drawing memory (sizes the block)
    // false: no block, sharedAlloc is plain malloc. For an overlay that never switches between
    // glass and wallpaper and needs its heap back when either is freed (set before either is used).
    extern bool useSharedBlock;
    void shutdown();
    // Before a reboot or power off (any thread): stops the worker for good, so no debugger or
    // capture of ours is open while the system shuts down.
    void stopForPowerOff();
    void newSession();                             // call on every show
    void dropFrames();                             // glass switched on mid-showing: no old frames
    void refreshFrames();   // keep the frames, take a fresh one now (glass back within a showing)
    // A Frosted Glass setting slider moved (Theme Settings): ult::glassBlurRadius / glassDarkness
    // were set directly. Wakes the worker for a fresh blur, and for 1 s its config.ini re-read
    // leaves those two keys alone (the file holds the last saved value, not the one sliding).
    void noteSettingEdit();
    void wakeForShow(u64 nowNs);                   // start capturing at once (glass will be drawn)
#ifdef __SWITCH2__
    void warmUp();                                 // about to be shown: the capture is opened meanwhile
    void quitSoon();                               // about to close: the worker ends meanwhile (shutdown() joins it)
#endif
    void setWantCapture(bool on);                  // render loop, every frame (wakes the worker on false -> true)
    void screenChanged();                          // HOME button pressed: check what's on screen soon
    void screenChanged(bool staysShown);           // the same, and whether the overlay stays on screen
    bool hasFrame();                               // this showing has a glass frame
    // A VIC copy of a new game frame started under maxAgeNs ago and not published yet: its strip is
    // a few ms away (the renderer may wait for it rather than show the last one again)
    bool copyInFlight(u64 nowNs, u64 maxAgeNs);
#ifdef __SWITCH2__
    // Switch 2: called by the render loop for each frame that would draw glass. true: this showing's
    // first picture isn't there yet, the frame stays transparent (0.3 s at most from its start).
    bool holdForStill(u64 nowNs);
    bool stillReady();                             // this showing has its first picture
#endif
    bool unavailable();                            // no glass for now (normal background): nothing to wait for
    // The game in front (or vi at HOME) is held by another debugger, so the glass can't show it
    // (Switch Frame Tap streaming, the cheat engine) and the VIC can't either. The renderer then
    // releases the glass and shows the wallpaper (ult::glassFallback) until heldCheckFree().
    bool heldByOther();
    // Glass being switched on with the wallpaper up (render thread, worker stopped): true if the
    // game is held from it, marked held so the wallpaper simply stays (nothing reloaded).
    bool heldNow();
    // Glass released for the wallpaper (worker stopped): is the process free again (the game, or
    // vi with HOME / an applet in front)? Checked on a small thread that sleeps until asked (render
    // thread: start / stop it, request a check on events, poll heldCheckFree()).
    void startHeldCheck();
    void stopHeldCheck();                          // also done by shutdown()
    void requestHeldCheck();
    bool heldCheckFree();                          // true once free (the thread then ends)
    u64 lastHomePressNs();                         // last HOME press (screenChanged), 0 if none
    bool hasStandIn();                             // a previous showing's frame can stand in until then
    // Copies the latest strips if they changed since `seenGen`; false if none.
    bool fetch(u32& seenGen, Strip& cur, Strip& prev, bool& hasPrev, u64& curTick, u32& curX);
#ifdef __SWITCH2__
    // Whether there is a newer strip than seenGen's
    bool newerThan(u32 seenGen);
    // A panel being moved: the strip for its new place, out of the last picture (false: not in it)
    bool cropNow(u32 key, Strip& out);
#endif

#if USING_LIVE_LOGGING_DIRECTIVE
    namespace live {
        void log(const char* fmt, ...);            // live_logging.log (only with live_logging on)
        void flushLog();                           // write buffered lines now (overlay exit)
    }
#endif

} // namespace ult::glass
