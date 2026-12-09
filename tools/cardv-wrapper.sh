#!/bin/sh
# SD-card boot wrapper for the VIOFO A229 Plus front unit.
#
# HOW IT GETS RUN (no firmware flash): the stock boot hook /etc/init.d/S99_Sysctl contains
#   if [ -f /mnt/sd/cardv ]; then ./mnt/sd/cardv & ...
# so when a file /mnt/sd/cardv exists, the camera runs THAT instead of /usr/bin/cardv.
# The SD card is mounted plain vfat with no `noexec`, files land mode 0755, so a script here
# is executable. Because the hook skips the normal `cardv &` branch, this wrapper MUST start
# the real app itself. Keep the name "cardv" so pidof/killall in the shutdown scripts match.
# Revert everything: delete /mnt/sd/cardv (and /mnt/sd/lv/*), then reboot. No firmware touched.
#
# !! REDACTED !! Replace <CONSUMER_HOST_IP> with the LAN IP of the one machine you let pull the
# HD stream and read the temperature (the host running your RTSP relay). See docs/ for details.
# This file opens a PASSWORDLESS root telnet shell on the LAN while present -- read docs/root-shell.md
# and decide if you want that before using it.

telnetd -l /bin/sh &

# Files in /mnt/sd/lv control the live-view patch (see docs/live-view-patch.md):
#   cardv.default   patched app run on every boot instead of /usr/bin/cardv (e.g. the 1080p or
#                   top/bottom build from tools/mkpatch.py).
#   pending         written before the patched app starts, removed once it has run 120 s. If a
#                   boot finds it, the previous patched boot did not survive -> run stock this boot.
#   view            live-view code set ~45 s after boot (cmd 3028; 0 front, 2 rear, 3 both). Absent
#                   = camera default. With a top/bottom build you normally set this to 3.
#   hd              if present, start the 2K hdtail stream (:8601). Absent = off.
#   once            one-shot TEST boot (deleted first; any later boot is normal again) with:
#     nohd          no hdtail this boot
#     cardv.patched app to test instead of cardv.default/stock; console -> lv/cardv.log
LV=/mnt/sd/lv
TEST=0
if [ -f $LV/once ]; then
    rm -f $LV/once; sync
    TEST=1
fi

# 2K front live stream (raw H.264) for a single client, on demand. See hdtail.c.
# -a serves ONLY your consumer host; hdtail also checks the peer itself.
if [ -f $LV/hd ] && { [ $TEST = 0 ] || [ ! -f $LV/nohd ]; }; then
    [ -x /mnt/sd/hdtail ] && tcpsvd -c 1 -E 0 8601 /mnt/sd/hdtail F -a <CONSUMER_HOST_IP> >/dev/null 2>&1 &
fi
# SoC temperature over HTTP: http://<cam>:8602/cgi-bin/temp (busybox httpd, serves only /mnt/sd/www,
# allow-list in /mnt/sd/httpd-www.conf = your consumer host only).
[ -d /mnt/sd/www ] && httpd -p 8602 -h /mnt/sd/www -c /mnt/sd/httpd-www.conf

# Live-view layout after boot (the camera comes up in its stored view).
if [ -f $LV/view ]; then
    ( sleep 45; wget -q -O /dev/null "http://127.0.0.1/?custom=1&cmd=3028&par=$(cat $LV/view)" ) &
fi

# Pick the app.
APP=""
if [ $TEST = 1 ] && [ -f $LV/cardv.patched ]; then
    APP=$LV/cardv.patched
elif [ $TEST = 0 ] && [ -f $LV/cardv.default ]; then
    if [ -f $LV/pending ]; then
        echo "$(date) previous patched boot did not survive 120 s -> stock this boot" >> $LV/fallback.log
        rm -f $LV/pending; sync
    else
        APP=$LV/cardv.default
    fi
fi

# Run the patched app from a RAM copy (tmpfs) so a half-written SD file can't brick a boot; fall
# back to the stock app if it exits. The 120 s guard above makes the NEXT boot stock if this one
# does not stay up, so a bad patch self-recovers without the SD card.
if [ -n "$APP" ] && mkdir -p /var/run/lv && mount -t tmpfs -o size=24m tmpfs /var/run/lv &&
        cp $APP /var/run/lv/cardv && chmod 755 /var/run/lv/cardv && cmp -s $APP /var/run/lv/cardv; then
    if [ $TEST = 1 ]; then
        echo "== patched app start $(cut -d. -f1 /proc/uptime)" > $LV/cardv.log
        /var/run/lv/cardv >> $LV/cardv.log 2>&1
        echo "== patched app exited rc=$? at $(cut -d. -f1 /proc/uptime), starting stock" >> $LV/cardv.log
    else
        touch $LV/pending; sync
        ( sleep 120; pidof cardv >/dev/null && { rm -f $LV/pending; sync; } ) &
        /var/run/lv/cardv
        echo "$(date) patched app exited rc=$? -> stock" >> $LV/fallback.log
    fi
fi
exec /usr/bin/cardv
