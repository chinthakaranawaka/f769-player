#include "ts_demux.h"
#include <string.h>
#include <stdio.h>

void ts_init(ts_demux_t *t)
{
    t->pmt_pid = -1; t->audio_pid = -1; t->meta_pid = -1; t->codec = TS_CODEC_NONE;
    t->error[0] = 0; t->packets = t->resyncs = 0;
    ts_segment_start(t);
}

void ts_segment_start(ts_demux_t *t)
{
    t->mode = 0; t->pkt_len = 0; t->head_len = 0; t->skip = 0; t->meta_len = 0; t->meta_on = 0;
}

/* ---------------------------------------------------------------- ID3 timed metadata */
static uint32_t syncsafe(const uint8_t *p) { return ((uint32_t)(p[0] & 0x7f) << 21) | ((p[1] & 0x7f) << 14) | ((p[2] & 0x7f) << 7) | (p[3] & 0x7f); }

static void id3_frame_text(const uint8_t *s, int n, char *out, int outsz)
{
    int o = 0;
    if (n < 2) { out[0] = 0; return; }
    int enc = s[0]; s++; n--;
    if (enc == 1 || enc == 2) {                           /* UTF-16: keep the basic Latin part */
        int be = enc == 2, i = 0;
        if (n >= 2 && s[0] == 0xFF && s[1] == 0xFE) { be = 0; i = 2; }
        else if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF) { be = 1; i = 2; }
        for (; i + 1 < n && o < outsz - 1; i += 2) {
            unsigned c = be ? (s[i] << 8) | s[i + 1] : (s[i + 1] << 8) | s[i];
            if (!c) break;
            out[o++] = c < 0x80 ? (char)c : '?';
        }
    } else {
        for (int i = 0; i < n && s[i] && o < outsz - 1; i++) out[o++] = (char)s[i];   /* Latin-1 / UTF-8 (cleaned later) */
    }
    out[o] = 0;
}

static void parse_id3(ts_demux_t *t, const uint8_t *p, int n)
{
    char title[96] = "", artist[96] = "", both[200];
    while (n >= 10) {
        if (memcmp(p, "ID3", 3)) { p++; n--; continue; }
        int ver = p[3];
        uint32_t size = syncsafe(p + 6), pos = 10;
        if (size + 10 > (uint32_t)n) size = (uint32_t)n - 10;
        while (pos + 10 <= size + 10) {
            const uint8_t *f = p + pos;
            uint32_t fs = ver == 4 ? syncsafe(f + 4) : ((uint32_t)f[4] << 24) | (f[5] << 16) | (f[6] << 8) | f[7];
            if (!f[0] || fs == 0 || pos + 10 + fs > size + 10) break;
            if (!memcmp(f, "TIT2", 4)) id3_frame_text(f + 10, (int)fs, title, sizeof title);
            else if (!memcmp(f, "TPE1", 4)) id3_frame_text(f + 10, (int)fs, artist, sizeof artist);
            pos += 10 + fs;
        }
        break;
    }
    if (!title[0] || !t->on_title) return;
    if (artist[0]) { snprintf(both, sizeof both, "%s - %s", artist, title); t->on_title(t, both); }
    else t->on_title(t, title);
}

/* ---------------------------------------------------------------- MPEG-TS */
static void ts_packet(ts_demux_t *t, const uint8_t *p)
{
    int pid = ((p[1] & 0x1F) << 8) | p[2], pusi = p[1] & 0x40, afc = (p[3] >> 4) & 3, off = 4;
    t->packets++;
    if (p[1] & 0x80) return;                              /* transport error */
    if (afc & 2) off += 1 + p[4];
    if (!(afc & 1) || off >= 188) return;                 /* no payload */
    const uint8_t *d = p + off;
    int n = 188 - off;

    if (pid == 0 && pusi) {                               /* PAT */
        int ptr = d[0];
        if (1 + ptr + 8 > n) return;
        const uint8_t *s = d + 1 + ptr;
        if (s[0] != 0x00) return;
        int slen = ((s[1] & 0x0F) << 8) | s[2], end = 3 + slen - 4;
        for (int i = 8; i + 4 <= end && 1 + ptr + i + 4 <= n; i += 4) {
            int prog = (s[i] << 8) | s[i + 1], ppid = ((s[i + 2] & 0x1F) << 8) | s[i + 3];
            if (prog != 0) { t->pmt_pid = ppid; break; }
        }
        return;
    }
    if (pid == t->pmt_pid && pusi) {                      /* PMT */
        int ptr = d[0];
        if (1 + ptr + 12 > n) return;
        const uint8_t *s = d + 1 + ptr;
        if (s[0] != 0x02) return;
        int slen = ((s[1] & 0x0F) << 8) | s[2], end = 3 + slen - 4;
        int pil = ((s[10] & 0x0F) << 8) | s[11];
        int audio = -1, codec = TS_CODEC_NONE, meta = -1, latm = 0;
        for (int i = 12 + pil; i + 5 <= end && 1 + ptr + i + 5 <= n; ) {
            int st = s[i], epid = ((s[i + 1] & 0x1F) << 8) | s[i + 2], esl = ((s[i + 3] & 0x0F) << 8) | s[i + 4];
            if (audio < 0 && st == 0x0F) { audio = epid; codec = TS_CODEC_AAC; }
            else if (audio < 0 && (st == 0x03 || st == 0x04)) { audio = epid; codec = TS_CODEC_MP3; }
            else if (st == 0x11) latm = 1;
            else if (st == 0x15 && meta < 0) meta = epid;
            i += 5 + esl;
        }
        if (audio >= 0) { t->audio_pid = audio; t->codec = codec; t->error[0] = 0; }
        else if (latm) snprintf(t->error, sizeof t->error, "AAC LATM in TS is not supported");
        else snprintf(t->error, sizeof t->error, "No audio track in the stream");
        t->meta_pid = meta;
        return;
    }
    if (pid == t->audio_pid) {
        if (pusi) {                                       /* PES header: 00 00 01 id len(2) flags(2) hlen */
            if (n < 9 || d[0] || d[1] || d[2] != 1) return;
            int h = 9 + d[8];
            if (h >= n) return;
            d += h; n -= h;
        }
        if (t->on_audio) t->on_audio(t, d, n, t->codec);
        return;
    }
    if (pid == t->meta_pid) {
        if (pusi) {
            if (t->meta_on && t->meta_len) parse_id3(t, t->meta, t->meta_len);
            t->meta_len = 0; t->meta_on = 0;
            if (n < 9 || d[0] || d[1] || d[2] != 1) return;
            int h = 9 + d[8];
            if (h >= n) return;
            d += h; n -= h;
            t->meta_on = 1;
        }
        if (t->meta_on) {
            int k = n;
            if (t->meta_len + k > (int)sizeof t->meta) k = (int)sizeof t->meta - t->meta_len;
            memcpy(t->meta + t->meta_len, d, (size_t)k);
            t->meta_len += k;
        }
    }
}

