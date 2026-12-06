#include "icy.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdio.h>

void icy_reset(icy_t *s)
{
    void (*a)(icy_t *, const uint8_t *, int) = s->on_audio;
    void (*t)(icy_t *, const char *) = s->on_title;
    void *u = s->user;
    uint8_t raw = s->raw;
    memset(s, 0, sizeof *s);
    s->on_audio = a; s->on_title = t; s->user = u; s->raw = raw;
    s->phase = ICY_HEADERS; s->first_line = 1; s->content_length = -1;
}

int icy_body_done(const icy_t *s)
{
    if (s->phase != ICY_BODY) return 0;
    if (s->chunked) return s->chunk_state == 3;
    return s->content_length >= 0 && s->body_bytes >= (uint32_t)s->content_length;
}

static int ci_prefix(const char *s, const char *pfx)
{
    while (*pfx) { if (tolower((unsigned char)*s++) != tolower((unsigned char)*pfx++)) return 0; }
    return 1;
}
static const char *ci_find(const char *h, const char *n)
{
    for (; *h; h++) if (ci_prefix(h, n)) return h;
    return 0;
}
static const char *skip_ws(const char *p) { while (*p == ' ' || *p == '\t') p++; return p; }

int icy_parse_url(const char *url, int *ssl, char *host, int hostsz, int *port, char *path, int pathsz)
{
    url = skip_ws(url);
    if (ci_prefix(url, "http://"))       { *ssl = 0; url += 7; }
    else if (ci_prefix(url, "https://")) { *ssl = 1; url += 8; }
    else return -1;
    *port = *ssl ? 443 : 80;
    int i = 0;
    while (*url && *url != '/' && *url != ':' && *url != '?') { if (i < hostsz - 1) host[i++] = *url; url++; }
    host[i] = 0;
    if (!i) return -1;
    if (*url == ':') { *port = atoi(url + 1); while (*url && *url != '/' && *url != '?') url++; }
    i = 0;
    if (*url != '/') path[i++] = '/';
    while (*url && *url != '\r' && *url != '\n' && *url != ' ') { if (i < pathsz - 1) path[i++] = *url; url++; }
    path[i] = 0;
    return 0;
}

static void header_line(icy_t *s, const char *l)
{
    if (s->first_line) {
        s->first_line = 0;
        const char *sp = strchr(l, ' ');
        s->status = sp ? atoi(sp + 1) : 0;
        return;
    }
    if (ci_prefix(l, "icy-metaint:"))       s->metaint = atoi(l + 12);
    else if (ci_prefix(l, "icy-br:"))        s->bitrate = atoi(l + 7);
    else if (ci_prefix(l, "icy-name:"))      snprintf(s->name, sizeof s->name, "%s", skip_ws(l + 9));
    else if (ci_prefix(l, "location:"))      snprintf(s->location, sizeof s->location, "%s", skip_ws(l + 9));
    else if (ci_prefix(l, "content-type:"))  snprintf(s->ctype, sizeof s->ctype, "%s", skip_ws(l + 13));
    else if (ci_prefix(l, "content-length:")) s->content_length = atoi(skip_ws(l + 15));
    else if (ci_prefix(l, "transfer-encoding:") && ci_find(l, "chunked")) s->chunked = 1;
}

static void headers_done(icy_t *s)
{
    if (s->status >= 300 && s->status < 400 && s->location[0]) { s->phase = ICY_REDIRECT; return; }
    if (s->status != 200) { snprintf(s->error, sizeof s->error, "HTTP error %d", s->status); s->phase = ICY_FAILED; return; }
    if (s->raw) { s->phase = ICY_BODY; s->metaint = 0; return; }
    if (ci_find(s->ctype, "mpegurl") || ci_find(s->ctype, "scpls") || ci_find(s->ctype, "pls+xml")) {
        s->phase = ICY_PLAYLIST; s->llen = 0; s->location[0] = 0; return;
    }
    if (ci_find(s->ctype, "ogg") || ci_find(s->ctype, "opus") || ci_find(s->ctype, "flac") || ci_find(s->ctype, "mp4")) {
        snprintf(s->error, sizeof s->error, "Unsupported stream (%.20s)", s->ctype); s->phase = ICY_FAILED; return;
    }
    s->codec = ci_find(s->ctype, "aac") ? ICY_CODEC_AAC : ICY_CODEC_MP3;   /* audio/aac, audio/aacp, audio/x-aac */
    s->phase = ICY_BODY;
    s->audio_left = s->metaint;
}

