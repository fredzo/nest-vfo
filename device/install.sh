#!/bin/sh
set -eu
app=/media/scratch/.nest-vfo
backup=$app/backup

[ -x "$app/nest-vfo" ] || { echo "nest-vfo: binary missing" >&2; exit 1; }
mkdir -p "$backup"
chmod 700 "$backup"
for name in rcS monitrc nlscpm.monitrc; do
    case "$name" in
        rcS) source=/etc/init.d/rcS;;
        monitrc) source=/etc/monitrc;;
        nlscpm.monitrc) source=/etc/monit.d/nlscpm.monitrc;;
    esac
    if [ ! -f "$backup/$name" ]; then
        cp -p "$source" "$backup/$name"
    fi
done

cp -p /etc/init.d/rcS "$app/rcS.previous"
cp -p /etc/monitrc "$app/monitrc.previous"
cp -p /etc/monit.d/nlscpm.monitrc "$app/nlscpm.previous"

rollback() {
    code=$?
    trap - EXIT
    if [ "$code" != 0 ]; then
        echo "nest-vfo: installation failed; restoring previous deployment" >&2
        if [ -x /etc/init.d/nest-vfo ]; then
            /etc/init.d/nest-vfo stop || echo "nest-vfo: stop failed during rollback" >&2
        fi
        cp -p "$app/rcS.previous" /etc/init.d/rcS
        cp -p "$app/monitrc.previous" /etc/monitrc
        cp -p "$app/nlscpm.previous" /etc/monit.d/nlscpm.monitrc
        if [ -f "$app/nest-vfo.previous" ]; then
            cp -p "$app/nest-vfo.previous" "$app/nest-vfo"
        fi
        monit reload
        if grep -q '^include /etc/monit.d/nest-vfo.monitrc$' /etc/monitrc; then
            /etc/init.d/nest-vfo start
            monit monitor nest-vfo
        else
            monit monitor nlclient
            monit monitor nlsleepd
            monit monitor nestlocal
        fi
    fi
    rm -f "$app/rcS.previous" "$app/monitrc.previous" "$app/nlscpm.previous"
    exit "$code"
}
trap rollback EXIT

"$app/nest-vfo" --check-system

cp "$app/nest-vfo.init" /etc/init.d/nest-vfo
chmod 755 /etc/init.d/nest-vfo
cp "$app/nest-vfo.monitrc" /etc/monit.d/nest-vfo.monitrc
chmod 644 /etc/monit.d/nest-vfo.monitrc

if grep -q '^include /etc/monit.d/nlclient.monitrc$' /etc/monitrc; then
    monit unmonitor nlclient
fi
if grep -q '^check process nlsleepd ' /etc/monit.d/nlscpm.monitrc; then
    monit unmonitor nlsleepd
fi
if grep -q '^include /etc/monit.d/nestlocal.monitrc$' /etc/monitrc; then
    monit unmonitor nestlocal
fi
if grep -q '^include /etc/monit.d/nest-vfo.monitrc$' /etc/monitrc; then
    monit unmonitor nest-vfo
fi

stop_executable() {
    target=$1
    for process in /proc/[0-9]*; do
        [ "$(readlink "$process/exe" 2>/dev/null)" = "$target" ] || continue
        process_id=${process#/proc/}
        kill "$process_id"
        for _ in 1 2 3 4 5 6 7 8 9 10; do
            [ "$(readlink "$process/exe" 2>/dev/null)" = "$target" ] || break
            sleep 1
        done
        if [ "$(readlink "$process/exe" 2>/dev/null)" = "$target" ]; then
            echo "nest-vfo: forcing stop of $target after timeout" >&2
            kill -9 "$process_id"
        fi
    done
}
stop_executable /nestlabs/sbin/nlclient
stop_executable /nestlabs/sbin/nlsleepd
stop_executable /nestlabs/sbin/nestlocal
stop_executable /media/scratch/.unfr0zen/bin/nestlocal
/etc/init.d/nest-vfo restart
sleep 2
/etc/init.d/nest-vfo status
[ -s /var/run/nest-vfo/status ]

# Build boot changes from the preserved originals; repeated installs stay identical.
awk '
    /\$\{INITDIR\}\/nlsleep start/ { print "# nest-vfo: no thermostat display sleep"; next }
    /\$\{INITDIR\}\/nestlocal start/ { print "# nest-vfo: thermostat bridge disabled"; next }
    /\$\{INITDIR\}\/nestlabs start/ { print "/etc/init.d/nest-vfo start"; found++; next }
    { print }
    END { if (found != 1) exit 1 }
' "$backup/rcS" > "$app/rcS.new"
awk '
    /^include .*\/(nlclient|nestlocal)\.monitrc$/ { next }
    { print }
    END { print "include /etc/monit.d/nest-vfo.monitrc" }
' "$backup/monitrc" > "$app/monitrc.new"
awk '
    /^check / { skip = ($3 == "nlsleepd") }
    !skip { print }
' "$backup/nlscpm.monitrc" > "$app/nlscpm.new"

cp "$app/rcS.new" /etc/init.d/rcS
cp "$app/monitrc.new" /etc/monitrc
cp "$app/nlscpm.new" /etc/monit.d/nlscpm.monitrc
monit -t
monit reload
sleep 1
monit monitor nest-vfo
sync
rm -f "$app/rcS.new" "$app/monitrc.new" "$app/nlscpm.new" \
    "$app/rcS.previous" "$app/monitrc.previous" "$app/nlscpm.previous" "$app/nest-vfo.previous"
trap - EXIT
echo "nest-vfo: installed; original application and startup preserved on device"
