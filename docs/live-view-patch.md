# The no-flash hi-res / top-bottom live view

This is the headline result: a **higher-resolution live view** (up to 1080p), and **front+rear
composed top/bottom in one live stream**, from a camera whose stock live stream is fixed at
640×360 — **without flashing firmware**. You run a patched copy of the app from the SD card; a
plain reboot drops you back to stock.

> **Firmware:** all offsets are for front **V1.5_260813**. On any other build the patcher's
> asserts fail and nothing is written — you'd re-derive the offsets for your version.

## What's actually achieved

| Build (`tools/mkpatch.py`) | Live view | Notes |
|---|---|---|
| `1920 1080 6000` | front **1920×1080**, ~4.7 Mbit/s, keeps the date/time stamp | the clean "just make the preview sharp" build |
| `1280 720 4000` | front **1280×720** | works, but loses the date/time stamp at 720 width |
| `1280 1440 6000 … --tb` | **front top, rear bottom**, 1280×1440, 30 fps, stamp fixed | one stream with both cameras |

All three keep recording intact (verified 1800/1800 frames per minute), run at ~45 °C, and add
only moderate CPU. Latency at the relay edge is ≤1 s for the 1080p build.

## Why it works

The RTSP/Wi-Fi live stream is hard-wired to **entry 30** of a size table in `cardv`
(`640×360 / 30 / 307200 B/s`; see [firmware-internals.md](firmware-internals.md)). There is no
command to resize the live view at runtime — the encoder path's max buffer is allocated at
640×360, so even a runtime set can't grow it. But the size comes from that static table, so
**rewriting entry 30 (plus the PIP compose buffer size) resizes the live encoder at startup.**
That's the whole 720p/1080p patch: ~12–13 bytes.

### Top/bottom (`--tb`)

The "both" view is composed by `PipView_OnDraw_3sensor`, mode 12, which stock draws as front
full-canvas with the rear scaled into the top-left quarter (the inset). `--tb` rewrites that
one function's destination rectangles — front → top half `{0,0,W,H/2}`, rear → bottom half
`{0,H/2,W,H/2}` — using a NEON trick that keeps the exact instruction count so nothing else
shifts. Set the live view to "both" (`cmd=3028=3`) and you get one combined stream.

### The 1280-width date/time stamp fix

The on-screen date/time is drawn by `cardv` (`MovieStamp_*`), and the padding between the
speed/GPS text and the date is chosen by a switch over a per-path *layout width* that only knows
`{3840, 2560, 1920, 640}`. At an unknown width like 1280 it picks the 2560 layout → a 135-char
string → the date lands at ~x=1400, off a 1280 canvas. The fix stores the **640** layout width
for the patched width via a 7-instruction stub in a zero gap between `.fini` and `.rodata` (same
executable segment), so the date fits — without touching the font, template, or real width. The
patcher adds this automatically whenever `W` isn't one of the four known widths.

## What does NOT work, and why

- **1920×2160 top/bottom (full 2K both)** fails: the camera decodes 0 frames. Two reasons —
  the common compose pool is too small (the patcher grows it, that part's fine), but the real
  blocker is that the **source VPRC outputs are sized equal to the canvas**, so a 2160-tall
  canvas asks the 1440-tall front sensor to upscale and produces nothing. Decoupling source size
  from canvas size would need more surgery (where the app hands the display size to the imaging
  library) and isn't done. With 16:9 halves the ceiling is therefore **1280×1440** (source
  height ≤ 1440); a side-by-side variant would cap at 2560×720.
- **True side-by-side** live isn't built for this model's live compositor (the SDK
  `SideBySide`/`Both2` layouts aren't wired up); `--tb` is top/bottom only.
- **720p loses the date/time stamp** unless you also apply the stamp fix (the patcher does this
  for you at non-standard widths; 1080p is a known width so it keeps the stamp natively).

## Build it

You need your **own** stock `cardv`, extracted from your firmware with
[NTKFWinfo](https://github.com/EgorKin/NTKFWinfo) (this repo ships no binary):

```sh
# 1080p front preview
python3 tools/mkpatch.py 1920 1080 6000 cardv.1080 /path/to/your/stock/cardv

# front+rear top/bottom, 1280x1440
python3 tools/mkpatch.py 1280 1440 6000 cardv.tb --tb /path/to/your/stock/cardv
```

It prints the output dimensions and the patched file's md5, and refuses (asserts) if the input
isn't the expected build.

## Deploy it (reversibly, from the SD card — no flash)

Uses the same SD boot-hook as the root shell ([root-shell.md](root-shell.md)) and the wrapper in
`tools/cardv-wrapper.sh`. Over FTP from a LAN machine:

```sh
curl -T cardv-wrapper.sh "ftp://root:@<CAMERA_IP>/cardv"           # the boot wrapper
curl -T cardv.1080       "ftp://root:@<CAMERA_IP>/lv/cardv.default"# the patched app
echo 0 > view && curl -T view "ftp://root:@<CAMERA_IP>/lv/view"    # 0=front (use 3 for --tb builds)
```

Then reboot. The wrapper runs the patched app from a RAM copy and keeps a **120-second guard**:
if the patched app doesn't stay up, the *next* boot automatically falls back to stock — so a bad
patch self-recovers. To go back to stock permanently, delete `/mnt/sd/lv/cardv.default` (or the
whole `/mnt/sd/cardv` wrapper) and reboot. Nothing in the firmware was changed.

## Recovery

Worst case (a patch that hangs every boot): the SD guard makes the next boot stock on its own.
If you ever disable the guard or brick a boot anyway, the stock image's **UART serial console
auto-logs in as root** — that's your last-resort recovery, so don't run any of this on a camera
you can't physically open.
