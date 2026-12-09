#!/bin/sh
# SoC temperature (deg C x1000, i.e. 45123 = 45.123 C) for an external monitor. Read-only.
# Serve under busybox httpd as /mnt/sd/www/cgi-bin/temp (see cardv-wrapper.sh).
printf "Content-Type: text/plain\r\n\r\n"
cat /sys/class/thermal/thermal_zone0/temp
