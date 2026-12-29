/*
 * ChalkPhone SIP user agent (UDP).
 *
 * Transport: UDP, or TLS over one connection to the server that stays open (the server sends its
 * requests back down it; Via and Contact say transport=tls). Over TLS nothing is retransmitted.
 *
 * Registration: digest auth, refresh at ~80% of the granted lifetime, retries with backoff,
 * answers OPTIONS keepalives (Asterisk qualify) and NOTIFYs from the server (missed calls).
 *
 * Calls, one at a time:
 *   incoming: an INVITE with a G.722 or G.711 offer rings (180); sip_answer() sends 200 OK with
 *     our SDP. A second caller gets 486 Busy Here, an offer without G.722/PCMU/PCMA gets 488.
 *   outgoing: sip_dial() sends an INVITE offering G.722, PCMU, PCMA, answers the server's digest
 *     challenge, and ACKs the answer. Hanging up before the answer sends CANCEL.
 *   Either side can hang up an active call (BYE).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    SIP_OFFLINE,        // no network
    SIP_REGISTERING,    // REGISTER in flight or waiting to retry
    SIP_REGISTERED,
    SIP_FAILED,         // server refused (bad password, forbidden); retrying slowly
} sip_state_t;

typedef enum {
    CALL_IDLE,
    CALL_RINGING,       // incoming call waiting for sip_answer()
    CALL_CALLING,       // outgoing INVITE sent, the far end isn't ringing yet
    CALL_RINGBACK,      // outgoing, the far end is ringing
    CALL_ACTIVE,
} call_state_t;

typedef struct {
    char ip[16];        // remote RTP address and port, from the caller's SDP
    int port;
    int pt;             // RTP payload type: 9 G.722, 0 PCMU, 8 PCMA
    bool srtp;          // SDES SRTP (RTP/SAVP, AES_CM_128_HMAC_SHA1_80)
    int crypto_tag;     // the a=crypto tag we answer with
    uint8_t rx_key[30]; // the far end's master key and salt: what we receive
    uint8_t tx_key[30]; // ours, per call: what we send
} sip_media_t;

typedef struct {
    call_state_t state;
    const sip_media_t *media;   // CALL_ACTIVE (again after a re-INVITE); CALL_RINGBACK with early media
    const char *name;           // the other party: display name, or the user part of its URI
    const char *ext;            // the other party's user part (e.g. "201"): what to dial to call back
    int status;                 // CALL_IDLE after a failed outgoing call: its SIP status (486 busy...); else 0
    const char *asserted;       // outgoing: the user part of P-Asserted-Identity on the 18x/200 (the 200's wins), or ""
    bool missed;                // CALL_IDLE: an incoming call was cancelled while ringing (not answered elsewhere)
} sip_call_info_t;

typedef void (*sip_state_cb_t)(sip_state_t state);
typedef void (*sip_call_cb_t)(const sip_call_info_t *info);
typedef void (*sip_missed_cb_t)(bool waiting);   // the server's <number>-missed message-waiting state

typedef struct {
    const char *server;     // IP or hostname
    int server_port;
    int local_port;
    int rtp_port;           // local RTP port offered in our SDP
    const char *user;
    const char *password;
    int expires;            // requested registration lifetime, seconds
    bool tls;               // SIP over TLS (one connection to the server) instead of UDP
    /* TLS, all DER (NULL/0 when not set). With ca, the server's certificate must chain to it and name server;
     * with cert and key, the phone presents its own (mutual TLS). */
    const uint8_t *ca, *cert, *key;
    size_t ca_len, cert_len, key_len;
    bool srtp;              // require SRTP: offer only RTP/SAVP, refuse offers and answers without it
    sip_state_cb_t on_state; // callbacks run on the SIP task
    sip_call_cb_t on_call;
    sip_missed_cb_t on_missed;  // NULL: missed-call notifications are answered but not passed on
} sip_config_t;

void sip_start(const sip_config_t *cfg);

/* Network status from the Wi-Fi layer (any task). local_ip is copied. */
void sip_network_up(const char *local_ip);
void sip_network_down(void);

/* From any task. Answer a ringing call; hang up (decline, cancel) the current one; call an extension. */
void sip_answer(void);
void sip_hangup(void);
void sip_dial(const char *ext);
void sip_test_drop(void);        // bench: close the TLS connection, as if it had failed

const char *sip_state_name(sip_state_t s);
