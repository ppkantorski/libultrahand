/********************************************************************************
 * File: ounce_capture.cpp
 * Description:
 *   See ounce_capture.hpp. The order of the requests is OunceDVR's
 *   (https://github.com/calbeeb/OunceDVR, stream-module/source/main.c, MIT).
 *
 *  Licensed under both GPLv2 and CC-BY-4.0
 *  Copyright (c) 2026-2027 ppkantorski
 ********************************************************************************/
#ifdef __SWITCH2__

#include <arm_neon.h>
#include <ounce_capture.hpp>
#include <vi2_capture_tipc.h>
#include <cstdlib>
#include <cstring>
#include <malloc.h>

namespace ult {
    namespace {
        constexpr u64 kStream = POC_VI2_FOURCC_TRA1;   // what is on the screen, whole
        constexpr u64 kTarget = 1;
        constexpr u64 kPictureWaitNs = 300'000'000ULL;
        constexpr u64 kPictureLookNs = 20'000'000ULL;

        void closeSession(Handle& h) {
            if (h == INVALID_HANDLE) return;
            poc_tls_put_u64(armGetTls(), 0, POC_TIPC_TYPE_CLOSE);
            svcSendSyncRequest(h);
            svcCloseHandle(h);
            h = INVALID_HANDLE;
        }

        void closeHandle(Handle& h) {
            if (h != INVALID_HANDLE) svcCloseHandle(h);
            h = INVALID_HANDLE;
        }

    }

    bool OunceCapture::send(Handle session, u32 at) {
        m_at = at;
        m_answer = 0;
        m_rc = svcSendSyncRequest(session);
        return R_SUCCEEDED(m_rc);
    }

    bool OunceCapture::check(u32 answer) {
        m_answer = answer;
        return answer == 0;
    }

    bool OunceCapture::result() { return check(poc_parse_result(armGetTls())); }

    // Memory lent to the service is ours again once it is done with it. It must not be freed before:
    // after half a second it is left alone instead.
    void OunceCapture::freeLent(u8*& memory) {
        u8* const p = memory;
        memory = nullptr;
        for (int i = 0; p && i < 100; ++i) {
            MemoryInfo info = {};
            u32 page = 0;
            if (R_SUCCEEDED(svcQueryMemory(&info, &page, reinterpret_cast<u64>(p))) &&
                (info.perm & Perm_Rw) == Perm_Rw && !(info.attr & MemAttr_IsBorrowed)) {
                std::free(p);
                return;
            }
            svcSleepThread(5'000'000);
        }
    }

