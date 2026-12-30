#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"
#include "digest.h"
#include "sip_msg.h"
#include "sip.h"

#include <fcntl.h>
#include <time.h>
#include "esp_tls.h"
#include "esp_heap_caps.h"
#include "mbedtls/ssl.h"
#include "mbedtls/base64.h"
#if !CONFIG_CHALKPHONE_SIP_TLS_INSECURE
#include "esp_crt_bundle.h"
#endif

static const char *TAG = "sip";

/* The built firmware version (ESP-IDF's PROJECT_VER, as the SETUP reply gives it) for User-Agent, kept to
 * [0-9A-Za-z._-] so it can't break the header. */
// Verifies: DS-PHN-003 (sip-ua) [FR-PHN-029] (User-Agent: ChalkPhone/<firmware version>, as SETUP reports it)
static const char *fw_version(void)
{
    static char v[33];
    if (!v[0]) {
        const char *src = esp_app_get_description()->version;
        size_t n = 0;
        for (; *src && n < sizeof(v) - 1; src++) {
            char c = *src;
            if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '.' || c == '_' || c == '-') {
                v[n++] = c;
            }
        }
        if (!n) {
            strcpy(v, "unknown");
        }
    }
    return v;
}

#define TIME_KNOWN      1767225600          // 2026-01-01: a clock before this is still at its 1970 start
#define SIP_BUF         4096                // an INVITE with SDP is ~1.2 KB; leave room
#define T1_MS           500                 // RFC 3261 retransmit timers (UDP)
#define T2_MS           4000
#define TIMER_F_MS      (64 * T1_MS)        // give up on a transaction after 32 s
#define BACKOFF_MIN_MS  5000
#define BACKOFF_MAX_MS  60000
#define FAILED_RETRY_MS 60000               // after a refusal (e.g. wrong password)
#define RING_TIMEOUT_MS 90000               // the server cancels long before this; a safety net
#define OUT_RING_TIMEOUT_MS 120000          // outgoing: cancel if still unanswered (Asterisk's Dial gives up at 30 s)
#define LOOP_MAX_WAIT_MS 100                // poll the event queue at least this often
#define TLS_CONNECT_MS  10000
#define TLS_WRITE_MS    2000                // give up on a stalled TLS write
#define KEEPALIVE_MS    30000               // TLS: a CRLF ping after this long without sending (RFC 5626 4.4.1)
#define USER_AGENT      "User-Agent: ChalkPhone/%s\r\n"     // + fw_version(): the built firmware version (FR-PHN-029)
#define NOTIFY_BODY_MAX 512             // larger NOTIFY bodies get 413 (sip-user-agent section 5)
#define ALLOW           "Allow: INVITE, ACK, BYE, CANCEL, OPTIONS, NOTIFY\r\n"

typedef enum { EV_NET_UP, EV_NET_DOWN, EV_ANSWER, EV_HANGUP, EV_DIAL, EV_TEST_DROP } ev_type_t;
typedef struct {
    ev_type_t type;
    char arg[32];       // EV_NET_UP: our IP; EV_DIAL: the extension
} sip_ev_t;

/* A client transaction (REGISTER, BYE, INVITE, CANCEL): retransmit until a response or Timer F. */
typedef struct {
    bool active;
    char call_id[128];
    unsigned long cseq;
    char msg[SIP_BUF];
    int len;
    struct sockaddr_in to;
    int64_t started, next_tx;
    int interval;
} client_tx_t;

static sip_config_t s_cfg;
static QueueHandle_t s_evq;
static sip_state_t s_state = SIP_OFFLINE;

static int s_sock = -1;                     // UDP (always bound; the only transport unless s_cfg.tls)
static esp_tls_t *s_tls;                    // TLS: the one connection to the server, all SIP goes over it
static int s_tls_fd = -1;
static int s_tls_port;                      // our end of it, for Via and Contact
static int64_t s_tls_tx_at;                 // last write: a keepalive ping goes after KEEPALIVE_MS of quiet
static esp_tls_client_session_t *s_session; // the last handshake's session, offered on reconnect (RAM only)
static char s_rx[2 * SIP_BUF + 1];          // TLS: bytes received, not yet a whole message
static int s_rx_len;
static struct sockaddr_in s_server;
static bool s_net_up;
static char s_local_ip[16];
static char s_call_id[40];                  // registration Call-ID (one per boot)
static char s_from_tag[20];
static unsigned long s_cseq;
static int s_backoff_ms;
static int64_t s_register_at = -1;          // when to send the next REGISTER; -1 = not scheduled
static bool s_reg_with_auth;

static client_tx_t s_reg, s_bye, s_inv, s_cancel;

/* The call (dialog), as the called party (incoming) or the caller (outgoing). */
static struct {
    call_state_t state;
    bool outgoing;
    char call_id[128];
    char local_tag[20];
    char local_hdr[340];        // our From in requests we send (with our tag)
    char remote_hdr[300];       // our To in requests we send (with their tag)
    char remote_target[256];    // their Contact URI: where our BYE goes
    char routes[512];           // route set, as Route header lines
    unsigned long local_cseq;
    struct sockaddr_in peer;
    sip_media_t media;
    char name[64];              // the other party, for display and logs
    char ext[32];               // the other party's user part, for calling back
    char asserted[32];          // outgoing: P-Asserted-Identity's user part from the 18x/200 (the real number behind "missed")
    bool missed;                // ending: an incoming call cancelled while ringing, not answered elsewhere
    unsigned long sdp_session;
    uint8_t tx_key[30];         // our SRTP master key and salt for this call (SDES), sent in our SDP
    int64_t ring_started;
} s_call;

/*
 * Our outgoing INVITE. Kept apart from s_call so late responses can still be handled after
 * the call has ended here: the 487 after our CANCEL needs an ACK, and a 200 that crossed our
 * CANCEL needs an ACK and a BYE.
 */
static struct {
    bool active;                // responses to it are still expected
    char call_id[128];
    char uri[96];               // Request-URI: sip:<ext>@<server>
    char from_hdr[128];         // our From, with tag
    char to_hdr[128];           // To as sent (no tag)
    char branch[17];
    unsigned long cseq;
    bool provisional;           // a 1xx arrived: CANCEL is allowed now
    bool cancel_pending;        // hung up before any 1xx: CANCEL when one arrives
    bool auth_tried;
    char ack[2048];             // ACK for the 2xx, resent if the 2xx is retransmitted
    int ack_len;
    int64_t started;
    int64_t done_at;            // answered or cancelled: forget it TIMER_F_MS later (0 = not yet)
} s_out;

/* The latest INVITE server transaction: its last response is resent on INVITE retransmits,
 * and a final response is retransmitted until the ACK arrives. */
static struct {
    bool active;
    char call_id[128];
    unsigned long cseq;
    char req[SIP_BUF];
    char resp[SIP_BUF];
    int resp_len;
    bool awaiting_ack, is_2xx;
    struct sockaddr_in peer;
    int64_t started, next_tx;
    int interval;
} s_ist;

