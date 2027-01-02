# Ultrahand notifications: the `.notify` API

Any homebrew (an overlay, a sysmodule, an app) can show a notification in Ultrahand by writing a
small JSON file. Nothing has to be linked: libultrahand is not needed on the writer's side.

## 0. Which way to use

| You are | One-off notification | Live (progress) notification |
|---|---|---|
| A libultrahand overlay, showing it while it runs | `tsl::notification->show(...)` / `showNow(...)` | `tsl::notification->showLive(...)`, `updateLive`, `finishLive`, `dismissLive` (section 6) |
| Any process (overlay, sysmodule, app), shown by whichever overlay is running | a `.notify` file (section 1), or `ult::pushNotificationJson` | a `.notify` file with `"update"` (section 4), or `ult::LiveNotification` (section 6) |

Direct calls (`tsl::notification->...`) only show inside the calling overlay, and end when it
closes. `.notify` files are shown by any libultrahand overlay, and a live one carries on
from one overlay to the next. All existing calls and keys work as before: the new
parameters have defaults, and the new keys are ignored by an older Ultrahand (before 2.7.0).

## 1. Posting a notification

Write a file to

```
sdmc:/config/ultrahand/notifications/<App>-<tick>.notify
```

- `<App>` is your app's name, with no `-` in it. It names the icon and the mute flag (below).
- `<tick>` is `armGetSystemTick()` at the time of writing. Ultrahand uses it to tell a fresh
  notification from one left over from before it started.
- Write the JSON to a temporary name first (e.g. `<App>-<tick>.tmp`) and `rename` it to the
  `.notify` name, so Ultrahand never reads a half-written file.

The smallest notification:

```json
{"text":"Hello"}
```

Ultrahand reads the folder every 300 ms. When a notification ends (it times out or the user
dismisses it), Ultrahand deletes its file.

## 2. Keys

| Key | Type | Default | Meaning |
|---|---|---|---|
| `text` | string | (required) | The body. `\n` starts a new line. Words can have a color: see below. |
| `title` | string | none | A bold first line. With a title, text is left-aligned by default. |
| `font_size` | number | 26, or 24 with a title | 8 to 48. |
| `duration` | number (ms) | 4000 | 500 to 30000. `0` keeps it up until dismissed. A live (`update`) one counts it from its final text. |
| `priority` | number | 20 | Higher shows first when several wait. |
| `silent` | bool | false | No notification sound. Good for routine events (deletes, renames). |
| `show_time` | `"false"` | shown | Hides the time stamp. |
| `alignment` | `"left"`, `"center"`, `"right"` | center, or left with a title | Text alignment. |
| `split_type` | `"word"` or `"char"` | auto | Where long lines wrap. |
| `live` | bool or ms | true (3000 ms) | A live notification written more than this long before Ultrahand started is dropped unseen. `false` always shows it. |
| `update` | bool | false | **New in 2.7.0.** The notification follows its file while shown (live progress). See section 4. |
| `scroll` | bool | false | **New in 2.7.0.** A line too wide for the notification scrolls sideways instead of wrapping. See section 5. |
| `live_timeout` | number (ms) | none | **New in 2.7.0.** For a live (`update`) one: taken down (and its file deleted) when its text hasn't changed for this long, so a writer that stopped without finishing (a cancelled transfer) doesn't leave it up. 1000 to 600000. |

Booleans may also be written as the strings `"true"` / `"false"`. Unknown keys are ignored, so
an Ultrahand before 2.7.0 simply shows a notification with `update` or `scroll` as a normal, static one.

### Colors, bold and italic in `text` and `title`

**New in 2.7.3.** `{#RRGGBB}`, `{#RGB}` or `{#name}` starts a color, `{$bold}` and `{$italic}` start a style.
They last until `{/}` (back to normal text in the theme's color) or the end of the text, over line breaks too:

```json
{"title":"{#green}Backup{/} complete", "text":"Saved {#FFAA00}{$bold}12 files{/} to the {$italic}SD card{/}"}
```

- Names: `green`, `red`, `blue`, `yellow`, `orange`, `pink`, `purple`, `white`, or a color of the user's
  theme: `text`, `info`, `header`, `warning`, `section`, `on_value`, `off_value`, `healthy_ram`, `neutral_ram`,
  `bad_ram`.
- It works the same in `tsl::notification->show(...)`, live notifications and Ultrahand's `notify` command.
- Bold, italic and a color can be on together. A new color replaces the one before it and keeps the style.
- Nothing nests: `{/}` always ends the color and the styles.
- Anything else in braces is shown as it is written. So are the tags themselves, by an overlay built
  with a libultrahand before 2.7.3.
- The word "Ultrahand" is drawn as the logo, in the theme's logo colors, unless it has a color.

## 3. Icon and mute flag

- Icon: `sdmc:/config/ultrahand/assets/notifications/<App>.rgba`. Raw RGBA8888 pixels, square,
  8 to 128 px a side, no header (its side is the square root of size / 4).
- Mute: if `sdmc:/config/ultrahand/flags/notifications/<App>.flag` exists, your notifications are
  deleted unseen. Users toggle this in Ultrahand; you don't have to check it yourself.

## 4. Live notifications (`"update": true`)

Use this for anything that changes while it is on screen: a transfer, a download, a build.

1. Post the notification as in section 1, with `"update": true`. Keep its path.
2. To change it, rewrite **the same file** with new JSON. Ultrahand re-reads every shown live
   notification every 300 ms (every 100 ms on Switch 2) and swaps in the new `text` and `title`, in place: no fade,
   no sound. Only those two keys change after posting.
3. While live, it does not time out. The user can still dismiss it.
4. It stays up when the user switches overlays: the next overlay picks it up from its file.
   A live file that hasn't been rewritten for 2 minutes is treated as left behind (its
   writer is gone) and dropped.