    bool OunceCapture::open() {
        void* const tls = armGetTls();
        close();
        m_w = kW * kPer;
        m_h = kH * kPer;
        m_slot = 0;
        m_at = 1;
        m_answer = 0;
        // (a forbidden system call ends the process: asked first)
        m_rc = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        if (!envIsSyscallHinted(0x15) || !envIsSyscallHinted(0x06)) return false;   // CreateTransferMemory, QueryMemory
        if (R_FAILED(m_rc = smGetServiceOriginal(&m_root, smEncodeName(POC_GSV_T_SERVICE)))) return false;

        u64 cookie = 0;
        poc_pack_gsv_t_open(tls, POC_GSV3_POOL_SELECTOR, POC_GSV_T_PARAM5_FULL);
        if (!send(m_root, 2) || !check(poc_parse_gsv_t_open(tls, &m_user, &cookie))) return false;

        m_at = 3;
        m_rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        m_bitmap = static_cast<u8*>(memalign(0x100, 0x100));
        m_userMemory = static_cast<u8*>(memalign(0x1000, POC_USER_TMEM_SIZE));
        if (!m_bitmap || !m_userMemory) return false;
        std::memset(m_userMemory, 0, POC_USER_TMEM_SIZE);
        if (R_FAILED(m_rc = svcCreateTransferMemory(&m_userTransfer, m_userMemory, POC_USER_TMEM_SIZE, Perm_None))) return false;
        poc_pack_user_init(tls, POC_CUR_PROCESS_HANDLE, m_userTransfer, cookie, POC_USER_TMEM_SIZE);
        if (!send(m_user, 4) || !result()) return false;
        poc_pack_user_bind_proc(tls, POC_CUR_PROCESS_HANDLE);
        if (!send(m_user, 5) || !result()) return false;
        poc_pack_cmd0(tls, 0xda);
        if (!send(m_user, 6) || !check(poc_parse_handle_reply(tls, &m_quick))) return false;
        poc_pack_cmd0(tls, 0x11);
        if (!send(m_quick, 7) || !result()) return false;
        poc_pack_cmd_u32(tls, 0x25, 1);
        if (!send(m_quick, 8) || !result()) return false;
        poc_pack_cmd_u32(tls, 0x26, 0);
        if (!send(m_quick, 9) || !check(poc_parse_handle_reply(tls, &m_done))) return false;
        poc_pack_0083_open_vi2_cap(tls, POC_VI2_ROLE_TRA1);
        if (!send(m_user, 10) || !check(poc_parse_handle_reply(tls, &m_capture))) return false;
        m_capturing = true;

        // The picture's memory. All three slots use the same: one picture is taken at a time.
        PocSurfaceDesc desc;
        u64 needed = 0, align = 0;
        poc_surface_desc_init_nv12(&desc, static_cast<u16>(m_w), static_cast<u16>(m_h));
        poc_pack_0083_query_nv12_size(tls, &desc, 1);
        if (!send(m_user, 11) || !check(poc_parse_query_surface_size(tls, &needed, &align))) return false;
        m_stride = (m_w + 0xFFu) & ~0xFFu;
        m_chromaAt = (m_stride * ((m_h + 3u) & ~3u) + 0x3FFu) & ~0x3FFu;
        if (align < 0x1000) align = 0x1000;
        m_at = 12;
        m_rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        if ((align & (align - 1)) || needed < m_chromaAt + m_stride * (m_h / 2) || needed > 0x600000 || align > 0x100000) return false;
        m_pictureBytes = static_cast<u32>((needed + align - 1) & ~(align - 1));
        m_picture = static_cast<u8*>(memalign(align, m_pictureBytes));
        if (!m_picture) return false;
        std::memset(m_picture, 0, m_pictureBytes);
        armDCacheFlush(m_picture, m_pictureBytes);
        if (R_FAILED(m_rc = svcCreateTransferMemory(&m_pictureTransfer, m_picture, m_pictureBytes, Perm_Rw))) return false;
        poc_pack_alloc_mempool(tls, 3, m_pictureBytes);
        if (!send(m_user, 13) || !check(poc_parse_u32_reply(tls, &m_pool))) return false;
        poc_pack_map_mempool_tmem(tls, m_pictureTransfer, m_pool, m_pictureBytes, 0);
        if (!send(m_user, 14) || !result()) return false;
        poc_pack_0083_alloc_nv12_surface(tls, &desc, 1, m_pool);
        if (!send(m_user, 15) || !check(poc_parse_u32_reply(tls, &m_surface))) return false;

        poc_pack_cmd0(tls, 0x11);
        if (!send(m_capture, 16) || !result()) return false;
        const u32 slots = poc_tls_get_u32(tls, 0x0c);
        poc_pack_cmd_u32(tls, 0x1b, slots);
        if (!send(m_capture, 17) || !check(poc_parse_handle_reply(tls, &m_release))) return false;
        poc_pack_vi2_reg_target(tls, kTarget, kSlots, 1);
        if (!send(m_capture, 18) || !result()) return false;
        m_target = true;
        poc_pack_vi2_reg_stream(tls, kStream, 1);
        if (!send(m_capture, 19) || !result()) return false;
        m_stream = true;
        return true;
    }

