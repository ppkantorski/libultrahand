/********************************************************************************
 * File: vi2_surface.hpp
 * Author: ppkantorski
 * Description:
 *   Switch 2 (ULTRAHAND_OUNCE_BACKEND): a global transparent pitch-linear RGBA8888
 *   (or 16Bx2 block-linear, premultiplied: setBlockLinear)
 *   overlay surface through vi2:v (IGrvisorSession sel=7) and vi2:m2 (sel=0x8001), used
 *   by the VI2 backend (vi2_backend.cpp). 1280x720 by default, or 1920x1080
 *   (setResolution), so the overlay is scaled to the output by the backend, smoothly,
 *   rather than by the overlay plane.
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

#pragma once
#ifdef ULTRAHAND_OUNCE_BACKEND

#include <cstdint>
#include <switch.h>

namespace ult {

    class Vi2Surface {
    public:
        using LogFn = void (*)(void* user, const char* line);

        // Tesla's screen (the coordinates Ultrahand lays out in), and the default surface.
        static constexpr uint32_t kWidth          = 1280;
        static constexpr uint32_t kHeight         = 720;
        static constexpr uint32_t kNumBufs        = 2;

        // Bytes the two buffers take at a resolution.
        static uint32_t bufferBytesFor(uint32_t w, uint32_t h, bool blockLinear = false) {
            if (blockLinear) h = (h + 15u) & ~15u;   // (whole blocks of 16 rows)
            return ((alignPitch(w * 4) * h + 0xFFFu) & ~0xFFFu) * kNumBufs;
        }

        // The image's format (before initialize). Block-linear (blocks of 16 rows, the caller
        // writes the pixels in that order) and marked as premultiplied: the display turns it to
        // the handheld panel itself, as it does games, and the system's own compositor (video
        // capture) blends it as the screen does. Pitch-linear, it does neither.
        void setBlockLinear(bool on) { m_block_linear = on; }
        bool blockLinear() const     { return m_block_linear; }

        // The surface's size (before initialize).
        void setResolution(uint32_t w, uint32_t h) { m_w = w; m_h = h; }

        // Memory set aside for the buffers whatever the resolution (and kept through shutdown()
        // for the next initialize()): the same in every mode, so the overlay's own share does not
        // depend on handheld or docked, and a change between them needs no new allocation.
        // releaseMemory() gives it back.
        void setReserve(uint32_t bytes) { m_reserve = bytes; }
        void releaseMemory();

        Result initialize(LogFn log_fn, void* log_user);
        void   shutdown();

        bool isReady() const { return m_ready; }

        // Enables/disables the vi2:m2(0x8001) hardware overlay route on demand.
        // Kept OFF at idle so screen0 stays 100% under am's control; turned ON
        // while the overlay (or a notification) is shown.
        void setRouteEnabled(bool enable, bool prefer_home = false);

        // Until the display is done with the buffers after the route went off (it follows at its
        // next refresh, not in the call). Before they are freed for good.
        void waitRouteOff() const;
        void refreshScreen0(bool prefer_home = false);
        bool hasActiveApp() const   { return m_last_app_pid != 0; }
        u64  screen0Pid() const     { return m_last_s0_id; }   // what screen0 was last routed to (0: nothing yet)
        u64  activeAppPid() const   { return m_last_app_pid; }
        bool isRouteEnabled() const { return m_vi2m2_enabled; }

        uint32_t frameWidth()  const { return m_w; }
        uint32_t frameHeight() const { return m_h; }
        
        // Bytes of one buffer (all of it is cleared before each frame).
        uint32_t bufferBytes() const { return m_buf_bytes; }

        // Whether the buffer the next beginFrame returns is free: VI2 has reclaimed its
        // slot, so the display no longer reads it. 1 free, 0 still in use, -1 unknown.
        int nextBufferFree();
        u64 lastSlots() const    { return m_last_slots; }      // (for the log)
        u32 presentCount() const { return m_present_count; }

        // Buffer of frameWidth() x frameHeight() pixels, *out_stride_px apart.
        uint32_t* beginFrame(uint32_t* out_stride_px);

        // flush: clean the whole buffer from the data cache first. Pass false when the
        // caller flushed what it wrote itself.
        Result    presentFrame(bool flush = true);

        // Index (0 / 1) of the buffer the next beginFrame returns.
        uint32_t  nextBufferIndex() const { return m_cur_buf; }

        // Buffer idx (0 / 1) as beginFrame returns it, to read the one not being drawn.
        const uint32_t* bufferAt(uint32_t idx) const {
            return (m_ready && m_fb_mem) ? reinterpret_cast<const uint32_t*>(m_fb_mem + static_cast<size_t>(idx & 1u) * m_buf_bytes)
                                         : nullptr;
        }

    private:
        TipcService m_vi2v_root{};
        TipcService m_grv{};
        TipcService m_uqs{};
        TipcService m_vi2m2_root{};
        TipcService m_vi2m2{};
        Handle      m_notif_event = INVALID_HANDLE;

        bool m_vi2v_open       = false;
        bool m_grv_open        = false;
        bool m_uqs_open        = false;
        bool m_vi2m2_root_open = false;
        bool m_vi2m2_open      = false;
        bool m_vi2m2_enabled   = false;
        bool m_nvmap_ok        = false;
        bool m_display_open    = false;
        bool m_layer_open      = false;
        bool m_layer_attach    = false;
        bool m_layer_select    = false;

        u32  m_uqs_slot      = 0;
        u32  m_nvmap_handle  = 0;
        u8*  m_fb_mem        = nullptr;
        uint32_t m_fb_cap    = 0;          // m_fb_mem's size
        uint32_t m_reserve   = 0;          // see setReserve()
        u64  m_display_name  = 0;
        u64  m_endpoint_name = 0;
        u64  m_layer_token   = 0;
        u64  m_last_s0_id    = 0;
        u64  m_s0_fail_id    = 0;
        u64  m_last_app_pid  = 0;
        u64  m_app_seen_ms   = 0;   // when the application's pid was last read
        u64  m_route_off_ns  = 0;   // when the route was last turned off
        u8   m_cur_buf       = 0;
        u32  m_present_count = 0;
        u64  m_last_slots    = 0;   // availability as last read
        LogFn m_log_fn   = nullptr;
        void* m_log_user = nullptr;
        bool  m_ready    = false;
        bool  m_block_linear = false;   // see setBlockLinear()
        uint32_t m_w          = kWidth;            // landscape image size
        uint32_t m_h          = kHeight;
        uint32_t m_buf_bytes  = 0;                 // per buffer (set by initialize)

        // Rows padded to a 256-byte pitch, as display engines expect.
        static uint32_t alignPitch(uint32_t bytes) { return (bytes + 0xFFu) & ~0xFFu; }
        uint32_t pitch() const { return alignPitch(m_w * 4); }
    };

} // namespace ult

#endif // ULTRAHAND_OUNCE_BACKEND
