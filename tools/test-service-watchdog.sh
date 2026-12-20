#!/bin/sh
# Run on the camera: sh test-service-watchdog.sh /tmp/start-test-source.sh /tmp/wifi-test-source.sh
# All commands that could signal processes or touch networking are mocked.
set -eu
D=/tmp/p2v-watch-test-$$
mkdir -p "$D/base/bin" "$D/hooks" "$D/bin"
export WATCH_TEST_ROOT=$D
cleanup() {
    rm -f "$D/base/bin/hkctl" "$D/base/motion.conf" "$D/base/wifi.conf" "$D/base/wifi.conf.backup" \
        "$D/bin/pgrep" "$D/bin/sleep" "$D/start.sh" "$D/wifi.sh" "$D/hooks/mjpg" "$D/hooks/wifi" \
        "$D/state/video.failed" "$D/state/controls.failed" "$D/state/motion.failed" \
        "$D/video.pid" "$D/controls.pid" "$D/motion.pid" "$D/video.bad" "$D/controls.bad" "$D/motion.bad" \
        "$D/launches" "$D/kills" "$D/radio-ssid" "$D/lease" "$D/dhcp-attempts" \
        "$D/wifi-state/ssid" "$D/wifi-state/internet.failures" "$D/wifi-state/google-motion-quiet"
    rmdir "$D/base/bin" "$D/base" "$D/hooks" "$D/bin" "$D/state" "$D/wifi-state/lock" "$D/wifi-state" "$D" 2>/dev/null || true
}
trap cleanup EXIT
fail() { echo "FAIL: $*"; exit 1; }
cat > "$D/bin/pgrep" <<'EOF'
#!/bin/sh
for pattern; do :; done
case "$pattern" in
 *camd*) name=video; command="$WATCH_TEST_ROOT/base/bin/camd -p 8080";;
 *serve*) name=controls; command="$WATCH_TEST_ROOT/base/bin/hkctl serve 8081";;
 *motion*) name=motion; command="$WATCH_TEST_ROOT/base/bin/hkctl motion 8080";;
 *) exit 1;;
esac
# Match using this camera's basic regex engine, as its pgrep does.
echo "$command" | grep -q "$pattern" || exit 1
cat "$WATCH_TEST_ROOT/$name.pid" 2>/dev/null || exit 1
EOF
cat > "$D/base/bin/hkctl" <<'EOF'
#!/bin/sh
case "$1" in
health) [ ! -f "$WATCH_TEST_ROOT/$2.bad" ];;
daemon)
 case "$3 $4" in *camd*) name=video;; *serve*) name=controls;; *motion*) name=motion;; *) exit 2;; esac
 echo "$name" >> "$WATCH_TEST_ROOT/launches"
 echo 12345 > "$WATCH_TEST_ROOT/$name.pid";;