    bool OunceCapture::waitFence() {
        void* const tls = armGetTls();
        PocSyncFence fence;
        static_assert(sizeof(fence) == sizeof(m_fence));
        std::memcpy(&fence, m_fence, sizeof(fence));
        if (!fence.syncpt_id_inv) return true;
        u64 count = 0;
        const auto reached = [&](u32 at) -> int {   // 1 yes, 0 not yet, -1 the request failed
            poc_pack_quick_read_syncpt(tls, fence.syncpt_id_inv);
            if (!send(m_quick, at) || !check(poc_parse_quick_read_syncpt(tls, &count))) return -1;
            return static_cast<s32>(static_cast<u32>(count) - static_cast<u32>(fence.threshold)) >= 0;
        };
        if (const int r = reached(21)) return r > 0;
        svcResetSignal(m_done);
        poc_pack_quick_wait_fence(tls, 0, &fence);
        if (!send(m_quick, 22) || !result()) return false;
        const int r = reached(23);
        if (r < 0) return false;
        if (!r) {
            // The signal can be missed (every ten seconds or so): the count is looked at again
            // after each part of the wait, so that costs milliseconds and not the picture
            const u64 until = armTicksToNs(armGetSystemTick()) + kPictureWaitNs;
            for (;;) {
                const Result rc = svcWaitSynchronizationSingle(m_done, kPictureLookNs);
                if (R_SUCCEEDED(rc)) break;
                const int now = reached(23);
                if (now < 0) return false;
                if (now) { ++m_missed; break; }
                if (armTicksToNs(armGetSystemTick()) >= until) {
                    m_at = 24;
                    m_rc = rc;
                    break;
                }
            }
        }
        svcResetSignal(m_done);
        return R_SUCCEEDED(m_rc);
    }

    bool OunceCapture::take() {
        if (!m_stream) return false;
        void* const tls = armGetTls();
        PocVi2CaptureRequest request = {};
        request.surface_id = m_surface;
        request.target_buf_slot = static_cast<u8>(m_slot);
        request.target_id = kTarget;
        poc_pack_vi2_queue_capture(tls, kStream, &request);
        PocSyncFence fence = {};
        if (!send(m_capture, 20) || !check(poc_parse_fence_reply(tls, &fence))) return false;
        std::memcpy(m_fence, &fence, sizeof(fence));
        if (!waitFence()) return false;
        poc_pack_vi2_get_frame_info(tls, kTarget, static_cast<u8>(m_slot));
        PocVi2CaptureFrameInfo info = {};
        if (!send(m_capture, 25) || !check(poc_parse_vi2_frame_info(tls, &info)) || !check(info.capture_result)) return false;
        if (R_SUCCEEDED(svcWaitSynchronizationSingle(m_release, 0))) {
            svcResetSignal(m_release);
            poc_pack_vi2_drain_release(tls, m_bitmap, 0x80);
            svcSendSyncRequest(m_capture);
        }
        m_slot = (m_slot + 1) % kSlots;
        return true;
    }

