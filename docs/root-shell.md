# A root shell on the camera, without flashing

The live-view patch, `hdtail`, and remote reboot all need a way to run code on the camera. You
can get a persistent root shell **without flashing firmware**, using access the stock image
already leaves open.

> ⚠️ **Read the security section before you do this.** It opens an unauthenticated root shell on
> your LAN. That's fine behind a trusted router you control; it is not something to leave on an
> untrusted network.

## Why it's even possible

The stock firmware ships wide open (see [firmware-internals.md](firmware-internals.md)): `root`
has no password, FTP is writable over the LAN, the SD card is mounted without `noexec`, and
BusyBox on the camera includes the `telnetd` applet (it's just not started normally).

## The SD boot-hook trick

The stock boot script `/etc/init.d/S99_Sysctl` contains:

```sh
if [ -f /mnt/sd/cardv ]; then ./mnt/sd/cardv & ...
```

So **if a file `/mnt/sd/cardv` exists, the camera runs it instead of `/usr/bin/cardv`** at boot.
Because the hook takes that branch *instead of* launching the real app, your file has to start
the app itself. The minimal version is three lines:

```sh
#!/bin/sh
telnetd -l /bin/sh &
exec /usr/bin/cardv
```

`-l /bin/sh` skips the login prompt and drops straight to a root shell (root has no password
anyway). `tools/cardv-wrapper.sh` in this repo is the full version — it also wires up the
live-view patch, `hdtail`, and the temperature endpoint, with a self-recovery guard.

## Installing it (over FTP, from any LAN machine)

```sh
curl -s -T cardv "ftp://root:@<CAMERA_IP>/cardv"     # ftpd root = /mnt/sd, so this lands at /mnt/sd/cardv
```

Read it back and verify it's byte-identical before you rely on it. It activates on the next
boot (see [remote-reboot.md](remote-reboot.md)). After that:

```sh
telnet <CAMERA_IP>        # passwordless root /bin/sh; recording keeps running alongside
```

`telnetd` is raw (no login to drive), so for scripting, talk to port 23 with a small socket
client that strips the telnet IAC bytes, or use an expect-style wrapper.

## Reverting

Delete the file and reboot — **no firmware was touched**, so all your settings and Wi-Fi config
are intact (unlike a flash, which factory-resets):

```sh
curl -s "ftp://root:@<CAMERA_IP>/" -Q "DELE /cardv"   # or delete /mnt/sd/cardv from the shell
touch /tmp/reset && sync && reboot
```

## Security — read this

- While `/mnt/sd/cardv` is present, **anyone on the LAN can telnet in as root with no password**,
  and (separately, and already true on stock firmware) **anyone on the LAN can read/write the
  whole SD card over FTP as root with no password**, including staging a firmware image at the
  SD root. These are real exposures.
- This is acceptable only behind a router you fully control, ideally with the camera on an
  isolated VLAN/subnet. It is **not** acceptable on a shared or untrusted network.
- A bad script in the wrapper can stop recording or fail a boot. The wrapper in this repo
  mitigates that with a 120-second guard that makes the *next* boot fall back to stock, and by
  running the patched app from a RAM copy — but the ultimate recovery is the UART console (root
  auto-login) or pulling the SD card. Don't deploy this on a camera you can't physically reach.
- The "permanent" alternative (uncommenting `telnetd` in `/etc/inetd.conf` and reflashing) needs
  a modified-image flash and all its brick risk, for the same shell. The SD-hook route is
  reversible and flash-free, which is why it's the one documented here.