static void ts_bytes(ts_demux_t *t, const uint8_t *d, int n)
{
    while (n > 0) {
        if (t->pkt_len == 0) {                            /* find sync */
            if (*d != 0x47) {
                const uint8_t *s = memchr(d, 0x47, (size_t)n);
                t->resyncs++;
                if (!s) return;
                n -= (int)(s - d); d = s;
            }
            if (n >= 188) {                               /* fast path: whole packet in the input */
                ts_packet(t, d);
                d += 188; n -= 188;
                continue;
            }
        }
        int k = 188 - t->pkt_len;
        if (k > n) k = n;
        memcpy(t->pkt + t->pkt_len, d, (size_t)k);
        t->pkt_len += k; d += k; n -= k;
        if (t->pkt_len == 188) { ts_packet(t, t->pkt); t->pkt_len = 0; }
    }
}

/* ---------------------------------------------------------------- packed audio (.aac / .mp3 segments) */
static void packed_bytes(ts_demux_t *t, const uint8_t *d, int n)
{
    if (t->skip) {
        uint32_t k = t->skip < (uint32_t)n ? t->skip : (uint32_t)n;
        if (t->meta_len + (int)k <= (int)sizeof t->meta) { memcpy(t->meta + t->meta_len, d, k); t->meta_len += (int)k; }
        t->skip -= k; d += k; n -= (int)k;
        if (!t->skip && t->meta_len) { parse_id3(t, t->meta, t->meta_len); t->meta_len = 0; }
    }
    if (n <= 0) return;
    if (t->codec == TS_CODEC_NONE) t->codec = (d[0] == 0xFF && (n < 2 || (d[1] & 0xF6) == 0xF0)) ? TS_CODEC_AAC : TS_CODEC_MP3;
    if (t->on_audio) t->on_audio(t, d, n, t->codec);
}

void ts_feed(ts_demux_t *t, const uint8_t *d, int n)
{
    while (t->mode == 0 && n > 0) {                       /* look at the first 10 bytes of the segment */
        t->head[t->head_len++] = *d++; n--;
        if (t->head_len == 1 && t->head[0] == 0x47) {
            t->mode = 1;
            ts_bytes(t, t->head, 1);
        } else if (t->head_len == 10 || (t->head_len >= 3 && memcmp(t->head, "ID3", 3))) {
            t->mode = 2;
            if (t->head_len == 10 && !memcmp(t->head, "ID3", 3)) {
                memcpy(t->meta, t->head, 10); t->meta_len = 10;
                t->skip = syncsafe(t->head + 6) + ((t->head[5] & 0x10) ? 10 : 0);
            } else {
                if (t->codec == TS_CODEC_MP3 || t->codec == TS_CODEC_AAC) { /* keep the codec of the stream */ }
                else t->codec = TS_CODEC_NONE;
                packed_bytes(t, t->head, t->head_len);
            }
        }
    }
    if (n <= 0) return;
    if (t->mode == 1) ts_bytes(t, d, n);
    else packed_bytes(t, d, n);
}

void ts_segment_end(ts_demux_t *t)
{
    if (t->meta_on && t->meta_len) { parse_id3(t, t->meta, t->meta_len); t->meta_on = 0; t->meta_len = 0; }
}