const char *sip_state_name(sip_state_t s)
{
    static const char *names[] = { "OFFLINE", "REGISTERING", "REGISTERED", "FAILED" };
    return s <= SIP_FAILED ? names[s] : "?";
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void rand_hex(char *out, int bytes)
{
    for (int i = 0; i < bytes; i++) {
        sprintf(out + 2 * i, "%02x", (unsigned)(esp_random() & 0xff));
    }
}

static void set_state(sip_state_t st)
{
    if (st == s_state) {
        return;
    }
    ESP_LOGI(TAG, "%s -> %s", sip_state_name(s_state), sip_state_name(st));
    s_state = st;
    if (s_cfg.on_state) {
        s_cfg.on_state(st);
    }
}

static void trace(const char *dir, const char *msg, int len)
{
#if CONFIG_CHALKPHONE_SIP_TRACE
    // Through the log, not stdout, so it pauses with the rest while a setup session is open.
    esp_log_write(ESP_LOG_INFO, TAG, "----- SIP %s (%d bytes) -----\n%.*s\n", dir, len, len, msg);
#endif
}

static const char *tp(void)
{
    return s_cfg.tls ? "TLS" : "UDP";
}

static int local_port(void)
{
    return s_cfg.tls ? s_tls_port : s_cfg.local_port;
}

static const char *contact_params(void)
{
    return s_cfg.tls ? ";transport=tls" : "";     // so the server sends requests back down our connection
}

static void tls_drop(const char *why);

/* TLS: write all of it, or drop the connection (registration then starts over on a new one). */
static void tls_send(const char *msg, int len)
{
    if (!s_tls) {
        ESP_LOGW(TAG, "No TLS connection: message not sent");
        return;
    }
    int64_t until = now_ms() + TLS_WRITE_MS;
    for (int done = 0; done < len;) {
        int n = esp_tls_conn_write(s_tls, msg + done, len - done);
        if (n > 0) {
            done += n;
            s_tls_tx_at = now_ms();
        } else if ((n == ESP_TLS_ERR_SSL_WANT_WRITE || n == ESP_TLS_ERR_SSL_WANT_READ) && now_ms() < until) {
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            tls_drop("write failed");
            return;
        }
    }
}

static void send_raw(const char *msg, int len, const struct sockaddr_in *to)
{
    trace("send", msg, len);
    if (s_cfg.tls) {
        tls_send(msg, len);     // everything goes to the server, whatever `to` says
    } else if (sendto(s_sock, msg, len, 0, (const struct sockaddr *)to, sizeof(*to)) < 0) {
        ESP_LOGW(TAG, "sendto failed: errno %d", errno);
    }
}

/* ---------- Client transactions ---------- */

static void ctx_start(client_tx_t *t, const struct sockaddr_in *to)
{
    t->active = true;
    t->to = *to;
    t->started = now_ms();
    t->interval = T1_MS;
    t->next_tx = t->started + (s_cfg.tls ? TIMER_F_MS : T1_MS);    // TLS is reliable: only Timer F
    send_raw(t->msg, t->len, to);
}

/* Retransmit if due. True when the transaction just timed out. */
static bool ctx_tick(client_tx_t *t, int64_t now)
{
    if (!t->active || now < t->next_tx) {
        return false;
    }
    if (now - t->started >= TIMER_F_MS) {
        t->active = false;
        return true;
    }
    send_raw(t->msg, t->len, &t->to);
    t->interval = t->interval * 2 > T2_MS ? T2_MS : t->interval * 2;
    t->next_tx = now + t->interval;
    return false;
}

static bool ctx_matches(const client_tx_t *t, const char *resp, const char *method)
{
    char call_id[128], m[16];
    unsigned long cseq;
    return t->active && sip_header(resp, "Call-ID", "i", 0, call_id, sizeof(call_id)) &&
           strcmp(call_id, t->call_id) == 0 && sip_cseq(resp, &cseq, m, sizeof(m)) && cseq == t->cseq &&
           strcmp(m, method) == 0;
}

/* ---------- Registration ---------- */

static void schedule_register(int delay_ms)
{
    s_register_at = now_ms() + delay_ms;
}

// Verifies: DS-PHN-003 (sip-ua) [FR-PHN-016, FR-PHN-017] (re-register with backoff; refresh before expiry)
static void backoff_retry(void)
{
    s_backoff_ms = s_backoff_ms ? s_backoff_ms * 2 : BACKOFF_MIN_MS;
    if (s_backoff_ms > BACKOFF_MAX_MS) {
        s_backoff_ms = BACKOFF_MAX_MS;
    }
    ESP_LOGW(TAG, "Retrying registration in %d s", s_backoff_ms / 1000);
    schedule_register(s_backoff_ms);
}

static void send_register(const char *auth_line)
{
    char branch[17];
    rand_hex(branch, 8);
    strlcpy(s_reg.call_id, s_call_id, sizeof(s_reg.call_id));
    s_reg.cseq = ++s_cseq;
    s_reg_with_auth = auth_line != NULL;
    s_reg.len = snprintf(s_reg.msg, sizeof(s_reg.msg),
        "REGISTER sip:%s SIP/2.0\r\n"
        "Via: SIP/2.0/%s %s:%d;branch=z9hG4bK%s;rport\r\n"
        "Max-Forwards: 70\r\n"
        "From: <sip:%s@%s>;tag=%s\r\n"
        "To: <sip:%s@%s>\r\n"
        "Call-ID: %s\r\n"
        "CSeq: %lu REGISTER\r\n"
        "Contact: <sip:%s@%s:%d%s>\r\n"
        "Expires: %d\r\n"
        "%s"
        ALLOW
        USER_AGENT
        "Content-Length: 0\r\n\r\n",
        s_cfg.server,
        tp(), s_local_ip, local_port(), branch,
        s_cfg.user, s_cfg.server, s_from_tag,
        s_cfg.user, s_cfg.server,
        s_call_id,
        s_reg.cseq,
        s_cfg.user, s_local_ip, local_port(), contact_params(),
        s_cfg.expires,
        auth_line ? auth_line : "", fw_version());
    ctx_start(&s_reg, &s_server);
}

/*
 * The Authorization (or Proxy-Authorization) header line answering a 401/407 for method + uri.
 * Picks an MD5 challenge from the (possibly several) WWW-/Proxy-Authenticate headers.
 */
static bool make_auth(const char *resp, int status, const char *method, const char *uri, char *line, size_t n)
{
    const char *chal_hdr = status == 407 ? "Proxy-Authenticate" : "WWW-Authenticate";
    const char *auth_hdr = status == 407 ? "Proxy-Authorization" : "Authorization";
    char chal[512];
    for (int i = 0; sip_header(resp, chal_hdr, NULL, i, chal, sizeof(chal)); i++) {
        if (digest_authorization(auth_hdr, chal, s_cfg.user, s_cfg.password, method, uri, 1, line, n)) {
            return true;
        }
    }
    ESP_LOGE(TAG, "No usable MD5 digest challenge in %d response", status);
    return false;
}

static bool answer_challenge(const char *resp, int status)
{
    char uri[80], line[768];
    snprintf(uri, sizeof(uri), "sip:%s", s_cfg.server);
    if (!make_auth(resp, status, "REGISTER", uri, line, sizeof(line))) {
        return false;
    }
    send_register(line);
    return true;
}

static int granted_expires(const char *resp)
{
    char v[256], e[16];
    // Our binding's lifetime is on its Contact; fall back to Expires, then to what we asked for.
    for (int i = 0; sip_header(resp, "Contact", "m", i, v, sizeof(v)); i++) {
        if (strstr(v, s_local_ip) && sip_param(v, "expires", e, sizeof(e))) {
            return atoi(e);
        }
    }
    if (sip_header(resp, "Expires", NULL, 0, e, sizeof(e))) {
        return atoi(e);
    }
    return s_cfg.expires;
}

static void on_register_response(const char *resp, int status)
{
    if (status < 200) {
        s_reg.interval = T2_MS;     // provisional: keep the transaction, retransmit slowly
        return;
    }
    s_reg.active = false;

    if (status >= 200 && status < 300) {
        int expires = granted_expires(resp);
        if (expires <= 0) {
            // We asked for a binding and got none back: treat as a failure.
            ESP_LOGW(TAG, "Registered with expires=0?");
            backoff_retry();
            return;
        }
        int refresh_ms = expires * 1000 * 8 / 10;
        if (refresh_ms < 10000) {
            refresh_ms = 10000;
        }
        ESP_LOGI(TAG, "Registered as %s@%s (expires %d s, refresh in %d s)", s_cfg.user, s_cfg.server, expires,
                 refresh_ms / 1000);
        s_backoff_ms = 0;
        schedule_register(refresh_ms);
        set_state(SIP_REGISTERED);
        return;
    }

    if (status == 401 || status == 407) {
        char chal[512], stale[8] = "";
        const char *chal_hdr = status == 407 ? "Proxy-Authenticate" : "WWW-Authenticate";
        if (sip_header(resp, chal_hdr, NULL, 0, chal, sizeof(chal))) {
            sip_param(chal, "stale", stale, sizeof(stale));
        }
        // First challenge, or our nonce went stale: answer it. A second challenge for fresh
        // credentials means the password is wrong.
        if ((!s_reg_with_auth || strcasecmp(stale, "true") == 0) && answer_challenge(resp, status)) {
            return;
        }
        ESP_LOGE(TAG, "Registration rejected: wrong username or password for %s", s_cfg.user);
    } else {
        ESP_LOGE(TAG, "Registration failed: %d", status);
    }
    set_state(SIP_FAILED);
    schedule_register(FAILED_RETRY_MS);
}

/* ---------- Responses ---------- */

/*
 * Build a response to req. The To header gets to_tag if it has no tag yet (NULL: a random
 * one, for responses outside any dialog). body (SDP) may be NULL.
 */
static int build_response(const char *req, int code, const char *reason, const char *to_tag, const char *extra,
                          const char *body, char *out, size_t size)
{
    int n = snprintf(out, size, "SIP/2.0 %d %s\r\n", code, reason);
    n += sip_copy_headers(req, "Via", "v", out + n, size - n);
    n += sip_copy_headers(req, "From", "f", out + n, size - n);

    char to_hdr[300];
    if (sip_header(req, "To", "t", 0, to_hdr, sizeof(to_hdr))) {
        char tag[20];
        if (strstr(to_hdr, ";tag=") || code == 100) {
            n += snprintf(out + n, size - n, "To: %s\r\n", to_hdr);
        } else {
            if (!to_tag) {
                rand_hex(tag, 8);
                to_tag = tag;
            }
            n += snprintf(out + n, size - n, "To: %s;tag=%s\r\n", to_hdr, to_tag);
        }
    }
    n += sip_copy_headers(req, "Call-ID", "i", out + n, size - n);
    n += sip_copy_headers(req, "CSeq", NULL, out + n, size - n);
    int blen = body ? (int)strlen(body) : 0;
    n += snprintf(out + n, size - n, "%s" USER_AGENT "%sContent-Length: %d\r\n\r\n%s", extra ? extra : "", fw_version(),
                  body ? "Content-Type: application/sdp\r\n" : "", blen, body ? body : "");
    return n;
}

/* A response that needs no transaction state (OPTIONS, BYE, CANCEL, refusals). */
static void respond(const char *req, const struct sockaddr_in *to, int code, const char *reason, const char *to_tag,
                    const char *extra)
{
    char out[SIP_BUF];
    int n = build_response(req, code, reason, to_tag, extra, NULL, out, sizeof(out));
    send_raw(out, n, to);
}

/* ---------- Calls ---------- */

static void set_call_status(call_state_t st, const sip_media_t *media, int status)
{
    s_call.state = st;
    memcpy(s_call.media.tx_key, s_call.tx_key, sizeof(s_call.tx_key));   // media is always &s_call.media
    if (s_cfg.on_call) {
        const sip_call_info_t info = {
            .state = st, .media = media, .name = s_call.name, .ext = s_call.ext, .status = status,
            .asserted = s_call.asserted, .missed = st == CALL_IDLE && s_call.missed,
        };
        s_cfg.on_call(&info);
    }
}

static void set_call(call_state_t st, const sip_media_t *media)
{
    set_call_status(st, media, 0);
}

static void end_call_status(const char *why, int status)
{
    if (s_call.state != CALL_IDLE) {
        ESP_LOGI(TAG, "Call ended: %s", why);
        set_call_status(CALL_IDLE, NULL, status);
    }
}

static void end_call(const char *why)
{
    end_call_status(why, 0);
}

static void ist_begin(const char *req, const struct sockaddr_in *from)
{
    char m[16];
    s_ist.active = true;
    s_ist.awaiting_ack = false;
    s_ist.resp_len = 0;
    s_ist.peer = *from;
    strlcpy(s_ist.req, req, sizeof(s_ist.req));
    sip_header(req, "Call-ID", "i", 0, s_ist.call_id, sizeof(s_ist.call_id));
    sip_cseq(req, &s_ist.cseq, m, sizeof(m));
}

/* Respond to the current INVITE. Final responses are retransmitted until the ACK. */
static void ist_respond(int code, const char *reason, const char *extra, const char *body)
{
    s_ist.resp_len = build_response(s_ist.req, code, reason, s_call.local_tag, extra, body, s_ist.resp,
                                    sizeof(s_ist.resp));
    send_raw(s_ist.resp, s_ist.resp_len, &s_ist.peer);
    if (code >= 200) {
        s_ist.awaiting_ack = true;
        s_ist.is_2xx = code < 300;
        s_ist.started = now_ms();
        s_ist.interval = T1_MS;
        s_ist.next_tx = s_ist.started + T1_MS;
    }
}

/* The remote party's media from an SDP offer: first audio stream, G.722 preferred, then PCMU, PCMA. */
static bool parse_sdp(const char *msg, sip_media_t *m)
{
    const char *body = strstr(msg, "\r\n\r\n");
    if (!body) {
        return false;
    }
    char sess_ip[16] = "", media_ip[16] = "";
    int port = 0, pt = -1;
    int audio = 0;      // 0 before our m=audio line, 1 inside its section, 2 after it
    bool savp = false, crypto = false;

    for (const char *line = body + 4; *line; ) {
        const char *le = strpbrk(line, "\r\n");
        int len = le ? (int)(le - line) : (int)strlen(line);
        char l[256];
        snprintf(l, sizeof(l), "%.*s", len, line);

        if (strncmp(l, "m=", 2) == 0) {
            if (audio == 0 && strncmp(l, "m=audio ", 8) == 0) {
                audio = 1;
                port = atoi(l + 8);
                bool g722 = false, pcmu = false, pcma = false;
                const char *p = strstr(l, "RTP/AVP");
                if (!p && (p = strstr(l, "RTP/SAVP")) != NULL) {
                    savp = true;
                    p++;        // same length as "RTP/AVP" after this
                }
                for (p = p ? p + 7 : ""; *p; ) {
                    char *end;
                    long v = strtol(p, &end, 10);
                    if (end == p) {
                        break;
                    }
                    g722 |= v == 9;
                    pcmu |= v == 0;
                    pcma |= v == 8;
                    p = end;
                }
                pt = g722 ? 9 : (pcmu ? 0 : (pcma ? 8 : -1));
            } else if (audio == 1) {
                audio = 2;
            }
        } else if (audio == 1 && !crypto && strncmp(l, "a=crypto:", 9) == 0) {
            // a=crypto:<tag> AES_CM_128_HMAC_SHA1_80 inline:<key and salt, base64>[|lifetime][|MKI]
            int tag = 0;
            char b64[48] = "";
            size_t klen = 0;
            if (sscanf(l + 9, "%d AES_CM_128_HMAC_SHA1_80 inline:%47[A-Za-z0-9+/=]", &tag, b64) == 2 &&
                mbedtls_base64_decode(m->rx_key, sizeof(m->rx_key), &klen, (const unsigned char *)b64,
                                      strlen(b64)) == 0 && klen == sizeof(m->rx_key)) {
                const char *mki = strchr(l, '|');
                if (!mki || !strchr(mki + 1, ':')) {    // an MKI ("|1:4") isn't supported; a lifetime is fine
                    m->crypto_tag = tag;
                    crypto = true;
                }
            }
        } else if (strncmp(l, "c=IN IP4 ", 9) == 0) {
            char *dst = audio == 1 ? media_ip : (audio == 0 ? sess_ip : NULL);
            if (dst) {
                sscanf(l + 9, "%15[0-9.]", dst);
            }
        }
        if (!le) {
            break;
        }
        line = le + strspn(le, "\r\n");
    }
    const char *ip = media_ip[0] ? media_ip : sess_ip;
    if (port <= 0 || pt < 0 || !ip[0]) {
        return false;
    }
    // SRTP must be offered whole (SAVP with a key we can use), and is required when the server requires it:
    // a call never falls back to clear audio by itself (DS-SEC-002 section 4).
    if (savp != crypto || (s_cfg.srtp && !savp)) {
        ESP_LOGW(TAG, "SDP refused: %s", savp ? "RTP/SAVP without a usable AES_CM_128_HMAC_SHA1_80 key"
                                              : "clear RTP, and this server requires SRTP");
        return false;
    }
    strlcpy(m->ip, ip, sizeof(m->ip));
    m->port = port;
    m->pt = pt;
    m->srtp = savp;
    return true;
}

/* G.722's RTP clock is 8000 too, despite 16 kHz audio (RFC 3551). */
static const char *codec_rtpmap(int pt)
{
    return pt == 9 ? "G722" : (pt == 8 ? "PCMA" : "PCMU");
}

/* Our SDES line: a=crypto:<tag> AES_CM_128_HMAC_SHA1_80 inline:<our key and salt> (RFC 4568). */
static void crypto_line(char *out, size_t n, int tag)
{
    unsigned char b64[48];
    size_t len = 0;
    mbedtls_base64_encode(b64, sizeof(b64), &len, s_call.tx_key, sizeof(s_call.tx_key));
    snprintf(out, n, "a=crypto:%d AES_CM_128_HMAC_SHA1_80 inline:%s\r\n", tag, (const char *)b64);
}

static void our_sdp(char *out, size_t n)
{
    int pt = s_call.media.pt;
    char crypto[96] = "";
    if (s_call.media.srtp) {
        crypto_line(crypto, sizeof(crypto), s_call.media.crypto_tag);     // answer with the tag we accepted
    }
    snprintf(out, n,
        "v=0\r\n"
        "o=ChalkPhone %lu 1 IN IP4 %s\r\n"
        "s=ChalkPhone\r\n"
        "c=IN IP4 %s\r\n"
        "t=0 0\r\n"
        "m=audio %d %s %d\r\n"
        "a=rtpmap:%d %s/8000\r\n"
        "%s"
        "a=ptime:20\r\n"
        "a=sendrecv\r\n",
        s_call.sdp_session, s_local_ip, s_local_ip, s_cfg.rtp_port, s_call.media.srtp ? "RTP/SAVP" : "RTP/AVP", pt,
        pt, codec_rtpmap(pt), crypto);
}

/* Our offer for an outgoing call: G.722 first, then G.711. */
// Verifies: DS-PHN-003 (sip-ua) [FR-CAL-019, FR-CAL-020] (offer G.722 first, then PCMU and PCMA)
static void offer_sdp(char *out, size_t n)
{
    char crypto[96] = "";
    if (s_cfg.srtp) {
        crypto_line(crypto, sizeof(crypto), 1);
    }
    snprintf(out, n,
        "v=0\r\n"
        "o=ChalkPhone %lu 1 IN IP4 %s\r\n"
        "s=ChalkPhone\r\n"
        "c=IN IP4 %s\r\n"
        "t=0 0\r\n"
        "m=audio %d %s 9 0 8\r\n"
        "a=rtpmap:9 G722/8000\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:8 PCMA/8000\r\n"
        "%s"
        "a=ptime:20\r\n"
        "a=sendrecv\r\n",
        s_call.sdp_session, s_local_ip, s_local_ip, s_cfg.rtp_port, s_cfg.srtp ? "RTP/SAVP" : "RTP/AVP", crypto);
}

/* The URI inside a Contact header value ("<sip:x@y>;params" or "sip:x@y;params"). */
static void contact_uri(const char *msg, char *out, size_t n)
{
    char contact[256];
    out[0] = '\0';
    if (sip_header(msg, "Contact", "m", 0, contact, sizeof(contact))) {
        const char *lt = strchr(contact, '<');
        if (lt) {
            snprintf(out, n, "%.*s", (int)strcspn(lt + 1, ">"), lt + 1);
        } else {
            snprintf(out, n, "%.*s", (int)strcspn(contact, ";"), contact);
        }
    }
}

/*
 * The route set from Record-Route headers, as Route header lines: in order for the called
 * party, reversed for the caller (RFC 3261 12.1).
 */
static void build_routes(const char *msg, bool reverse, char *out, size_t n)
{
    char rr[4][256];
    int count = 0;
    while (count < 4 && sip_header(msg, "Record-Route", NULL, count, rr[count], sizeof(rr[0]))) {
        count++;
    }
    int len = 0;
    out[0] = '\0';
    for (int i = 0; i < count; i++) {
        len += snprintf(out + len, n - len, "Route: %s\r\n", rr[reverse ? count - 1 - i : i]);
        if (len >= (int)n) {
            out[0] = '\0';
            return;
        }
    }
}

static void respond_200_sdp(void)
{
    char sdp[512], extra[160];
    our_sdp(sdp, sizeof(sdp));
    snprintf(extra, sizeof(extra), "Contact: <sip:%s@%s:%d%s>\r\n" ALLOW, s_cfg.user, s_local_ip, local_port(), contact_params());
    ist_respond(200, "OK", extra, sdp);
}

/* The user part of the URI in a From/To header value ("201" from "Test A" <sip:201@host>). */
static void uri_user(const char *hdr, char *out, size_t n)
{
    const char *u = strstr(hdr, "sip:");
    if (u) {
        u += 4;
        snprintf(out, n, "%.*s", (int)strcspn(u, "@>;"), u);
    } else {
        out[0] = '\0';
    }
}

/* P-Asserted-Identity's user part (sip:, sips: or tel: URI) into s_call.asserted; unchanged when there's none, so
 * the 200's identity replaces the 18x's but a 200 without one keeps it. */
// Verifies: DS-PHN-003 (sip-ua) [FR-CAL-027] (the real number behind "missed" becomes the redial target)
static void take_asserted(const char *resp)
{
    char pai[160];
    if (!sip_header(resp, "P-Asserted-Identity", NULL, 0, pai, sizeof(pai))) {
        return;
    }
    const char *u = strstr(pai, "sip:");
    u = u ? u + 4 : (u = strstr(pai, "sips:")) ? u + 5 : (u = strstr(pai, "tel:")) ? u + 4 : NULL;
    int len = u ? (int)strcspn(u, "@>;") : 0;
    if (len > 0 && len < (int)sizeof(s_call.asserted)) {
        snprintf(s_call.asserted, sizeof(s_call.asserted), "%.*s", len, u);
    }
}

/* Display name, or the user part of the URI, from a From header value. */
static void caller_name(const char *from, char *out, size_t n)
{
    const char *s = from;
    while (*s == ' ') {
        s++;
    }
    if (*s == '"') {
        const char *e = strchr(s + 1, '"');
        snprintf(out, n, "%.*s", e ? (int)(e - s - 1) : 0, s + 1);
        if (out[0]) {
            return;
        }
    }
    const char *u = strstr(from, "sip:");
    if (u) {
        u += 4;
        snprintf(out, n, "%.*s", (int)strcspn(u, "@>;"), u);
    } else {
        strlcpy(out, "unknown", n);
    }
}

static void on_invite(const char *req, const struct sockaddr_in *from)
{
    char call_id[128], to[300], tag[64], m[16];
    unsigned long cseq = 0;
    sip_header(req, "Call-ID", "i", 0, call_id, sizeof(call_id));
    sip_cseq(req, &cseq, m, sizeof(m));

    if (s_ist.active && strcmp(call_id, s_ist.call_id) == 0 && cseq == s_ist.cseq) {
        if (s_ist.resp_len) {
            send_raw(s_ist.resp, s_ist.resp_len, &s_ist.peer);     // INVITE retransmitted: repeat ourselves
        }
        return;
    }

    sip_header(req, "To", "t", 0, to, sizeof(to));
    if (sip_param(to, "tag", tag, sizeof(tag))) {
        // In-dialog: a re-INVITE (e.g. the server moving the media). Only for our active call.
        if (s_call.state != CALL_ACTIVE || strcmp(call_id, s_call.call_id) != 0 ||
            strcmp(tag, s_call.local_tag) != 0) {
            respond(req, from, 481, "Call/Transaction Does Not Exist", NULL, NULL);
            return;
        }
        ist_begin(req, from);
        sip_media_t media;
        if (!parse_sdp(req, &media) || media.pt != s_call.media.pt) {
            ist_respond(488, "Not Acceptable Here", NULL, NULL);
            return;
        }
        s_call.media = media;
        respond_200_sdp();
        set_call(CALL_ACTIVE, &s_call.media);
        return;
    }

    if (s_call.state != CALL_IDLE) {
        respond(req, from, 486, "Busy Here", NULL, NULL);
        return;
    }
    sip_media_t media;
    if (!parse_sdp(req, &media)) {
        ESP_LOGW(TAG, "Incoming call refused: no G.722 or G.711 audio in the offer");
        respond(req, from, 488, "Not Acceptable Here", NULL, NULL);
        return;
    }

    // A new call.
    memset(&s_call, 0, sizeof(s_call));
    strlcpy(s_call.call_id, call_id, sizeof(s_call.call_id));
    rand_hex(s_call.local_tag, 8);
    snprintf(s_call.local_hdr, sizeof(s_call.local_hdr), "%s;tag=%s", to, s_call.local_tag);
    sip_header(req, "From", "f", 0, s_call.remote_hdr, sizeof(s_call.remote_hdr));
    caller_name(s_call.remote_hdr, s_call.name, sizeof(s_call.name));
    uri_user(s_call.remote_hdr, s_call.ext, sizeof(s_call.ext));
    contact_uri(req, s_call.remote_target, sizeof(s_call.remote_target));
    build_routes(req, false, s_call.routes, sizeof(s_call.routes));
    s_call.peer = *from;
    s_call.media = media;
    s_call.local_cseq = esp_random() & 0xFFFF;
    s_call.sdp_session = esp_random() & 0x7FFFFFFF;
    esp_fill_random(s_call.tx_key, sizeof(s_call.tx_key));     // a fresh SRTP key for every call
    s_call.ring_started = now_ms();

    ist_begin(req, from);
    ist_respond(180, "Ringing", NULL, NULL);
    ESP_LOGI(TAG, "Incoming call from %s (%s%s, RTP %s:%d)", s_call.name, codec_rtpmap(media.pt),
             media.srtp ? ", SRTP" : "", media.ip,
             media.port);
    set_call(CALL_RINGING, NULL);
}

static void on_ack(const char *req)
{
    char call_id[128], m[16];
    unsigned long cseq;
    if (s_ist.awaiting_ack && sip_header(req, "Call-ID", "i", 0, call_id, sizeof(call_id)) &&
        strcmp(call_id, s_ist.call_id) == 0 && sip_cseq(req, &cseq, m, sizeof(m)) && cseq == s_ist.cseq) {
        s_ist.awaiting_ack = false;
    }
}

// Verifies: DS-PHN-003 (sip-ua) [FR-CAL-005] (caller cancelled before answer)
static void on_cancel(const char *req, const struct sockaddr_in *from)
{
    char call_id[128], m[16];
    unsigned long cseq = 0;
    sip_header(req, "Call-ID", "i", 0, call_id, sizeof(call_id));
    sip_cseq(req, &cseq, m, sizeof(m));
    if (!s_ist.active || strcmp(call_id, s_ist.call_id) != 0 || cseq != s_ist.cseq) {
        respond(req, from, 481, "Call/Transaction Does Not Exist", NULL, NULL);
        return;
    }
    respond(req, from, 200, "OK", s_call.local_tag, NULL);
    if (s_call.state == CALL_RINGING && strcmp(call_id, s_call.call_id) == 0) {
        ist_respond(487, "Request Terminated", NULL, NULL);
        // A missed call, unless another phone answered it: "Reason: SIP;cause=200;text="Call completed elsewhere""
        char reason[128] = "";
        sip_header(req, "Reason", NULL, 0, reason, sizeof(reason));
        s_call.missed = strstr(reason, "cause=200") == NULL;
        end_call(s_call.missed ? "caller hung up before answer (missed call)" : "answered elsewhere");
        s_call.missed = false;
    }
}

// Verifies: DS-PHN-003 (sip-ua) [FR-CAL-018] (far end hung up)
static void on_bye(const char *req, const struct sockaddr_in *from)
{
    char call_id[128];
    sip_header(req, "Call-ID", "i", 0, call_id, sizeof(call_id));
    if (s_call.state == CALL_IDLE || strcmp(call_id, s_call.call_id) != 0) {
        respond(req, from, 481, "Call/Transaction Does Not Exist", NULL, NULL);
        return;
    }
    respond(req, from, 200, "OK", NULL, NULL);
    if (strcmp(call_id, s_ist.call_id) == 0) {
        s_ist.awaiting_ack = false;
    }
    end_call("the other side hung up");
}

static void send_bye(void)
{
    char branch[17];
    rand_hex(branch, 8);
    strlcpy(s_bye.call_id, s_call.call_id, sizeof(s_bye.call_id));
    s_bye.cseq = ++s_call.local_cseq;
    s_bye.len = snprintf(s_bye.msg, sizeof(s_bye.msg),
        "BYE %s SIP/2.0\r\n"
        "Via: SIP/2.0/%s %s:%d;branch=z9hG4bK%s;rport\r\n"
        "Max-Forwards: 70\r\n"
        "%s"
        "From: %s\r\n"
        "To: %s\r\n"
        "Call-ID: %s\r\n"
        "CSeq: %lu BYE\r\n"
        USER_AGENT
        "Content-Length: 0\r\n\r\n",
        s_call.remote_target[0] ? s_call.remote_target : s_cfg.server,
        tp(), s_local_ip, local_port(), branch,
        s_call.routes,
        s_call.local_hdr,
        s_call.remote_hdr,
        s_call.call_id,
        s_bye.cseq, fw_version());
    ctx_start(&s_bye, &s_call.peer);
}

/* ---------- Outgoing calls ---------- */

static void send_invite(const char *auth_line)
{
    char sdp[512];
    offer_sdp(sdp, sizeof(sdp));
    rand_hex(s_out.branch, 8);
    s_out.cseq = ++s_call.local_cseq;
    s_out.provisional = false;
    strlcpy(s_inv.call_id, s_out.call_id, sizeof(s_inv.call_id));
    s_inv.cseq = s_out.cseq;
    s_inv.len = snprintf(s_inv.msg, sizeof(s_inv.msg),
        "INVITE %s SIP/2.0\r\n"
        "Via: SIP/2.0/%s %s:%d;branch=z9hG4bK%s;rport\r\n"
        "Max-Forwards: 70\r\n"
        "From: %s\r\n"
        "To: %s\r\n"
        "Call-ID: %s\r\n"
        "CSeq: %lu INVITE\r\n"
        "Contact: <sip:%s@%s:%d%s>\r\n"
        "%s"
        ALLOW
        USER_AGENT
        "Content-Type: application/sdp\r\n"
        "Content-Length: %d\r\n\r\n%s",
        s_out.uri,
        tp(), s_local_ip, local_port(), s_out.branch,
        s_out.from_hdr,
        s_out.to_hdr,
        s_out.call_id,
        s_out.cseq,
        s_cfg.user, s_local_ip, local_port(), contact_params(),
        auth_line ? auth_line : "", fw_version(),
        (int)strlen(sdp), sdp);
    ctx_start(&s_inv, &s_server);
}

/* ACK for a non-2xx final response: part of the INVITE transaction, so the same branch. */
static void send_ack_non2xx(const char *resp)
{
    char to[300], msg[1024];
    sip_header(resp, "To", "t", 0, to, sizeof(to));
    int n = snprintf(msg, sizeof(msg),
        "ACK %s SIP/2.0\r\n"
        "Via: SIP/2.0/%s %s:%d;branch=z9hG4bK%s;rport\r\n"
        "Max-Forwards: 70\r\n"
        "From: %s\r\n"
        "To: %s\r\n"
        "Call-ID: %s\r\n"
        "CSeq: %lu ACK\r\n"
        USER_AGENT
        "Content-Length: 0\r\n\r\n",
        s_out.uri, tp(), s_local_ip, local_port(), s_out.branch, s_out.from_hdr, to, s_out.call_id, s_out.cseq, fw_version());
    send_raw(msg, n, &s_server);
}

/* ACK for the 2xx: a new request inside the dialog (new branch, sent to the remote target). */
static void send_ack_2xx(void)
{
    char branch[17];
    rand_hex(branch, 8);
    s_out.ack_len = snprintf(s_out.ack, sizeof(s_out.ack),
        "ACK %s SIP/2.0\r\n"
        "Via: SIP/2.0/%s %s:%d;branch=z9hG4bK%s;rport\r\n"
        "Max-Forwards: 70\r\n"
        "%s"
        "From: %s\r\n"
        "To: %s\r\n"
        "Call-ID: %s\r\n"
        "CSeq: %lu ACK\r\n"
        USER_AGENT
        "Content-Length: 0\r\n\r\n",
        s_call.remote_target[0] ? s_call.remote_target : s_out.uri,
        tp(), s_local_ip, local_port(), branch,
        s_call.routes, s_call.local_hdr, s_call.remote_hdr, s_call.call_id, s_out.cseq, fw_version());
    send_raw(s_out.ack, s_out.ack_len, &s_server);
}

/* CANCEL matches the INVITE: same branch, same CSeq number, To without a tag. */
static void send_cancel(void)
{
    strlcpy(s_cancel.call_id, s_out.call_id, sizeof(s_cancel.call_id));
    s_cancel.cseq = s_out.cseq;
    s_cancel.len = snprintf(s_cancel.msg, sizeof(s_cancel.msg),
        "CANCEL %s SIP/2.0\r\n"
        "Via: SIP/2.0/%s %s:%d;branch=z9hG4bK%s;rport\r\n"
        "Max-Forwards: 70\r\n"
        "From: %s\r\n"
        "To: %s\r\n"
        "Call-ID: %s\r\n"
        "CSeq: %lu CANCEL\r\n"
        USER_AGENT
        "Content-Length: 0\r\n\r\n",
        s_out.uri, tp(), s_local_ip, local_port(), s_out.branch, s_out.from_hdr, s_out.to_hdr, s_out.call_id,
        s_out.cseq, fw_version());
    ctx_start(&s_cancel, &s_server);
    s_out.cancel_pending = false;
    s_out.done_at = now_ms();
}

/* Stop an unanswered outgoing call. CANCEL is only allowed once the server has sent a 1xx. */
static void cancel_out(void)
{
    if (s_out.provisional) {
        send_cancel();
    } else {
        s_out.cancel_pending = true;    // keep retransmitting the INVITE; CANCEL on the first 1xx
    }
}

static bool out_matches(const char *resp, const char *method)
{
    char call_id[128], m[16];
    unsigned long cseq;
    return s_out.active && sip_header(resp, "Call-ID", "i", 0, call_id, sizeof(call_id)) &&
           strcmp(call_id, s_out.call_id) == 0 && sip_cseq(resp, &cseq, m, sizeof(m)) && cseq == s_out.cseq &&
           strcmp(m, method) == 0;
}

// Verifies: DS-PHN-003 (sip-ua) [FR-CAL-014] (a final failure ends the outgoing call)
static void on_invite_response(const char *resp, int status)
{
    // Still our live call? (It isn't once hung up here; late responses then only get tidied up.)
    bool live = s_call.outgoing && s_call.state != CALL_IDLE && strcmp(s_call.call_id, s_out.call_id) == 0;

    if (status < 200) {
        s_inv.active = false;           // any 1xx stops the INVITE retransmissions
        s_out.provisional = true;
        if (s_out.cancel_pending) {
            send_cancel();
            return;
        }
        if (live && (status == 180 || status == 183)) {
            take_asserted(resp);
            sip_media_t media;
            bool early = status == 183 && parse_sdp(resp, &media);     // early media: the network's own tones
            if (early) {
                s_call.media = media;
            }
            if (s_call.state != CALL_RINGBACK || early) {
                set_call(CALL_RINGBACK, early ? &s_call.media : NULL);
            }
        }
        return;
    }
    s_inv.active = false;

    if (status < 300) {
        if (s_out.ack_len) {
            send_raw(s_out.ack, s_out.ack_len, &s_server);     // a retransmitted 2xx: our ACK was lost
            return;
        }
        if (!live && s_call.state != CALL_IDLE) {
            ESP_LOGW(TAG, "Late answer to a cancelled call while busy with another; ignored");
            return;
        }
        sip_header(resp, "To", "t", 0, s_call.remote_hdr, sizeof(s_call.remote_hdr));
        contact_uri(resp, s_call.remote_target, sizeof(s_call.remote_target));
        if (live) {
            take_asserted(resp);
        }
        build_routes(resp, true, s_call.routes, sizeof(s_call.routes));
        send_ack_2xx();
        s_out.done_at = now_ms();
        sip_media_t media;
        if (!live) {
            ESP_LOGI(TAG, "Answered just after we hung up: ending it");
            send_bye();
        } else if (!parse_sdp(resp, &media)) {
            send_bye();
            end_call_status("no usable audio in the answer", 488);
        } else {
            s_call.media = media;
            ESP_LOGI(TAG, "Call to %s answered (%s%s)", s_call.ext, codec_rtpmap(media.pt), media.srtp ? ", SRTP" : "");
            set_call(CALL_ACTIVE, &s_call.media);
        }
        return;
    }

    send_ack_non2xx(resp);
    if ((status == 401 || status == 407) && live && !s_out.auth_tried && !s_out.cancel_pending) {
        char line[768];
        if (make_auth(resp, status, "INVITE", s_out.uri, line, sizeof(line))) {
            s_out.auth_tried = true;
            send_invite(line);
            return;
        }
    }
    s_out.active = false;
    if (live) {
        char why[64];
        snprintf(why, sizeof(why), "call to %s failed (%d)", s_call.ext, status);
        end_call_status(why, status);
    }
}

static void do_dial(const char *ext)
{
    if (s_call.state != CALL_IDLE) {
        return;
    }
    memset(&s_call, 0, sizeof(s_call));
    s_call.outgoing = true;
    strlcpy(s_call.ext, ext, sizeof(s_call.ext));
    strlcpy(s_call.name, ext, sizeof(s_call.name));
    // A finished call (answered or cancelled) lingers only to re-ACK stray retransmissions, so a new
    // call may replace it; one still waiting for its first reply to a pending CANCEL may not.
    if (s_state != SIP_REGISTERED || (s_out.active && !s_out.done_at)) {
        ESP_LOGW(TAG, "Can't call %s: %s", ext, s_state != SIP_REGISTERED ? "not registered" : "the last call is still closing");
        set_call_status(CALL_IDLE, NULL, 503);
        return;
    }

    memset(&s_out, 0, sizeof(s_out));
    s_out.active = true;
    s_out.started = now_ms();
    rand_hex(s_out.call_id, 16);
    strlcpy(s_call.call_id, s_out.call_id, sizeof(s_call.call_id));
    rand_hex(s_call.local_tag, 8);
    snprintf(s_out.uri, sizeof(s_out.uri), "sip:%s@%s", ext, s_cfg.server);
    snprintf(s_out.from_hdr, sizeof(s_out.from_hdr), "<sip:%s@%s>;tag=%s", s_cfg.user, s_cfg.server, s_call.local_tag);
    snprintf(s_out.to_hdr, sizeof(s_out.to_hdr), "<%s>", s_out.uri);
    strlcpy(s_call.local_hdr, s_out.from_hdr, sizeof(s_call.local_hdr));
    strlcpy(s_call.remote_hdr, s_out.to_hdr, sizeof(s_call.remote_hdr));
    s_call.peer = s_server;
    s_call.local_cseq = esp_random() & 0xFFFF;
    s_call.sdp_session = esp_random() & 0x7FFFFFFF;
    esp_fill_random(s_call.tx_key, sizeof(s_call.tx_key));     // a fresh SRTP key for every call

    ESP_LOGI(TAG, "Calling %s", ext);
    send_invite(NULL);
    set_call(CALL_CALLING, NULL);
}

static void do_answer(void)
{
    if (s_call.state != CALL_RINGING) {
        return;
    }
    respond_200_sdp();
    ESP_LOGI(TAG, "Answered call from %s", s_call.name);
    set_call(CALL_ACTIVE, &s_call.media);
}

// Verifies: DS-PHN-003 (sip-ua) [FR-CAL-015, FR-CAL-018] (CANCEL before answer, BYE after)
static void do_hangup(void)
{
    if (s_call.state == CALL_RINGING) {
        ist_respond(603, "Decline", NULL, NULL);
        end_call("declined");
    } else if (s_call.state == CALL_CALLING || s_call.state == CALL_RINGBACK) {
        cancel_out();
        end_call("cancelled here");
    } else if (s_call.state == CALL_ACTIVE) {
        send_bye();
        s_ist.awaiting_ack = false;
        end_call("hung up here");
    }
}

/* ---------- Notifications from the server ---------- */

/* Value of "Name: value" in a body of header-like lines (message-summary, x-chalkphone), trimmed. */
static bool body_field(const char *body, const char *name, char *out, size_t n)
{
    size_t nl = strlen(name);
    for (const char *l = body; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
        while (*l == ' ' || *l == '\t') {
            l++;
        }
        if (strncasecmp(l, name, nl) == 0 && l[nl] == ':') {
            const char *v = l + nl + 1;
            while (*v == ' ' || *v == '\t') {
                v++;
            }
            int len = (int)strcspn(v, "\r\n");
            while (len > 0 && (v[len - 1] == ' ' || v[len - 1] == '\t')) {
                len--;
            }
            snprintf(out, n, "%.*s", len, v);
            return true;
        }
    }
    return false;
}

/* A NOTIFY, answered statelessly like OPTIONS: only from our server and addressed to our number. message-summary
 * for the <number>-missed mailbox sets or clears the missed-call flag; x-chalkphone is accepted (nothing acts on
 * its keys yet); other events get 489. Idempotent, so a retransmission over UDP just gets another 200. */
// Verifies: DS-PHN-003 (sip-ua) [FR-CAL-026] (missed calls from the server, including those missed while offline)
static void on_notify(const char *req, const struct sockaddr_in *from)
{
    // Over TLS everything comes down the one registered connection (stray UDP is dropped before this); over
    // UDP the source must be the server.
    if (!s_cfg.tls && from->sin_addr.s_addr != s_server.sin_addr.s_addr) {
        ESP_LOGW(TAG, "NOTIFY from %s refused: not the server", inet_ntoa(from->sin_addr));
        respond(req, from, 403, "Forbidden", NULL, NULL);
        return;
    }
    char ruri[160] = "", to[300] = "", ru_user[64] = "", to_user[64] = "";
    sscanf(req, "%*s %159s", ruri);
    sip_header(req, "To", "t", 0, to, sizeof(to));
    uri_user(ruri, ru_user, sizeof(ru_user));
    uri_user(to, to_user, sizeof(to_user));
    if (strcmp(ru_user, s_cfg.user) != 0 && strcmp(to_user, s_cfg.user) != 0) {
        ESP_LOGW(TAG, "NOTIFY for %s refused: not our number", to_user[0] ? to_user : ru_user);
        respond(req, from, 403, "Forbidden", NULL, NULL);
        return;
    }
    const char *body = strstr(req, "\r\n\r\n");
    body = body ? body + 4 : "";
    if (strlen(body) > NOTIFY_BODY_MAX) {
        respond(req, from, 413, "Request Entity Too Large", NULL, NULL);
        return;
    }
    char event[64];
    if (!sip_header(req, "Event", "o", 0, event, sizeof(event))) {
        respond(req, from, 400, "Missing Event", NULL, NULL);
        return;
    }
    event[strcspn(event, " ;")] = '\0';
    if (strcasecmp(event, "message-summary") == 0) {
        char waiting[8] = "", account[128] = "", box[64] = "";
        body_field(body, "Messages-Waiting", waiting, sizeof(waiting));
        body_field(body, "Message-Account", account, sizeof(account));
        uri_user(account, box, sizeof(box));
        size_t ul = strlen(s_cfg.user);
        if (strncmp(box, s_cfg.user, ul) == 0 && strcmp(box + ul, "-missed") == 0) {
            bool yes = strcasecmp(waiting, "yes") == 0;
            ESP_LOGI(TAG, "Missed calls: %s", yes ? "yes" : "none");
            if (s_cfg.on_missed) {
                s_cfg.on_missed(yes);
            }
        } else {
            ESP_LOGI(TAG, "Message waiting (%s) for mailbox \"%s\": not ours to show, ignored", waiting, box);
        }
        respond(req, from, 200, "OK", NULL, NULL);
    } else if (strcasecmp(event, "x-chalkphone") == 0) {
        char v[8] = "";
        body_field(body, "v", v, sizeof(v));
        // Each one is a full snapshot. No key acts yet (quiet, set.*, firmware); a newer v is ignored, not refused.
        ESP_LOGI(TAG, "ChalkPhone notification (v %s)%s", v[0] ? v : "?", strcmp(v, "1") == 0 ? "" : ": unknown version, ignored");
        respond(req, from, 200, "OK", NULL, NULL);
    } else {
        respond(req, from, 489, "Bad Event", NULL, "Allow-Events: message-summary, x-chalkphone\r\n");
    }
}

/* ---------- Dispatch ---------- */

static void on_request(const char *req, const struct sockaddr_in *from)
{
    char method[16];
    if (!sip_method(req, method, sizeof(method))) {
        return;
    }
    if (strcmp(method, "ACK") == 0) {
        on_ack(req);    // ACKs get no response
    } else if (strcmp(method, "INVITE") == 0) {
        on_invite(req, from);
    } else if (strcmp(method, "CANCEL") == 0) {
        on_cancel(req, from);
    } else if (strcmp(method, "BYE") == 0) {
        on_bye(req, from);
    } else if (strcmp(method, "OPTIONS") == 0) {
        // Asterisk's qualify keepalive: without a 200 the contact shows as Unreachable.
        respond(req, from, 200, "OK", NULL, ALLOW "Accept: application/sdp\r\n");
    } else if (strcmp(method, "NOTIFY") == 0) {
        on_notify(req, from);
    } else {
        respond(req, from, 501, "Not Implemented", NULL, NULL);
    }
}

static void on_packet(char *buf, int len, const struct sockaddr_in *from)
{
    buf[len] = '\0';
    trace("recv", buf, len);
    int status = sip_status(buf);
    if (!status) {
        on_request(buf, from);
    } else if (ctx_matches(&s_reg, buf, "REGISTER")) {
        on_register_response(buf, status);
    } else if (out_matches(buf, "INVITE")) {
        on_invite_response(buf, status);
    } else if (ctx_matches(&s_cancel, buf, "CANCEL")) {
        if (status >= 200) {
            s_cancel.active = false;
        }
    } else if (ctx_matches(&s_bye, buf, "BYE")) {
        if (status >= 200) {
            s_bye.active = false;
            if (status >= 300) {
                ESP_LOGW(TAG, "BYE answered %d", status);
            }
        } else {
            s_bye.interval = T2_MS;
        }
    } else {
        ESP_LOGD(TAG, "Stray response %d ignored", status);
    }
}

/* ---------- TLS transport ---------- */

// Verifies: DS-PHN-003 (sip-ua) [FR-SEC-008] (SIP over TLS to the server)
static bool tls_connect(void)
{
    esp_tls_cfg_t cfg = {
        .timeout_ms = TLS_CONNECT_MS,
    };
    // The server: against the ChalkPhone root from setup, which also checks its name (an IP matches an IP SAN).
    // Without one, public CAs, or on a test build, nothing at all.
    const char *check = "server checked against the ChalkPhone root";
    if (s_cfg.ca) {
        cfg.cacert_buf = s_cfg.ca;
        cfg.cacert_bytes = s_cfg.ca_len;
    } else {
#if CONFIG_CHALKPHONE_SIP_TLS_INSECURE
        check = "server certificate NOT checked";       // esp-tls skips the check when given no CA
#else
        cfg.crt_bundle_attach = esp_crt_bundle_attach;
        check = "server checked against public CAs";
#endif
    }
    // Resumption: a reconnect offers the last session's ID; Asterisk keeps a session cache, so it can skip the
    // certificates and key exchange (no ticket: it issues none). Kept in RAM only, so a power cycle starts afresh.
    cfg.client_session = s_session;
    if (s_cfg.cert && s_cfg.key) {      // mutual TLS: the server asks for it
        cfg.clientcert_buf = s_cfg.cert;
        cfg.clientcert_bytes = s_cfg.cert_len;
        cfg.clientkey_buf = s_cfg.key;
        cfg.clientkey_bytes = s_cfg.key_len;
    }
    if (s_cfg.ca && time(NULL) < TIME_KNOWN) {
        ESP_LOGW(TAG, "TLS waits for the time from the network (certificates need the date)");
        return false;       // backoff retries
    }
    esp_tls_t *tls = esp_tls_init();
    if (!tls) {
        return false;
    }
    int64_t t0 = now_ms();
    heap_caps_monitor_local_minimum_free_size_start();      // the handshake's low point, for the log
    int ok = esp_tls_conn_new_sync(s_cfg.server, strlen(s_cfg.server), s_cfg.server_port, &cfg, tls);
    size_t low = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    heap_caps_monitor_local_minimum_free_size_stop();
    if (ok != 1 && s_session) {
        esp_tls_free_client_session(s_session);     // perhaps the server forgot it: offer none next time
        s_session = NULL;
    }
    esp_tls_client_session_t *fresh = ok == 1 ? esp_tls_get_client_session(tls) : NULL;
    bool resumed = fresh && s_session &&
        fresh->saved_session.MBEDTLS_PRIVATE(id_len) == s_session->saved_session.MBEDTLS_PRIVATE(id_len) &&
        memcmp(fresh->saved_session.MBEDTLS_PRIVATE(id), s_session->saved_session.MBEDTLS_PRIVATE(id),
               fresh->saved_session.MBEDTLS_PRIVATE(id_len)) == 0;
    if (fresh) {
        if (s_session) {
            esp_tls_free_client_session(s_session);
        }
        s_session = fresh;
    }
    ESP_LOGI(TAG, "TLS connect and handshake: %d ms (%s), internal RAM lowest during it %u bytes",
             (int)(now_ms() - t0), resumed ? "session resumed" : "full handshake", (unsigned)low);
    if (ok != 1) {
        esp_tls_error_handle_t e = NULL;
        int code = 0, flags = 0;
        esp_tls_get_error_handle(tls, &e);
        esp_tls_get_and_clear_last_error(e, &code, &flags);
        ESP_LOGW(TAG, "TLS to %s:%d failed (mbedTLS -0x%04X, certificate check flags 0x%X)", s_cfg.server,
                 s_cfg.server_port, -code, flags);
        esp_tls_conn_destroy(tls);
        return false;
    }
    int fd = -1;
    esp_tls_get_conn_sockfd(tls, &fd);
    struct sockaddr_in me;
    socklen_t mlen = sizeof(me);
    getsockname(fd, (struct sockaddr *)&me, &mlen);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);     // reads return WANT_READ instead of blocking
    s_tls = tls;
    s_tls_fd = fd;
    s_tls_port = ntohs(me.sin_port);
    s_rx_len = 0;
    s_tls_tx_at = now_ms();
    mbedtls_ssl_context *ssl = esp_tls_get_ssl_context(tls);
    ESP_LOGI(TAG, "TLS up to %s:%d (%s, %s), local port %d, %s%s", s_cfg.server, s_cfg.server_port,
             mbedtls_ssl_get_version(ssl), mbedtls_ssl_get_ciphersuite(ssl), s_tls_port, check,
             cfg.clientcert_buf ? ", our certificate presented" : "");
    return true;
}

