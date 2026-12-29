#!/bin/sh
# The wireguard service (wireguard.md §2, §3). Makes the server's key once and keeps it on its own volume,
# brings up the tunnel interface with the server's address A, publishes the public key to the database, then
# checks the contact peers every 2 s, applies them with `wg syncconf` when they change, and writes back their
# latest handshakes when those change.
# The interface is left up when the service stops, so Asterisk's transport on A keeps its address.
set -eu

log() { echo "wg-sync: $*" >&2; }
die() { log "$*"; exit 1; }

: "${WG_SUBNET:?WG_SUBNET must be set (a private IPv4 subnet, e.g. 10.77.0.0/24)}"
: "${WG_PORT:?WG_PORT must be set (the UDP port mobiles reach)}"
: "${WG_DB_PASSWORD:?WG_DB_PASSWORD must be set (openssl rand -hex 24)}"
IFACE="${WG_IFACE:-wg0}"
DB_HOST="${DB_HOST:-127.0.0.1}"
DB_PORT="${DB_PORT:-5433}"
INTERVAL="${WG_SYNC_SECONDS:-2}"

case "$IFACE" in *[!a-z0-9_-]*|'') die "WG_IFACE must be a short interface name like wg0" ;; esac
[ "${#IFACE}" -le 15 ] || die "WG_IFACE is longer than 15 characters"
case "$WG_PORT" in *[!0-9]*|'') die "WG_PORT must be a port number" ;; esac
case "$WG_DB_PASSWORD" in *[!0-9a-fA-F]*) die "WG_DB_PASSWORD must be hex" ;; esac

# A is the subnet's first address (the web service and Asterisk derive it the same way).
net="${WG_SUBNET%/*}"; prefix="${WG_SUBNET#*/}"
case "$net/$prefix" in *[!0-9./]*) die "WG_SUBNET must look like 10.77.0.0/24" ;; esac
IFS=. read -r o1 o2 o3 o4 <<EOT
$net
EOT
n=$(( (o1 << 24) + (o2 << 16) + (o3 << 8) + o4 + 1 ))
A="$(( (n >> 24) & 255 )).$(( (n >> 16) & 255 )).$(( (n >> 8) & 255 )).$(( n & 255 ))"

DIR=/var/lib/wireguard
KEY="$DIR/server.key"
CONF="$DIR/peers.conf"
umask 077
rm -f /run/wg-ready
if [ ! -s "$KEY" ]; then
    wg genkey > "$KEY"
    log "made the server key in $DIR"
fi
PUB="$(wg pubkey < "$KEY")"

if ! ip link show "$IFACE" >/dev/null 2>&1; then
    # This container has NET_ADMIN but not SYS_MODULE, so the host must have the module loaded already.
    ip link add "$IFACE" type wireguard ||
        die "can't make $IFACE: load the wireguard module on the host (modprobe wireguard, and list it in /etc/modules-load.d/)"
fi
ip address replace "$A/$prefix" dev "$IFACE"
wg set "$IFACE" listen-port "$WG_PORT" private-key "$KEY"
ip link set "$IFACE" up
log "$IFACE up as $A/$prefix, UDP $WG_PORT, key $PUB"

# Peers must not reach anything but A (FR-SEC-022). Docker turns forwarding on for every new interface, and this
# container can't turn it off (/proc/sys is read-only here), so the drop belongs to deployment's firewall.
if [ "$(cat "/proc/sys/net/ipv4/conf/$IFACE/forwarding" 2>/dev/null || echo 0)" = 1 ]; then
    log "forwarding is on for $IFACE: deployment's firewall must drop forwarded traffic from and to $IFACE (wireguard.md §2)"
fi

export PGPASSWORD="$WG_DB_PASSWORD" PGCONNECT_TIMEOUT=5
q() { psql -h "$DB_HOST" -p "$DB_PORT" -U chalkphone_wg -d kidphone -X -q -At -v ON_ERROR_STOP=1 "$@"; }

# psql fills in :'key' only in SQL it reads from stdin or a file, never in -c.
until printf "SELECT app.wg_set_server_key(:'key');\n" | q -v key="$PUB" >/dev/null; do
    log "waiting for the database to publish the server key"
    sleep 5
done

# The config is rebuilt in memory each pass, but written and applied only when it changed (or the last apply
# failed), so an idle server doesn't rewrite the file every pass. The first pass always applies, because the
# interface may have come back without peers after a host restart.
seen=""
applied=""
while :; do
    if peers="$(q -F ' ' -c "SELECT public_key, address FROM app.v_wg_peers ORDER BY address")"; then
        conf="$(
            echo "[Interface]"
            echo "PrivateKey = $(cat "$KEY")"
            echo "ListenPort = $WG_PORT"
            echo "$peers" | while read -r pk addr; do
                [ -n "$pk" ] || continue
                printf '\n[Peer]\nPublicKey = %s\nAllowedIPs = %s/32\n' "$pk" "$addr"
            done
        )"
        if [ "$conf" != "$applied" ]; then
            printf '%s\n' "$conf" > "$CONF.new"
            mv "$CONF.new" "$CONF"
            if wg syncconf "$IFACE" "$CONF"; then
                applied="$conf"
                touch /run/wg-ready
            else
                log "wg syncconf failed"
            fi
        fi
        # Handshakes for the setup page's tick: only those that changed since the last pass.
        hs="$(wg show "$IFACE" latest-handshakes | awk '$2 > 0')"
        if [ -n "$hs" ] && [ "$hs" != "$seen" ]; then
            sql="$(echo "$hs" | awk '{ printf "SELECT app.wg_set_handshake(%c%s%c, to_timestamp(%d));\n", 39, $1, 39, $2 }')"
            if echo "$sql" | q >/dev/null; then seen="$hs"; fi
        fi
    else
        log "can't read the peer list; keeping the interface as it is"
    fi
    sleep "$INTERVAL"
done
