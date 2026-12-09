# Full-resolution footage off the camera over the LAN (no flash)

The 640×360 RTSP stream is the only *stream* a stock camera gives you, but the **full-res
recordings are reachable over the network by FTP** — this is the biggest no-flash win.

## FTP access

The stock firmware runs `ftpd -w /mnt/sd` (writable) on port 21. Login is **`root` with an
empty password** (anonymous is rejected). It serves the SD-card root:

```
ftp://root:@<CAMERA_IP>/
  DCIM/Movie/            full-res clips (loop + event)
  DCIM/Movie/Parking/    parking-mode clips
  DCIM/Photo/            stills
  format.txt
```

Reachable on the LAN only (same link caveat as RTSP — it won't work over a slow remote link).

### Clip format

- Clips are **~1–5 min loop files** (length follows your loop setting), named
  `YYYY_MMDD_HHMMSS_<seq>F.MP4` (front) and `…R.MP4` (rear).
- **Both front and rear are H.264 2560×1440 (2K) on disk** — the rear is H.264 here, not H.265.
- At 1440P/Normal that's roughly **9 GB/hr per camera (~18 GB/hr for both)**.
- A finished clip is simply one for which a newer clip exists. To archive, poll the `Movie`
  listing and pull everything older than the current newest file.

Because `ftpd` is writable, `STOR`/`DELE` also work. That is a convenience (and a risk — see
the security notes). Treat the camera as the FTP *server*; it cannot push to you.

## Near-live 2K, by tailing the clip that's being written

You don't have to wait for a clip to finish. The active clip grows in place and you can read
the tail of it. Two things built on that are in `tools/`:

### A 2K still on demand

Read the file head (the `moov`/`avcC` box, which holds SPS/PPS) plus the last few MB of the
growing clip, find the newest IDR frame, wrap it Annex-B and hand it to ffmpeg → a **2560×1440
JPEG about 2 seconds after the moment**, for a few MB of transfer. Works for front and rear.
No on-camera code needed — pure FTP range reads. (The prototype that proved this isn't shipped,
but it's ~30 lines around the layout described below.)

### A near-live 2K video stream — `tools/hdtail.c`

For an actual moving picture, FTP range-reads per frame are too slow; `hdtail.c` is a tiny
static ARM helper that runs **on the camera**, reads the growing clip directly off the SD card,
and emits a clean H.264 Annex-B elementary stream on a socket for one client (feed it to a
relay like go2rtc). See [the README's hdtail section](../README.md). The key facts it relies on:

- Clip layout: `ftyp`, `skip`, a `moov` placeholder (already carrying `avcC`), `skip`, then
  `mdat` with a 64-bit size. Video data starts at offset 65536.
- In `mdat`, **every video sample is one length-prefixed NAL** (IDR starts `65 88`, P-frame
  `21 9a/9b` — note the P-frame has `nal_ref_idc=1`, so it's `0x21`, not `0x41`). Samples are
  padded to 4 bytes, with a 512-byte AAC chunk after some frames and the occasional 8/16 KB
  non-video block.
- **SPS/PPS are only in `avcC`, never inline**, so they must be injected before every IDR.
- Front GOP 15 (2 keyframes/s), rear GOP 30 (1/s), 1800 samples/min = 30 fps.

## The hard limit: your network, not the camera

This is the honest caveat for anyone recreating it. The camera's SD read (~27 MB/s), CPU, and
the recording itself are **not** the bottleneck — your Wi-Fi is.

- On **2.4 GHz** (single-stream HT20) the camera tops out around **22–27 Mbit/s** of FTP. Front
  2K is ~20 Mbit/s, so a full-rate front tail *just* fits and front+rear does not.
- Moving the camera to **5 GHz** (it has a dual-band RTL8821CS) raises FTP to ~**32–37 Mbit/s**,
  and then the **camera CPU** becomes the ceiling (~35 Mbit/s practical). Front 2K fits
  comfortably; **front + rear at full rate (~39 Mbit/s) still does not.**
- Over **LTE / a remote link**, HD doesn't work at all (upload measured ~10 Mbit/s here; a 2K
  stream froze). Stills are fine remotely; moving HD is a LAN thing. For remote HD you'd
  re-encode down to ~720p on your own hardware, not on the camera.

Workable "both cameras" shapes: **front full-rate + rear keyframes-only** (`hdtail R key`,
~1 fps, <1 Mbit/s), or accept that "both in HD at once, live" isn't in the bandwidth budget and
use the top/bottom live-view patch instead ([live-view-patch.md](live-view-patch.md)), which
composes both into one modest stream on the camera.
