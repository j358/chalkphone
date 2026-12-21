#!/bin/sh
# Test helper, predates the management app: add / remove / list SIP accounts in the realtime tables.
#
#   scripts/account.sh add 201 "Mum (Linphone)"   -> prints the generated SIP password
#   scripts/account.sh del 201
#   scripts/account.sh list
#
# Run from the compose directory on the host (it uses `docker compose exec postgres`).
# The server address shown comes from SIP_HOST (environment or .env), else this host's first IP.
set -eu

[ -f .env ] && SIP_HOST="${SIP_HOST:-$(sed -n 's/^SIP_HOST=//p' .env)}"
HOST="${SIP_HOST:-$(hostname -I | awk '{print $1}')}"

psql() { docker compose exec -T postgres psql -U kidphone -d kidphone -v ON_ERROR_STOP=1 -q "$@"; }

case "${1:-}" in
add)
    ext="${2:?extension, e.g. 201}"
    name="${3:-$ext}"
    case "$ext" in [12][0-9][0-9]) ;; *) echo "extension must be 1xx (phone) or 2xx (contact)" >&2; exit 1 ;; esac
    # Verifies: DS-SEC-001 (sip-access) [FR-SEC-001] (128 random bits per account)
    pass="$(openssl rand -hex 16)"
    psql <<SQL
BEGIN;
INSERT INTO ps_aors (id, max_contacts, remove_existing, qualify_frequency)
    VALUES ('$ext', 1, 'yes', 30);
INSERT INTO ps_auths (id, auth_type, username, password)
    VALUES ('$ext', 'userpass', '$ext', '$pass');
INSERT INTO ps_endpoints (id, transport, aors, auth, context, disallow, allow, callerid,
                          direct_media, rtp_symmetric, force_rport, rewrite_contact)
    VALUES ('$ext', 'transport-udp', '$ext', '$ext', 'kidphone', 'all', 'g722,ulaw,alaw', '"$name" <$ext>',
            'no', 'yes', 'yes', 'yes');
COMMIT;
SQL
    echo "Added $ext ($name)"
    echo "  server   $HOST (UDP 5060)"
    echo "  username $ext"
    echo "  password $pass"
    ;;
del)
    ext="${2:?extension}"
    psql -c "BEGIN; DELETE FROM ps_endpoints WHERE id='$ext'; DELETE FROM ps_auths WHERE id='$ext'; DELETE FROM ps_aors WHERE id='$ext'; COMMIT;"
    echo "Removed $ext"
    ;;
list)
    psql -c "SELECT id, callerid, allow FROM ps_endpoints ORDER BY id;"
    ;;
*)
    sed -n '2,8p' "$0"
    exit 1
    ;;
esac