5. To finish, rewrite the file one last time with `"update": false` and the final text (a
   summary, say). From then on it times out after its `duration` (as first posted) like any notification,
   with the notification sound unless that last write has `"silent": true`. Ultrahand
   deletes the file when it's gone.
6. To take it down at once instead (cancelled), delete the file. It fades out the next time Ultrahand looks.
7. If the file is gone when you go to rewrite it, the user dismissed it. Stop updating it,
   and don't recreate it. (Post a separate notification for the result if you still want one.)

Rewriting in place on Horizon:

- Open with `fopen(path, "r+b")`. If that fails, check whether the file is still listed in
  its folder (`opendir`/`readdir`, not `stat`, which opens the file too). Listed: Ultrahand
  is reading it at that moment (only one process can have a file open while it is
  written), so try again shortly. Not listed: it is gone (step 7).
- A file opened this way cannot be written past its current end. Set its length first with
  `ftruncate(fileno(f), length)`, then `fwrite` the new JSON from the start.
- Use `setvbuf(f, nullptr, _IONBF, 0)` so the write goes out in one piece.
- Write no more than about 3 times a second. Faster ones are wasted SD work: on Switch 1
  Ultrahand only looks every 300 ms (sys-haze writes twice a second).

```c
// Rewrites a shown notification in place; false when it is gone (dismissed)
static bool rewrite(const char* path, const char* json, int n) {
    FILE* f = fopen(path, "r+b");
    if (!f) return false;
    setvbuf(f, NULL, _IONBF, 0);
    ftruncate(fileno(f), n);
    fwrite(json, 1, n, f);
    fclose(f);
    return true;
}

// Post once (write "<App>-<tick>.tmp", then rename it to path; section 1)
//   {"title":"MyApp","text":"Downloading · 0%","update":true,"silent":true,"scroll":true,"duration":5000}

// Each change
char json[512];
int n = snprintf(json, sizeof json,
    "{\"title\":\"MyApp\",\"text\":\"Downloading · %d%%\",\"update\":true,\"silent\":true,\"scroll\":true}", pct);
if (!rewrite(path, json, n)) shown = false;   // dismissed: stop updating

// Done: the final text, then it times out on its own (with the sound)
n = snprintf(json, sizeof json,
    "{\"title\":\"MyApp\",\"text\":\"Download complete\",\"update\":false}");
rewrite(path, json, n);
```

## 5. Scrolling lines (`"scroll": true`)

With `scroll`, each line of `text` (split at `\n`) stays on one line. A line wider than the
notification (with a title: past the time stamp's right edge) scrolls exactly like a focused list item's long label in Ultrahand: it waits
2 s, eases up to 166 px/s, runs until a copy of the line (8 spaces behind it) reaches the
start, eases to a stop, rests 1 s, and repeats. Lines that fit don't move. It works with
`update`: put the long, changing part (a file name, a song title) on its own line.

Without `scroll`, long lines wrap onto the next line as before.

## 6. Live notifications in code

**Direct, in your overlay** (libtesla). Ends when your overlay closes. Thread-safe.

```cpp
const u32 id = tsl::notification->showLive("Downloading · 0%", 26, "MyOverlay");
// showLive(msg, fontSize = 26, title = {}, durationMs = 4000, scroll = true, silent = true)
tsl::notification->updateLive(id, "Downloading · 42%");     // in place; no time-out while live
if (!tsl::notification->isLiveShown(id)) { /* the user dismissed it */ }
tsl::notification->finishLive(id, "Download complete");      // last text, then it times out (with the sound)
// or: tsl::notification->dismissLive(id);                   // take it down now
```

Each call returns false once the notification is gone (dismissed). An empty title keeps
the one it has.

**File-backed, from anywhere** (libultra, `ult::LiveNotification`). Writes and rewrites
the `.notify` file for you, following section 4 (tick name, tmp + rename, in-place rewrite,
busy retry). It carries on across overlays.

```cpp
ult::LiveNotification n("MyApp", "MyApp");   // (appID, title = {}, fontSize = 26, durationMs = 4000, scroll = true)
n.update("Downloading · 0%");                // the first call posts it
if (!n.update("Downloading · 42%")) { /* dismissed: stop */ }
n.finish("Download complete");               // or n.dismiss();
```

Call `update` at most about 3 times a second (an unchanged text is not written again).
Destroyed while still live, it is taken down. A sysmodule without libultrahand can follow
section 4 by hand (sys-haze's `notifier.cpp` does).

## 7. Example: sys-haze

sys-haze (`sysHaze/source/notifier.cpp`) uses all of the above:

```
title: sys-haze
text:  Gamedump (Part 00).nsp            <- scrolls if too long
       Receiving · 42% · 244.1 MB/s
       1.673 GB / 3.912 GB · 0:10 left   (no size known: 5.214 GB · 1:02 elapsed)
keys:  "update":true, "scroll":true, "silent":true, "live_timeout":15000
```

When the transfer finishes it rewrites the same file with the summary and `"update": false`
(`Received 1 file (3.912 GB) / in 16.0s · 244.5 MB/s`), which then times out with the sound.
Deletes and renames are posted with `"silent":true`.
