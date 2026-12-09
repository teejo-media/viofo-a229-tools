# The stock HTTP / NetCtrl API and RTSP

Everything in this file works on a **stock, un-flashed** camera in Wi-Fi station mode. No
root shell, no patch. All you need is to be on the same LAN as the camera.

> Replace `<CAMERA_IP>` with your camera's LAN address throughout.

## RTSP live view

```
rtsp://<CAMERA_IP>/xxx.mov        # also: rtsp://<CAMERA_IP>  and  rtsp://<CAMERA_IP>:554/
```

- The stream is **640×360 H.264, ~1.3 Mbit/s, ~24 fps actual** (it advertises 30). It is a
  dedicated second encoder path ("AOF LiveView"), **not** the recording encoder. It is this
  size in *every* mode — recording on or off, every PIP/view setting. There is no
  higher-resolution stream and no second substream in stock firmware. Full-resolution video
  only ever goes to the SD card (see [ftp-fullres.md](ftp-fullres.md)).
- **The camera serves exactly one RTSP client.** A second client causes `4xx` / timeouts for
  everyone. Put a relay (e.g. [go2rtc](https://github.com/AlexxIT/go2rtc)) in front of it and
  make the relay the only client; fan out from there to players/NVR.
- It is rock-solid on the LAN. It stalls within seconds over a slow/remote link (LTE, VPN) —
  that is the link, not the camera. Probe from inside the LAN.

## Control commands (`cmd=`)

HTTP GET against port 80:

```
http://<CAMERA_IP>/?custom=1&cmd=<id>&par=<value>
```

`cmd=3002` returns the full list of supported ids for your firmware (95 of them on
V1.5_260813). `cmd=3014` returns all current settings as XML — treat it as the source of
truth for the live values. The ones worth knowing:

| cmd | par | Effect | Notes |
|-----|-----|--------|-------|
| `2001` | `0` / `1` | SD recording off / on | Verified; `cmd=3014` reflects it, rec timer `2016` resets/counts |
| `3028` | `0` / `2` / `1` / `3` | **Live-view source: front / rear / front+rear inset** | See below |
| `3012` | — | Firmware version string | e.g. `VIOFO_A229S_V1.5_260813;V1.3.1_250421` |
| `3014` | — | All settings (XML) | Baseline / ground truth |
| `3017` | — | SD free space | |
| `2016` | — | Current clip elapsed time | Handy "is it recording?" probe |

### Live-view source switching (`cmd=3028`) — a useful stock trick

Switching the live view between cameras happens **live, with no reload and no button press** —
the running RTSP stream just changes source:

- `3028&par=0` → **front** only
- `3028&par=2` → **rear** only (full frame)
- `3028&par=1` or `3028&par=3` → **front + rear inset** (rear in the top-left quarter). The
  camera stores `par=1` as `3`, so a read-back shows `3`.
- `3028&par=12` → also front+rear inset on this model (**not** side-by-side, despite what some
  A129-era notes suggest).

So on stock firmware you can flip front/rear/both from a dashboard button or an automation.
**This is independent of resolution** — it is always the 640×360 stream.

> Interaction with the live-view patch: the top/bottom patched build
> ([live-view-patch.md](live-view-patch.md)) specifically reworks the "both" compositor (mode
> 12). With that build you pin the view to "both" (`3028=3`) and get one combined top/bottom
> stream; you stop switching sources. If you run the plain 1080p front-only patch instead, the
> 3028 switching still behaves as above.

## Commands to NEVER send to a live camera

These either reset/reformat, change the radio, or (worse) are undocumented on this model and
can **hang the app** with no reply until a power-cycle. Avoid unless you have a recovery plan:

- `3001` (mode), `3003` (Wi-Fi), `3004` (format), `3010` / `3011` (reset), `3018`, `3033`
  (Wi-Fi mode — leave at `1` = station), `3029` (returns Wi-Fi credentials).
- `2014` is a setter (live-view bitrate), not a reader.
- **`3013` does not flash firmware on this build — it hangs `cardv`** (frozen clock, dark feed,
  blinking REC LED, HTTP stops answering) until a power-cycle. See
  [the "what didn't work" section of the README](../README.md). The software restart commands
  `9095` / `9423` seen on other VIOFO models are **not** in this camera's `3002` list.

## Time zone

The clock is GPS time plus a **manual** time-zone offset set in the app/menu; it does not do
DST automatically (except a US-DST toggle). The zone index exists internally (GMT+0=0, +1=1,
+2=2, …) but there is **no `cmd=` id for it** in the `3002` list, so it is not Wi-Fi-settable —
you set it in the VIOFO app twice a year, or you leave it and live with the offset.
