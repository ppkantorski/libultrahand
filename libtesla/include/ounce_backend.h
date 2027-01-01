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
 *  Copyright (c) 2026-2027 ppkantorski
 ********************************************************************************/

#pragma once

#include <stdbool.h>
#include <stdint.h>

// The VI2 log (sdmc:/kaihen/vi2.log) and everything kept only for it: built in only with
// VI_LOGGING=1 (make VI_LOGGING=1, see ultrahand_switch2.mk), for debugging. Off, a log call
// and its arguments compile to nothing.
#ifndef VI_LOGGING
#define VI_LOGGING 0
#endif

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

// Implemented by vi2_backend.cpp.
void uhBackendSubmitFrame(const uint16_t* rgba4444, uint16_t width, uint16_t height);
// The same frame at 8 bits per channel (straight, R in the low byte), its pixels in the same order
void uhBackendSubmitFrame8888(const uint32_t* rgba8888, uint16_t width, uint16_t height);

// A full-colour image drawn in the frame being made (a notification icon): x, y, w, h in
// frame pixels; rgba8888 straight (R, G, B, A bytes), w x h, as drawn; hires (optional, null
// for none): the same image larger, hiresSide x hiresSide, shown at the screen's resolution
// over the w x h box; key: changes when the image does. Its opaque pixels keep their 8 bits
// on screen where the frame still shows the image (the frame has it as RGBA4444 too, as
// drawn). Up to 8 per frame, until the frame is handed over (uhBackendSubmitFrame).
void uhBackendFrameImage(int16_t x, int16_t y, uint16_t w, uint16_t h, const uint8_t* rgba8888,
                         const uint8_t* hires, uint16_t hiresSide, uint32_t key);

// An image the overlay keeps on screen for a while (sys-tune's album art), drawn at the
// screen's resolution: w x h in frame pixels, its larger version hiresSide x hiresSide.
// Returns its key (0: no memory) and, in *ref4444 and *hires8888, buffers the backend owns:
// the overlay fills *ref4444 with the image's RGBA4444 as it draws it in the frame (w x h)
// and *hires8888 with the larger version (RGBA8888 straight: R, G, B, A bytes), before it
// first shows it. Shown in each frame drawn with uhBackendFrameImageRef (where it is drawn,
// fully opaque: not while fading); freed with uhBackendImageRelease (the buffers with it).
uint32_t uhBackendImageCreate(uint16_t w, uint16_t h, uint16_t hiresSide, uint16_t** ref4444, uint8_t** hires8888);
void uhBackendFrameImageRef(int16_t x, int16_t y, uint32_t key);
void uhBackendImageRelease(uint32_t key);

// A rounded rectangle's outline drawn in the frame being made, drawn by the backend at the
// surface's resolution instead of from the frame (a 1 px line scaled up 1.5x came out uneven):
// x, y, w, h, radius and width in frame pixels; the colour straight RGBA8888 (R in the low
// byte; its alpha includes any fade). Up to 8 per frame, over everything else.
void uhBackendFrameOutline(float x, float y, float w, float h, float radius, float width, uint32_t rgba8888);

// Full colour (Switch 1's full-colour layer): the frame being made is drawn over an 8-bit
// wallpaper, which the backend puts under it as the frame is copied out, at 8 bits per channel.
// rgb: pre-multiplied RGB, 3 bytes a pixel, w x h: the frame's size, or 2/3 of it (448x720
// under a 672x1080 frame: upscaled 1.5x here, as Tesla's 4-bit wallpaper is). The frame's
// pixels go over it as Tesla's own blend would put them over a 4-bit wallpaper (colour =
// frame + wallpaper x (1 - frame alpha), alpha = frame alpha + bgA8 x (1 - frame alpha)), the
// wallpaper faded by op8 (the overlay's opacity). key changes whenever the picture's pixels
// do. For the frame being drawn, until it is handed over (uhBackendSubmitFrame); a frame
// without one has no wallpaper. The memory is read until the frame is taken.
// region (optional, null: the whole frame): where it shows, in frame pixels (as Switch 1's
// Renderer::s_fcClipY0/Y1, s_fcWallRowOff and s_fcCutTop/Bot): only rows [clip_y0, clip_y1);
// frame row y shows the wallpaper's row y + row_off (clamped to it); and the first cut_top_n /
// last cut_bot_n of those rows have their wallpaper scaled by an N x N coverage (255: whole)
// over their first N pixels and, mirrored, their last N (a window's rounded corners). The
// coverage is read until the frame is taken.
// changed_from (non-zero): the picture is the one of key changed_from with only its pixels
// [changed_x0, changed_x1) x [changed_y0, changed_y1) (the wallpaper's own) changed: an
// animated wallpaper's next frame. Only those are composed again, when changed_from is the key
// last shown.
typedef struct {
    uint16_t       clip_y0, clip_y1;
    int16_t        row_off;
    uint8_t        cut_top_n, cut_bot_n;
    const uint8_t* cut_top;
    const uint8_t* cut_bot;
    uint64_t       changed_from;
    uint16_t       changed_x0, changed_x1, changed_y0, changed_y1;
    uint8_t        planar;   // each row R, G, B (w bytes each), not interleaved: at the frame's size only
} UltrahandBackendWallRegion;
void uhBackendFrameWallpaper(const uint8_t* rgb, uint16_t w, uint16_t h, uint8_t op8, uint8_t bgA8, uint64_t key,
                             const UltrahandBackendWallRegion* region);

