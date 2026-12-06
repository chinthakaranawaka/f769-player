#include "tags.h"
#include "mp3_sync.h"
#include <string.h>
#include <stdio.h>

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static uint32_t syncsafe(const uint8_t *p) { return ((p[0] & 0x7f) << 21) | ((p[1] & 0x7f) << 14) | ((p[2] & 0x7f) << 7) | (p[3] & 0x7f); }

static int utf8_put(char *d, int di, int dsz, uint32_t c)
{
    if (c < 0x80)       { if (di + 1 < dsz) d[di++] = (char)c; }
    else if (c < 0x800) { if (di + 2 < dsz) { d[di++] = (char)(0xC0 | (c >> 6)); d[di++] = (char)(0x80 | (c & 0x3F)); } }
    else if (c < 0x10000) { if (di + 3 < dsz) { d[di++] = (char)(0xE0 | (c >> 12)); d[di++] = (char)(0x80 | ((c >> 6) & 0x3F)); d[di++] = (char)(0x80 | (c & 0x3F)); } }
    else { if (di + 4 < dsz) { d[di++] = (char)(0xF0 | (c >> 18)); d[di++] = (char)(0x80 | ((c >> 12) & 0x3F)); d[di++] = (char)(0x80 | ((c >> 6) & 0x3F)); d[di++] = (char)(0x80 | (c & 0x3F)); } }
    return di;
}

/* ID3 text (first byte = encoding) -> UTF-8 */
static void id3_text(const uint8_t *s, int n, char *dst, int dsz)
{
    int di = 0;
    if (n < 1) { dst[0] = 0; return; }
    int enc = s[0]; s++; n--;
    if (enc == 0) {
        for (int i = 0; i < n && s[i]; i++) di = utf8_put(dst, di, dsz, s[i]);
    } else if (enc == 3) {
        for (int i = 0; i < n && s[i] && di < dsz - 1; i++) dst[di++] = (char)s[i];
    } else {
        int be = (enc == 2);
        if (n >= 2 && s[0] == 0xFF && s[1] == 0xFE) { be = 0; s += 2; n -= 2; }
        else if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF) { be = 1; s += 2; n -= 2; }
        for (int i = 0; i + 1 < n; i += 2) {
            uint32_t c = be ? (s[i] << 8) | s[i + 1] : (s[i + 1] << 8) | s[i];
            if (!c) break;
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
                uint32_t c2 = be ? (s[i + 2] << 8) | s[i + 3] : (s[i + 3] << 8) | s[i + 2];
                if (c2 >= 0xDC00 && c2 < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); i += 2; }
            }
            di = utf8_put(dst, di, dsz, c);
        }
    }
    dst[di] = 0;
    while (di > 0 && (dst[di - 1] == ' ')) dst[--di] = 0;
}

