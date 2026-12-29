#!/sbin/sh
# SM-G935F rev 9. Start TWRP only after the EVG3 SYSTEM device is read-only.
# Do not rely on the UI preference stored on encrypted /data.
set -eu
system=/dev/block/sda14
tries=0
while [ ! -b "$system" ] && [ "$tries" -lt 10 ]; do
    /sbin/sleep 1
    tries=$((tries + 1))
done
/sbin/grep -Fxq PARTNAME=SYSTEM /sys/class/block/sda14/uevent
[ "$(/sbin/blockdev --getsize64 "$system")" = 4508876800 ] || exit 1
/sbin/blockdev --setro "$system"
[ "$(/sbin/blockdev --getro "$system")" = 1 ] || exit 1
echo 'hero2lte: SYSTEM read-only before TWRP' > /dev/kmsg
exec /sbin/recovery