*) exit 2;;
esac
EOF
printf '#!/bin/sh\nexit 0\n' > "$D/bin/sleep"
chmod 700 "$D/bin/pgrep" "$D/bin/sleep" "$D/base/bin/hkctl"
PATH=$D/bin:$PATH; export PATH
# Replace fixed production paths only; retain the actual decision/restart logic.
cat > "$D/start.sh" <<'EOF'
kill() {
 echo "$*" >> "$WATCH_TEST_ROOT/kills"
 case "$1" in
 -TERM) [ -f "$WATCH_TEST_ROOT/ignore-term" ] || rm -f "$WATCH_TEST_ROOT/video.pid";;
 -KILL) rm -f "$WATCH_TEST_ROOT/video.pid";;
 esac
}
EOF
sed "s#/mnt/sif/owrt#$D/base#g; s#/tmp/hk-watch#$D/hooks#g; s#/tmp/plug2view-watch#$D/state#g" "$1" >> "$D/start.sh"
echo 11111 > "$D/video.pid"; echo 22222 > "$D/controls.pid"; echo 33333 > "$D/motion.pid"
touch "$D/hooks/mjpg"
sh "$D/start.sh" check
[ ! -f "$D/launches" ] && [ ! -f "$D/kills" ] || fail 'healthy services changed'
touch "$D/video.bad"
sh "$D/start.sh" check
[ -f "$D/state/video.failed" ] && [ ! -f "$D/kills" ] || fail 'first failure restarted service'
rm "$D/video.bad"
sh "$D/start.sh" check
[ ! -f "$D/state/video.failed" ] || fail 'success did not reset failure'
touch "$D/video.bad"
sh "$D/start.sh" check
echo 44444 > "$D/video.pid"
sh "$D/start.sh" check
[ ! -f "$D/kills" ] || fail 'replacement PID inherited previous failure'
sh "$D/start.sh" check
grep -q 'TERM 44444' "$D/kills" || fail 'second failure did not stop target'
[ "$(cat "$D/launches")" = video ] || fail 'healthy services restarted'
touch "$D/ignore-term"
sh "$D/start.sh" check
sh "$D/start.sh" check
grep -q 'KILL 12345' "$D/kills" || fail 'unresponsive survivor not force-stopped'
rm "$D/ignore-term"
rm "$D/video.bad" "$D/launches" "$D/video.pid"
sh "$D/start.sh" check
[ "$(cat "$D/launches")" = video ] || fail 'missing service not restarted'
rm "$D/hooks/mjpg" "$D/launches" "$D/video.pid"
sh "$D/start.sh" check
[ ! -f "$D/launches" ] || fail 'intentional stop ignored'
echo 'PASS: healthy services, two-failure threshold, reset, replacement PID, selective restart and intentional stop'

# Exercise Wi-Fi recovery and failover without using the radio or DHCP.
cat > "$D/wifi.sh" <<'EOF'
iwpriv() {
    case "$2:$3" in
        set:SSID=*) printf '%s\n' "${3#SSID=}" > "$WATCH_TEST_ROOT/radio-ssid";;
        connStatus:)
            if [ -s "$WATCH_TEST_ROOT/radio-ssid" ] &&
               [ "$(cat "$WATCH_TEST_ROOT/radio-ssid")" != "$NO_ASSOCIATION" ]; then
                echo Connected
            else
                echo Disconnected
            fi;;
    esac
}
ifconfig() {
    if [ "$1" = eth2 ]; then
        [ "${WIRED:-}" != 1 ] || echo 'inet addr:192.0.2.2'
        return 0
    fi
    case "$2" in
        0.0.0.0) rm -f "$WATCH_TEST_ROOT/lease" "$WATCH_TEST_ROOT/radio-ssid";;
        '') [ ! -f "$WATCH_TEST_ROOT/lease" ] || echo 'inet addr:192.0.2.1';;
    esac
}
mock_busybox() {
    ssid=$(cat "$WATCH_TEST_ROOT/radio-ssid")
    printf '%s\n' "$ssid" >> "$WATCH_TEST_ROOT/dhcp-attempts"
    [ "$ssid" != "$NO_LEASE" ] || return 1
    touch "$WATCH_TEST_ROOT/lease"
}
ping() {
    [ "$1 $2 $3 $4 $5 $6" = '-I ra0 -c 1 -w 3' ] || exit 2
    [ "$7" != "${NO_REPLY_TARGET:-}" ] &&
        [ "${NO_INTERNET:-}" != all ] &&
        [ "${NO_INTERNET:-}" != "$(cat "$WATCH_TEST_ROOT/radio-ssid")" ]
}
sleep() { return 0; }
kill() { return 0; }
rmdir() { echo 'rmdir: not found' >&2; return 127; }
EOF
sed "s#/mnt/sif/owrt#$D/base#g; s#/tmp/hk-watch#$D/hooks#g; s#/tmp/plug2view-wifi#$D/wifi-state#g; s#/var/run/udhcpc_ra0.pid#$D/no-dhcp-pid#g; s#/bin/busybox udhcpc#mock_busybox#g" "$2" >> "$D/wifi.sh"
printf 'SSID=Primary\nPASS=test\n' > "$D/base/wifi.conf"
if NO_ASSOCIATION=Primary sh "$D/wifi.sh"; then fail 'mock association unexpectedly succeeded'; fi
[ -s "$D/hooks/wifi" ] || fail 'first failed join has no recovery hook'
[ ! -d "$D/wifi-state/check.lock" ] || fail 'Wi-Fi lock was left behind without rmdir'
mkdir "$D/wifi-state/lock"

