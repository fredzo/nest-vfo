#!/bin/sh
set -eu
backup=/media/scratch/.nest-vfo/backup
for name in rcS monitrc nlscpm.monitrc; do
    [ -r "$backup/$name" ] || { echo "nest-vfo: missing backup $name" >&2; exit 1; }
done
monit unmonitor nest-vfo
/etc/init.d/nest-vfo stop
cp -p "$backup/rcS" /etc/init.d/rcS
cp -p "$backup/monitrc" /etc/monitrc
cp -p "$backup/nlscpm.monitrc" /etc/monit.d/nlscpm.monitrc
monit -t
monit reload
sync
echo "Original startup restored. Reboot to return to the thermostat."
