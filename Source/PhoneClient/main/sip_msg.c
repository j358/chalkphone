#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "sip_msg.h"

static void copy_trimmed(const char *s, const char *e, char *out, size_t n)
{
    while (s < e && isspace((unsigned char)*s)) {
        s++;
    }
    while (e > s && isspace((unsigned char)e[-1])) {
        e--;
    }
    size_t len = (size_t)(e - s);
    if (len >= n) {
        len = n - 1;
    }
    memcpy(out, s, len);
    out[len] = '\0';
}

int sip_status(const char *msg)
{
    return strncmp(msg, "SIP/2.0 ", 8) == 0 ? atoi(msg + 8) : 0;
}

bool sip_method(const char *msg, char *out, size_t n)
{
    if (sip_status(msg)) {
        return false;
    }
    const char *sp = strchr(msg, ' ');
    if (!sp) {
        return false;
    }
    copy_trimmed(msg, sp, out, n);
    return true;
}

/*
 * Walk header lines. For each one whose name matches, set *value / *line_end and return the line start.
 * `from` is where to continue (NULL = first header line).
 */
static const char *next_header(const char *msg, const char *from, const char *name, const char *compact,
                               const char **value, const char **line_end)
{
    const char *end = strstr(msg, "\r\n\r\n");
    if (!end) {
        end = msg + strlen(msg);
    }
    const char *line = from ? from : strstr(msg, "\r\n");
    if (!line) {
        return NULL;
    }
    if (!from) {
        line += 2;      // skip the start line
    }
    while (line < end) {
        const char *le = strstr(line, "\r\n");
        if (!le || le > end) {
            le = end;
        }
        const char *colon = memchr(line, ':', (size_t)(le - line));
        if (colon) {
            const char *ne = colon;
            while (ne > line && isspace((unsigned char)ne[-1])) {
                ne--;
            }
            size_t nlen = (size_t)(ne - line);
            if ((strlen(name) == nlen && strncasecmp(line, name, nlen) == 0) ||
                (compact && strlen(compact) == nlen && strncasecmp(line, compact, nlen) == 0)) {
                *value = colon + 1;
                *line_end = le;
                return line;
            }
        }
        line = le + 2;
    }
    return NULL;
}

bool sip_header(const char *msg, const char *name, const char *compact, int index, char *out, size_t n)
{
    const char *value, *le, *from = NULL;
    for (int i = 0;; i++) {
        if (!next_header(msg, from, name, compact, &value, &le)) {
            return false;
        }
        if (i == index) {
            copy_trimmed(value, le, out, n);
            return true;
        }
        from = le + 2;
    }
}

int sip_copy_headers(const char *msg, const char *name, const char *compact, char *out, size_t n)
{
    int written = 0;
    const char *value, *le, *from = NULL;
    while (next_header(msg, from, name, compact, &value, &le)) {
        char v[512];
        copy_trimmed(value, le, v, sizeof(v));
        int w = snprintf(out + written, n - (size_t)written, "%s: %s\r\n", name, v);
        if (w < 0 || (size_t)(written + w) >= n) {
            break;
        }
        written += w;
        from = le + 2;
    }
    return written;
}

bool sip_param(const char *value, const char *param, char *out, size_t n)
{
    size_t plen = strlen(param);
    for (const char *p = value; (p = strcasestr(p, param)) != NULL; p += plen) {
        // Must be a whole parameter name: preceded by a separator, followed by '='.
        bool start_ok = (p == value) || strchr(" \t,;", p[-1]);
        const char *q = p + plen;
        while (*q == ' ') {
            q++;
        }
        if (!start_ok || *q != '=') {
            continue;
        }
        q++;
        while (*q == ' ') {
            q++;
        }
        const char *e;
        if (*q == '"') {
            q++;
            e = strchr(q, '"');
            if (!e) {
                return false;
            }
        } else {
            e = q + strcspn(q, ",; \t>");
        }
        copy_trimmed(q, e, out, n);
        return true;
    }
    return false;
}

bool sip_cseq(const char *msg, unsigned long *num, char *method, size_t n)
{
    char v[64];
    if (!sip_header(msg, "CSeq", NULL, 0, v, sizeof(v))) {
        return false;
    }
    char *end;
    *num = strtoul(v, &end, 10);
    copy_trimmed(end, v + strlen(v), method, n);
    return end != v;
}
