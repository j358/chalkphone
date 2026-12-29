#!/bin/sh
# End-to-end test of SIP_MODE=internet (tls-and-srtp.md §7) on any Docker host, from a repo checkout:
#
#   Tests/integration/internet-mode/run.sh [image-tag]     default: $IMAGE_TAG, else this checkout's commit (its
#                                                          images must exist)
#   KEEP=1 ...                                             leave the stack and work directory up afterwards
#   PKI_CURVE=P-256 ...                                    every key P-256 (default P-384): CAs, server and the
#                                                          phones' own keys
#
# Makes a throwaway PKI, starts the stack as compose project chalkphone-e2e in its own network namespace (nothing
# published on the host), seeds a household with the admin command, then runs e2e.py. Removes it all afterwards.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../../.." && pwd)"
tag="${1:-${IMAGE_TAG:-$(git -C "$repo" rev-parse --short=7 HEAD 2>/dev/null || true)}}"
[ -n "$tag" ] || { echo "run.sh: give the image tag (no git here to take it from the checkout)" >&2; exit 2; }
curve="${PKI_CURVE:-P-384}"
work="$(mktemp -d)"
export E2E_DIR="$work" E2E_HERE="$here"
dc() {
    docker compose -p chalkphone-e2e --env-file "$work/.env" \
        -f "$repo/Source/Backend/docker-compose.yml" -f "$here/compose.e2e.yml" "$@"
}
cleanup() {
    status=$?
    if [ "${KEEP:-}" = 1 ]; then
        echo "Kept: stack chalkphone-e2e and $work"
    else
        dc down -v --remove-orphans >/dev/null 2>&1 || true
        docker run --rm -v "$work:/w" python:3.12-slim sh -c 'rm -rf /w/* /w/.env' 2>/dev/null || true
        rm -rf "$work"
    fi
    exit $status
}
trap cleanup EXIT INT TERM

cat > "$work/.env" <<ENV
IMAGE_TAG=$tag
COMPOSE_PROFILES=web
DB_PASSWORD=$(openssl rand -hex 16)
DIALPLAN_DB_PASSWORD=$(openssl rand -hex 24)
ARI_PASSWORD=$(openssl rand -hex 24)
SIP_MODE=internet
SIP_HOST=localhost
PUBLIC_URL=http://127.0.0.1:8095
WEB_LISTEN=127.0.0.1:8095
# The registration alert goes to e2e.py's listener, after 4 s instead of 5 minutes.
ALERT_URL=http://127.0.0.1:8099/alert
ALERT_AFTER_SECONDS=4
ENV
echo "== images $tag"
dc build -q netns
dc pull -q postgres dbmigrate asterisk web

echo "== throwaway PKI"
# In the test client's image, so the host needs only Docker. The root key is made, used and deleted here.
dc run --rm --no-deps -T -v "$repo/Source/Backend/scripts:/scripts:ro" -e PKI_ROOT_PASS=e2e-only -e PKI_CURVE="$curve" netns sh -eu -c '
    p=/w/pki; s=/scripts/pki.sh
    sh $s root $p/root >/dev/null; sh $s issuing $p/root $p/issuing >/dev/null
    sh $s server $p/issuing $p/server localhost 127.0.0.1 >/dev/null
    sh $s phone-ca /w/secrets/phone-ca $p/root >/dev/null
    sh $s asterisk $p/issuing $p/server /w/secrets/phone-ca /w/tls >/dev/null
    sh $s root $p/other-root >/dev/null; sh $s issuing $p/other-root $p/other >/dev/null
    sh $s device $p/other /w/other stranger >/dev/null
    # A client certificate under our own root (via the issuing CA), sent with that CA: the old revocation hole.
    sh $s device $p/issuing /w/rooted rooted >/dev/null
    cat /w/rooted/rooted.crt $p/issuing/issuing.crt > /w/rooted/chain.crt
    cp $p/root/root.crt /w/root.crt
    openssl rand -hex 32 > /w/secrets/email_pepper
    chown -R 10001 /w/secrets; chmod 400 /w/secrets/email_pepper /w/secrets/phone-ca/phone-ca.key
    chmod 755 /w/secrets /w/secrets/phone-ca
    rm -rf $p/root $p/other-root' 2>&1 | grep -v "self-signature ok\|^subject=" || true

echo "== stack"
dc up -d --quiet-pull
for i in $(seq 60); do
    dc exec -T netns python -c "import urllib.request; urllib.request.urlopen('http://127.0.0.1:8095/api/health', timeout=2)" \
        2>/dev/null && break
    [ "$i" = 60 ] && { dc logs --tail 50; exit 1; }
    sleep 2
done

# Asterisk must reach the database (res_odbc), or nothing registers and every check below fails for that reason.
for i in $(seq 15); do
    dc exec -T asterisk asterisk -rx "odbc show" 2>/dev/null | grep -q "active connections: [1-9]" && break
    [ "$i" = 15 ] && { echo "FAIL  Asterisk has no database connection (odbc show):"; dc exec -T asterisk asterisk -rx "odbc show"; exit 1; }
    sleep 2
done
echo "PASS  Asterisk is connected to the database"

echo "== seed"
email="e2e-$(openssl rand -hex 4)@example.org"
code="$(printf '%s\n' "$email" | dc exec -T web chalkphone household add 2>/dev/null | sed -n 's/^ *or code: //p')"
[ -n "$code" ] || { echo "no first-login code"; exit 1; }

echo "== test"
dc exec -T -e E2E_CURVE="$curve" -e E2E_EMAIL="$email" -e E2E_CODE="$code" -e E2E_WORK=/w netns python /e2e/e2e.py \
    || { dc logs --tail 80 asterisk web; exit 1; }
