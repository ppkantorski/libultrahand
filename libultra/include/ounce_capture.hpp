/********************************************************************************
 * File: ounce_capture.hpp
 * Description:
 *   Switch 2: pictures of what is on screen, for the frosted glass (glass.cpp).
 *   It comes from the system's compositor (gsv:t and its vi2 capture session, the way
 *   OunceDVR does: see vi2_capture_tipc.h), at any place: HOME, applets and games. Our own
 *   overlay is in them, unless it is on the layer they leave out (uhBackendKeepOutOfCaptures).
 *
 *  Licensed under both GPLv2 and CC-BY-4.0
 *  Copyright (c) 2026-2027 ppkantorski
 ********************************************************************************/
#pragma once
#ifdef __SWITCH2__

#include <switch.h>
#include <glass.hpp>

namespace ult {
    class OunceCapture {
      public:
        static constexpr u32 kW = glass::kGridW, kH = glass::kGridH;   // cells

        ~OunceCapture() { close(); }

        // The session and its picture memory (~830 KB, 960x540, and 1 MB lent) until close()
        bool open();
        bool isOpen() const { return m_stream; }
        bool take();            // the next picture (waits for it, 0.3 s at most)

        // The last one taken: the cells [x0, x1) x [y0, y1) as RGB, each the average of its 4x4
        // pixels, into rgb (kW x kH cells x 3)
        void cells(u32 x0, u32 x1, u32 y0, u32 y1, u8* rgb) const;
        void close();           // everything given back; nothing of the system's is held after it

        // The request that failed and what it returned (for the log)
        u32 failedAt() const { return m_at; }
        u32 failedWith() const { return R_FAILED(m_rc) ? m_rc : m_answer; }

        u32 missedSignals() const { return m_missed; }

      private:
        static constexpr u32 kPer = 4;          // pixels of the picture across a cell
        static constexpr u32 kSlots = 3;

        bool send(Handle session, u32 at);      // the request in the message buffer
        bool result();                          // its answer (nothing but a result)
        bool check(u32 answer);
        bool waitFence();
        void freeLent(u8*& memory);

        Handle m_root = INVALID_HANDLE, m_user = INVALID_HANDLE, m_quick = INVALID_HANDLE;
        Handle m_capture = INVALID_HANDLE, m_done = INVALID_HANDLE, m_release = INVALID_HANDLE;
        Handle m_userTransfer = INVALID_HANDLE, m_pictureTransfer = INVALID_HANDLE;
        u8* m_userMemory = nullptr;
        u8* m_picture = nullptr;
        u8* m_bitmap = nullptr;
        u32 m_pictureBytes = 0;
        u32 m_w = 0, m_h = 0;
        u32 m_stride = 0, m_chromaAt = 0;
        u32 m_pool = 0, m_surface = 0;
        u32 m_slot = 0;
        u32 m_at = 0, m_answer = 0;
        u32 m_missed = 0;                       // pictures done without their signal (waitFence)
        Result m_rc = 0;
        u8  m_fence[16] = {};
        bool m_capturing = false, m_target = false, m_stream = false;
    };
}

#endif
