/********************************************************************************
 * File: vi2_surface.cpp
 * Author: ppkantorski
 * Description:
 *   The VI2 overlay surface (vi2_surface.hpp). Switch 2 only (ULTRAHAND_OUNCE_BACKEND).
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
#include "vi2_surface.hpp"
#include "ounce_backend.h"   // VI_LOGGING

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <switch2/services/vi2.h>

namespace ult {

    namespace {

        constexpr u64 kGrvProcKey  = 0x4B484F5600000001ULL; // 'KHOV' + 1
        constexpr u64 kUqsKind     = 1ULL;
        constexpr u64 kUqsClientId = 0x4B484F56ULL;         // 'KHOV'
        constexpr u64 kNoClientId  = 0x4B484F55ULL;         // nobody: a screen routed to it shows nothing
        constexpr u32 kClientIds   = 16;                    // kUqsClientId and the ones after it
        constexpr Result kNameTaken = MAKERESULT(114, 9);   // 0x1272
        constexpr s64 kRefreshNs   = 17'000'000LL;
        constexpr u64 kCoverToken  = 0x4B484F5600000002ULL; // screen1's cover: its layer,
        constexpr u64 kShotToken   = 0x4B484F5600000004ULL; // (the overlay's in screenshots)
        constexpr u32 kCoverImage  = 3;                     // and its image (the buffers are 1 and 2)

    #if VI_LOGGING
        void surfaceLogf(Vi2Surface::LogFn fn, void* user, const char* fmt, ...) {
            if (!fn) return;
            char buf[192];
            va_list ap;
            va_start(ap, fmt);
            std::vsnprintf(buf, sizeof(buf), fmt, ap);
            va_end(ap);
            fn(user, buf);
        }
        #define VI2S_LOG(...) surfaceLogf(m_log_fn, m_log_user, __VA_ARGS__)
    #else
        #define VI2S_LOG(...) ((void)0)   // (the log is built in only with VI_LOGGING=1)
    #endif

        u64 packName8(const char* s) {
            u64 v = 0;
            if (!s) return 0;
            const size_t n = std::strlen(s);
            std::memcpy(&v, s, n < 8 ? n : 8);
            return v;
        }

        Result openTipcService(const char* name, TipcService* out) {
            Handle h = INVALID_HANDLE;
            const Result rc = smGetServiceOriginal(&h, smEncodeName(name));
            if (R_SUCCEEDED(rc))
                tipcCreate(out, h);
            return rc;
        }

        Result grvOpenSelector(TipcService* root, u32 selector, TipcService* out_grv) {
            return tipcDispatchIn(root, 1, selector,
                .out_num_objects = 1,
                .out_objects = out_grv,
            );
        }

        Result grvCreateUserQuick(TipcService* grv, u64 client_id, u64 flags,
                                  TipcService* out_uqs, u32* out_slot) {
            const struct {
                u64 id;
                u64 flags;
            } in = { client_id, flags };
            return tipcDispatchInOut(grv, 101, in, *out_slot,
                .out_num_objects = 1,
                .out_objects = out_uqs,
            );
        }

        Result grvDestroyUserQuick(TipcService* grv, u32 slot) {
            return tipcDispatchIn(grv, 102, slot);
        }

        Result grvBindProcessKeyed(TipcService* grv, u64 key, Handle process_handle) {
            const struct __attribute__((packed)) {
                u64 key;
                u8  mode;
                u8  pad[3];
            } in = { key, 0, {0, 0, 0} };
            static_assert(sizeof(in) == 12, "cmd 321 payload must be 12 bytes");
            return tipcDispatchIn(grv, 321, in,
                .in_num_handles = 1,
                .in_handles = { process_handle },
            );
        }

        Result grvUnbindProcessKeyed(TipcService* grv, u64 key) {
            return tipcDispatchIn(grv, 322, key);
        }

        Result grvNvmapAllocKeyed(TipcService* grv, u64 key, u64 cpu_addr, u64 size, u32* out_handle) {
            const struct {
                u64 key;
                u64 addr;
                u64 size;
            } in = { key, cpu_addr, size };
            return tipcDispatchInOut(grv, 323, in, *out_handle);
        }

        Result grvNvmapFreeKeyed(TipcService* grv, u64 key, u32 nvmap_handle) {
            const struct __attribute__((packed)) {
                u64 key;
                u32 handle;
            } in = { key, nvmap_handle };
            static_assert(sizeof(in) == 12, "cmd 324 payload must be 12 bytes");
            return tipcDispatchIn(grv, 324, in);
        }

        struct __attribute__((packed)) GrvRegisterImages241In {
            u32 slot;
            u32 base_image_id;
            u8  image_desc[128];
            u8  flags;
            u8  pad[3];
            u32 count;
            u64 base_addr;
            u64 end_addr;
            u32 nvmap_id;
            u64 extra;
        };
        static_assert(sizeof(GrvRegisterImages241In) == 172, "GrvRegisterImages241In must be 172 bytes");

        void fillPitchLinearRgba8888Desc(u8 desc[128], u32 width, u32 height,
                                         u32 pitch_bytes, u32 image_stride, u8 color_fam = 1) {
            std::memset(desc, 0, 128);
            const u64 hdr = 0x02ULL |
                            (static_cast<u64>(color_fam << 2) << 8) |
                            (static_cast<u64>(width - 1) << 32) |
                            (static_cast<u64>(height - 1) << 48);
            std::memcpy(desc + 0x00, &hdr, 8);

            const u32 base_offset = 0;
            std::memcpy(desc + 0x08, &base_offset, 4);
            std::memcpy(desc + 0x0C, &image_stride, 4);

            // Plane 0 (+0x18): Kind=1 (PitchLinear), Components=6, SampleFormat=3, Swizzle=0xE4 (RGBA)
            const u64 plane0_q0 = 0xE4030601ULL;
            const u64 plane0_q1 = static_cast<u64>(pitch_bytes);
            std::memcpy(desc + 0x18, &plane0_q0, 8);
            std::memcpy(desc + 0x20, &plane0_q1, 8);
        }

        // The same image in 16Bx2 block-linear order (Kind=8, blocks of two GOBs: 16 rows), its
        // blending set to premultiplied (bits 14..15 = 2). The pitch is in 64-byte GOBs.
        void fillBlockLinearRgba8888Desc(u8 desc[128], u32 width, u32 height,
                                         u32 pitch_bytes, u32 image_stride, u8 color_fam = 1) {
            fillPitchLinearRgba8888Desc(desc, width, height, pitch_bytes, image_stride, color_fam);
            u64 hdr;
            std::memcpy(&hdr, desc + 0x00, 8);
            hdr |= 2ULL << 14;
            std::memcpy(desc + 0x00, &hdr, 8);
            const u64 plane0_q0 = 0xE4030608ULL;
            const u64 plane0_q1 = static_cast<u64>(pitch_bytes / 64u) | (1ULL << 32);   // log2 of the block's GOBs
            std::memcpy(desc + 0x18, &plane0_q0, 8);
            std::memcpy(desc + 0x20, &plane0_q1, 8);
        }

        Result grvRegisterImages241(TipcService* grv, const GrvRegisterImages241In& in) {
            return tipcDispatchIn(grv, 241, in);
        }

        Result m2OpenSelector(TipcService* root, u32 selector, TipcService* out_m2) {
            return tipcDispatchIn(root, 1, selector,
                .out_num_objects = 1,
                .out_objects = out_m2,
            );
        }

        Result m2RouteScreen(TipcService* m2, u64 screen_name, u64 display_name, u64 endpoint_name) {
            const struct {
                u64 screen_name;
                u64 display_name;
                u64 endpoint_name;
            } in = { screen_name, display_name, endpoint_name };
            static_assert(sizeof(in) == 24, "vi2:m2 cmd 521 payload must be 24 bytes");
            return tipcDispatchIn(m2, 521, in);
        }

        Result m2SetEnabled(TipcService* m2, bool enable) {
            const struct {
                u8 mode; // 1 = disable, 2 = enable
                u8 pad[3];
            } in = { static_cast<u8>(enable ? 2 : 1), {0, 0, 0} };
            static_assert(sizeof(in) == 4, "vi2:m2 cmd 526 payload must be 4 bytes");
            return tipcDispatchIn(m2, 526, in);
        }

        Result uqsGetEventSlotCount(TipcService* uqs, u32* out_max) {
            return tipcDispatchOut(uqs, 3, *out_max);
        }

        Result uqsGetNotificationLimit(TipcService* uqs, u32* out_limit) {
            return tipcDispatchOut(uqs, 1, *out_limit);
        }

        Result uqsConfigureNotifications(TipcService* uqs, u32 limit, Handle* out_event) {
            return tipcDispatchIn(uqs, 11, limit,
                .out_handle_attrs = { SfOutHandleAttr_HipcCopy },
                .out_handles = out_event,
            );
        }

        Result uqsOpenDisplay(TipcService* uqs, u64 display_name, u32 notif_idx) {
            const struct __attribute__((packed)) {
                u64 name;
                u32 notif_idx;
            } in = { display_name, notif_idx };
            static_assert(sizeof(in) == 12, "uqs cmd 101 payload must be 12 bytes");
            return tipcDispatchIn(uqs, 101, in);
        }

        Result uqsCloseDisplay(TipcService* uqs, u64 display_name) {
            return tipcDispatchIn(uqs, 102, display_name);
        }

        Result uqsCreateLayer(TipcService* uqs, u64 layer_token, u32 destroy_notif, u32 avail_notif) {
            const struct {
                u64 token;
                u32 destroy_notif;
                u32 avail_notif;
            } in = { layer_token, destroy_notif, avail_notif };
            return tipcDispatchIn(uqs, 201, in);
        }

        Result uqsCloseLayer(TipcService* uqs, u64 layer_token) {
            return tipcDispatchIn(uqs, 202, layer_token);
        }

        Result uqsAttachLayer(TipcService* uqs, u64 layer_token, u64 display_name) {
            const struct {
                u64 token;
                u64 display_name;
            } in = { layer_token, display_name };
            return tipcDispatchIn(uqs, 251, in);
        }

        Result uqsDetachLayer(TipcService* uqs, u64 layer_token) {
            return tipcDispatchIn(uqs, 252, layer_token);
        }

        Result uqsSelectLayer(TipcService* uqs, u64 display_name, u64 endpoint_name, u64 layer_token) {
            const struct {
                u64 display_name;
                u64 endpoint_name;
                u64 layer_token;
            } in = { display_name, endpoint_name, layer_token };
            return tipcDispatchIn(uqs, 111, in);
        }

        Result uqsClearLayerSelection(TipcService* uqs, u64 display_name, u64 endpoint_name) {
            const struct {
                u64 display_name;
                u64 endpoint_name;
            } in = { display_name, endpoint_name };
            return tipcDispatchIn(uqs, 112, in);
        }

        // The refresh rate's word of a display (as libounce's vi2QueryDisplayRefreshRate): bit 0 is
        // 60 Hz, bit 1 120 Hz, bit 63 VRR.
        Result uqsGetRefreshWord(TipcService* uqs, u64 display_name, u64* out_word) {
            return tipcDispatchInOut(uqs, 354, display_name, *out_word);
        }

        struct UqsPresentIn {
            u64               layer_token;
            u8                slot;
            u8                pad[3];
            u32               image_id;
            Vi2PresentOptions options;
            Vi2Dependency     producer;
        };
        static_assert(sizeof(UqsPresentIn) == 96, "UqsPresentIn must be 96 bytes");

        struct UqsPresentOut {
            u64           avail_slots;
            Vi2Dependency release;
        };
        static_assert(sizeof(UqsPresentOut) == 24, "UqsPresentOut must be 24 bytes");

        Result uqsGetAvailability(TipcService* uqs, u64 layer_token, u64* out_slots) {
            return tipcDispatchInOut(uqs, 212, layer_token, *out_slots);
        }

        // A present without an image (228, as libounce's vi2UnregisterLayerImage): the layer is empty.
        Result uqsPresentNothing(TipcService* uqs, u64 layer_token, u8 slot, u32 width, u32 height) {
            struct __attribute__((packed)) {
                u64               token;
                u8                slot;
                u8                pad[3];
                Vi2PresentOptions options;
            } in = {};
            static_assert(sizeof(in) == 0x4c, "uqs cmd 228 payload must be 76 bytes");
            in.token = layer_token;
            in.slot  = slot;
            Vi2PresentOptions options;
            vi2MakeBasicPresentOptions(&options, width, height, armGetSystemTick());
            options.flags &= ~u64{1};       // (no image)
            in.options = options;
            UqsPresentOut out{};
            return tipcDispatchInOut(uqs, 228, in, out);
        }

        Result uqsPresentLayer(TipcService* uqs, u64 layer_token, u8 slot, u32 image_id,
                               u32 width, u32 height, u64* out_slots) {
            UqsPresentIn in{};
            in.layer_token = layer_token;
            in.slot        = slot;
            in.image_id    = image_id;
            vi2MakeBasicPresentOptions(&in.options, width, height, armGetSystemTick());

            UqsPresentOut out{};
            const Result rc = tipcDispatchInOut(uqs, 229, in, out);
            if (R_SUCCEEDED(rc) && out_slots)
                *out_slots = out.avail_slots;
            return rc;
        }


    } // namespace

    Result Vi2Surface::initialize(LogFn log_fn, void* log_user) {
        m_log_fn   = log_fn;
        m_log_user = log_user;

        if (m_ready)
            return 0;

        const uint32_t totalBytes = bufferBytesFor(m_w, m_h, m_block_linear);
        m_buf_bytes = totalBytes / kNumBufs;
        VI2S_LOG("[vi2] init (%ux%u, %s, total=0x%x)\n",
             m_w, m_h, m_block_linear ? "block-linear" : "pitch-linear", totalBytes);

        Result rc = openTipcService("vi2:v", &m_vi2v_root);
        if (R_FAILED(rc)) {
            VI2S_LOG("[vi2] sm('vi2:v') failed rc=0x%08x\n", rc);
            shutdown();
            return rc;
        }
        m_vi2v_open = true;

        rc = grvOpenSelector(&m_vi2v_root, 7, &m_grv);
        if (R_FAILED(rc)) {
            VI2S_LOG("[vi2] vi2:v sel=7 failed rc=0x%08x\n", rc);
            shutdown();
            return rc;
        }
        m_grv_open = true;

        (void)grvUnbindProcessKeyed(&m_grv, kGrvProcKey);
        rc = grvBindProcessKeyed(&m_grv, kGrvProcKey, CUR_PROCESS_HANDLE);
        if (R_FAILED(rc)) {
            VI2S_LOG("[vi2] bind keyed proc failed rc=0x%08x\n", rc);
            shutdown();
            return rc;
        }

        // Another name while ours is still taken by a surface that never went away (an overlay
        // that crashed, say): VI2 keeps those until the console restarts.
        for (u32 i = 0; i < kClientIds; ++i) {
            m_client_id = kUqsClientId + i;
            rc = grvCreateUserQuick(&m_grv, m_client_id, 0, &m_uqs, &m_uqs_slot);
            if (rc != kNameTaken) {
                if (i) VI2S_LOG("[vi2] %u earlier surface(s) still held by the display: made under another name\n", i);
                break;
            }
        }
        if (R_FAILED(rc)) {
            VI2S_LOG("[vi2] create UserQuick failed rc=0x%08x\n", rc);
            shutdown();
            return rc;
        }
        m_uqs_open = true;

        // Framebuffer MUST come from MemType_Heap (aligned_alloc), never static .bss.
        // The set-aside block when there is one (see setReserve), kept from before if it fits.
        // (a stand-in has another surface's memory, and no cover)
        const uint32_t coverBytes = m_stand_in ? 0u : kCoverBytes;
        const uint32_t allocBytes = (totalBytes > m_reserve ? totalBytes : m_reserve) + coverBytes;
        const uint32_t mapBytes   = totalBytes + coverBytes;
        if (m_fb_mem && m_fb_cap < allocBytes) {
            std::free(m_fb_mem);
            m_fb_mem = nullptr;
            m_fb_cap = 0;
        }
        if (!m_fb_mem) {
            m_fb_mem = static_cast<u8*>(std::aligned_alloc(0x1000, allocBytes));
            m_fb_cap = m_fb_mem ? allocBytes : 0;
        }
        if (!m_fb_mem) {
            VI2S_LOG("[vi2] aligned_alloc(0x%x) failed\n", allocBytes);
            shutdown();
            return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        }
        std::memset(m_fb_mem, 0, mapBytes);
        armDCacheFlush(m_fb_mem, mapBytes);

        rc = grvNvmapAllocKeyed(&m_grv, kGrvProcKey, reinterpret_cast<u64>(m_fb_mem),
                                mapBytes, &m_nvmap_handle);
        if (R_FAILED(rc)) {
            VI2S_LOG("[vi2] nvmap alloc failed rc=0x%08x\n", rc);
            shutdown();
            return rc;
        }
        m_nvmap_ok = true;

        GrvRegisterImages241In reg{};
        reg.slot          = m_uqs_slot;
        reg.base_image_id = 1;
        if (m_block_linear) fillBlockLinearRgba8888Desc(reg.image_desc, m_w, m_h, pitch(), m_buf_bytes, 1);
        else                fillPitchLinearRgba8888Desc(reg.image_desc, m_w, m_h, pitch(), m_buf_bytes, 1);
        reg.flags         = 0;
        reg.count         = kNumBufs;
        reg.base_addr     = static_cast<u64>(m_nvmap_handle) << 32;
        reg.end_addr      = (static_cast<u64>(m_nvmap_handle) << 32) | (totalBytes - 1);
        reg.nvmap_id      = m_nvmap_handle;
        reg.extra         = 0;

        rc = grvRegisterImages241(&m_grv, reg);
        if (R_FAILED(rc)) {
            VI2S_LOG("[vi2] register images failed rc=0x%08x\n", rc);
            shutdown();
            return rc;
        }

        u32 max_event_slot = 0;
        u32 notif_limit = 0;
        rc = uqsGetEventSlotCount(&m_uqs, &max_event_slot);
        if (R_FAILED(rc)) { shutdown(); return rc; }

        rc = uqsGetNotificationLimit(&m_uqs, &notif_limit);
        if (R_FAILED(rc)) { shutdown(); return rc; }
        if (notif_limit > 0x3ff) notif_limit = 0x3ff;

        rc = uqsConfigureNotifications(&m_uqs, notif_limit, &m_notif_event);
        if (R_FAILED(rc)) { shutdown(); return rc; }

        rc = openTipcService("vi2:m2", &m_vi2m2_root);
        if (R_SUCCEEDED(rc)) {
            m_vi2m2_root_open = true;
            rc = m2OpenSelector(&m_vi2m2_root, 0x8001, &m_vi2m2);
            if (R_SUCCEEDED(rc)) {
                m_vi2m2_open = true;
                (void)m2RouteScreen(&m_vi2m2, packName8("screen1"), kUqsKind, m_client_id);
                (void)m2RouteScreen(&m_vi2m2, packName8("screen2"), kUqsKind, m_client_id);
            }
        }

        // "overlay" is on screen1, "overlay0" and "overlay2" on screen2. Both screens are routed
        // to us, so whichever opens is shown.
        static constexpr const char* kNormal[]  = { "overlay", "overlay0" };
        static constexpr const char* kOutside[] = { "overlay0", "overlay2", "overlay" };
        const char* const* const names = m_want_outside ? kOutside : kNormal;
        const u32 nNames = m_want_outside ? 3u : 2u;
        m_endpoint_name = packName8("default");
        m_layer_token   = 0x4B484F5600000001ULL;

        bool opened = false;
        for (u32 n = 0; n < nNames; ++n) {
            const char* const cname = names[n];
            const u64 dname = packName8(cname);
            rc = uqsOpenDisplay(&m_uqs, dname, 1);
            if (R_FAILED(rc)) {
                VI2S_LOG("[vi2] display '%s' didn't open: rc=0x%08x\n", cname, rc);
                continue;
            }
            m_display_name = dname;
            m_display_open = true;

            rc = uqsCreateLayer(&m_uqs, m_layer_token, 2, 3);
            if (R_FAILED(rc)) {
                uqsCloseDisplay(&m_uqs, m_display_name);
                m_display_open = false;
                continue;
            }
            m_layer_open = true;

            rc = uqsAttachLayer(&m_uqs, m_layer_token, m_display_name);
            if (R_FAILED(rc)) {
                uqsCloseLayer(&m_uqs, m_layer_token);
                m_layer_open = false;
                uqsCloseDisplay(&m_uqs, m_display_name);
                m_display_open = false;
                continue;
            }
            m_layer_attach = true;

            rc = uqsSelectLayer(&m_uqs, m_display_name, m_endpoint_name, m_layer_token);
            if (R_FAILED(rc)) {
                uqsDetachLayer(&m_uqs, m_layer_token);
                m_layer_attach = false;
                uqsCloseLayer(&m_uqs, m_layer_token);
                m_layer_open = false;
                uqsCloseDisplay(&m_uqs, m_display_name);
                m_display_open = false;
                continue;
            }
            m_layer_select = true;
            m_outside = cname[7] != '\0';     // (not plain "overlay")
            opened = true;
            VI2S_LOG("[vi2] ready on display '%s'\n", cname);
            break;
        }

        if (!opened) {
            shutdown();
            return R_FAILED(rc) ? rc : MAKERESULT(Module_Libnx, LibnxError_NotFound);
        }

        m_cur_buf       = 0;
        m_was_shown     = false;
        m_shot_used     = false;
        m_emptied       = false;
        m_present_count = 0;
        m_presented     = false;
        m_ready         = true;
        if (!m_stand_in) {
            if (m_outside) openCover();
            openShot();
        }
        return 0;
    }

    // The display whose picture goes to capture2 is the system compositor's. Each process has its own.
    void Vi2Surface::openShot() {
        m_shot_open = m_shot_shown = m_shot_behind = false;
        if (!m_vi2m2_open) return;
        m_shot_used = true;
        const u64 name = packName8("adraw:c1");
        Result rc = uqsOpenDisplay(&m_uqs, name, 1);
        if (R_SUCCEEDED(rc)) {
            if (R_SUCCEEDED(rc = uqsCreateLayer(&m_uqs, kShotToken, 2, 3))) {
                if (R_SUCCEEDED(rc = uqsAttachLayer(&m_uqs, kShotToken, name))) {
                    if (R_SUCCEEDED(rc = uqsSelectLayer(&m_uqs, name, m_endpoint_name, kShotToken))) m_shot_open = true;
                    else uqsDetachLayer(&m_uqs, kShotToken);
                }
                if (!m_shot_open) uqsCloseLayer(&m_uqs, kShotToken);
            }
            if (!m_shot_open) uqsCloseDisplay(&m_uqs, name);
        }
        VI2S_LOG("[vi2] screenshots: layer 0x%x\n", rc);
    }

    // As with screen2, the last picture is kept until another one comes: the surface would stay held
    void Vi2Surface::emptyShot() {
        if (!m_shot_open || !m_shot_shown) return;
        u64 slots = 0, after = 0;
        if (R_FAILED(uqsGetAvailability(&m_uqs, kShotToken, &slots)) || !(slots & 0xFFFFFFFFu)) return;
        const Result rc = uqsPresentNothing(&m_uqs, kShotToken, static_cast<u8>(__builtin_ctzll(slots)), frameWidth(), frameHeight());
        if (R_SUCCEEDED(rc)) m_shot_shown = false;
        u32 ms = 0;
        const u64 shown = ~slots & 3u;
        for (; ms < 40; ms += 2) {   // (the picture given back)
            if (R_SUCCEEDED(uqsGetAvailability(&m_uqs, kShotToken, &after)) && (after & shown) == shown) break;
            svcSleepThread(2'000'000);
        }
        VI2S_LOG("[vi2] screenshots emptied: 0x%x, slots 0x%llx, then 0x%llx after %u ms\n", rc,
                 static_cast<unsigned long long>(slots), static_cast<unsigned long long>(after), ms);
    }

    void Vi2Surface::closeShot() {
        m_shot_behind = false;
        if (!m_shot_open || !m_uqs_open) return;
        const u64 name = packName8("adraw:c1");
        emptyShot();
        if (m_vi2m2_open) (void)m2RouteScreen(&m_vi2m2, packName8("capture2"), kUqsKind, kNoClientId);
        const Result r1 = uqsDetachLayer(&m_uqs, kShotToken);
        const Result r2 = uqsClearLayerSelection(&m_uqs, name, m_endpoint_name);
        const Result r3 = uqsCloseLayer(&m_uqs, kShotToken);
        const Result r4 = uqsCloseDisplay(&m_uqs, name);
        VI2S_LOG("[vi2] screenshots closed: detach 0x%x, clear 0x%x, layer 0x%x, display 0x%x\n", r1, r2, r3, r4);
        (void)r1; (void)r2; (void)r3; (void)r4;
        m_shot_open = m_shot_shown = false;
    }

    // (with screen0, whenever what is behind the overlay changes)
    void Vi2Surface::routeShot() {
        const Result r0 = m2RouteScreen(&m_vi2m2, packName8("capture0"), kUqsKind, m_last_s0_id);
        const Result r2 = m2RouteScreen(&m_vi2m2, packName8("capture2"), kUqsKind, m_shot_open && m_in_shots ? m_client_id : kNoClientId);
        m_shot_behind = R_SUCCEEDED(r0);
    #if VI_LOGGING
        static u32 s_last = ~0u;
        const u32 now = r0 ^ (r2 << 1) ^ (m_in_shots ? 0x80000000u : 0u);
        if (now != s_last)
            VI2S_LOG("[vi2] screenshots: behind 0x%x, overlay 0x%x (%s)\n", r0, r2, m_in_shots ? "in them" : "left out");
        s_last = now;
    #endif
        (void)r2;
    }

    void Vi2Surface::setInScreenshots(bool on) {
        if (on == m_in_shots) return;
        if (!on && m_vi2m2_enabled) emptyShot();   // (while it is still routed: our buffer is given back)
        m_in_shots = on;
        if (m_vi2m2_open && m_last_s0_id) routeShot();
    }

    void Vi2Surface::registerCover() {
        const u32 at = m_buf_bytes * kNumBufs;
        GrvRegisterImages241In reg{};
        reg.slot          = m_uqs_slot;
        reg.base_image_id = kCoverImage;
        // (block-linear and premultiplied whatever the overlay's own is: pitch-linear, the video capture
        // neither blends nor turns it, and the glass got a black area)
        fillBlockLinearRgba8888Desc(reg.image_desc, kCoverW, kCoverH, alignPitch(kCoverW * 4), kCoverBytes, 1);
        reg.count         = 1;
        reg.base_addr     = (static_cast<u64>(m_nvmap_handle) << 32) | at;
        reg.end_addr      = (static_cast<u64>(m_nvmap_handle) << 32) | (at + kCoverBytes - 1);
        reg.nvmap_id      = m_nvmap_handle;
        const Result rc = grvRegisterImages241(&m_grv, reg);
        m_cover_image = R_SUCCEEDED(rc);          // (without it: an empty present)
        VI2S_LOG("[vi2] screen1's cover: image 0x%x\n", rc);
    }

    void Vi2Surface::openCover() {
        m_cover_slot = 0;
        m_cover_shown = false;
        m_cover_token = kCoverToken;
        registerCover();

        const u64 name = packName8("overlay");
        Result rc = uqsOpenDisplay(&m_uqs, name, 1);
        if (R_SUCCEEDED(rc)) {
            if (R_SUCCEEDED(rc = uqsCreateLayer(&m_uqs, m_cover_token, 2, 3))) {
                if (R_SUCCEEDED(rc = uqsAttachLayer(&m_uqs, m_cover_token, name))) {
                    if (R_SUCCEEDED(rc = uqsSelectLayer(&m_uqs, name, m_endpoint_name, m_cover_token))) m_cover_name = name;
                    else uqsDetachLayer(&m_uqs, m_cover_token);
                }
                if (!m_cover_name) uqsCloseLayer(&m_uqs, m_cover_token);
            }
            if (!m_cover_name) uqsCloseDisplay(&m_uqs, name);
        }
        VI2S_LOG("[vi2] screen1's cover: layer 0x%x\n", rc);
    }

    // m_cover_slot: one the display is done with
    bool Vi2Surface::coverSlotFree() {
        u64 slots = 0;
        if (R_FAILED(uqsGetAvailability(&m_uqs, m_cover_token, &slots))) return false;
        if (!((slots >> m_cover_slot) & 1u)) m_cover_slot ^= 1u;
        return (slots >> m_cover_slot) & 1u;
    }

    void Vi2Surface::presentCover() {
        if (!m_cover_name) return;
        if (!coverSlotFree()) return;
        const Result rc = m_cover_image ? uqsPresentLayer(&m_uqs, m_cover_token, m_cover_slot, kCoverImage, kCoverW, kCoverH, nullptr)
                                        : uqsPresentNothing(&m_uqs, m_cover_token, m_cover_slot, kCoverW, kCoverH);
        if (R_SUCCEEDED(rc)) {
            m_cover_slot ^= 1u;
            m_cover_shown = true;
        }
    #if VI_LOGGING
        static Result s_last = 1;
        if (rc != s_last) VI2S_LOG("[vi2] screen1 covered: 0x%x\n", rc);
        s_last = rc;
    #endif
    }

    bool Vi2Surface::memoryInUse(size_t skipFrom, size_t skipTo) const {
        if (!m_fb_mem || !envIsSyscallHinted(0x06)) return false;   // (QueryMemory)
        const u64 base = reinterpret_cast<u64>(m_fb_mem);
        const u64 end = base + static_cast<u64>(m_buf_bytes) * kNumBufs + (m_stand_in ? 0u : kCoverBytes);
        for (u64 at = base; at < end;) {
            if (skipTo > skipFrom && at >= base + skipFrom && at < base + skipTo) { at = base + skipTo; continue; }
            MemoryInfo info{};
            u32 page = 0;
            if (R_FAILED(svcQueryMemory(&info, &page, at)) || !info.size) return false;
            if (info.device_refcount || (info.attr & MemAttr_IsDeviceMapped)) return true;
            const u64 next = info.addr + info.size;
            at = skipTo > skipFrom && at < base + skipFrom && next > base + skipFrom ? base + skipFrom : next;
        }
        return false;
    }

    bool Vi2Surface::nameTaken() const {
        TipcService root{}, grv{}, quick{};
        bool taken = false;
        if (R_FAILED(openTipcService("vi2:v", &root))) return false;
        if (R_SUCCEEDED(grvOpenSelector(&root, 7, &grv))) {
            u32 slot = 0;
            const Result rc = grvCreateUserQuick(&grv, m_client_id, 0, &quick, &slot);
            taken = rc == kNameTaken;
            if (R_SUCCEEDED(rc)) {
                (void)grvDestroyUserQuick(&grv, slot);
                tipcClose(&quick);
            }
            tipcClose(&grv);
        }
        tipcClose(&root);
        return taken;
    }

    bool Vi2Surface::stillHeld(u32 looks, size_t skipFrom, size_t skipTo) {
        // (With the screenshots' layer the name stays taken until this process ends, and is free for the
        // next one: nothing to be told from it. The memory says whether the screen still has a picture.)
        bool taken = !m_shot_used, used = true;
        u32 n = 0;
        for (; n < looks; ++n) {
            if (n) svcSleepThread(kRefreshNs);
            if (taken) taken = nameTaken();
            if (used)  used  = memoryInUse(skipFrom, skipTo);
            if (!taken && (!used || m_always_mapped)) break;
        }
        VI2S_LOG("[vi2] closed: name %s, memory %s (looked %u times)\n", taken ? "TAKEN" : "free",
                 used ? "mapped" : "free", n < looks ? n + 1 : n);
        return taken || (used && !m_always_mapped);
    }

    // screen0 and screen1 go back to the system when our route goes off, and with them what we
    // showed there. Nobody else draws on screen2: it keeps the last picture it was given, and with
    // it our surface, its name and memory, after everything of ours is closed. So the last thing
    // it gets is no picture at all, while it is still shown (as libounce's window does it). Hiding
    // did that already (emptyOutside); if not, the route goes on again for it, and the system's own
    // overlays (quick settings) are off the screen that long.
    void Vi2Surface::closeOutside() {
        Result r0 = 0, rc0 = 0;
        if (m_was_shown && !m_emptied) {
            const bool on = m_vi2m2_enabled;
            if (!on) setRouteEnabled(true, m_prefer_home);
            for (u32 i = 0; i < 6 && nextBufferFree() == 0; ++i) svcSleepThread(kRefreshNs / 2);
            r0 = uqsPresentNothing(&m_uqs, m_layer_token, m_cur_buf, frameWidth(), frameHeight());
            for (u32 i = 0; m_cover_shown && i < 6 && !coverSlotFree(); ++i) svcSleepThread(kRefreshNs / 2);
            if (m_cover_shown)
                rc0 = uqsPresentNothing(&m_uqs, m_cover_token, m_cover_slot, kCoverW, kCoverH);
            svcSleepThread(3 * kRefreshNs);
        }
        // Emptied as it was hidden, the display holds nothing of ours any more: one refresh, before
        // the surface goes (below), is enough. Otherwise one after each step.
        const auto settle = [&] { if (!m_emptied) svcSleepThread(kRefreshNs); };
        // (the order of libounce's window: detached before its selection is cleared)
        if (m_cover_name) {
            uqsDetachLayer(&m_uqs, m_cover_token);
            uqsClearLayerSelection(&m_uqs, m_cover_name, m_endpoint_name);
        }
        const Result r1 = m_layer_attach ? uqsDetachLayer(&m_uqs, m_layer_token) : 0;
        const Result r2 = m_layer_select ? uqsClearLayerSelection(&m_uqs, m_display_name, m_endpoint_name) : 0;
        settle();
        if (m_vi2m2_open) {
            (void)m2RouteScreen(&m_vi2m2, packName8("screen2"), kUqsKind, kNoClientId);
            if (m_was_shown) settle();
            if (m_vi2m2_enabled && R_SUCCEEDED(m2SetEnabled(&m_vi2m2, false)))
                m_vi2m2_enabled = false;
        }
        if (m_cover_name) uqsCloseLayer(&m_uqs, m_cover_token);
        const Result r3 = m_layer_open ? uqsCloseLayer(&m_uqs, m_layer_token) : 0;
        settle();
        if (m_cover_name) uqsCloseDisplay(&m_uqs, m_cover_name);
        m_cover_name = 0;
        const Result r4 = m_display_open ? uqsCloseDisplay(&m_uqs, m_display_name) : 0;
        m_layer_attach = m_layer_select = m_layer_open = m_display_open = false;

        // The surface and the memory, asked again while the display is still busy with them
        Result rq = 0, rm = m_nvmap_ok ? 1 : 0;
        bool quickGone = false;
        u32 tries = 0;
        for (; tries < 12; ++tries) {
            svcSleepThread(kRefreshNs);
            if (!quickGone) {
                rq = grvDestroyUserQuick(&m_grv, m_uqs_slot);
                quickGone = R_SUCCEEDED(rq);
            }
            if (rm) rm = grvNvmapFreeKeyed(&m_grv, kGrvProcKey, m_nvmap_handle);
            if (quickGone && !rm) break;
        }
        VI2S_LOG("[vi2] screen2 closed: empty 0x%x 0x%x%s, detach 0x%x, clear 0x%x, layer 0x%x, display 0x%x, surface 0x%x, "
                 "memory 0x%x, %u more tries\n", r0, rc0, m_emptied ? " (when hidden)" : m_was_shown ? "" : " (never shown)", r1, r2, r3, r4, rq, rm, tries);
        (void)r0; (void)rc0; (void)r1; (void)r2; (void)r3; (void)r4;
        m_nvmap_ok = false;
        m_nvmap_handle = 0;
        tipcClose(&m_uqs);
        m_uqs_open = false;
        m_outside = false;
    }

    // The picture shown given back means the display took the empty present after it.
    bool Vi2Surface::emptyOutside() {
        const auto wait = [](auto&& isFree) {
            for (int i = 0; i < 25 && !isFree(); ++i) svcSleepThread(2'000'000);
            return isFree();
        };
        const auto layerFree = [&] { return nextBufferFree() == 1; };
        const auto coverFree = [&] {
            u64 slots = 0;
            return R_SUCCEEDED(uqsGetAvailability(&m_uqs, m_cover_token, &slots)) && ((slots >> m_cover_slot) & 1u);
        };
        if (!layerFree() || R_FAILED(uqsPresentNothing(&m_uqs, m_layer_token, m_cur_buf, frameWidth(), frameHeight())))
            return false;
        m_cur_buf ^= 1u;
        if (m_cover_shown) {
            if (!coverSlotFree() || R_FAILED(uqsPresentNothing(&m_uqs, m_cover_token, m_cover_slot, kCoverW, kCoverH)))
                return false;
            m_cover_slot ^= 1u;
        }
        return wait(layerFree) && (!m_cover_shown || wait(coverFree));
    }

    // Another surface shown on screen2 makes it drop the one before. An empty one, on memory in the
    // middle of ours: should it stay there itself, the next overlay's own buffers cover that part
    // (its image ends before it, its other memory starts after), and showing them drops it.
    void Vi2Surface::takeOver(size_t& from, size_t& to) {
        from = to = 0;
        const u32 need = bufferBytesFor(kWidth, kHeight);
        const u32 have = m_buf_bytes * kNumBufs;
        if (!m_fb_mem || have < need) return;
        Vi2Surface next;
        next.m_stand_in = next.m_want_outside = true;
        from = ((have - need) / 2) & ~size_t{0xFFFF};
        to = from + need;
        next.m_fb_mem = m_fb_mem + from;
        next.m_fb_cap = need;
        const Result rc = next.initialize(m_log_fn, m_log_user);
        Result rp = rc;
        if (R_SUCCEEDED(rc) && next.m_outside) {
            rp = next.presentFrame();
            next.setRouteEnabled(true, m_prefer_home);
            svcSleepThread(4 * kRefreshNs);
        }
        VI2S_LOG("[vi2] an empty surface takes over screen2: rc=0x%x, present 0x%x\n", rc, rp);
        (void)rp;
        next.shutdown();
        next.m_fb_mem = nullptr;
    }

    // Whether the display really let go, once our sessions are closed too. What closing on screen1
    // leaves in the same process tells whether being mapped still means anything by then.
    void Vi2Surface::checkClosed(bool wasOutside) {
        if (!wasOutside) {
            bool used = memoryInUse();
            for (u32 n = 1; used && n < 6; ++n) {
                svcSleepThread(kRefreshNs);
                used = memoryInUse();
            }
            m_always_mapped = used;
            VI2S_LOG("[vi2] closed on screen1: memory %s\n", used ? "still mapped" : "free");
            return;
        }
        if (!stillHeld(8)) return;
        size_t from = 0, to = 0;
        takeOver(from, to);
        if (stillHeld(20, from, to)) {
            VI2S_LOG("[vi2] LEFT BEHIND on screen2\n");
            m_left_behind  = true;
            m_want_outside = false;
        }
    }

    void Vi2Surface::shutdown() {
        closeShot();
        const bool wasOutside = m_ready && m_outside;
        const bool check = m_ready && !m_stand_in && (wasOutside || m_want_outside);   // (screen1: only on the way to screen2)
        if (m_outside && m_uqs_open && m_grv_open)
            closeOutside();                       // (what is left of it is closed below)
        if (m_vi2m2_open) {
            if (m_vi2m2_enabled) {
                m2SetEnabled(&m_vi2m2, false);
                m_vi2m2_enabled = false;
            }
            tipcClose(&m_vi2m2);
            m_vi2m2_open = false;
        }
        if (m_vi2m2_root_open) {
            tipcClose(&m_vi2m2_root);
            m_vi2m2_root_open = false;
        }
        if (m_uqs_open) {
            if (m_layer_select) {
                uqsClearLayerSelection(&m_uqs, m_display_name, m_endpoint_name);
                m_layer_select = false;
            }
            if (m_layer_attach) {
                uqsDetachLayer(&m_uqs, m_layer_token);
                m_layer_attach = false;
            }
            if (m_layer_open) {
                uqsCloseLayer(&m_uqs, m_layer_token);
                m_layer_open = false;
            }
            if (m_display_open) {
                uqsCloseDisplay(&m_uqs, m_display_name);
                m_display_open = false;
            }
        }
        if (m_notif_event != INVALID_HANDLE) {
            svcCloseHandle(m_notif_event);
            m_notif_event = INVALID_HANDLE;
        }
        if (m_grv_open) {
            if (m_nvmap_ok) {
                const Result rc = grvNvmapFreeKeyed(&m_grv, kGrvProcKey, m_nvmap_handle);
                if (R_FAILED(rc)) VI2S_LOG("[vi2] memory not given back: rc=0x%08x\n", rc);
                m_nvmap_handle = 0;
                m_nvmap_ok = false;
            }
            if (m_uqs_open) {
                const Result rc = grvDestroyUserQuick(&m_grv, m_uqs_slot);
                if (R_FAILED(rc)) VI2S_LOG("[vi2] surface not given back: rc=0x%08x\n", rc);
            }
            grvUnbindProcessKeyed(&m_grv, kGrvProcKey);
        }
        if (m_uqs_open) {
            tipcClose(&m_uqs);
            m_uqs_open = false;
        }
        if (m_grv_open) {
            tipcClose(&m_grv);
            m_grv_open = false;
        }
        if (m_vi2v_open) {
            tipcClose(&m_vi2v_root);
            m_vi2v_open = false;
        }
        if (check)
            checkClosed(wasOutside);
        if (m_fb_mem && !m_reserve && !m_stand_in)   // (a set-aside block stays for the next initialize)
            releaseMemory();
        m_ready = false;
    }

    void Vi2Surface::releaseMemory() {
        if (m_fb_mem) {
            std::free(m_fb_mem);
            m_fb_mem = nullptr;
            m_fb_cap = 0;
        }
    }

    void Vi2Surface::refreshScreen0(bool prefer_home) {
        m_prefer_home = prefer_home;
        if (!m_vi2m2_open)
            return;
        
        u64 app_pid = 0;
        u64 adraw_pid = 0;
        u64 qlaunch_pid = 0;

        if (R_SUCCEEDED(pmdmntInitialize())) {
            if (R_FAILED(pmdmntGetApplicationProcessId(&app_pid)))
                app_pid = 0;
            (void)pmdmntGetProcessId(&adraw_pid, 0x0400000000000072ULL);
            (void)pmdmntGetProcessId(&qlaunch_pid, 0x0400000000001000ULL);
            pmdmntExit();
        }
        
        if (adraw_pid) m_comp_pid = adraw_pid;

        // No application only once none has been seen for a second: a single failed read
        // looked like the game closing and launching again (taken as "the game is in front").
        const u64 nowMs = armTicksToNs(armGetSystemTick()) / 1000000ULL;
        if (app_pid)
            m_app_seen_ms = nowMs;
        else if (m_last_app_pid && nowMs - m_app_seen_ms < 1000)
            app_pid = m_last_app_pid;
        m_last_app_pid = app_pid;
        const bool home = prefer_home || !app_pid;
        if (home && m_home_in_front && (m_ask_front || m_vi2m2_enabled))
            m_menu_front = m_home_in_front();
        // As the system has it: a game is on screen0 itself. Anything else is the compositor's: the
        // Home Menu as its input (ind0), and likewise the game while the lock screen is up or going.
        // On screen0 itself the Home Menu froze, with no input the unlock didn't finish, and after the
        // Album its last picture was still there. Another applet has no input from here.
        const bool composed = adraw_pid && (m_composed || (home && m_menu_front));
        const u64 in_id = !composed ? kNoClientId : home ? qlaunch_pid : app_pid;
        const u64 s0_id = !home && !composed ? app_pid : adraw_pid ? adraw_pid : qlaunch_pid;
        if (in_id != 0 && in_id != m_last_in_id && R_SUCCEEDED(m2RouteScreen(&m_vi2m2, packName8("ind0"), kUqsKind, in_id)))
            m_last_in_id = in_id;
        if (s0_id != 0 && s0_id != m_last_s0_id) {
            const Result rc = m2RouteScreen(&m_vi2m2, packName8("screen0"), kUqsKind, s0_id);
            if (R_SUCCEEDED(rc)) {
                if (m_vi2m2_enabled)   // (shown: what is behind the overlay now)
                    VI2S_LOG("[vi2] behind the overlay: %s (pid %llu)\n",
                         s0_id == app_pid ? "the application" : "the Home Menu",
                         static_cast<unsigned long long>(s0_id));
                m_last_s0_id = s0_id;
                // (what goes with screen0, all to the same one: am's group of it)
                static constexpr const char* kWithScreen0[] = {
                    "trans0", "capture1", "capture3", "capture4", "rtc0", "rtc1", "rtc2", "player0", "player1",
                    "player2", "player3", "#depv0", "#depv1", "#depv2", "#depovl0", "#depovl1", "null"
                };
                [[maybe_unused]] u32 failed = 0;
                for (const char* const name : kWithScreen0)
                    if (R_FAILED(m2RouteScreen(&m_vi2m2, packName8(name), kUqsKind, s0_id))) ++failed;
                VI2S_LOG("[vi2] screen0's group: pid %llu (%u refused), input %lld%s\n", static_cast<unsigned long long>(s0_id),
                         failed, m_last_in_id == kNoClientId ? -1LL : static_cast<long long>(m_last_in_id), composed ? ", composed" : "");
                routeShot();
            #if VI_LOGGING
                m_s0_fail_id = 0;
            #endif
            }
        #if VI_LOGGING
            else if (s0_id != m_s0_fail_id) {   // (retried every 250 ms; logged once)
                VI2S_LOG("[vi2] routing %s (pid %llu) behind the overlay failed: rc=0x%08x\n",
                     s0_id == app_pid ? "the application" : "the Home Menu",
                     static_cast<unsigned long long>(s0_id), rc);
                m_s0_fail_id = s0_id;
            }
        #endif
        }
    }

    void Vi2Surface::setRouteEnabled(bool enable, bool prefer_home) {
        if (!m_vi2m2_open || enable == m_vi2m2_enabled)
            return;
        if (enable) {
            m_emptied = false;
            m_last_s0_id = m_last_in_id = 0;
            m_ask_front = true;
            refreshScreen0(prefer_home);
            m_ask_front = false;
            if (m_outside) {
                // (asked again at every showing: nothing else may have taken them meanwhile)
                // screen1 is the system's own (quick settings, GameChat, the lock screen), under the overlay; covered
                // only if its compositor isn't there
                m_system_under = m_comp_pid && R_SUCCEEDED(m2RouteScreen(&m_vi2m2, packName8("screen1"), kUqsKind, m_comp_pid));
                const Result r1 = m_system_under ? 0 : m2RouteScreen(&m_vi2m2, packName8("screen1"), kUqsKind, m_client_id);
                const Result r2 = m2RouteScreen(&m_vi2m2, packName8("screen2"), kUqsKind, m_client_id);
                VI2S_LOG("[vi2] shown on screen2 (routes 0x%x 0x%x), screen1: %s\n", r1, r2, m_system_under ? "the system's" : "covered");
                (void)r1; (void)r2;
                if (!m_system_under) presentCover();
            }
        }
        const Result rc = m2SetEnabled(&m_vi2m2, enable);
        if (R_SUCCEEDED(rc))
            m_vi2m2_enabled = enable;
        if (enable && m_outside && !m_system_under) presentCover();   // (and as it is on screen)
        m_was_shown = m_was_shown || enable;
        if (!enable)
            m_route_off_ns = armTicksToNs(armGetSystemTick());
    }

    void Vi2Surface::clearAndHide(bool quick) {
        if (m_ready && m_fb_mem) {
            const auto waitFree = [&] {
                for (int i = 0; !quick && i < 25 && nextBufferFree() == 0; ++i) svcSleepThread(2'000'000);
                return nextBufferFree() != 0;
            };
            [[maybe_unused]] bool free = waitFree();
            if (!quick && m_vi2m2_enabled) emptyShot();
            // On screen2 no picture at all does it in one go: once the one shown is given back,
            // nothing of ours is left there, and the next showing draws both buffers whole.
            if (!quick && free && m_outside && m_vi2m2_enabled) {
                if ((m_emptied = emptyOutside())) {
                    setRouteEnabled(false);
                    return;
                }
                free = waitFree();
            }
            std::memset(m_fb_mem + static_cast<size_t>(m_cur_buf) * m_buf_bytes, 0, m_buf_bytes);
            m_hiding = true;       // (not in screenshots: emptied above)
            [[maybe_unused]] const Result rc = presentFrame();
            m_hiding = false;
            [[maybe_unused]] const bool shown = waitFree();   // (the buffer before it is given back: it is on screen)

            // (the other one too: whichever the screen keeps, there is nothing in it)
            u8* other = m_fb_mem + static_cast<size_t>(m_cur_buf) * m_buf_bytes;
            std::memset(other, 0, m_buf_bytes);
            armDCacheFlush(other, m_buf_bytes);
            if (!quick && (!free || !shown || R_FAILED(rc)))
                VI2S_LOG("[vi2] hidden with the display late: buffer free %d, present 0x%x, on screen %d\n", free, rc, shown);
        }
        setRouteEnabled(false);
    }

    void Vi2Surface::waitRouteOff() const {
        constexpr u64 kTwoRefreshesNs = 34'000'000ULL;   // (60 Hz)
        if (!m_route_off_ns || m_emptied) return;        // (emptied: it gave both buffers back before)
        const u64 since = armTicksToNs(armGetSystemTick()) - m_route_off_ns;
        if (since < kTwoRefreshesNs)
            svcSleepThread(static_cast<s64>(kTwoRefreshesNs - since));
    }

    int Vi2Surface::nextBufferFree() {
        if (!m_ready)
            return -1;
        u64 slots = 0;
        if (R_FAILED(uqsGetAvailability(&m_uqs, m_layer_token, &slots)))
            return -1;
    #if VI_LOGGING
        m_last_slots = slots;   // (for the log)
    #endif
        return ((slots >> m_cur_buf) & 1u) ? 1 : 0;
    }

    u32 Vi2Surface::refreshHz() {
        if (!m_ready)
            return 0;
        u64 word = 0;
        const Result rc = uqsGetRefreshWord(&m_uqs, m_display_name, &word);
    #if VI_LOGGING
        static u64 s_lastWord = ~0ULL;
        if (word != s_lastWord) VI2S_LOG("[vi2] refresh rate: rc=0x%08x word 0x%llx\n", rc, static_cast<unsigned long long>(word));
        s_lastWord = word;
    #endif
        if (R_FAILED(rc))
            return 0;
        return (word & 1u) ? 60 : (word & 2u) ? 120 : 0;
    }

    uint32_t* Vi2Surface::beginFrame(uint32_t* out_stride_px) {
        if (out_stride_px) *out_stride_px = pitch() / 4u;
        if (!m_ready || !m_fb_mem) return nullptr;
        return reinterpret_cast<uint32_t*>(m_fb_mem + static_cast<size_t>(m_cur_buf) * m_buf_bytes);
    }

    Result Vi2Surface::presentFrame(bool flush) {
        if (!m_ready || !m_fb_mem)
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);

        if (flush) {
            u8* buf = m_fb_mem + static_cast<size_t>(m_cur_buf) * m_buf_bytes;
            armDCacheFlush(buf, m_buf_bytes);
        }

        u64 avail_slots = 0;
        const u32 image_id = 1u + static_cast<u32>(m_cur_buf);
        const Result rc = uqsPresentLayer(&m_uqs, m_layer_token, m_cur_buf, image_id,
                                          frameWidth(), frameHeight(), &avail_slots);
        m_presented = m_presented || R_SUCCEEDED(rc);
        m_emptied   = false;
        if (m_shot_open && m_in_shots && !m_hiding && R_SUCCEEDED(rc) &&
            R_SUCCEEDED(uqsPresentLayer(&m_uqs, kShotToken, m_cur_buf, image_id, frameWidth(), frameHeight(), nullptr)))
            m_shot_shown = true;
    #if VI_LOGGING
        ++m_present_count;      // (for the log)
    #endif
        m_cur_buf ^= 1u;
        return rc;
    }

} // namespace ult

#endif // ULTRAHAND_OUNCE_BACKEND