printf 'SSID=Backup\nPASS=test\n' > "$D/base/wifi.conf.backup"
NO_ASSOCIATION=Primary sh "$D/wifi.sh" check
[ "$(cat "$D/dhcp-attempts")" = Backup ] || fail 'association failure did not select backup'
[ -s "$D/wifi-state/google-motion-quiet" ] || fail 'Wi-Fi reassociation did not mark Google motion quiet time'
sh "$D/wifi.sh" check
[ "$(cat "$D/dhcp-attempts")" = Backup ] || fail 'healthy backup was interrupted'
sh "$D/wifi.sh" status | grep -q 'Active Wi-Fi: Backup' || fail 'status did not report backup'
rm "$D/dhcp-attempts" "$D/lease"
sh "$D/wifi.sh" check
[ "$(cat "$D/dhcp-attempts")" = Primary ] || fail 'recovery did not prefer primary'

rm "$D/dhcp-attempts" "$D/lease"
NO_LEASE=Primary sh "$D/wifi.sh" check
[ "$(cat "$D/dhcp-attempts")" = "$(printf 'Primary\nBackup')" ] || fail 'DHCP failure did not select backup'

sh "$D/wifi.sh"
rm "$D/dhcp-attempts"
NO_INTERNET=Primary sh "$D/wifi.sh" check
[ ! -f "$D/dhcp-attempts" ] || fail 'one internet failure caused a switch'
NO_REPLY_TARGET=1.1.1.1 sh "$D/wifi.sh" check
NO_INTERNET=Primary sh "$D/wifi.sh" check
[ ! -f "$D/dhcp-attempts" ] || fail 'a successful second target did not reset the failure count'
WIRED=1 NO_INTERNET=all sh "$D/wifi.sh" check
NO_INTERNET=Primary sh "$D/wifi.sh" check
[ ! -f "$D/dhcp-attempts" ] || fail 'Wi-Fi internet failures were counted with Ethernet connected'
NO_INTERNET=Primary sh "$D/wifi.sh" check
[ "$(cat "$D/dhcp-attempts")" = Backup ] || fail 'primary internet outage did not select backup'

rm "$D/dhcp-attempts"
NO_INTERNET=Backup sh "$D/wifi.sh" check
NO_INTERNET=Backup sh "$D/wifi.sh" check
[ "$(cat "$D/dhcp-attempts")" = Primary ] || fail 'backup internet outage did not select primary'

rm "$D/dhcp-attempts"
NO_INTERNET=all sh "$D/wifi.sh" check
NO_INTERNET=all sh "$D/wifi.sh" check
[ "$(cat "$D/dhcp-attempts")" = "$(printf 'Backup\nPrimary')" ] || fail 'failed internet failover did not restore primary'
rm "$D/dhcp-attempts"
for check in 1 2 3 4; do NO_INTERNET=all sh "$D/wifi.sh" check; done
[ ! -f "$D/dhcp-attempts" ] || fail 'both networks offline caused repeated switching'

sh "$D/wifi.sh" off
[ ! -f "$D/hooks/wifi" ] || fail 'Wi-Fi off kept recovery enabled'
sh "$D/wifi.sh" check
[ ! -f "$D/lease" ] || fail 'Wi-Fi off was undone by a queued check'
echo 'PASS: Wi-Fi recovery, association and DHCP fallback, internet failover in both directions, retry delay and explicit off'
