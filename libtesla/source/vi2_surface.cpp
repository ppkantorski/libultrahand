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
 *  Copyright (c) 2026 ppkantorski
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

        rc = grvCreateUserQuick(&m_grv, kUqsClientId, 0, &m_uqs, &m_uqs_slot);
        if (R_FAILED(rc)) {
            VI2S_LOG("[vi2] create UserQuick failed rc=0x%08x\n", rc);
            shutdown();
            return rc;
        }
        m_uqs_open = true;

        // Framebuffer MUST come from MemType_Heap (aligned_alloc), never static .bss.
        // The set-aside block when there is one (see setReserve), kept from before if it fits.
        const uint32_t allocBytes = totalBytes > m_reserve ? totalBytes : m_reserve;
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
        std::memset(m_fb_mem, 0, totalBytes);
        armDCacheFlush(m_fb_mem, totalBytes);

        rc = grvNvmapAllocKeyed(&m_grv, kGrvProcKey, reinterpret_cast<u64>(m_fb_mem),
                                totalBytes, &m_nvmap_handle);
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
                (void)m2RouteScreen(&m_vi2m2, packName8("screen1"), kUqsKind, kUqsClientId);
                (void)m2RouteScreen(&m_vi2m2, packName8("screen2"), kUqsKind, kUqsClientId);
            }
        }

        static const char* kCandidates[] = { "overlay", "overlay0" };
        m_endpoint_name = packName8("default");
        m_layer_token   = 0x4B484F5600000001ULL;

        bool opened = false;
        for (const char* cname : kCandidates) {
            const u64 dname = packName8(cname);
            rc = uqsOpenDisplay(&m_uqs, dname, 1);
            if (R_FAILED(rc)) continue;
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
            opened = true;
            VI2S_LOG("[vi2] ready on display '%s'\n", cname);
            break;
        }

        if (!opened) {
            shutdown();
            return R_FAILED(rc) ? rc : MAKERESULT(Module_Libnx, LibnxError_NotFound);
        }

        m_cur_buf       = 0;
        m_present_count = 0;
        m_ready         = true;
        return 0;
    }

    void Vi2Surface::shutdown() {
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
                grvNvmapFreeKeyed(&m_grv, kGrvProcKey, m_nvmap_handle);
                m_nvmap_handle = 0;
                m_nvmap_ok = false;
            }
            if (m_uqs_open) {
                grvDestroyUserQuick(&m_grv, m_uqs_slot);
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
        if (m_fb_mem && !m_reserve)   // (a set-aside block stays for the next initialize)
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
        
        // No application only once none has been seen for a second: a single failed read
        // looked like the game closing and launching again (taken as "the game is in front").
        const u64 nowMs = armTicksToNs(armGetSystemTick()) / 1000000ULL;
        if (app_pid)
            m_app_seen_ms = nowMs;
        else if (m_last_app_pid && nowMs - m_app_seen_ms < 1000)
            app_pid = m_last_app_pid;
        m_last_app_pid = app_pid;
        const u64 home_id = (adraw_pid != 0) ? adraw_pid : qlaunch_pid;
        const u64 s0_id   = (!prefer_home && app_pid != 0) ? app_pid : home_id;
        if (s0_id != 0 && s0_id != m_last_s0_id) {
            const Result rc = m2RouteScreen(&m_vi2m2, packName8("screen0"), kUqsKind, s0_id);
            if (R_SUCCEEDED(rc)) {
                if (m_vi2m2_enabled)   // (shown: what is behind the overlay now)
                    VI2S_LOG("[vi2] behind the overlay: %s (pid %llu)\n",
                         s0_id == app_pid ? "the application" : "the Home Menu",
                         static_cast<unsigned long long>(s0_id));
                m_last_s0_id = s0_id;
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
            m_last_s0_id = 0;
            refreshScreen0(prefer_home);
        }
        const Result rc = m2SetEnabled(&m_vi2m2, enable);
        if (R_SUCCEEDED(rc))
            m_vi2m2_enabled = enable;
        if (!enable)
            m_route_off_ns = armTicksToNs(armGetSystemTick());
    }

    void Vi2Surface::waitRouteOff() const {
        constexpr u64 kTwoRefreshesNs = 34'000'000ULL;   // (60 Hz)
        if (!m_route_off_ns) return;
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
    #if VI_LOGGING
        ++m_present_count;      // (for the log)
    #endif
        m_cur_buf ^= 1u;
        return rc;
    }

} // namespace ult

#endif // ULTRAHAND_OUNCE_BACKEND
