# The wireguard service (Design/backend/wireguard.md, DS-SEC-004): owns the tunnel interface and the server's
# key, and applies the contact peers the web service records. Runs on the host network with NET_ADMIN.
FROM alpine:3.21
RUN apk add --no-cache wireguard-tools-wg iproute2 postgresql16-client
COPY wg-sync.sh /usr/local/bin/wg-sync
RUN chmod 755 /usr/local/bin/wg-sync
VOLUME /var/lib/wireguard
HEALTHCHECK --interval=5s --timeout=3s --retries=12 CMD test -f /run/wg-ready
ENTRYPOINT ["/usr/local/bin/wg-sync"]