static void id3v2(rd_t *r, track_meta_t *m)
{
    uint8_t h[10], fh[10], buf[300];
    if (r->read(r->ctx, 0, h, 10) != 10 || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) return;
    int ver = h[3];
    uint32_t tag_end = 10 + syncsafe(h + 6), pos = 10;
    int unsync = h[5] & 0x80;
    m->audio_start = tag_end + ((h[5] & 0x10) ? 10 : 0);
    if (tag_end > r->size) return;
    if ((h[5] & 0x40) && ver >= 3) {                      /* extended header */
        if (r->read(r->ctx, pos, fh, 4) != 4) return;
        pos += ver == 4 ? syncsafe(fh) : be32(fh) + 4;
    }
    int hl = ver == 2 ? 6 : 10, art_rank = 0;
    while (pos + hl < tag_end) {
        if (r->read(r->ctx, pos, fh, hl) != hl || fh[0] == 0) break;
        uint32_t sz = ver == 2 ? ((uint32_t)fh[3] << 16) | (fh[4] << 8) | fh[5] : ver == 4 ? syncsafe(fh + 4) : be32(fh + 4);
        uint32_t body = pos + hl;
        if (sz == 0 || body + sz > tag_end) break;
        char *dst = 0;
        const char *id = (const char *)fh;
        if (!memcmp(id, ver == 2 ? "TT2" : "TIT2", hl == 6 ? 3 : 4)) dst = m->title;
        else if (!memcmp(id, ver == 2 ? "TP1" : "TPE1", hl == 6 ? 3 : 4)) dst = m->artist;
        else if (!memcmp(id, ver == 2 ? "TAL" : "TALB", hl == 6 ? 3 : 4)) dst = m->album;
        if (dst) {
            int n = sz < sizeof buf ? (int)sz : (int)sizeof buf;
            if (r->read(r->ctx, body, buf, n) == n) id3_text(buf, n, dst, 96);
        } else if (!unsync && !memcmp(id, ver == 2 ? "PIC" : "APIC", hl == 6 ? 3 : 4)) {
            int n = sz < sizeof buf ? (int)sz : (int)sizeof buf;
            if (r->read(r->ctx, body, buf, n) == n && n > 16) {
                int i = 1, enc = buf[0], type;
                if (ver == 2) i += 3; else { while (i < n && buf[i]) i++; i++; }       /* image format / MIME */
                type = i < n ? buf[i++] : 0;
                if (enc == 1 || enc == 2) { while (i + 1 < n && (buf[i] || buf[i + 1])) i += 2; i += 2; }
                else { while (i < n && buf[i]) i++; i++; }                             /* description */
                /* be tolerant of sloppy taggers: look for the real image signature nearby */
                for (int k = (i < n ? i : 1); k + 3 < n; k++) {
                    int jpg = buf[k] == 0xFF && buf[k + 1] == 0xD8 && buf[k + 2] == 0xFF;
                    int png = buf[k] == 0x89 && buf[k + 1] == 'P' && buf[k + 2] == 'N' && buf[k + 3] == 'G';
                    if (jpg || png) {
                        int rank = (type == 3 ? 2 : 1) + (jpg ? 2 : 0);    /* prefer JPEG, then front cover */
                        if (rank > art_rank) { art_rank = rank; m->art_off = body + k; m->art_size = sz - k; m->art_is_jpeg = (uint8_t)jpg; }
                        break;
                    }
                }
            }
        }
        pos = body + sz;
    }
}

static void id3v1(rd_t *r, track_meta_t *m)
{
    uint8_t t[128], tmp[32];
    if (r->size < 128 + m->audio_start || r->read(r->ctx, r->size - 128, t, 128) != 128 || memcmp(t, "TAG", 3)) return;
    m->audio_bytes -= 128;
    struct { char *dst; int off; } f[3] = { { m->title, 3 }, { m->artist, 33 }, { m->album, 63 } };
    for (int i = 0; i < 3; i++) {
        if (f[i].dst[0]) continue;
        tmp[0] = 0; memcpy(tmp + 1, t + f[i].off, 30); tmp[31] = 0;
        id3_text(tmp, 31, f[i].dst, 96);
    }
}

/* first confirmed layer III frame: rate/bitrate, and the Xing/Info frame count if present */
static void mp3_probe(rd_t *r, track_meta_t *m)
{
    static uint8_t b[8192];
    mp3_hdr_t h;
    /* look through the first 64 kB after the tag; some files carry junk or a second tag first */
    for (uint32_t base = 0; base < 65536 && base < m->audio_bytes; base += sizeof b - 2048) {
        int n = r->read(r->ctx, m->audio_start + base, b, sizeof b);
        int i = mp3_find_frame(b, n, 0, n < (int)sizeof b, &h);
        if (i < 0) { if (n < (int)sizeof b) break; continue; }
        int mpeg1 = h.ver == 3;
        m->samplerate = h.rate; m->bitrate_kbps = h.kbps; m->channels = h.mono ? 1 : 2;
        m->audio_start += base + (uint32_t)i; m->audio_bytes -= base + (uint32_t)i;
        m->valid = 1;
        const uint8_t *x = b + i + 4 + (mpeg1 ? (h.mono ? 17 : 32) : (h.mono ? 9 : 17));
        uint32_t frames = 0;
        if (i + 4 + 36 + 12 <= n && (!memcmp(x, "Xing", 4) || !memcmp(x, "Info", 4)) && (x[7] & 1)) frames = be32(x + 8);
        uint32_t cbr_ms = (uint32_t)((uint64_t)m->audio_bytes * 8 / h.kbps);
        if (frames) {
            uint64_t ms = (uint64_t)frames * h.spf * 1000 / h.rate;
            /* trust the VBR header only if it is plausible next to the file size (8..640 kbps) */
            if (ms && ms < 0x7FFFFFFF && (uint64_t)m->audio_bytes * 8 / ms >= 8 && (uint64_t)m->audio_bytes * 8 / ms <= 640) {
                m->dur_ms = (uint32_t)ms;
                m->bitrate_kbps = (uint16_t)((uint64_t)m->audio_bytes * 8 / ms);
                return;
            }
        }
        m->dur_ms = cbr_ms;
        return;
    }
}

