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
    uint8_t  toggle_from_chat; // the toggle came from a C button hold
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
/// A full-colour image drawn in the frame being made (a notification icon): x, y, w, h in
/// frame pixels; rgba8888 straight (R, G, B, A bytes), w x h, as drawn; hires (optional, null
/// for none): the same image larger, hiresSide x hiresSide, shown at the screen's resolution
/// over the w x h box; key: changes when the image does. Its opaque pixels keep their 8 bits
/// on screen where the frame still shows the image (the frame has it as RGBA4444 too, as
/// drawn). Up to 8 per frame, until the frame is handed over (uhBackendSubmitFrame).
void uhBackendFrameImage(int16_t x, int16_t y, uint16_t w, uint16_t h, const uint8_t* rgba8888,
                         const uint8_t* hires, uint16_t hiresSide, uint32_t key);
/// An image the overlay keeps on screen for a while (sys-tune's album art), drawn at the
/// screen's resolution: w x h in frame pixels, its larger version hiresSide x hiresSide.
/// Returns its key (0: no memory) and, in *ref4444 and *hires8888, buffers the backend owns:
/// the overlay fills *ref4444 with the image's RGBA4444 as it draws it in the frame (w x h)
/// and *hires8888 with the larger version (RGBA8888 straight: R, G, B, A bytes), before it
/// first shows it. Shown in each frame drawn with uhBackendFrameImageRef (where it is drawn,
/// fully opaque: not while fading); freed with uhBackendImageRelease (the buffers with it).
uint32_t uhBackendImageCreate(uint16_t w, uint16_t h, uint16_t hiresSide, uint16_t** ref4444, uint8_t** hires8888);
void uhBackendFrameImageRef(int16_t x, int16_t y, uint32_t key);
void uhBackendImageRelease(uint32_t key);
/// A rounded rectangle's outline drawn in the frame being made, drawn by the backend at the
/// surface's resolution instead of from the frame (a 1 px line scaled up 1.5x came out uneven):
/// x, y, w, h, radius and width in frame pixels; the colour straight RGBA8888 (R in the low
/// byte; its alpha includes any fade). Up to 8 per frame, over everything else.
void uhBackendFrameOutline(float x, float y, float w, float h, float radius, float width, uint32_t rgba8888);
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
/// Tesla's vsync wait, after submitting: returns when the host thread has read the submitted
/// frame (it reads it from Tesla's buffer, which Tesla must not draw into before), or after
/// timeout_ns, taking the frame back then (uhBackendReclaimFrame).
void uhBackendWaitFrameTaken(uint64_t timeout_ns);
/// The submitted frame's buffer is Tesla's again (the host thread will not read it): called
/// before drawing into it, and before freeing it.
void uhBackendReclaimFrame(void);
/// True once the host thread has opened HID (npads), which haptics need.
bool uhBackendHidReady(void);
/// True while the lock screen is up and Feature Settings' On Lock Screen is off: nothing is
/// shown and no notification is taken up until it is passed.
bool uhBackendLockScreenUp(void);
void uhBackendLog(const char* msg);
void uhBackendSetNextOverlay(const char* path, const char* args);

/// The overlay's entry (tesla.hpp, TESLA_INIT_IMPL): its services, its main(), their exit.
int  ultrahandOunceMain(int argc, char* argv[]);

#ifdef __cplusplus
}
#endif