// For the frosted glass (glass.cpp): which cells of the screen (240x135, 8x8 pixels each) our
// frame is over now, as last presented: 1 where it is. And since when (armGetSystemTick in ms);
// a present is on screen up to three refreshes later.
#define UH_CELL_COLS 240u
#define UH_CELL_ROWS 135u
void uhBackendCoveredCells(uint8_t* covered, uint32_t* sinceMs);

// The overlay is to be kept out of the system's pictures of the screen (frosted glass on): it
// goes on the screen layer they don't read, at once. Off: where
// they do, from its next showing on.
void uhBackendKeepOutOfCaptures(bool on);
// Whether it is there now
bool uhBackendOutsideCaptures(void);
// It is to be, and has not been moved yet: a picture taken now has the overlay in it
bool uhBackendMovingOutside(void);
// The display's refresh rate in Hz (60 or 120), read twice a second while the overlay is shown.
// 0: not known.
uint32_t uhBackendDisplayHz(void);
// To check that it is so: our frame's brightness in each cell (0-255), noted while on is set
// (from the next frame on). False: none yet.
bool uhBackendOwnCells(bool on, uint8_t* luma);
// The glass has a new picture: the overlay's next frame is drawn with it (vi2_backend.cpp, lateWait)
void uhBackendGlassPicture(void);
// Waits for the next one (false: none within timeout_ns). One that came since the last wait counts.
bool uhBackendWaitGlassPicture(uint64_t timeout_ns);
// The screen's refresh as the glass's pictures show it, in ns (the median time between them,
// each taken at the next composition; VRR: the game's pace). The backend times its frames by it.
void uhBackendRefreshSeen(uint32_t ns);
// ... and whether that pace is steady (the game's frames evenly spaced): on a 120 Hz screen (VRR)
// the late wait is used only then
void uhBackendPaceSteady(bool steady);
// Tesla starts a frame (Renderer::startFrame, after its frame limiter): the drawing time the
// backend times its frames by is counted from here
void uhBackendFrameStarted(void);

// The wallpaper memory is about to be freed or reused: no frame reads it from now on (a copy
// in progress is waited for). What is on screen stays until the next frame is handed over.
void uhBackendWallpaperGone(void);
void uhBackendSetVisible(bool visible);

// Whether the overlay holds input while shown (tsl::hlp::requestForeground): false gives it
// to the game and the system, the overlay still shown and still reading it.
void uhBackendSetInputClaimed(bool claimed);

// The theme's background alpha (0-15): the backend corrects that alpha alone, at 8 bits,
// for the Switch 2 overlay plane (vi2_backend.cpp, g_alphaGamma).
void uhBackendSetBackgroundAlpha(uint8_t alpha4);

// A notification is drawn while the overlay is hidden: show the frames (input stays with
// the game). Called for every such frame; lapses on its own 300 ms after the last.
void uhBackendSetPromptVisible(bool visible);
/* The notification on screen stays there for up to ms with no new frame (a page being built);
 * uhBackendSetPromptVisible ends it. Nothing on screen: does nothing. */
void uhBackendHoldPrompt(uint32_t ms);
void uhBackendSetLayerPos(int16_t x, int16_t y);
// The same with the layer's size given (vi's 1920x1080 space) instead of tsl::cfg's
void uhBackendSetLayerPlace(int16_t x, int16_t y, uint16_t w, uint16_t h);
// The frame being made is a whole screen with the overlay's window (what it drew, w x h) at
// x, y in it: this frame's wallpaper (uhBackendFrameWallpaper) belongs to that window, its size
// and region are the window's, and it shows there only. Called after the wallpaper's call.
void uhBackendFrameWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
// The frame about to be submitted has nothing drawn outside x0..x1, y0..y1 (all 0 there): only
// there, and where the last frame had something, is it compared with the last one. Empty: its
// pixels are the last submitted frame's. Counts for that frame only; not called: anywhere.
void uhBackendFrameContent(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
void uhBackendGetInput(UltrahandBackendInput* out);

// HOME (hide_pressed) left the overlay shown (a game session that keeps it): what is behind
// the overlay follows the switch between game and Home Menu at once.
void uhBackendOverlayStays(void);

// Tesla's vsync wait, after submitting: returns when the host thread has read the submitted
// frame (it reads it from Tesla's buffer, which Tesla must not draw into before), or after
// timeout_ns, taking the frame back then (uhBackendReclaimFrame).
void uhBackendWaitFrameTaken(uint64_t timeout_ns);

// The submitted frame's buffer is Tesla's again (the host thread will not read it): called
// before drawing into it, and before freeing it.
void uhBackendReclaimFrame(void);

// True once the host thread has opened HID (npads), which haptics need.
bool uhBackendHidReady(void);

// True while the lock screen is up and Feature Settings' On Lock Screen is off: nothing is
// shown and no notification is taken up until it is passed.
bool uhBackendLockScreenUp(void);

// Input Settings' Hold C to Open, at once: on (the config's time, else 500 ms) or off. Returns
// the value to save as config.ini ounce_chat_hold_ms, which every overlay reads as it starts.
uint32_t uhBackendSetChatHold(bool on);
#if VI_LOGGING
void uhBackendLog(const char* msg);
#else
#define uhBackendLog(msg) ((void)0)
#endif
void uhBackendSetNextOverlay(const char* path, const char* args);

// The overlay's entry (tesla.hpp, TESLA_INIT_IMPL): its services, its main(), their exit.
int  ultrahandOunceMain(int argc, char* argv[]);

#ifdef __cplusplus
}
#endif