/* name of a well-known non-MP3 format, or NULL */
static const char *container_check(rd_t *r, uint32_t off)
{
    uint8_t s[12] = { 0 };
    if (r->read(r->ctx, off, s, sizeof s) < 12) return 0;
    if (!memcmp(s + 4, "ftyp", 4)) return "MP4/M4A (AAC)";
    if (!memcmp(s, "RIFF", 4))     return "WAV/RIFF";
    if (!memcmp(s, "OggS", 4))     return "Ogg";
    if (!memcmp(s, "fLaC", 4))     return "FLAC";
    if (!memcmp(s, "\x30\x26\xB2\x75", 4)) return "WMA/ASF";
    if (!memcmp(s, "#!AMR", 5))    return "AMR";
    if (s[0] == 0xFF && (s[1] & 0xF6) == 0xF0) return "AAC (ADTS)";
    return 0;
}

void tags_read(rd_t *r, track_meta_t *m)
{
    memset(m, 0, sizeof *m);
    id3v2(r, m);
    if (m->audio_start >= r->size) m->audio_start = 0;
    m->audio_bytes = r->size - m->audio_start;
    id3v1(r, m);
    m->format = container_check(r, 0);
    if (!m->format && m->audio_start) m->format = container_check(r, m->audio_start);
    if (!m->format) mp3_probe(r, m);
}

/* ------------------------------------------------------------------ WAV ---- */
static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static void wav_info_list(rd_t *r, uint32_t off, uint32_t size, track_meta_t *m)
{
    uint8_t h[8], t[100];
    uint32_t end = off + size;
    off += 4;                                              /* "INFO" */
    while (off + 8 <= end) {
        if (r->read(r->ctx, off, h, 8) != 8) return;
        uint32_t n = le32(h + 4);
        char *dst = !memcmp(h, "INAM", 4) ? m->title : !memcmp(h, "IART", 4) ? m->artist : !memcmp(h, "IPRD", 4) ? m->album : 0;
        if (dst) {
            uint32_t k = n < sizeof t - 1 ? n : sizeof t - 1;
            t[0] = 0;                                      /* treat as Latin-1 text */
            if (r->read(r->ctx, off + 8, t + 1, k) == (int)k) { t[k + 1] = 0; id3_text(t, (int)k + 1, dst, 96); }
        }
        off += 8 + n + (n & 1);
    }
}

