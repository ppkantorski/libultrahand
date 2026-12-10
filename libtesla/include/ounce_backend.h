/********************************************************************************
 * File: ounce_backend.h
 * Author: ppkantorski
 * Description:
 *   Switch 2 (ULTRAHAND_OUNCE_BACKEND): the bridge between tesla.hpp and the VI2
 *   backend (vi2_backend.cpp), which owns the display surface, HID and the open
 *   combo, and shows Tesla's 448x720 RGBA4444 frames.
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

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct UltrahandBackendInput {
    uint64_t buttons;
    int32_t  lstick_x;
    int32_t  lstick_y;
    int32_t  rstick_x;
    int32_t  rstick_y;
    uint8_t  toggle_requested;
    uint8_t  hide_pressed;  // HOME or power went down since the last read (Tesla hides, as on Switch 1)
    uint8_t  home_pressed;  // of those, HOME (a game session that keeps the overlay shown gives input back)
    uint8_t  power_pressed; // of those, power (a game session may pause before sleep)
    uint8_t  touch_count;   // 0 or 1 (the first touch only)
    uint16_t touch_x;       // 1280x720 screen space, as Tesla expects
    uint16_t touch_y;
    uint16_t touch_start_x; // where (and when: armGetSystemTick) the current touch began,
    uint16_t touch_start_y; // recorded by the host thread as it happened (swipe-to-open)
    uint64_t touch_start_tick;
} UltrahandBackendInput;

/// Implemented by vi2_backend.cpp.
void uhBackendSubmitFrame(const uint16_t* rgba4444, uint16_t width, uint16_t height);
void uhBackendSetVisible(bool visible);
// Whether the overlay holds input while shown (tsl::hlp::requestForeground): false gives it
// to the game and the system, the overlay still shown and still reading it.
void uhBackendSetInputClaimed(bool claimed);
/// The theme's background alpha (0-15): the backend corrects that alpha alone, at 8 bits,
/// for the Switch 2 overlay plane (vi2_backend.cpp, g_alphaGamma).
void uhBackendSetBackgroundAlpha(uint8_t alpha4);
/// A notification is drawn while the overlay is hidden: show the frames (input stays with
/// the game). Called for every such frame; lapses on its own 300 ms after the last.
void uhBackendSetPromptVisible(bool visible);
void uhBackendSetLayerPos(int16_t x, int16_t y);
void uhBackendGetInput(UltrahandBackendInput* out);
/// HOME (hide_pressed) left the overlay shown (a game session that keeps it): what is behind
/// the overlay follows the switch between game and Home Menu at once.
void uhBackendOverlayStays(void);
/// Tesla's vsync wait: returns when the host thread has put the last submitted frame
/// on screen (it takes a new one), or after timeout_ns.
void uhBackendWaitFrameTaken(uint64_t timeout_ns);
/// True once the host thread has opened HID (npads), which haptics need.
bool uhBackendHidReady(void);
void uhBackendLog(const char* msg);
void uhBackendSetNextOverlay(const char* path, const char* args);

/// The overlay's entry (tesla.hpp, TESLA_INIT_IMPL): its services, its main(), their exit.
int  ultrahandOunceMain(int argc, char* argv[]);

#ifdef __cplusplus
}
#endif
