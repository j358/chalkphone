#!/bin/sh
# ChalkPhone PKI (DS-SEC-002 §3). Two separate trusts:
#  - the server's identity: root CA -> issuing CA -> Asterisk's server certificate; phones check the server
#    against the root;
#  - phones' identities: a self-signed phone CA, the only thing Asterisk trusts for client certificates.
#    Replacing it cuts off every phone certificate it signed, stolen ones included; the root never vouches for a
#    phone, so an old CA sent along with a stolen certificate leads nowhere (tls-and-srtp §3, Revocation).
# Certificates: Keys are ECDSA P-384, or P-256 with PKI_CURVE=P-256 (each key made in that run; a mixed chain
# is fine, and chains made before P-384 became the default keep working). A signature's hash follows the
# signer's curve: SHA-384 for P-384, SHA-256 for P-256.
#
#   pki.sh root     <root-dir>                       root CA, 10 years. Key encrypted with a passphrase that never
#                                                    goes on the server; if the directory stays on the server, keep
#                                                    it root-only and out of every container (FR-SEC-013)
#   pki.sh issuing  <root-dir> <issuing-dir>         issuing CA, 5 years, signed by the root; signs only the
#                                                    server's certificate
#   pki.sh server   <issuing-dir> <out-dir> <name>...  Asterisk's certificate; each name is a DNS name or an IP
#   pki.sh phone-ca <phone-ca-dir> <root-dir|root.crt>
#                                                    the phone CA, self-signed, 5 years; the web service signs
#                                                    phones' requests with it. root.crt is copied beside it, for
#                                                    phones to check the server. Replace it to revoke every phone
#   pki.sh device   <phone-ca-dir> <out-dir> <cn>    bench device certificate, key made here. Real phones make
#                                                    their own key and the web service signs their request
#                                                    (FR-SEC-019). No certificate outlives its CA
#   pki.sh sign     <phone-ca-dir> <request> <number> <out.crt>
#                                                    signs a phone's own request (PEM or DER) as the web service
#                                                    does: CN=chalkphone-<number>, client authentication, 3 years.
#                                                    For the bench; the setup page uses the web service
#   pki.sh asterisk <issuing-dir> <server-dir> <phone-ca-dir> <out-dir>
#                                                    the files Asterisk's mutual TLS mode reads: server.crt (with
#                                                    the issuing CA), server.key, and ca.crt = the phone CA alone
# device and sign also take an issuing CA's directory, for tests that a root-chained client is refused.
#
# The root passphrase is prompted for, or read from PKI_ROOT_PASS if set: scripted tests only, never in a
# server's .env or anywhere on the server (FR-SEC-013).
# Writes nothing over an existing key. Files land with mode 600 (keys) or 644.
set -eu

die() { echo "pki.sh: $*" >&2; exit 1; }
need_new() { [ ! -e "$1" ] || die "$1 exists; refusing to overwrite it"; }
umask 077

CURVE="${PKI_CURVE:-P-384}"
case "$CURVE" in P-256|P-384) ;; *) die "PKI_CURVE must be P-256 or P-384" ;; esac
newkey() { openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:"$CURVE" -pkeyopt ec_param_enc:named_curve "$@"; }
# The hash a certificate's key signs with: SHA-384 for a P-384 key, SHA-256 otherwise.
md_of() { if openssl x509 -in "$1" -noout -text | grep -q 'NIST CURVE: P-384'; then echo -sha384; else echo -sha256; fi; }
# Days until a CA certificate expires; dies when it has.
days_left() {
    end="$(openssl x509 -in "$1" -noout -enddate | cut -d= -f2)"
    left=$(( ($(date -d "$end" +%s) - $(date +%s)) / 86400 ))
    [ "$left" -ge 1 ] || die "$1 expires $end; make a new one"
    echo "$left"
}

serial() { openssl rand -hex 16; }
# Sets cacrt/cakey to the CA in a directory: the phone CA, or an issuing CA (required when $2 = issuing).
ca_of() {
    if [ "${2:-}" != issuing ] && [ -f "$1/phone-ca.key" ]; then cacrt="$1/phone-ca.crt"; cakey="$1/phone-ca.key"
    elif [ -f "$1/issuing.key" ]; then cacrt="$1/issuing.crt"; cakey="$1/issuing.key"
    else die "no ${2:-phone or issuing} CA key in $1"; fi
}
# Passphrase options for the root key: prompt unless PKI_ROOT_PASS is set.
rootpass() { if [ -n "${PKI_ROOT_PASS:-}" ]; then echo "$1 env:PKI_ROOT_PASS"; fi; }