/* Close the connection. With the network up, registration starts over (with backoff) on a new one. */
static void tls_drop(const char *why)
{
    if (!s_tls) {
        return;
    }
    ESP_LOGW(TAG, "TLS connection closed: %s", why);
    esp_tls_conn_destroy(s_tls);
    s_tls = NULL;
    s_tls_fd = -1;
    s_rx_len = 0;
    // Every message about the call went down that connection, and a new one has a new address the server
    // can't tie to the dialog: end the call here rather than leave a call that can't be hung up (review, PR #5).
    end_call("the connection to the server was lost");
    if (s_net_up) {
        s_reg.active = false;
        set_state(SIP_REGISTERING);
        backoff_retry();
    }
}

/* Whole messages out of the byte stream: headers to the blank line, then Content-Length bytes of body. */
static void tls_deliver(void)
{
    static char msg[SIP_BUF + 1];
    while (s_tls && s_rx_len > 0) {
        int skip = 0;
        while (skip < s_rx_len && (s_rx[skip] == '\r' || s_rx[skip] == '\n')) {
            skip++;     // keepalive CRLFs between messages (RFC 5626)
        }
        if (skip) {
            memmove(s_rx, s_rx + skip, s_rx_len - skip);
            s_rx_len -= skip;
            continue;
        }
        s_rx[s_rx_len] = '\0';
        char *end = strstr(s_rx, "\r\n\r\n");
        if (!end) {
            if (s_rx_len > SIP_BUF) {
                tls_drop("message headers too long");
            }
            return;
        }
        int hdr = end + 4 - s_rx;
        char save = s_rx[hdr], cl[16];
        s_rx[hdr] = '\0';      // look for Content-Length in this message's headers only
        int body = sip_header(s_rx, "Content-Length", "l", 0, cl, sizeof(cl)) ? atoi(cl) : 0;
        s_rx[hdr] = save;
        if (body < 0 || hdr + body > SIP_BUF) {
            tls_drop("message too long");
            return;
        }
        if (s_rx_len < hdr + body) {
            return;     // the rest is still on its way
        }
        int len = hdr + body;
        memcpy(msg, s_rx, len);
        memmove(s_rx, s_rx + len, s_rx_len - len);
        s_rx_len -= len;
        on_packet(msg, len, &s_server);
    }
}

