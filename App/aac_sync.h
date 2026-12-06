/* AAC ADTS frame-header parsing and validated frame search (same idea as mp3_sync.h):
 * a header only counts when the next header, one frame later, matches the same stream. */
#ifndef AAC_SYNC_H
#define AAC_SYNC_H
#include <stdint.h>

typedef struct {
    uint8_t  profile;    /* 0 = Main, 1 = LC, 2 = SSR, 3 = LTP */
    uint8_t  sf_index;
    uint8_t  channels;
    uint32_t rate;       /* core sample rate (HE-AAC doubles it at the output) */
    uint16_t len;        /* frame length including the header */
} adts_hdr_t;

static inline int adts_parse_hdr(const uint8_t *p, adts_hdr_t *h)
{
    static const uint32_t rates[12] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000 };
    if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0) return 0;          /* sync, layer 00 */
    int sf = (p[2] >> 2) & 0x0F, ch = ((p[2] & 1) << 2) | (p[3] >> 6);
    int len = ((p[3] & 3) << 11) | (p[4] << 3) | (p[5] >> 5);
    int hdr = (p[1] & 1) ? 7 : 9;
    if (sf >= 12 || ch < 1 || ch > 2 || len < hdr + 1) return 0;
    h->profile = (uint8_t)(p[2] >> 6);
    h->sf_index = (uint8_t)sf;
    h->channels = (uint8_t)ch;
    h->rate = rates[sf];
    h->len = (uint16_t)len;
    return 1;
}

static inline int adts_same_stream(const adts_hdr_t *a, const adts_hdr_t *b)
{
    return a->sf_index == b->sf_index && a->channels == b->channels && a->profile == b->profile;
}

/* offset of the next real ADTS frame in buf[0..n), -1 if none (keep the last 6 bytes), -2 if a
 * candidate needs more data to be confirmed (only when !at_eof) */
static inline int adts_find_frame(const uint8_t *buf, int n, const adts_hdr_t *lock, int at_eof, adts_hdr_t *out)
{
    adts_hdr_t h, nx;
    for (int i = 0; i + 7 <= n; i++) {
        if (buf[i] != 0xFF || !adts_parse_hdr(buf + i, &h)) continue;
        if (lock && !adts_same_stream(&h, lock)) continue;
        int next = i + h.len;
        if (next + 7 > n) {
            if (at_eof && next <= n) { *out = h; return i; }
            if (at_eof) continue;
            return -2;
        }
        if (!adts_parse_hdr(buf + next, &nx) || !adts_same_stream(&h, &nx)) continue;
        *out = h;
        return i;
    }
    return -1;
}
#endif