cmd="${1:-}"; [ $# -gt 0 ] && shift
case "$cmd" in
root)
    [ $# -eq 1 ] || die "usage: pki.sh root <root-dir>"
    d="$1"; mkdir -p "$d"; need_new "$d/root.key"
    [ -n "${PKI_ROOT_PASS:-}" ] || echo "Choose a passphrase for the root key (keep it in the password manager)."
    # shellcheck disable=SC2046
    newkey -aes256 $(rootpass -pass) -out "$d/root.key"
    # shellcheck disable=SC2046
    md=-sha256; [ "$CURVE" = P-384 ] && md=-sha384
    # shellcheck disable=SC2046
    openssl req -new -x509 -key "$d/root.key" $(rootpass -passin) "$md" -days 3650 -set_serial "0x$(serial)" \
        -subj "/O=ChalkPhone/CN=ChalkPhone Root CA" \
        -addext "basicConstraints=critical,CA:TRUE" \
        -addext "keyUsage=critical,keyCertSign,cRLSign" \
        -addext "subjectKeyIdentifier=hash" \
        -out "$d/root.crt"
    chmod 644 "$d/root.crt"
    echo "Root CA: $d/root.crt; key $d/root.key, encrypted: keep it root-only and out of every container, and the passphrase off the server."
    ;;
issuing)
    [ $# -eq 2 ] || die "usage: pki.sh issuing <root-dir> <issuing-dir>"
    r="$1"; d="$2"; mkdir -p "$d"; need_new "$d/issuing.key"
    [ -f "$r/root.key" ] || die "$r/root.key not found"
    newkey -out "$d/issuing.key"
    openssl req -new -key "$d/issuing.key" -subj "/O=ChalkPhone/CN=ChalkPhone Issuing CA $(date +%Y-%m)" -out "$d/issuing.csr"
    cat > "$d/issuing.ext" <<EOF
basicConstraints=critical,CA:TRUE,pathlen:0
keyUsage=critical,keyCertSign,cRLSign
subjectKeyIdentifier=hash
authorityKeyIdentifier=keyid
EOF
    # shellcheck disable=SC2046
    openssl x509 -req -in "$d/issuing.csr" -CA "$r/root.crt" -CAkey "$r/root.key" $(rootpass -passin) -set_serial "0x$(serial)" \
        "$(md_of "$r/root.crt")" -days 1825 -extfile "$d/issuing.ext" -out "$d/issuing.crt"
    rm -f "$d/issuing.csr" "$d/issuing.ext"
    cp "$r/root.crt" "$d/root.crt"
    chmod 644 "$d/issuing.crt" "$d/root.crt"
    echo "Issuing CA: $d/issuing.crt, key $d/issuing.key (lives on the server)."
    ;;
phone-ca)
    [ $# -eq 2 ] || die "usage: pki.sh phone-ca <phone-ca-dir> <root-dir|root.crt>"
    d="$1"; r="$2"; [ -d "$r" ] && r="$r/root.crt"
    [ -f "$r" ] || die "$r not found"
    mkdir -p "$d"; need_new "$d/phone-ca.key"
    newkey -out "$d/phone-ca.key"
    # shellcheck disable=SC2046
    openssl req -new -x509 -key "$d/phone-ca.key" "$( [ "$CURVE" = P-384 ] && echo -sha384 || echo -sha256 )" -days 1825 \
        -set_serial "0x$(serial)" -subj "/O=ChalkPhone/CN=ChalkPhone Phone CA $(date +%Y-%m)" \
        -addext "basicConstraints=critical,CA:TRUE,pathlen:0" \
        -addext "keyUsage=critical,keyCertSign,cRLSign" \
        -addext "subjectKeyIdentifier=hash" \
        -out "$d/phone-ca.crt"
    cp "$r" "$d/root.crt"
    chmod 644 "$d/phone-ca.crt" "$d/root.crt"
    echo "Phone CA: $d/phone-ca.crt, key $d/phone-ca.key (lives on the server, for the web service)."
    ;;
server|device)
    [ $# -ge 3 ] || die "usage: pki.sh $cmd <ca-dir> <out-dir> <name>..."
    i="$1"; d="$2"; shift 2; mkdir -p "$d"
    if [ "$cmd" = server ]; then ca_of "$i" issuing; else ca_of "$i"; fi
    if [ "$cmd" = server ]; then
        base=server; cn="$1"; san=""
        for n in "$@"; do
            case "$n" in
                *[!0-9.]*) case "$n" in *:*) t=IP ;; *) t=DNS ;; esac ;;
                *) t=IP ;;
            esac
            san="${san:+$san,}$t:$n"
        done
        ext="basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature
extendedKeyUsage=serverAuth
subjectAltName=$san"
        days=825
    else
        [ $# -eq 1 ] || die "usage: pki.sh device <issuing-dir> <out-dir> <cn>"
        cn="$1"; base="$cn"
        ext="basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature
extendedKeyUsage=clientAuth"
        days=1095
    fi
    # Never past its CA (tls-and-srtp §3): a certificate outliving its issuer stops verifying.
    left="$(days_left "$cacrt")"
    [ "$days" -le "$left" ] || days="$left"
    need_new "$d/$base.key"
    newkey -out "$d/$base.key"
    openssl req -new -key "$d/$base.key" -subj "/O=ChalkPhone/CN=$cn" -out "$d/$base.csr"
    printf '%s\nsubjectKeyIdentifier=hash\nauthorityKeyIdentifier=keyid\n' "$ext" > "$d/$base.ext"
    openssl x509 -req -in "$d/$base.csr" -CA "$cacrt" -CAkey "$cakey" -set_serial "0x$(serial)" \
        "$(md_of "$cacrt")" -days "$days" -extfile "$d/$base.ext" -out "$d/$base.crt"
    rm -f "$d/$base.csr" "$d/$base.ext"
    chmod 644 "$d/$base.crt"
    echo "$cmd certificate: $d/$base.crt, key $d/$base.key"
    ;;
sign)
    [ $# -eq 4 ] || die "usage: pki.sh sign <phone-ca-dir> <request> <number> <out.crt>"
    i="$1"; req="$2"; n="$3"; out="$4"
    ca_of "$i"
    case "$n" in *[!0-9]*|'') die "the number must be digits" ;; esac
    need_new "$out"
    fmt=PEM; grep -q -- '-----BEGIN' "$req" || fmt=DER
    openssl req -in "$req" -inform "$fmt" -verify -noout 2>/dev/null || die "$req is not a valid, signed request"
    openssl req -in "$req" -inform "$fmt" -noout -text | grep -qE 'NIST CURVE: P-(256|384)' || die "the key must be ECDSA P-256 or P-384"
    days=1095; left="$(days_left "$cacrt")"; [ "$days" -le "$left" ] || days="$left"
    t="$(mktemp -d)"; trap 'rm -rf "$t"' EXIT
    printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=clientAuth\nauthorityKeyIdentifier=keyid\n' > "$t/ext"
    # The request's own name and extensions are ignored, as in the web service (FR-SEC-019).
    openssl x509 -req -in "$req" -inform "$fmt" -CA "$cacrt" -CAkey "$cakey" -set_serial "0x$(serial)" \
        "$(md_of "$cacrt")" -days "$days" -subj "/O=ChalkPhone/CN=chalkphone-$n" -extfile "$t/ext" -out "$out"
    chmod 644 "$out"
    echo "phone certificate: $out (DER for SET cert: openssl x509 -in $out -outform DER | base64 -w0)"
    ;;
asterisk)
    [ $# -eq 4 ] || die "usage: pki.sh asterisk <issuing-dir> <server-dir> <phone-ca-dir> <out-dir>"
    i="$1"; s="$2"; p="$3"; d="$4"; mkdir -p "$d"
    [ -f "$p/phone-ca.crt" ] || die "$p/phone-ca.crt not found (pki.sh phone-ca)"
    # Asterisk trusts the phone CA alone: never the root, or a stolen certificate sent with an old CA that chains
    # to the root would still pass.
    [ "$(openssl x509 -in "$p/phone-ca.crt" -noout -subject)" = "$(openssl x509 -in "$p/phone-ca.crt" -noout -issuer | sed 's/^issuer/subject/')" ] \
        || die "$p/phone-ca.crt is not self-signed"
    cat "$s/server.crt" "$i/issuing.crt" > "$d/server.crt"
    cp "$s/server.key" "$d/server.key"
    cp "$p/phone-ca.crt" "$d/ca.crt"
    chmod 644 "$d/server.crt" "$d/ca.crt"; chmod 600 "$d/server.key"
    echo "Asterisk TLS files in $d: server.crt, server.key, ca.crt"
    ;;
*)
    awk 'NR>1 && !/^#/ {exit} NR>1' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