static void tls_receive(void)
{
    while (s_tls) {
        int n = esp_tls_conn_read(s_tls, s_rx + s_rx_len, sizeof(s_rx) - 1 - s_rx_len);
        if (n > 0) {
            s_rx_len += n;
            tls_deliver();
        } else if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE) {
            return;
        } else {
            tls_drop(n == 0 ? "closed by the server" : "read failed");
            return;
        }
    }
}

/* ---------- Task ---------- */

static bool resolve_server(void)
{
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_DGRAM };
    struct addrinfo *res = NULL;
    char port[8];
    snprintf(port, sizeof(port), "%d", s_cfg.server_port);
    if (getaddrinfo(s_cfg.server, port, &hints, &res) != 0 || !res) {
        ESP_LOGW(TAG, "Can't resolve %s", s_cfg.server);
        return false;
    }
    memcpy(&s_server, res->ai_addr, sizeof(s_server));
    freeaddrinfo(res);
    return true;
}

static void handle_event(const sip_ev_t *ev)
{
    switch (ev->type) {
    case EV_NET_UP:
        s_net_up = false;
        tls_drop("network changed");    // quietly: s_net_up is false
        s_net_up = true;
        strlcpy(s_local_ip, ev->arg, sizeof(s_local_ip));
        s_backoff_ms = 0;
        s_reg.active = false;
        if (resolve_server()) {
            set_state(SIP_REGISTERING);
            schedule_register(0);
        } else {
            backoff_retry();
        }
        break;
    case EV_NET_DOWN:
        s_net_up = false;
        tls_drop("network lost");
        s_reg.active = s_bye.active = s_inv.active = s_cancel.active = false;
        s_ist.active = s_ist.awaiting_ack = false;
        s_out.active = false;
        s_register_at = -1;
        end_call("network lost");
        set_state(SIP_OFFLINE);
        break;
    case EV_ANSWER:
        do_answer();
        break;
    case EV_HANGUP:
        do_hangup();
        break;
    case EV_TEST_DROP:
        tls_drop("closed on purpose (bench DROP)");
        break;
    case EV_DIAL:
        do_dial(ev->arg);
        break;
    }
}

