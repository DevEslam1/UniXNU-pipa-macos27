#!/bin/sh
# pipa macOS Bluetooth: launchd starts the jobs in /System/Library/LaunchDaemons as Apple system services, and the patched
# bluetoothd and BlueTool (our signature, trust category 0) may not run as such ("Launch Constraint Violation"). Load the same
# jobs, with the same labels and Mach services, as ordinary services instead. No kernel check is changed.
exec >/dev/console 2>&1
run=/private/var/run/org.unixnu.bluetooth
/bin/mkdir -p $run
n=0
while [ $n -lt 60 ] && [ ! -e /dev/cu.BLTH ]; do /bin/sleep 1; n=$((n+1)); done
for job in com.apple.BlueTool com.apple.bluetoothd; do
  /bin/launchctl bootout system/$job 2>/dev/null
  /bin/cp /System/Library/LaunchDaemons/$job.plist $run/$job.plist
  /usr/sbin/chown root:wheel $run/$job.plist; /bin/chmod 644 $run/$job.plist
done
# launchd takes the old job away some time after bootout returns, and our copy with the same label can go with it (seen 2026-12-11:
# BlueTool loaded at 2 minutes, gone at 6). So look again for three minutes. bluetoothd reads BlueTool's answer only when it starts:
# start it again when BlueTool came back later.
ours() { /bin/launchctl print system/$1 2>/dev/null | /usr/bin/grep -q "path = $run/$1.plist"; }
t=0
ok=0
while [ $t -lt 90 ]; do
  missing=0
  for job in com.apple.BlueTool com.apple.bluetoothd; do
    ours $job && continue
    missing=1
    ok=0
    /bin/launchctl bootout system/$job 2>/dev/null
    if /bin/launchctl bootstrap system $run/$job.plist 2>/dev/null; then
      /bin/echo "bluetooth: $job loaded, check $t"
      [ $job = com.apple.BlueTool ] && ours com.apple.bluetoothd && /bin/launchctl kickstart -k system/com.apple.bluetoothd
    fi
  done
  if [ $missing -eq 0 ]; then
    ok=$((ok+1))
    [ $ok -ge 5 ] && break
  fi
  t=$((t+1)); /bin/sleep 2
done
/bin/echo "bluetooth: done (checks=$t ok=$ok), $(/bin/launchctl list | /usr/bin/grep -c -E 'com.apple.(BlueTool|bluetoothd)$') of 2 jobs"
