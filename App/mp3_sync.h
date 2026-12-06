/* MPEG audio layer III frame-header parsing and validated frame search.
 * A header only counts as a frame if the next header, exactly one frame later, also
 * matches; once a stream is locked, headers with a different format are ignored.
 * This rejects the false sync words found in album art, junk and non-MP3 data. */
#ifndef MP3_SYNC_H
#define MP3_SYNC_H
#include <stdint.h>

typedef struct {
    uint8_t  ver;        /* 3 = MPEG-1, 2 = MPEG-2, 0 = MPEG-2.5 */
    uint8_t  mono;
    uint16_t kbps;
    uint32_t rate;
    uint16_t len;        /* frame length in bytes, including padding */
    uint16_t spf;        /* samples per frame (per channel) */
} mp3_hdr_t;

/* 1 if p[0..3] is a usable layer III header (free-format and reserved values rejected) */
static inline int mp3_parse_hdr(const uint8_t *p, mp3_hdr_t *h)
{
    static const uint16_t br[2][16] = {
        { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 },
        { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 } };
    static const uint16_t sr[3] = { 44100, 48000, 32000 };
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return 0;
    int ver = (p[1] >> 3) & 3, layer = (p[1] >> 1) & 3, bri = p[2] >> 4, sri = (p[2] >> 2) & 3;
    if (ver == 1 || layer != 1 || bri == 0 || bri == 15 || sri == 3 || (p[3] & 3) == 2) return 0;   /* emphasis 2 reserved */
    int mpeg1 = ver == 3;
    h->ver  = (uint8_t)ver;
    h->mono = (p[3] >> 6) == 3;
    h->kbps = br[mpeg1 ? 0 : 1][bri];
    h->rate = (uint32_t)sr[sri] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
    h->spf  = mpeg1 ? 1152 : 576;
    h->len  = (uint16_t)((mpeg1 ? 144000u : 72000u) * h->kbps / h->rate + ((p[2] >> 1) & 1));
    return 1;
}

static inline int mp3_same_stream(const mp3_hdr_t *a, const mp3_hdr_t *b)
{
    return a->ver == b->ver && a->rate == b->rate && a->mono == b->mono;
}

/* Find the next real frame in buf[0..n).
 * lock: format the stream is locked to, or NULL to accept any format.
 * Returns the offset, -1 if there is none (keep the last 3 bytes), or -2 if a candidate
 * needs more data to be confirmed (only when !at_eof). */
static inline int mp3_find_frame(const uint8_t *buf, int n, const mp3_hdr_t *lock, int at_eof, mp3_hdr_t *out)
{
    mp3_hdr_t h, nx;
    for (int i = 0; i + 4 <= n; i++) {
        if (buf[i] != 0xFF || !mp3_parse_hdr(buf + i, &h)) continue;
        if (lock && !mp3_same_stream(&h, lock)) continue;
        int next = i + h.len;
        if (next + 4 > n) {
            if (at_eof && next <= n) { *out = h; return i; }   /* last frame of the file */
            if (at_eof) continue;
            return -2;
        }
        if (!mp3_parse_hdr(buf + next, &nx) || !mp3_same_stream(&h, &nx)) continue;
        *out = h;
        return i;
    }
    return -1;
}
#endif