static void run_timers(void)
{
    int64_t now = now_ms();

    // Verifies: DS-PHN-003 (sip-ua) [FR-SEC-008] (TLS kept open through the home router's NAT)
    // Asterisk (PJSIP) doesn't answer the ping with a CRLF, so it only keeps the mapping: a dead connection
    // shows as a failed write, or as an unanswered REGISTER refresh (Timer F).
    if (s_tls && now - s_tls_tx_at >= KEEPALIVE_MS) {
        tls_send("\r\n\r\n", 4);
    }

    if (ctx_tick(&s_reg, now)) {
        ESP_LOGW(TAG, "No answer from %s:%d", s_cfg.server, s_cfg.server_port);
        if (s_tls) {
            tls_drop("no answer to REGISTER");      // a half-dead connection: start over on a new one
        } else {
            set_state(SIP_REGISTERING);
            backoff_retry();
        }
    }
    if (ctx_tick(&s_bye, now)) {
        ESP_LOGW(TAG, "BYE got no answer");
    }
    if (ctx_tick(&s_cancel, now)) {
        ESP_LOGW(TAG, "CANCEL got no answer");
    }
    if (ctx_tick(&s_inv, now)) {
        s_out.active = false;
        if (s_call.outgoing && s_call.state != CALL_IDLE) {
            end_call_status("no answer from the server", 408);
        }
    }
    if (s_call.outgoing && (s_call.state == CALL_CALLING || s_call.state == CALL_RINGBACK) &&
        now - s_out.started >= OUT_RING_TIMEOUT_MS) {
        cancel_out();
        end_call_status("nobody answered", 480);
    }
    if (s_out.active && s_out.done_at && now - s_out.done_at >= TIMER_F_MS) {
        s_out.active = false;       // stop listening for stragglers from a finished call
    }

    if (s_ist.awaiting_ack && now >= s_ist.next_tx) {
        if (now - s_ist.started >= TIMER_F_MS) {
            s_ist.awaiting_ack = false;
            if (s_ist.is_2xx && s_call.state == CALL_ACTIVE && strcmp(s_ist.call_id, s_call.call_id) == 0) {
                send_bye();     // the caller never confirmed our answer
                end_call("no ACK for our answer");
            }
        } else {
            send_raw(s_ist.resp, s_ist.resp_len, &s_ist.peer);
            s_ist.interval = s_ist.interval * 2 > T2_MS ? T2_MS : s_ist.interval * 2;
            s_ist.next_tx = now + s_ist.interval;
        }
    }

    if (s_call.state == CALL_RINGING && now - s_call.ring_started >= RING_TIMEOUT_MS) {
        ist_respond(480, "Temporarily Unavailable", NULL, NULL);
        end_call("nobody answered");
    }

    if (s_net_up && !s_reg.active && s_register_at >= 0 && now >= s_register_at) {
        s_register_at = -1;
        if (s_state != SIP_REGISTERED) {
            set_state(SIP_REGISTERING);
        }
        if (s_cfg.tls && !s_tls && !tls_connect()) {
            backoff_retry();
            return;
        }
        send_register(NULL);
    }
}