    // NV12 (BT.709, 16..235). Only the cache lines of those cells are dropped first.
    void OunceCapture::cells(u32 x0, u32 x1, u32 y0, u32 y1, u8* rgb) const {
        static_assert(kPer == 4 && kW % 8 == 0, "written for 4x4 pixels, 8 cells at a time");
        x0 &= ~7u;
        x1 = (x1 + 7u) & ~7u;
        const u8* const chroma = m_picture + m_chromaAt;
        const auto drop = [&](const u8* plane, u32 r0, u32 r1) {
            for (u32 y = r0; y < r1; ++y) {
                const uintptr_t row = reinterpret_cast<uintptr_t>(plane) + static_cast<size_t>(y) * m_stride;
                for (uintptr_t p = (row + x0 * kPer) & ~uintptr_t{63}; p < row + x1 * kPer; p += 64)
                    __asm__ __volatile__("dc civac, %0" : : "r"(p) : "memory");
            }
        };
        drop(m_picture, y0 * 4, y1 * 4);
        drop(chroma, y0 * 2, y1 * 2);
        __asm__ __volatile__("dsb sy" : : : "memory");

        for (u32 y = y0; y < y1; ++y) {
            const u8* const l = m_picture + static_cast<size_t>(y) * 4 * m_stride + x0 * 4;
            const u8* const c = chroma + static_cast<size_t>(y) * 2 * m_stride + x0 * 4;
            u8* out = rgb + (y * kW + x0) * 3;
            for (u32 x = 0; x < (x1 - x0) * 4; x += 32, out += 24) {
                // Sums of 16 luma and of 4 of each chroma
                uint16x8_t a = vdupq_n_u16(0), b = vdupq_n_u16(0);
                for (u32 k = 0; k < 4; ++k) {
                    a = vpadalq_u8(a, vld1q_u8(l + k * m_stride + x));
                    b = vpadalq_u8(b, vld1q_u8(l + k * m_stride + x + 16));
                }
                const uint8x16x2_t c0 = vld2q_u8(c + x), c1 = vld2q_u8(c + m_stride + x);
                const int16x8_t yy = vreinterpretq_s16_u16(vpaddq_u16(a, b));
                const int16x8_t u = vsubq_s16(vreinterpretq_s16_u16(vpadalq_u8(vpaddlq_u8(c0.val[0]), c1.val[0])), vdupq_n_s16(512));
                const int16x8_t v = vsubq_s16(vreinterpretq_s16_u16(vpadalq_u8(vpaddlq_u8(c0.val[1]), c1.val[1])), vdupq_n_s16(512));
                // (x 4096: 298 / 256 = 1.164 of 16 samples; the chroma factors of 4 samples)
                const auto mix = [&](s16 cu, s16 cv) {
                    int32x4_t lo = vmlal_n_s16(vdupq_n_s32(2048 - 256 * 298), vget_low_s16(yy), 298);
                    int32x4_t hi = vmlal_n_s16(vdupq_n_s32(2048 - 256 * 298), vget_high_s16(yy), 298);
                    lo = vmlal_n_s16(vmlal_n_s16(lo, vget_low_s16(u), cu), vget_low_s16(v), cv);
                    hi = vmlal_n_s16(vmlal_n_s16(hi, vget_high_s16(u), cu), vget_high_s16(v), cv);
                    return vqmovn_u16(vcombine_u16(vqshrun_n_s32(lo, 12), vqshrun_n_s32(hi, 12)));
                };
                uint8x8x3_t o;
                o.val[0] = mix(0, 1836);
                o.val[1] = mix(-218, -546);
                o.val[2] = mix(2163, 0);
                vst3_u8(out, o);
            }
        }
    }

    void OunceCapture::close() {
        void* const tls = armGetTls();
        // (keeps what failed, for the log)
        const u32 at = m_at, answer = m_answer;
        const Result rc = m_rc;
        if (m_stream) {
            poc_pack_cmd_u64(tls, 0x80, kStream);
            PocSyncFence fence = {};
            if (R_SUCCEEDED(svcSendSyncRequest(m_capture)) && !poc_parse_fence_reply(tls, &fence)) {
                std::memcpy(m_fence, &fence, sizeof(fence));
                waitFence();
            }
            poc_pack_cmd_u64(tls, 0x76, kStream);
            svcSendSyncRequest(m_capture);
            m_stream = false;
        }
        if (m_target) {
            poc_pack_cmd_u64(tls, 0x8a, kTarget);
            svcSendSyncRequest(m_capture);
            m_target = false;
        }
        closeHandle(m_release);
        closeSession(m_capture);
        if (m_surface) {
            poc_pack_cmd_u32(tls, 0x33c, m_surface);
            svcSendSyncRequest(m_user);
            m_surface = 0;
        }
        if (m_capturing) {
            poc_pack_cmd0(tls, 0x333);
            svcSendSyncRequest(m_user);
            m_capturing = false;
        }
        if (m_pool) {
            poc_pack_cmd_u32(tls, 0x80, m_pool);
            svcSendSyncRequest(m_user);
            m_pool = 0;
        }
        closeHandle(m_done);
        closeSession(m_quick);
        closeSession(m_user);
        closeSession(m_root);
        closeHandle(m_pictureTransfer);
        closeHandle(m_userTransfer);
        freeLent(m_picture);
        freeLent(m_userMemory);
        std::free(m_bitmap);
        m_bitmap = nullptr;
        m_at = at;
        m_answer = answer;
        m_rc = rc;
    }
}

#endif
