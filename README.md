# VIOFO A229 Plus (2CH) — what you can do over the network, without flashing

Notes and tools from reverse-engineering a **VIOFO A229 Plus** (front + rear, 2-channel) to get
more out of it over the LAN than the stock Wi-Fi app allows — **no firmware flash required** for
any of the headline results. Everything here is driven from another machine on the same network
(the examples assume a Linux box; nothing is specific to any particular home-automation setup).

> ⚠️ **This is unofficial, unsupported reverse engineering.** It is not endorsed by VIOFO. You
> can stop recording, hang the app, or (in the firmware-flash section) brick the camera if you
> ignore the warnings. A dashcam is a safety device — understand each step before you run it, and
> don't do this to a camera you can't physically reach. **Everything is at your own risk.**

## Firmware tested

| Unit | Version |
|---|---|
| Front | `VIOFO_A229S_V1.5_260813` |
| Rear | `V1.3.1_250421` |

The behaviours (HTTP API, RTSP, FTP, the reboot quirk, the root shell) are likely stable across
A229 Plus firmware. **The binary patch is not:** its offsets are specific to front
`V1.5_260813`, and the patcher refuses to run on anything else. If you're on a different build,
the general approach still applies but you'd re-derive the offsets. I only have this one camera
on this one version — reports from other versions are welcome.

## The three things worth the trip

1. **A higher-resolution live view.** The stock RTSP/Wi-Fi live stream is hard-wired to
   **640×360** and there's no command to change it. By patching one entry in a size table inside
   the camera app and running that patched app from the SD card, the live view goes to
   **1080p** — reversible, no flash. → [docs/live-view-patch.md](docs/live-view-patch.md)
2. **Front + rear in one live stream, top/bottom.** The stock "both" view is front with a tiny
   rear inset. A second patch rewrites the compositor so the rear fills the bottom half —
   **both cameras, one 1280×1440 stream**, stamp and all. → [docs/live-view-patch.md](docs/live-view-patch.md)
3. **Full-resolution 2K footage pulled off the camera.** RTSP only ever gives 640×360, but the
   real 2K recordings are reachable over **FTP**, and you can even tail the clip that's being
   written for a **near-live 2K stream**. The catch is honest: it's bounded by *your* Wi-Fi —
   full-rate front+rear at once won't fit most links. → [docs/ftp-fullres.md](docs/ftp-fullres.md)

## What works at a glance

| Capability | Needs root shell? | Needs the patch? | Reversible? |
|---|---|---|---|
| RTSP live view (640×360) | no | no | n/a (stock) |
| Recording on/off, front/rear/both view switch (`cmd=`) | no | no | n/a (stock) |
| Full-res 2K clips over FTP | no | no | read-only |
| Near-live 2K stream (`hdtail` on the camera) | yes | no | delete a file |
| Remote reboot / remote shutdown | yes | no | one-shot flag |
| Persistent root shell | — | no | delete a file + reboot |
| **1080p live view** | yes | **yes** | plain reboot = stock |
| **Front+rear top/bottom live** | yes | **yes** | plain reboot = stock |
| Firmware upgrade (the one thing that *does* flash) | no | n/a | factory reset |

## How it fits together

Three facts about the stock firmware make all of this possible, and none of them require
flashing:

- **It's Linux, wide open on the LAN.** The front unit is a Novatek NA51055 running Linux 4.19
  + BusyBox, with a writable FTP server (`root`, no password) and a serial console that
  auto-logs in as root. The whole camera app is one binary, `/usr/bin/cardv`, including the RTSP
  server. → [docs/firmware-internals.md](docs/firmware-internals.md)
- **The SD card can override the app at boot.** A stock boot hook runs `/mnt/sd/cardv` instead of
  the real app if that file exists. Drop a small script there (over FTP) and you have a
  persistent **root shell** and a place to run patched code — reversible, flash-free.
  → [docs/root-shell.md](docs/root-shell.md)
- **The live stream's size lives in a data table**, hard-wired to one entry. Rewrite that entry
  (and the "both" compositor) in a copy of `cardv`, run it from the SD card, and you get the
  hi-res / top-bottom live view above.

From there:

- **HTTP/NetCtrl API & RTSP** — the stock control surface, the `cmd=` map, live view-switching
  (`cmd=3028`: front / rear / both, no reload), and the commands that will hang the camera.
  → [docs/http-api.md](docs/http-api.md)
- **Full-res over FTP + `hdtail`** — the clip format, pulling finished 2K clips, a 2K still in
  ~2 s, and the near-live tail stream, with the bandwidth reality.
  → [docs/ftp-fullres.md](docs/ftp-fullres.md)
- **Remote reboot & shutdown** — a single `/proc/pwbc` quirk: `touch /tmp/reset && reboot`
  restarts cleanly; a *plain* `reboot` powers the camera fully off (that's your remote
  shutdown). → [docs/remote-reboot.md](docs/remote-reboot.md)
- **The live-view patch** — all three patched builds, what fails (1920×2160 both-cams-full-2K,
  true side-by-side) and why, and how to build/deploy/revert.
  → [docs/live-view-patch.md](docs/live-view-patch.md)

## The one thing that *does* need a flash (and the trap in it)

Upgrading the firmware itself obviously flashes. The mechanism is: **a `.bin` at the SD root is
flashed by U-Boot on the next boot** — not by any command. Notes, if you go there:

- `cmd=3013` does **not** trigger a flash on this build; it **hangs the app** until a
  power-cycle. There is no software-reboot command either. So a flash = stage the file, then
  **cut power** (a relay on the supply, or the button).
