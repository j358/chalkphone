/*
 * Minimal SIP message parsing over a NUL-terminated buffer.
 * Header names match case-insensitively, including the compact form (e.g. "Via" / "v").
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Status code of a response, or 0 if the message is a request. */
int sip_status(const char *msg);

/* Request method ("INVITE", "OPTIONS", ...). False for responses. */
bool sip_method(const char *msg, char *out, size_t n);

/* Value of the index-th occurrence of a header, trimmed. compact may be NULL. */
bool sip_header(const char *msg, const char *name, const char *compact, int index, char *out, size_t n);

/* Append every occurrence of a header to out as "Name: value\r\n". Returns bytes written. */
int sip_copy_headers(const char *msg, const char *name, const char *compact, char *out, size_t n);

/* Parameter from a header value: ";tag=x", "expires=60", or quoted 'nonce="abc"'. */
bool sip_param(const char *value, const char *param, char *out, size_t n);

/* Number from a "CSeq: 12 REGISTER" value, and its method. */
bool sip_cseq(const char *msg, unsigned long *num, char *method, size_t n);