static void playlist_line(icy_t *s, const char *l)
{
    if (ci_prefix(l, "#EXT-X-")) { s->phase = ICY_HLS; return; }      /* HLS playlist: handled by hls.c */
    const char *u = ci_find(l, "http");
    if (!u || l[0] == '#') return;                 /* "#EXTINF..." or noise */
    if (u != l && !ci_prefix(l, "file")) return;   /* .pls: File1=http://... */
    snprintf(s->location, sizeof s->location, "%s", u);
    s->phase = ICY_REDIRECT;
}

static void meta_done(icy_t *s)
{
    s->meta[s->meta_len < (int)sizeof(s->meta) ? s->meta_len : (int)sizeof(s->meta) - 1] = 0;
    char *t = strstr(s->meta, "StreamTitle='");
    if (!t) return;
    t += 13;
    char *e = strstr(t, "';");
    if (!e) { e = strrchr(t, '\''); if (!e) return; }
    *e = 0;
    if (s->on_title) s->on_title(s, t);
}

/* body bytes after any chunked framing: ICY metadata handling and delivery */
static void body(icy_t *s, const uint8_t *d, int n)
{
    s->body_bytes += (uint32_t)n;
    while (n > 0) {
        if (s->meta_left > 0) {                         /* inside a metadata block */
            int k = n < s->meta_left ? n : s->meta_left;
            for (int i = 0; i < k; i++) if (s->meta_len < (int)sizeof(s->meta) - 1) s->meta[s->meta_len++] = (char)d[i];
            s->meta_left -= k; d += k; n -= k;
            if (s->meta_left == 0) { meta_done(s); s->audio_left = s->metaint; }
        } else if (s->metaint > 0 && s->audio_left == 0) { /* metadata length byte */
            s->meta_left = *d++ * 16; n--; s->meta_len = 0;
            if (s->meta_left == 0) s->audio_left = s->metaint;
        } else {
            int k = n;
            if (s->metaint > 0 && k > s->audio_left) k = s->audio_left;
            if (s->on_audio) s->on_audio(s, d, k);
            if (s->metaint > 0) s->audio_left -= k;
            d += k; n -= k;
        }
    }
}

void icy_feed(icy_t *s, const uint8_t *d, int n)
{
    while (n > 0) {
        switch (s->phase) {
        case ICY_HEADERS:
        case ICY_PLAYLIST: {
            char c = (char)*d++; n--;
            if (c == '\r') break;
            if (c != '\n') { if (s->llen < (int)sizeof(s->line) - 1) s->line[s->llen++] = c; break; }
            s->line[s->llen] = 0;
            if (s->phase == ICY_PLAYLIST) playlist_line(s, s->line);
            else if (s->llen == 0) headers_done(s);
            else header_line(s, s->line);
            s->llen = 0;
            break;
        }
        case ICY_BODY:
            if (!s->chunked) { body(s, d, n); return; }
            /* chunked transfer: <hex size>\r\n<data>\r\n ... 0\r\n\r\n */
            if (s->chunk_state == 0) {                       /* size line */
                char c = (char)*d++; n--;
                if (c == '\n') { s->chunk_state = s->chunk_left ? 1 : 3; break; }
                int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
                if (v >= 0 && s->chunk_left < 0x08000000u && !(s->line[0])) s->chunk_left = s->chunk_left * 16 + (uint32_t)v;
                else if (c == ';') s->line[0] = 1;            /* chunk extension: ignore the rest of the line */
            } else if (s->chunk_state == 1) {                /* data */
                int k = (uint32_t)n < s->chunk_left ? n : (int)s->chunk_left;
                body(s, d, k);
                d += k; n -= k; s->chunk_left -= (uint32_t)k;
                if (!s->chunk_left) s->chunk_state = 2;
            } else if (s->chunk_state == 2) {                /* CRLF after the data */
                char c = (char)*d++; n--;
                if (c == '\n') { s->chunk_state = 0; s->chunk_left = 0; s->line[0] = 0; }
            } else {
                return;                                      /* last chunk seen: ignore trailers */
            }
            break;
        default:
            return;                                          /* redirect / failed: ignore the rest */
        }
    }
}
