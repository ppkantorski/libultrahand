# ☆ libultrahand
[![platform](https://img.shields.io/badge/platform-Switch%201%20%7C%202-898c8c?logo=C++.svg)](https://gbatemp.net/forums/nintendo-switch.283/?prefix_id=44)
[![language](https://raw.githubusercontent.com/ppkantorski/ppkantorski/main/.github/badges/static/language-cpp.svg)](https://github.com/topics/cpp)
[![GPLv2 License](https://raw.githubusercontent.com/ppkantorski/ppkantorski/main/.github/badges/static/license-gplv2.svg)](https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
[![Latest Version](https://raw.githubusercontent.com/ppkantorski/ppkantorski/main/.github/badges/libultrahand-latest-label.svg)](https://github.com/ppkantorski/libultrahand/releases/latest)
[![Downloads](https://raw.githubusercontent.com/ppkantorski/ppkantorski/main/.github/badges/libultrahand-downloads.svg)](https://github.com/ppkantorski/libultrahand/graphs/traffic)
[![GitHub issues](https://raw.githubusercontent.com/ppkantorski/ppkantorski/main/.github/badges/libultrahand-issues.svg)](https://github.com/ppkantorski/libultrahand/issues)
[![GitHub stars](https://raw.githubusercontent.com/ppkantorski/ppkantorski/main/.github/badges/libultrahand-stars.svg)](https://github.com/ppkantorski/libultrahand/stargazers)

An enhanced fork of [**libtesla**](https://github.com/WerWolv/libtesla) (originally by [WerWolv](https://github.com/WerWolv)) combined with the **libultra** utility library, for building Nintendo Switch overlays.

![libultrahand Logo](.pics/libultrahand.png)

---

## Features

### Rendering & UI
- Fully anti-aliased rendering of rounded rects, uniform rounded rects, bordered rounded rects, and circles
- Frosted glass backdrop: a blurred, tinted copy of whatever is behind the overlay (live in games, and on the HOME menu and in applets). Every libultrahand overlay gets it automatically when `Frosted Glass` is on in Ultrahand (6 MB of overlay memory or more)
- Full color (8-bit) wallpapers and glass, and a sharper glass capture, with more than 8 MB of overlay memory
- Large full-color frames are shared between the drawing thread and helper threads that sleep in between, so a frame never waits for a helper that gets no time from the game
- Nintendo Switch 2 support from the same source, drawn at 672×1080 (HiDPI) through a VI2 backend ([below](#switch-2-kaihen))
- NEON fills, blending, and glyph drawing; small shapes are drawn without spawning render threads
- Global alpha limiter for smooth show/hide transitions and glyph rendering
- Rewritten `List` class with `jumpToItem`, proper wall handling, and no pointer caching
- Touch scrolling with momentum, and a draggable scroll bar that keeps a minimum length on long lists
- `TrackBar` and `TrackBarV2` with touch support, click animations, and haptic feedback
- `ToggleListItem`, `CategoryHeader` (with right-side value display), and other standard UI elements
- `OverlayFrame` / `HeaderOverlayFrame` with auto-scrolling titles and subtitles
- `swapTo` page navigation with crash-safe rapid input handling
- Page scroll memory: a page rebuilt by `swapTo` (back from a submenu, a refresh) comes back where it was scrolled. A `Gui` that shows several lists (modes, sections) overrides `pageKey()` so each keeps its own place. Define `USING_PAGE_SCROLL_MEMORY=0` to leave it out
- Font Manager with universal glyph cache and full multi-language glyph support
- Smooth list item text scrolling, shake-highlight at list boundaries

### Theming & Appearance
- Full `theme.ini` system with extensive color variables covering every UI surface
- Per-overlay theme overrides via `UI_OVERRIDE_PATH`, scoped to `/config/<OVERLAY_NAME>/`
- Wallpaper support (`.rgba` and `.png`, 448×720 px; also 672×1080 on Switch 2) with heap-aware loading and optimized rendering
- Animated wallpapers (`.uaw`) streamed from the SD card, made with Ultrahand's `extra/make_uaw.py` or the [Ultrahand Wallpaper Designer](https://ppkantorski.github.io/Ultrahand-Wallpaper/)
- Ultrahand's per-wallpaper `Light` and `Color` presets (`wallpaper.ini`) are applied in every overlay
- Status bar widget with clock, temperature, battery, backdrop, and border (opt-in via `USING_WIDGET_DIRECTIVE`)
- Follows Ultrahand's `Theme Settings` (text border, uniform logo, bottom / divider / edge lines)

### Language & Localization
- Automatic string translation at render time via `drawString`
- Per-overlay language files (ISO 639-1 JSON) in `/config/<OVERLAY_NAME>/lang/`
- All language font glyphs accessible regardless of the active system language

### Sound & Haptics
- WAV sound effect playback (8–48 kHz, 16-bit PCM) via libnx `audout`, with volume control
- Sound and haptics each run on dedicated background threads for reliability and performance
- Haptic rumble patterns for click and double-click feedback
- Separate button and touch haptics (`ult::useButtonHaptics`, `ult::useTouchHaptics`, replacing `ult::useHapticFeedback`)

### Notifications
- Multi-slot toast notification system (as many as fit on the screen: 8, or 9 in the compact size)
- JSON-based API notifications written to `/config/ultrahand/notifications/` by any app
- Optional notification icons (any square RGBA8888 from 8 to 128 px, shown in a 50×50 box; in full 8-bit colour when the full-colour layer is on, and at screen resolution on Switch 2), titles, timestamps, duration, alignment, and font size
- Colored, bold and italic words in the text and title: `{#green}Done{/}`, by name, theme color, `{#RRGGBB}` or `{#RGB}`, `{$bold}` and `{$italic}`. Category headers, list items and track bars take them too
- Per-app notification filtering via flag files; API toggle hotkey for live enable/disable
- `tsl::notification->show` and `tsl::notification->showNow` for queued and immediate display
- Optional Switch 2 style notifications with their own outline color (`notification_border_color`), also at about the size of the system's own (Compact Size, on by default on Switch 2)
- Live notifications that change in place while shown, e.g. progress: `.notify` files with `"update": true` (or `ult::LiveNotification`), carried across overlays; or directly in an overlay with `tsl::notification->showLive` / `updateLive` / `finishLive` / `dismissLive`
- Scrolling lines (`"scroll": true`): a line too wide slides sideways instead of wrapping
- Full `.notify` file reference for any homebrew: [NOTIFICATIONS.md](NOTIFICATIONS.md)

### Input
- Full touch support alongside controller input: tap, hold, swipe, drag, and fling
- Holding a direction steps at a steady pace (timed after the Switch 2), with its own lighter hold sound
- Configurable per-item touch, hold, and release behavior on `ListItem`
- `tsl::shiftItemFocus` for programmatic focus control

### Network & Downloads
- curl-based file downloads with retry logic and NTP auto-sync for SSL reliability
- Internet access verification before initiating downloads
- Per-download socket init/exit to minimize memory pressure

### libultra Utilities
- **File & path**: copy, move, delete, mkdir, wildcard matching, directory traversal, dot-clean
- **INI**: full read/write, section and key management, pattern-matched bulk edits
- **JSON**: read/write via cJSON (migrated from jansson)
- **Hex**: binary file editing by offset, swap, string, decimal, reversed decimal, and custom pattern
- **Strings**: trim, split, format, version parsing, placeholder resolution
- **Lists**: file-backed list reading, set operations, filtering
- **Mod conversion**: `.pchtxt` to `.ips` or Atmosphere cheat format (with `@disabled` flag support)
- **Images**: PNG to RGBA conversion (`convertPngToRgba`)
- **Debug**: thread-safe timestamped logging via `USING_LOGGING_DIRECTIVE`

### Compatibility & Integration
- Drop-in replacement for libtesla: the same `tsl::` API, so an existing Tesla overlay's code builds with it. libtesla itself has no Switch 2 version, so moving to libultrahand is how a Tesla overlay gets there
- All overlays act as combo launchers for any overlay registered in Ultrahand's `overlays.ini`
- Launch Recall: combo re-entry returns to the exact overlay/package previously launched
- Ultrahand signature (`ULTR`, or `ULTR2` for Switch 2) embedded at link time to enable first-class Ultrahand integration
- Unsupported overlay warning when launching overlays compiled against incompatible AMS versions

---

## Build Examples

A growing ecosystem of libultrahand-based overlays, all launchable and manageable directly from [Ultrahand Overlay](https://github.com/ppkantorski/Ultrahand-Overlay):

| Overlay | Description |
|---|---|
| [Ultrahand Overlay](https://github.com/ppkantorski/Ultrahand-Overlay) | Fully scriptable overlay menu ecosystem and the main libultrahand reference |
| [Status Monitor](https://github.com/ppkantorski/Status-Monitor-Overlay) | Real-time CPU/GPU/RAM, temps, battery, and frequency stats |
| [sys-clk](https://github.com/ppkantorski/sys-clk) | Per-game CPU/GPU/memory overclocking and underclocking |
| [FPSLocker](https://github.com/ppkantorski/FPSLocker) | Custom FPS targets and display refresh rates for retail games |
| [Fizeau](https://github.com/ppkantorski/Fizeau) | Color temperature, saturation, gamma, and contrast adjustment |
| [ovl-sysmodules](https://github.com/ppkantorski/ovl-sysmodules) | Toggle system modules and monitor memory usage on the fly |
| [QuickNTP](https://github.com/ppkantorski/QuickNTP) | One-tap NTP time sync |
| [NX-FanControl](https://github.com/ppkantorski/NX-FanControl) | Custom fan curve control |
| [Tetris](https://github.com/ppkantorski/Tetris-Overlay) | Fully playable Tetris running as an overlay |
| [UltraGB](https://github.com/ppkantorski/UltraGB-Overlay) | Game Boy / GBC emulator running on top of any game |
| [ReverseNX-RT](https://github.com/ppkantorski/ReverseNX-RT) | Per-game handheld/docked mode switching |
| [SysDVR](https://github.com/ppkantorski/sysdvr-overlay) | SysDVR stream control overlay |
| [EdiZon](https://github.com/proferabg/EdiZon-Overlay) | In-game cheat and save editor |
| [DNS-MITM Manager](https://github.com/ppkantorski/DNS-MITM_Manager) | DNS-based network filtering management |

---

## Compiling

### Prerequisites

- [devkitPro](https://devkitpro.org) with `devkitA64` and `libnx`
- The following pacman packages:

```sh
(dkp-)pacman -S switch-curl switch-zlib switch-minizip switch-mbedtls
```

> `switch-minizip` is only required if your overlay uses download or unzip functionality.

### MSYS2 Users

MSYS2 will mangle compiler arguments that start with `/` (like devkitPro paths and flags), causing build failures. Prevent this by adding the following to your `~/.bashrc`:

```sh
if [[ -n "${DEVKITPRO:-}" ]]; then
    export MSYS2_ARG_CONV_EXCL='*'
fi
```

Then reload your shell:

```sh
source ~/.bashrc
```

This disables MSYS2's argument conversion entirely when building with devkitPro and avoids any path-mangling issues.

### Adding libultrahand to Your Project

The easiest way is to use `ultrahand.mk`. Add this after your `SOURCES` and `INCLUDES` definitions, adjusting the path to where you placed `libultrahand`:

```makefile
include $(TOPDIR)/lib/libultrahand/ultrahand.mk
```

Alternatively, add these manually:

```makefile
SOURCES  += lib/libultrahand/common lib/libultrahand/libultra/source lib/libultrahand/libtesla/source
INCLUDES += lib/libultrahand/common lib/libultrahand/libultra/include lib/libultrahand/libtesla/include
```

### Required Libraries

```makefile
LIBS := -lcurl -lz -lminizip -lmbedtls -lmbedx509 -lmbedcrypto -lnx
```

`-lminizip` can be omitted for overlays that do not use download or unzip functionality. With `-Wl,--gc-sections`, an overlay that never calls `ult::downloadFile` or `ult::syncNtp` has no curl or mbedtls code in it, with nothing to set.

### Services

libultrahand initializes the following libnx services. If your project already initializes any of these, remove the duplicates to avoid conflicts:

```cpp
fsdevMountSdmc();
splInitialize();
spsmInitialize();
ASSERT_FATAL(socketInitializeDefault());
ASSERT_FATAL(nifmInitialize(NifmServiceType_User));
ASSERT_FATAL(smInitialize());
```

`i2cInitialize()` is only used when `USING_WIDGET_DIRECTIVE` is enabled.

For `libultra` download methods, also call these in your service init/exit:

```cpp
initializeCurl();   // in initServices()
cleanupCurl();      // in exitServices()
```

### Recommended Build Flags

The following reflects the flag set used across official libultrahand projects. The target architecture is ARMv8-A on the Cortex-A57:

```makefile
ARCH := -march=armv8-a+simd+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS := -Wall -Os \
          -ffunction-sections -fdata-sections \
          -fomit-frame-pointer -fuse-linker-plugin \
          -finline-small-functions -fno-strict-aliasing \
          -frename-registers -falign-functions=16 \
          $(ARCH) $(DEFINES)

CXXFLAGS := $(CFLAGS) -std=c++23 \
            -fno-exceptions -fno-rtti \
            -fno-unwind-tables -fno-asynchronous-unwind-tables \
            -ffast-math -Wno-dangling-else

LDFLAGS := -specs=$(DEVKITPRO)/libnx/switch.specs \
           $(ARCH) -Wl,-Map,$(notdir $*.map) \
           -Wl,--gc-sections -Wl,--as-needed
```

> `-fno-exceptions` and `-fno-rtti` are strongly recommended for overlay binaries. If `USE_EXCEPTION_WRAP` is enabled, `-fno-unwind-tables` and `-fno-asynchronous-unwind-tables` should be set as well.

### Link-Time Optimization

LTO is highly recommended and should use parallel LTRANS jobs for faster builds. `ultrahand_rules.mk` detects the CPU count as `ULTRA_NPROC` (and runs make with that many jobs unless `-j` is given):

```makefile
CXXFLAGS += -flto=$(ULTRA_NPROC)
LDFLAGS  += -flto=$(ULTRA_NPROC) -fuse-linker-plugin
```

Or specify a fixed thread count (e.g. for CI environments):

```makefile
CXXFLAGS += -flto=6
LDFLAGS  += -flto=6 -fuse-linker-plugin
```

### Ultrahand Signature

All libultrahand overlays should append the Ultrahand signature to the final `.ovl` binary. This is how Ultrahand identifies libultrahand-compiled overlays in the overlay menu. `ultrahand.mk` sets it in `ULTRA_SIGNATURE`: `ULTR` for a Switch 1 build, `ULTR2` for a Switch 2 build (`make ounce`). `ultrahand_overlay.mk` (below) already has this rule:

```makefile
$(OUTPUT).ovl: $(OUTPUT).elf $(OUTPUT).nacp
	@elf2nro $< $@ $(NROFLAGS)
	@printf '$(ULTRA_SIGNATURE)' >> $@
```

On Switch 2, Ultrahand and nx-ovlloader only launch overlays that end in `ULTR2`. Overlays with the Switch 1 `ULTR` signature, or with none, are listed as unsupported ("Incompatible on Switch 2") and can't be forced to launch.

### Switch 2 (kaiHEN)

The same overlay source builds for Switch 2, where kaiHEN's nx-ovlloader loads it; Switch 1 builds are unaffected. Your `main()`, GUIs and `tsl::loop` stay as they are: on Switch 2 libtesla draws through its VI2 backend (`libtesla/source/vi2_*.cpp`) instead of vi. It needs [ounce-devkit](https://github.com/ouncebrew/ounce-devkit)'s libounce installed in devkitPro.

Three lines in a standard overlay Makefile:

```makefile
# At the top, in place of: include $(DEVKITPRO)/libnx/switch_rules
include ${TOPDIR}/lib/libultrahand/ultrahand_rules.mk

# After ARCH, CFLAGS, CXXFLAGS, LDFLAGS and LIBS are set (just before LIBDIRS)
include ${TOPDIR}/lib/libultrahand/ultrahand_switch2.mk

# At the end, after LIBDIRS, in place of the template's "no real need to edit
# anything past this point" part
include ${TOPDIR}/lib/libultrahand/ultrahand_overlay.mk
```

Then the overlay builds with:

| Command | Result |
|---|---|
| `make` / `make nx` | Switch 1 overlay, laid out in `out/` as it goes on the SD card |
| `make ounce` | Switch 2 overlay, laid out in `out/` |
| `make ounce sdout` | also `out/` zipped as `<TARGET>-ounce.zip` (`make nx sdout`: `<TARGET>-nx.zip`; `dist` is the same) |
| `make clean` | both consoles (`make ounce clean` / `make nx clean`: just that one) |

The consoles build in their own folders (`build`, `build_switch2`) but write the same file names, so build one at a time. `SWITCH2=1` / `SWITCH2=0` pick the console as well. `ultrahand_overlay.mk` also takes `OUT_EXTRA` (files or folders copied into `out/` as they are, such as `config`) and `EXCLUDE_SOURCES` (source file names left out of the build).

For Switch 2, `ultrahand_switch2.mk` swaps `ARCH` for the Switch 2's CPU flags, links libounce's specs, replaces `-lnx` with `-lounce_core -lm` (libounce without mimalloc, whose fixed costs do not fit an overlay's heap) and turns on the VI2 backend.

Optional Switch 2 flags:

```makefile
ifeq ($(SWITCH2),1)
CFLAGS += -DNO_HIDPI_DIRECTIVE=1    # draw at 448x720 (overlays that write the framebuffer)
CFLAGS += -DSWITCH2_MIN_HEAP_MB=10  # lowest heap size getCurrentHeapSize() reports
endif
```

#### What's different

| | Switch 1 | Switch 2 |
|---|---|---|
| **Resolution** | 448×720 | 672×1080 (HiDPI), same 448×720 layout units |
| **UI color** | RGBA4444 | RGBA8888 when memory allows, else RGBA4444 |
| **Wallpapers** | 448×720 | 448×720 or 672×1080 |
| **Overlay memory** | The overlay's own heap | 32–64 MB (default 48), shared with the loader and display buffers |
| **System modules** | Title IDs | kaiHEN plugins, by folder name (`/kaihen/plugins/<name>/`) |

- **HiDPI** needs no changes: text, shapes and images are scaled for you. It applies when at least 10 MB is free as the overlay starts, and `hidpi = false` in `config.ini` turns it off.
- **Memory:** `ult::getCurrentHeapSize()` returns what is free after the display buffers, about 28 MB at the default 48 MB. `ult::getFreeHeapSize()` returns what is free now.
- **Plugins:** `ult::module` (`module_funcs.hpp`) starts, stops and restarts them. `ipc_exists` and `ipc-exec` only reach services that plugins publish through kaiHEN.
- **Debugging:** `make ounce VI_LOGGING=1` logs to `/kaihen/vi2.log`. The display settings for `config.ini` are listed at the top of `vi2_backend.cpp`.

#### Drawing for both consoles

These work the same on Switch 1 and 2, so your overlay needs no `#ifdef`. On Switch 1, colors become the nearest 4-bit one and sizes stay 1:1.

```cpp
// 8-bit colors (r, g, b, a = 255), in the usual drawing functions
renderer->drawRoundedRect(x, y, w, h, 12, tsl::FullColor(30, 144, 255, 128));
renderer->drawString("Hello", false, x, y, 20, tsl::FullColor(255, 200, 0));
renderer->drawGradientRect(x, y, w, h, 12, tsl::FullColor(30, 144, 255), tsl::FullColor(10, 40, 90));

// ...and in any other one
renderer->withFullColor(tsl::FullColor(30, 144, 255), [&](tsl::Color c) {
    renderer->drawEmptyRect(x, y, w, h, c);
});

// An RGBA8888 image, sharp at 48x48 layout units on both consoles
const u32 size = tsl::gfx::Renderer::toPixels(48);                  // 72 with HiDPI, else 48
tsl::gfx::resizeBitmap(image, imageW, imageH, icon, size, size);    // once, when it is loaded
renderer->drawBitmapNative(x, y, size, size, icon);
```

| Function (`tsl::gfx::Renderer`) | |
|---|---|
| `isHiDPI()` | Drawn at 1.5× |
| `getPixelWidth()`, `getPixelHeight()` | The framebuffer's real size |
| `toPixels(len)` | A layout length in real pixels |
| `drawBitmapNative()`, `drawBitmapRGBA4444Native()` | Draw an image 1:1 in real pixels |
| `hasFullColorFramebuffer()` | The framebuffer is RGBA8888 |

#### Writing the framebuffer yourself

`getCurrentFramebuffer()` keeps an overlay in RGBA4444. With HiDPI on, write `getPixelWidth()` × `getPixelHeight()` pixels, or build with `NO_HIDPI_DIRECTIVE`. Two more options, both called before `tsl::loop`:

- `Renderer::useFullColorFramebuffer(keepFree)` asks for RGBA8888. Each frame, write to `getFullColorFramebuffer()`, or to `getCurrentFramebuffer()` when that is null. `getFramebufferOffset(x, y)` finds a pixel in either.
- `Renderer::useFullScreenFramebuffer(keepFree)` is for a small window moved with `setLayerPos`: notifications stay in the screen's corner at full size.

`keepFree` is the memory in bytes to leave for what your overlay loads later.

---

## Makefile Directives

All directives should be added to both `CFLAGS` and `CXXFLAGS` unless your `CXXFLAGS` is already defined as `$(CFLAGS)`, in which case adding to `CFLAGS` before that line is sufficient.

### Theme & Wallpaper Override

Scopes a `theme.ini` and `wallpaper.rgba` to your overlay at `/config/<OVERLAY_NAME>/`. An animated `wallpaper.uaw` in the same folder is used before `wallpaper.rgba`:

```makefile
UI_OVERRIDE_PATH := /config/<OVERLAY_NAME>/
CFLAGS   += -DUI_OVERRIDE_PATH="\"$(UI_OVERRIDE_PATH)\""
CXXFLAGS += -DUI_OVERRIDE_PATH="\"$(UI_OVERRIDE_PATH)\""
```

If the theme still does not appear, add the `INITIALIZE_IN_GUI_DIRECTIVE` as a fallback:

```makefile
CFLAGS   += -DINITIALIZE_IN_GUI_DIRECTIVE=1
CXXFLAGS += -DINITIALIZE_IN_GUI_DIRECTIVE=1
```

### Language Translations

Requires `UI_OVERRIDE_PATH`. Place ISO 639-1 named JSON files in `/config/<OVERLAY_NAME>/lang/`:

```json
{
  "English String": "Translated String",
  "Another String": "Another Translation"
}
```

Translation is applied automatically on every `drawString` call based on the active Ultrahand language setting.

### Status Bar Widget

```makefile
CFLAGS   += -DUSING_WIDGET_DIRECTIVE=1
CXXFLAGS += -DUSING_WIDGET_DIRECTIVE=1
```

Activates `i2cInitialize()` internally, so remove it from your own service init if present.

### Logging

Enables thread-safe file logging to `<packagePath>/log.txt` via `logMessage()`. Useful for debugging command execution and overlay behavior:

```makefile
CFLAGS   += -DUSING_LOGGING_DIRECTIVE=1
CXXFLAGS += -DUSING_LOGGING_DIRECTIVE=1
```

### Glass Panel

Lets your overlay draw frosted glass under a freely placed panel with `renderer->drawGlassPanel(x, y, w, h, radius, color)`. Panels larger than the menu column (56×90 cells of 8 px) also need their largest size in cells:

```makefile
CFLAGS   += -DUSING_GLASS_PANEL_DIRECTIVE=1
CXXFLAGS += -DUSING_GLASS_PANEL_DIRECTIVE=1
# Optional, only for panels larger than the menu column
CFLAGS   += -DGLASS_PANEL_MAX_W=160 -DGLASS_PANEL_MAX_H=90
CXXFLAGS += -DGLASS_PANEL_MAX_W=160 -DGLASS_PANEL_MAX_H=90
```

With more than 8 MB of overlay memory the panels get the sharper capture. When the heap is too tight for the full one, the glass captures half the screen's height around the panels instead (about half the memory). A panel that waits for its first glass frame appears with it at full strength.

### Glass One Buffer

Shares one buffer between the glass's screenshot and live game reads (480 KB less memory). Useful for overlays that are tight on memory:

```makefile
CFLAGS   += -DUSING_GLASS_ONE_BUFFER_DIRECTIVE=1
CXXFLAGS += -DUSING_GLASS_ONE_BUFFER_DIRECTIVE=1
```

### Favorites

List items whose text starts with the star symbol (`ult::STAR_SYMBOL`) draw the star in Ultrahand's star colors:

```makefile
CFLAGS   += -DUSING_FAVORITES_DIRECTIVE=1
CXXFLAGS += -DUSING_FAVORITES_DIRECTIVE=1
```

### Live Logging

For test builds only. Writes frame timing and glass diagnostics to `/config/ultrahand/live_logging.log` while `live_logging` is on in `config.ini`. Leave it out of release builds:

```makefile
CFLAGS   += -DUSING_LIVE_LOGGING_DIRECTIVE=1
CXXFLAGS += -DUSING_LIVE_LOGGING_DIRECTIVE=1
```

### Back Button Override

Disables the default back-button (`KEY_B`) behavior, allowing your overlay to handle it independently. Useful for overlays that implement custom or full-screen navigation:

```makefile
CFLAGS   += -DNO_BACK_KEY_DIRECTIVE=1
CXXFLAGS += -DNO_BACK_KEY_DIRECTIVE=1
```

### Targeted Optimizations

```makefile
# Apply -O3 to rendering components only (tesla.hpp)
CFLAGS   += -DTESLA_TARGETED_SPEED
CXXFLAGS += -DTESLA_TARGETED_SPEED

# Apply -Os to libultra utility components only
CFLAGS   += -DULTRA_TARGETED_SIZE
CXXFLAGS += -DULTRA_TARGETED_SIZE
```

These can be used together: `TESLA_TARGETED_SPEED` optimizes the hot rendering path while `ULTRA_TARGETED_SIZE` keeps utility code compact.

### Launcher Build

Enables launcher-specific code paths used exclusively when building the Ultrahand Overlay launcher itself. Not intended for general overlay development:

```makefile
CFLAGS   += -DIS_LAUNCHER_DIRECTIVE=1
CXXFLAGS += -DIS_LAUNCHER_DIRECTIVE=1
```

### Exception Wrap (~20KB size reduction)

Intercepts C++ exception entry points at the linker level, eliminating unwind table overhead. Requires including `<exception_wrap.hpp>` at the top of your `main.cpp`:

```makefile
CFLAGS   += -DUSE_EXCEPTION_WRAP=1
CXXFLAGS += -DUSE_EXCEPTION_WRAP=1
CXXFLAGS += -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables
LDFLAGS  += -Wl,-wrap,__cxa_throw \
            -Wl,-wrap,_Unwind_Resume \
            -Wl,-wrap,__gxx_personality_v0
```

---

## Contributing

Contributions are welcome. Please open an [issue](https://github.com/ppkantorski/libultrahand/issues/new/choose), submit a [pull request](https://github.com/ppkantorski/libultrahand/compare), or reach out on [GBATemp](https://gbatemp.net/threads/ultrahand-overlay-the-fully-craft-able-overlay-executor.633560/).

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/X8X3VR194) [![sponsor](https://github.com/ppkantorski/ppkantorski/raw/refs/heads/main/.pics/sponsor-icon.png)](https://github.com/sponsors/ppkantorski)

---

## License

Licensed under [GPLv2](LICENSE) with a [custom library](libultra) under [CC-BY-4.0](SUB_LICENSE).

Copyright © 2023–2027 ppkantorski
