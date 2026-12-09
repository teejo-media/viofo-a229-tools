# Firmware internals (offline analysis)

This is what the firmware turned out to be, from unpacking the two `.bin` files **offline** —
no camera changes to learn any of this. It is the map that made the live-view patch and the
root shell possible. All of it is for the version tested here:

- **Front:** `VIOFO_A229S_V1.5_260813` (the build this repo's offsets target).
- **Rear:** `V1.3.1_250421`.

> Get your own firmware from VIOFO's site/app, and unpack it yourself with
> **[NTKFWinfo](https://github.com/EgorKin/NTKFWinfo)** by EgorKin. This repo ships no firmware
> and no extracted files.

## Front unit (`FWA229S.bin`)

- **SoC: Novatek NA51055** (NT96660-class, dual Cortex-A9). Front image sensor Sony IMX675.
- **It runs Linux**, not a closed RTOS: U-Boot `ub51055`, **Linux 4.19.91**, BusyBox userland,
  and an editable **UBIFS** rootfs + app partition. NTKFWinfo unpacks and repacks both cleanly
  and fixes the Novatek CKSM header and the partition/whole-file CRCs.
- 5 partitions: `fdt` (board DTB), `uboot`, `kernel` (uImage, uncompressed), `rootfs`
  (~66 MB UBIFS), `app` (~2 MB UBIFS — ISP/AE/AWB tuning, sensor config, `application.dtb`).
- The **entire camera application is one stripped ~9.7 MB ARM binary, `/usr/bin/cardv`**: the
  menu, the recording pipeline, the HTTP/NetCtrl server, and an **embedded live555 RTSP
  server** (the `/bin/nvtrtspd` path is a dead fallback). Everything interesting lives in this
  one binary.

### Debug access already present in the stock image

You do not need to flash anything to get root — the stock image is wide open on the LAN:

- `/etc/passwd`: `root` has **no password**.
- `/etc/inittab`: the serial console (`ttyS0`) **auto-logs in as root**. A UART header on the
  board is an instant root shell (and the recovery path if you ever break a boot).
- `/etc/inetd.conf` (started at boot): **FTP on :21, `ftpd -w /mnt/sd` (writable)**, and TFTP
  on :69. `telnetd` lines are present but commented out.
- So: FTP gives networked read/write of the whole SD card (confirmed reachable on the LAN,
  login `root` / empty password), and UART gives a root console. The SD boot-hook trick in
  [root-shell.md](root-shell.md) turns the FTP write access into a persistent network root
  shell without flashing.

## Rear unit (`EthcamTxFW.bin`)

- The rear is an **Ethernet camera** ("Ethcam"), SoC **NA51089**, running a **closed RTOS**
  (not Linux): `fdt`, `fdt.app`, `uboot`, one compressed `rtos` blob. You cannot get a shell
  on it the way you can on the front.
- It sits on a **private front↔rear link at `192.168.0.12`** (a fixed internal address, not on
  your LAN) and sends H.265 (`ethcamD1`) and H.264 (`ethcamD2`) to the front unit, which muxes
  and records them. So the rear's full-res H.264 only reaches the outside world *through* the
  front: via the recorded file, or via the front's live compositor.

## The tables inside `cardv` that matter

Decoded out of `cardv`'s `.data` (used by the patch and the API notes):

- **NetCtrl command table** — the 95 `cmd=` ids and their tags (same set `cmd=3002` reports).
- **Size table @ `0x91fdb0`** — 34 entries × 108 bytes, `{w, h, fps, byterate, …, gop, …}`.
  The Wi-Fi/RTSP live stream is **hard-wired to entry 30** = `640×360 / 30 / 307200 B/s`. This
  is the single most important finding for the live-view patch: change entry 30 and the live
  stream changes size. (Entry 25 = 1280×720, entry 19 = 1920×1080, as ready-made templates.)
- **Settings/menu + option-value tables** — meanings of the menu codes: resolution
  (`4=1440P30`, `6=1080P30`, dual `63=1440P30+1440P30`, `13=1080P30+1080P30`), video bitrate
  (`0=Low…3=Max`), loop length, G-sensor, Wi-Fi band (`0=off, 1=2.4, 2=5`), language, and the
  ordered time-zone list. **Caveat:** the menu's internal setting-ids are a different number
  space from the `cmd=` ids, and the observed `cmd=3014` values don't map 1:1 to the single-cam
  resolution table (2002 is a packed dual-mode index on this 2-camera model). Use these tables
  to read *meanings*; use a live `cmd=3014` for the actual values.

## Record-resolution ceiling

From the menu registry: single camera **1440P (2K) max**; dual **1440P30+1440P30** or
**1080P30+1080P30**; fps 30 / 27.5. The SDK's `SideBySide` / `Both2` layout names exist in the
binary but are **not built** for this model's menu — there is no single-frame side-by-side
*recording* mode, and the rear arrives already encoded. (The live compositor is a different
story — see [live-view-patch.md](live-view-patch.md).)
