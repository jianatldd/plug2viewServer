#!/bin/sh
# Join the home Wi-Fi as a client (station) using the Ralink RT2860 driver's iwpriv
# interface. Installed at /mnt/sif/owrt/wifi.sh, run from 56mjpg.sh at boot and every
# minute by cron (via /tmp/hk-watch/wifi, "check" mode). Tries the primary
# profile in wifi.conf, then the optional profile in wifi.conf.backup.
#
#   wifi.sh            configure radio, associate, get a DHCP lease, install the check hook
#   wifi.sh check      recover from a lost link, address or internet connection (cron)
#   wifi.sh status     association status and ra0 address
#   wifi.sh off        drop the Wi-Fi link
#
# The vendor's globefish daemon runs `killall udhcpc` and may re-init ra0 into its
# ad-hoc setup mode; our DHCP client therefore runs under the `busybox` process name
# (killall matches the command name), and the cron check repairs the link.
BASE=/mnt/sif/owrt
CONF=$BASE/wifi.conf
HOOK=/tmp/hk-watch/wifi
STATE=/tmp/plug2view-wifi
IF=ra0
PIDF=/var/run/udhcpc_ra0.pid

connected() { iwpriv $IF connStatus 2>/dev/null | grep -q Connected; }
has_ip()    { ifconfig $IF 2>/dev/null | grep -q 'inet addr'; }
status() {
    iwpriv $IF connStatus
    ifconfig $IF | grep 'inet addr' || echo "$IF: no IP address"
    if connected && has_ip && [ -f "$STATE/ssid" ]; then
        printf 'Active Wi-Fi: '
        cat "$STATE/ssid"
    fi
}

quiet_google_motion() {
    if read -r uptime idle < /proc/uptime; then
        printf '%s\n' "${uptime%%.*}" > "$STATE/google-motion-quiet.next" &&
            mv "$STATE/google-motion-quiet.next" "$STATE/google-motion-quiet"
    fi
}

disconnect() {
    quiet_google_motion
    if [ -s "$PIDF" ]; then
        kill "$(cat "$PIDF")" 2>/dev/null
    fi
    rm -f "$PIDF" "$STATE/ssid"
    ifconfig $IF 0.0.0.0 down
}

join_profile() {
    [ -f "$1" ] || return 1
    SSID= PASS= AUTH= ENC=
    . "$1" || return 1
    [ -n "$SSID" ] || return 1

    # Register recovery before the first association or DHCP attempt.
    mkdir -p "${HOOK%/*}"
    echo "sh $BASE/wifi.sh check >>/tmp/wifi.log 2>&1" > "$HOOK"
    disconnect
    ifconfig $IF up
    iwpriv $IF set NetworkType=Infra
    iwpriv $IF set AuthMode="${AUTH:-WPA2PSK}"
    iwpriv $IF set EncrypType="${ENC:-AES}"
    iwpriv $IF set SSID="$SSID"
    if [ "$AUTH" != OPEN ]; then
        iwpriv $IF set WPAPSK="$PASS" >/dev/null 2>&1
    fi
    iwpriv $IF set SSID="$SSID"      # setting SSID again triggers the connection

    # The stock ash has arithmetic expansion disabled.
    i=0
    while [ "$i" -lt 20 ] && ! connected; do
        sleep 1
        i=$(expr "$i" + 1)
    done
    if ! connected; then
        echo "wifi: association failed for '$SSID'"
    # Wait for a lease before accepting a profile. On success udhcpc backgrounds
    # to renew it. The busybox process name avoids globefish's killall udhcpc.
    elif /bin/busybox udhcpc -n -t 4 -T 3 -i $IF -s "$BASE/wifi-dhcp.sh" -p "$PIDF" &&
         connected && has_ip; then
        printf '%s\n' "$SSID" > "$STATE/ssid"
        quiet_google_motion
        status
        return 0
    else
        echo "wifi: no usable DHCP lease for '$SSID'"
    fi
    disconnect
    return 1
}

profile_ssid() (
    [ -f "$1" ] || exit 1
    SSID=
    . "$1" && printf '%s\n' "$SSID"
)

internet_reachable() {
    # Either reply is enough. Numeric targets let the probe run without DNS.
    ping -I "$IF" -c 1 -w 3 1.1.1.1 >/dev/null 2>&1 ||
        ping -I "$IF" -c 1 -w 3 8.8.8.8 >/dev/null 2>&1
}

check_internet() {
    failure_file=$STATE/internet.failures
    primary=$(profile_ssid "$CONF")
    backup=$(profile_ssid "$CONF.backup")
    # Ethernet owns the default route when it has an IP address.
    if [ -z "$primary" ] || [ -z "$backup" ] || [ "$primary" = "$backup" ] ||
       ifconfig eth2 2>/dev/null | grep -q 'inet addr'; then
        rm -f "$failure_file"
        return 0
    fi
    if internet_reachable; then
        rm -f "$failure_file"
        return 0
    fi

    failures=0
    if [ -f "$failure_file" ]; then
        read -r failures < "$failure_file"
    fi
    failures=$(expr "${failures:-0}" + 1)
    printf '%s\n' "$failures" > "$failure_file"
    [ "$failures" -ge 2 ] || return 0

    previous=$CONF
    alternate=$CONF.backup
    if [ -f "$STATE/ssid" ] && [ "$(cat "$STATE/ssid")" = "$backup" ]; then
        previous=$CONF.backup
        alternate=$CONF
    fi

    echo "wifi: internet unreachable, trying the other network"
    if join_profile "$alternate" && internet_reachable; then
        rm -f "$failure_file"
        return 0
    fi

    # Restore local access and require five more failed checks before retrying.
    echo "wifi: other network has no verified internet access, restoring the previous network"
    printf '%s\n' -3 > "$failure_file"
    join_profile "$previous"
}

[ "$1" != status ] || { status; exit 0; }
mkdir -p "$STATE" || exit 1
i=0
while ! mkdir "$STATE/check.lock" 2>/dev/null; do
    [ "$1" != check ] || exit 0
    [ "$i" -lt 75 ] || exit 1
    sleep 1
    i=$(expr "$i" + 1)
done
trap 'rm -rf "$STATE/check.lock"' EXIT
trap 'exit 1' HUP INT TERM

case "$1" in
    off)   rm -f "$HOOK" "$STATE/internet.failures"; disconnect; exit 0 ;;
    check) [ -f "$HOOK" ] || exit 0
           if connected && has_ip; then
               check_internet
               exit $?
           fi
           echo "wifi check: link lost, re-joining ($(date))" ;;
esac

rm -f "$STATE/internet.failures"
[ -f "$CONF" ] || [ -f "$CONF.backup" ] || exit 0
join_profile "$CONF" || join_profile "$CONF.backup"