- The flash **deletes the `.bin`** after writing (so it won't reflash in a loop) and
  **factory-resets everything**, including the Wi-Fi station target — the camera comes back on
  its own default AP, off your LAN, and you re-point it in the VIOFO app.
- Only flash a **stock** image, or one you can recover: known-good `.bin` staged and **UART
  access confirmed**. A bad or interrupted flash on a camera you can't open is a brick. None of
  the no-flash tricks above carry this risk — that's the whole point of doing them from the SD
  card instead.

## What didn't work, and why

Worth saying plainly so nobody burns time re-trying these:

- **Both cameras full-rate 2K, live at once** — doesn't fit the bandwidth. ~39 Mbit/s needed;
  the camera tops out ~35 Mbit/s even on 5 GHz (CPU-bound there, Wi-Fi-bound on 2.4 GHz). Use
  the top/bottom patch, or front-full + rear-keyframes.
- **1920×2160 top/bottom (full-res both in one frame)** — the camera produces 0 frames: the
  compose sources are sized to the canvas, so a 2160-tall canvas upscales the 1440 front and
  fails. 1280×1440 is the ceiling for 16:9 halves. → [docs/live-view-patch.md](docs/live-view-patch.md)
- **True side-by-side live** — not built for this model's live compositor; only top/bottom works.
- **Resizing the live view at runtime via a command** — impossible: no live-view *size* command
  exists, and the encoder's max buffer is allocated at 640×360. Hence the binary patch.
- **HD live over LTE / a slow remote link** — won't hold (upload ~10 Mbit/s here; the stream
  froze). Stills work remotely; moving HD is LAN-only unless you re-encode to ~720p on your own
  hardware.
- **`cmd=3013` as a flash trigger** — hangs `cardv` (see above). The flash is file-at-SD-root +
  power-cycle, nothing else.

## Repo layout

```
docs/
  http-api.md            stock HTTP/NetCtrl API, RTSP, cmd=3028 view switching, "never send" list
  firmware-internals.md  SoC, partitions, cardv, the size table, the open debug access
  ftp-fullres.md         full-res 2K over FTP, clip format, hdtail, the bandwidth limit
  remote-reboot.md       the /proc/pwbc power-off trap: clean reboot vs. remote shutdown
  root-shell.md          the SD boot-hook root shell + its security implications
  live-view-patch.md     the hi-res / top-bottom patch: how, build, deploy, revert, limits
tools/
  mkpatch.py             the live-view patcher — runs on YOUR extracted cardv (ships no binary)
  hdtail.c               near-live 2K stream by tailing the growing recording (runs on the camera)
  cardv-wrapper.sh       the SD boot wrapper (IPs redacted → placeholders)
  temp.cgi               SoC-temperature endpoint helper
  httpd-www.conf         allow-list for the temperature endpoint
```

## Reproducing this

You need: the camera on a LAN you control; your own firmware from VIOFO, unpacked with
**[NTKFWinfo](https://github.com/EgorKin/NTKFWinfo)**; `python3`; and a cross-compiler for the
camera's ARMv7/musl userland if you want `hdtail` (I used [zig](https://ziglang.org) as a
one-liner C cross-compiler — see the header of `tools/hdtail.c`). For consuming the streams I put
a single-client relay ([go2rtc](https://github.com/AlexxIT/go2rtc)) in front of the camera's RTSP
and fanned out from there, but any RTSP relay/NVR works — the camera itself only serves **one**
RTSP client.

## Credits

- **[NTKFWinfo](https://github.com/EgorKin/NTKFWinfo)** by EgorKin — unpacks/repacks the Novatek
  firmware and fixes the CRCs. None of the firmware analysis would have been possible without it.
  The `mkpatch.py` patcher here is original, but it operates on a `cardv` you extract with
  NTKFWinfo.
- [go2rtc](https://github.com/AlexxIT/go2rtc) by AlexxIT — the RTSP relay I fanned the streams
  out from.
- [zig](https://ziglang.org) — cross-compiling `hdtail.c` for the camera.
- `ubi_reader`, `pyelftools` — supporting the firmware/binary analysis.

VIOFO, A229, and related names are trademarks of their owner; this project is not affiliated with
or endorsed by VIOFO.

## Disclaimer

- **Not affiliated.** This is an independent, unofficial project. I am not affiliated with,
  endorsed by, or sponsored by VIOFO or any other company, product, or project named here
  (including Novatek, the authors of NTKFWinfo, go2rtc, zig, or any other tool). All trademarks,
  product names, and firmware belong to their respective owners.
- **At your own risk.** Everything here is provided for educational and interoperability purposes
  only, with no warranty of any kind. Reverse-engineering and running unofficial code on your
  camera can stop it recording, hang it, void your warranty, or — in the firmware-flash section —
  permanently brick it. You are solely responsible for anything you do with this information, and
  for complying with the laws and regulations that apply to you. If you are not comfortable with
  that, don't do it.
- **Free and non-commercial.** This project is free, open, and non-commercial. It is shared to
  help other owners get more out of hardware they already own. It is not for sale, carries no
  warranty or support obligation, and nothing here should be sold or passed off as an official
  VIOFO capability.

## No binaries here

This repo contains **no VIOFO firmware and no `cardv` binary** (stock or patched) — `cardv` is
VIOFO's copyrighted code. It ships only original tooling (the patcher, `hdtail.c`, the wrapper)
and documentation. To use the live-view patch you extract `cardv` from *your own* camera's
firmware and run the patcher against it.

## License

The code and scripts in `tools/` are MIT-licensed (see [LICENSE](LICENSE)). The documentation is
provided as-is for educational and interoperability purposes.