static int next_wait_ms(void)
{
    int64_t now = now_ms(), wake = now + LOOP_MAX_WAIT_MS;
    const int64_t due[] = {
        s_reg.active ? s_reg.next_tx : INT64_MAX,
        s_bye.active ? s_bye.next_tx : INT64_MAX,
        s_inv.active ? s_inv.next_tx : INT64_MAX,
        s_cancel.active ? s_cancel.next_tx : INT64_MAX,
        s_ist.awaiting_ack ? s_ist.next_tx : INT64_MAX,
        s_net_up && s_register_at >= 0 ? s_register_at : INT64_MAX,
        s_tls ? s_tls_tx_at + KEEPALIVE_MS : INT64_MAX,
    };
    for (int i = 0; i < (int)(sizeof(due) / sizeof(due[0])); i++) {
        if (due[i] < wake) {
            wake = due[i];
        }
    }
    return wake > now ? (int)(wake - now) : 0;
}

static void sip_task(void *arg)
{
    static char buf[SIP_BUF + 1];

    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in local = {
        .sin_family = AF_INET,
        .sin_port = htons(s_cfg.local_port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (s_sock < 0 || bind(s_sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
        ESP_LOGE(TAG, "Can't bind UDP %d", s_cfg.local_port);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "SIP UA: server %s:%d over %s, user %s", s_cfg.server, s_cfg.server_port, tp(), s_cfg.user);

    while (true) {
        sip_ev_t ev;
        while (xQueueReceive(s_evq, &ev, 0)) {
            handle_event(&ev);
        }
        run_timers();

        int wait = next_wait_ms();
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(s_sock, &rd);
        int maxfd = s_sock;
        if (s_tls_fd >= 0) {
            FD_SET(s_tls_fd, &rd);
            maxfd = s_tls_fd > maxfd ? s_tls_fd : maxfd;
        }
        struct timeval tv = { .tv_sec = wait / 1000, .tv_usec = (wait % 1000) * 1000 };
        if (select(maxfd + 1, &rd, NULL, NULL, &tv) > 0) {
            if (FD_ISSET(s_sock, &rd)) {
                struct sockaddr_in from;
                socklen_t flen = sizeof(from);
                int len = recvfrom(s_sock, buf, SIP_BUF, 0, (struct sockaddr *)&from, &flen);
                if (len > 0 && !s_cfg.tls) {
                    on_packet(buf, len, &from);     // over TLS, stray UDP is ignored
                }
            }
            if (s_tls_fd >= 0 && FD_ISSET(s_tls_fd, &rd)) {
                tls_receive();
            }
        }
    }
}

void sip_start(const sip_config_t *cfg)
{
    s_cfg = *cfg;
    s_evq = xQueueCreate(8, sizeof(sip_ev_t));
    rand_hex(s_call_id, 16);        // one Call-ID per boot for all REGISTERs (RFC 3261 10.2)
    rand_hex(s_from_tag, 8);
    xTaskCreatePinnedToCore(sip_task, "sip", 12288, NULL, 5, NULL, 0);
}

static void post(ev_type_t type, const char *arg)
{
    sip_ev_t ev = { .type = type };
    if (arg) {
        strlcpy(ev.arg, arg, sizeof(ev.arg));
    }
    xQueueSend(s_evq, &ev, portMAX_DELAY);
}

void sip_network_up(const char *local_ip)
{
    post(EV_NET_UP, local_ip);
}

void sip_network_down(void)
{
    post(EV_NET_DOWN, NULL);
}

void sip_answer(void)
{
    post(EV_ANSWER, NULL);
}

void sip_hangup(void)
{
    post(EV_HANGUP, NULL);
}

void sip_test_drop(void)
{
    post(EV_TEST_DROP, NULL);
}

void sip_dial(const char *ext)
{
    post(EV_DIAL, ext);
}
