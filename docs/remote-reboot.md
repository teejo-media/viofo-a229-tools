# Remote reboot and remote shutdown

The camera in a permanent install runs off a battery feed, so it does **not** power-cycle when
the engine starts. If you want to reboot it (e.g. to apply a change) or shut it down remotely,
you need a software way — and it turns out one quirk gives you both.

These need a root shell (see [root-shell.md](root-shell.md)); run them from there.

## The power-off trap

The camera is BusyBox `init` (PID 1). On shutdown, `/etc/inittab` runs `/etc/init.d/rcK`,
whose last script `K99_Sys` contains, roughly:

```sh
if grep -q "power switch 2 value 0" /proc/pwbc; then
    if [ ! -f /tmp/reset ]; then
        devmem 0xf0060018 32 0x10 ; devmem ... ; devmem ...   # hardware power-OFF poke
    fi
fi
```

On a battery feed (no ignition line), `/proc/pwbc` shows `power switch 2 value 0` is **true**.
So the behaviour of a shutdown depends entirely on whether `/tmp/reset` exists:

- `/tmp/reset` **absent** → the power-off poke runs → the SoC powers **fully off** and stays
  dark. Nothing re-powers it on battery; you need a physical power-cycle or the power button.
- `/tmp/reset` **present** → `K99_Sys` skips the poke → a genuine **restart**.

`/tmp` is tmpfs, so the flag is one-shot and cleared on every boot — no risk of it lingering.
`K99_Sys` is the only thing that reads it.

## Remote reboot (comes back by itself)

```sh
touch /tmp/reset && sync && reboot
```

Verified unattended: the camera came back on its own in ~30–35 s, with the root shell, the app,
the recording, and Wi-Fi station mode all restored automatically (station mode, `3033=1`, is a
persisted setting). This is a *clean* reboot — `rcK` stops the app and unmounts the SD card
first.

## Remote shutdown (stays off until physically power-cycled)

```sh
reboot        # with NO /tmp/reset: the power-off trap fires and the camera goes dark
```

The failure mode above *is* the remote shutdown. Use it when you actually want the camera off.
Just know that it will **not** come back without hardware intervention (power button, or
cutting and restoring the supply) — so only do this if you have physical access or a
relay/smart-switch on the camera's supply.

## If you ever want both reliably, in hardware

A relay or smart switch on the camera's power feed, controlled by your automation, gives you a
hard reboot *and* a hard shutdown independent of any software quirk — and it's the only way to
recover if a software reboot ever hangs. It's also what you'd use to trigger a firmware flash
(U-Boot flashes a `.bin` staged at the SD root on the next boot). The `/tmp/reset` method above
is the no-hardware option and has been reliable for plain reboots.
