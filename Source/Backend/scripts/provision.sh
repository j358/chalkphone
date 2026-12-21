#!/bin/sh
# Linphone remote provisioning for test accounts (stand-in until the management app does this).
#
#   scripts/provision.sh make 201 [202 ...]   write a provisioning XML + QR code per account
#   scripts/provision.sh serve [minutes]      serve them on http://<server>:8095 (default 30 min)
#   scripts/provision.sh clean                delete all provisioning files and QR codes
#
# Each XML holds a plaintext SIP password, so its file name is a random token, the directory
# has an index.html (no listing), and the server only runs while you are scanning.
# Run from the compose directory on the host.
# The server address shown comes from SIP_HOST (environment or .env), else this host's first IP.
set -eu

[ -f .env ] && SIP_HOST="${SIP_HOST:-$(sed -n 's/^SIP_HOST=//p' .env)}"
HOST="${SIP_HOST:-$(hostname -I | awk '{print $1}')}"

PORT=8095
DIR=provisioning/www
QR=provisioning/qr

psql() { docker compose exec -T postgres psql -U kidphone -d kidphone -tA -v ON_ERROR_STOP=1 "$@"; }
xml_escape() { printf '%s' "$1" | sed -e 's/&/\&amp;/g' -e 's/</\&lt;/g' -e 's/>/\&gt;/g' -e 's/"/\&quot;/g'; }

case "${1:-}" in
make)
    shift
    [ $# -gt 0 ] || { echo "usage: $0 make EXT [EXT ...]" >&2; exit 1; }
    mkdir -p "$DIR" "$QR"
    [ -f "$DIR/index.html" ] || echo '<!doctype html><title>ChalkPhone</title>' > "$DIR/index.html"
    for ext in "$@"; do
        pass="$(psql -c "SELECT password FROM ps_auths WHERE id='$ext'")"
        [ -n "$pass" ] || { echo "no account $ext" >&2; exit 1; }
        name="$(psql -c "SELECT callerid FROM ps_endpoints WHERE id='$ext'" | sed -E 's/^"?([^"<]*)"? *<.*$/\1/')"
        # Verifies: DS-SEC-001 (sip-access) [FR-SEC-012] (unguessable file name; serve is time-boxed; index.html blocks listing)
        token="$(openssl rand -hex 16)"
        rm -f "$DIR"/"$ext"-*.xml
        cat > "$DIR/$ext-$token.xml" <<XML
<?xml version="1.0" encoding="UTF-8"?>
<config xmlns="http://www.linphone.org/xsds/lpconfig.xsd">
  <section name="proxy_0">
    <entry name="reg_identity" overwrite="true">&quot;$(xml_escape "$name")&quot; &lt;sip:$ext@$HOST&gt;</entry>
    <entry name="reg_proxy" overwrite="true">&lt;sip:$HOST;transport=udp&gt;</entry>
    <entry name="reg_route" overwrite="true">&lt;sip:$HOST;transport=udp&gt;</entry>
    <entry name="reg_expires" overwrite="true">600</entry>
    <entry name="reg_sendregister" overwrite="true">1</entry>
    <entry name="publish" overwrite="true">0</entry>
  </section>
  <section name="auth_info_0">
    <entry name="username" overwrite="true">$ext</entry>
    <entry name="userid" overwrite="true">$ext</entry>
    <entry name="passwd" overwrite="true">$pass</entry>
    <entry name="domain" overwrite="true">$HOST</entry>
    <entry name="realm" overwrite="true">asterisk</entry>
  </section>
  <section name="misc">
    <!-- One-shot: don't re-download this file on every app start. -->
    <entry name="transient_provisioning" overwrite="true">1</entry>
  </section>
</config>
XML
        url="http://$HOST:$PORT/$ext-$token.xml"
        # QR as PNG; segno needs no image libraries. Runs in a throwaway Python container.
        # Runs as the calling user so the PNGs aren't root-owned.
        docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -v "$PWD/$QR:/out" python:3.12-slim sh -c \
            "pip install -q --target /tmp/py segno >/dev/null 2>&1 && PYTHONPATH=/tmp/py python -c \"import segno; segno.make('$url', error='m').save('/out/$ext.png', scale=10, border=4)\""
        echo "$ext ($name): $url  ->  $QR/$ext.png"
    done
    ;;
serve)
    minutes="${2:-30}"
    [ -d "$DIR" ] || { echo "nothing to serve; run '$0 make EXT' first" >&2; exit 1; }
    echo "Serving $DIR on http://$HOST:$PORT for $minutes min (Ctrl+C to stop early)"
    exec timeout "${minutes}m" python3 -m http.server "$PORT" --bind "$HOST" --directory "$DIR"
    ;;
clean)
    rm -rf provisioning
    echo "Removed provisioning files"
    ;;
*)
    sed -n '2,10p' "$0"
    exit 1
    ;;
esac