int wav_read(rd_t *r, wav_info_t *wi, track_meta_t *m, const char **why)
{
    uint8_t h[40];
    memset(wi, 0, sizeof *wi);
    *why = "a damaged WAV file";
    if (r->read(r->ctx, 0, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return -1;
    uint32_t off = 12;
    int have_fmt = 0;
    while (off + 8 <= r->size) {
        if (r->read(r->ctx, off, h, 8) != 8) break;
        uint32_t n = le32(h + 4);
        if (!memcmp(h, "fmt ", 4) && n >= 16) {
            uint8_t f[40];
            int k = n < sizeof f ? (int)n : (int)sizeof f;
            if (r->read(r->ctx, off + 8, f, (uint32_t)k) != k) return -1;
            wi->fmt = le16(f); wi->channels = le16(f + 2); wi->rate = le32(f + 4);
            wi->block_align = le16(f + 12); wi->bits = le16(f + 14);
            if (wi->fmt == 0xFFFE && k >= 26) wi->fmt = le16(f + 24);     /* WAVE_FORMAT_EXTENSIBLE: sub-format */
            have_fmt = 1;
        } else if (!memcmp(h, "LIST", 4) && n >= 4) {
            uint8_t t[4];
            if (r->read(r->ctx, off + 8, t, 4) == 4 && !memcmp(t, "INFO", 4)) wav_info_list(r, off + 8, n, m);
        } else if (!memcmp(h, "data", 4)) {
            wi->data_off = off + 8;
            wi->data_size = n;
            if (wi->data_off + wi->data_size > r->size || n == 0xFFFFFFFFu) wi->data_size = r->size - wi->data_off;
            break;
        }
        off += 8 + n + (n & 1);
    }
    if (!have_fmt || !wi->data_off) return -1;
    if (wi->fmt != 1 && wi->fmt != 3) { *why = wi->fmt == 2 || wi->fmt == 0x11 ? "compressed ADPCM WAV" : wi->fmt == 0x55 ? "WAV with MP3 inside" : "compressed WAV"; return -1; }
    if (wi->channels < 1 || wi->channels > 2) { *why = "WAV with more than 2 channels"; return -1; }
    if (wi->fmt == 1 && wi->bits != 8 && wi->bits != 16 && wi->bits != 24 && wi->bits != 32) { *why = "unsupported WAV bit depth"; return -1; }
    if (wi->fmt == 3 && wi->bits != 32) { *why = "64-bit float WAV"; return -1; }
    if (wi->block_align != wi->channels * wi->bits / 8) wi->block_align = (uint16_t)(wi->channels * wi->bits / 8);
    static const uint32_t ok_rates[] = { 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
    int ok = 0;
    for (unsigned i = 0; i < sizeof ok_rates / sizeof ok_rates[0]; i++) ok |= wi->rate == ok_rates[i];
    if (!ok) { *why = "a WAV sample rate the codec does not support"; return -1; }
    wi->data_size -= wi->data_size % wi->block_align;
    m->samplerate = wi->rate; m->channels = (uint8_t)wi->channels;
    m->audio_start = wi->data_off; m->audio_bytes = wi->data_size;
    m->dur_ms = (uint32_t)((uint64_t)wi->data_size * 1000 / ((uint64_t)wi->rate * wi->block_align));
    m->bitrate_kbps = (uint16_t)((uint64_t)wi->rate * wi->block_align * 8 / 1000);
    m->valid = 1;
    return 0;
}

/* ------------------------------------------------------------------ album art ---- */
#include "tjpgd.h"       /* TJpgDec bundled with LVGL (src/libs/tjpgd), RGB888 output */

typedef struct {
    rd_t *r; uint32_t pos, end;
    uint16_t *dst; int dw, dh;
    int cx, cy, cw, ch;      /* crop window in source pixels */
} art_ctx_t;

static size_t art_in(JDEC *jd, uint8_t *buf, size_t n)
{
    art_ctx_t *c = jd->device;
    if (c->pos + n > c->end) n = c->end - c->pos;
    if (buf) n = (size_t)c->r->read(c->r->ctx, c->pos, buf, (uint32_t)n);
    c->pos += (uint32_t)n;
    return n;
}

/* first destination index whose source coordinate is >= s */
static int first_dst(int s, int origin, int span, int dn)
{
    int d = ((s - origin) * dn) / span - 1;
    if (d < 0) d = 0;
    while (d < dn && origin + (d * span + span / 2) / dn < s) d++;
    return d;
}

static int art_out(JDEC *jd, void *bitmap, JRECT *rc)
{
    art_ctx_t *c = jd->device;
    const uint8_t *px = bitmap;
    int rw = rc->right - rc->left + 1;
    for (int dy = first_dst(rc->top, c->cy, c->ch, c->dh); dy < c->dh; dy++) {
        int sy = c->cy + (dy * c->ch + c->ch / 2) / c->dh;
        if (sy > rc->bottom) break;
        for (int dx = first_dst(rc->left, c->cx, c->cw, c->dw); dx < c->dw; dx++) {
            int sx = c->cx + (dx * c->cw + c->cw / 2) / c->dw;
            if (sx > rc->right) break;
            const uint8_t *p = px + ((sy - rc->top) * rw + (sx - rc->left)) * 3;
            /* LVGL's TJpgDec build emits B,G,R */
            c->dst[dy * c->dw + dx] = (uint16_t)(((p[2] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[0] >> 3));
        }
    }
    return 1;
}

int art_decode(rd_t *r, uint32_t off, uint32_t size, uint16_t *dst, int dw, int dh)
{
    static uint8_t pool[8192];
    static JDEC jd;
    art_ctx_t c = { r, off, off + size, dst, dw, dh, 0, 0, 0, 0 };
    if (c.end > r->size) c.end = r->size;
    if (jd_prepare(&jd, art_in, pool, sizeof pool, &c) != JDR_OK) return -1;
    if ((uint32_t)jd.width * jd.height > 6000000u || jd.width < 16 || jd.height < 16) return -2;
    int side = jd.width < jd.height ? jd.width : jd.height;      /* centre square crop */
    c.cw = c.ch = side;
    c.cx = (jd.width - side) / 2; c.cy = (jd.height - side) / 2;
    return jd_decomp(&jd, art_out, 0) == JDR_OK ? 0 : -3;
}
