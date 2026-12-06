/* Host tests for MP3 stream handling: validated frame sync, format lock, junk recovery,
 * non-MP3 detection and the duration probe. The decode loop mirrors decode_frame() in App/player.c.
 * usage: mp3_tests <clean.mp3> <m4a file> */
#include "mp3dec.h"
#include "mp3_sync.h"
#include "tags.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t *load(const char *fn, long *sz)
{
    FILE *f = fopen(fn, "rb"); if (!f) { printf("cannot open %s\n", fn); exit(2); }
    fseek(f, 0, SEEK_END); *sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*sz + 16); fread(b, 1, *sz, f); fclose(f); return b;
}

typedef struct { const uint8_t *d; long n; } mem_t;
static int mrd(void *c, uint32_t off, void *buf, uint32_t n)
{
    mem_t *m = c; if (off >= m->n) return 0; if (off + n > m->n) n = m->n - off;
    memcpy(buf, m->d + off, n); return (int)n;
}

/* same algorithm as decode_frame(): 8 kB input window, refill below 4 kB, validated sync + lock */
typedef struct { int frames, errors, rate_changes; long out_samples; uint32_t first_rate; } result_t;
static result_t decode_all(const uint8_t *data, long size)
{
    result_t res = { 0 };
    HMP3Decoder dec = MP3InitDecoder();
    static uint8_t inbuf[8192]; static short pcm[2304];
    uint8_t *rd = inbuf; int left = 0, eof = 0; long pos = 0;
    mp3_hdr_t lock, h; int locked = 0; uint32_t cur_rate = 0;
    for (int guard = 0; guard < 1000000; guard++) {
        if (left < 4096 && !eof) {
            memmove(inbuf, rd, left); rd = inbuf;
            long got = size - pos; if (got > 8192 - left) got = 8192 - left;
            memcpy(inbuf + left, data + pos, got); pos += got; left += got;
            if (pos >= size) eof = 1;
        }
        if (left < 4) break;
        int off = mp3_find_frame(rd, left, locked ? &lock : 0, eof, &h);
        if (off == -2) { printf("unexpected -2\n"); break; }
        if (off < 0) { int drop = left > 3 ? left - 3 : left; rd += drop; left -= drop; if (eof) break; continue; }
        rd += off; left -= off;
        if (!locked) { lock = h; locked = 1; }
        int before = left;
        int err = MP3Decode(dec, &rd, &left, pcm, 0);
        if (err == ERR_MP3_INDATA_UNDERFLOW) { if (eof) break; continue; }
        if (err) { res.errors++; if (left == before) { rd++; left--; } continue; }
        MP3FrameInfo fi; MP3GetLastFrameInfo(dec, &fi);
        if ((uint32_t)fi.samprate != lock.rate) continue;
        if ((uint32_t)fi.samprate != cur_rate) { if (cur_rate) res.rate_changes++; else res.first_rate = fi.samprate; cur_rate = fi.samprate; }
        res.frames++; res.out_samples += fi.outputSamps / fi.nChans;
    }
    MP3FreeDecoder(dec);
    return res;
}

/* junk that is full of fake frame headers for other formats: what used to restart the codec */
static void fill_fake_headers(uint8_t *p, int n, unsigned seed)
{
    for (int i = 0; i < n; i++) { seed = seed * 1103515245u + 12345u; p[i] = (uint8_t)(seed >> 16); }
    static const uint8_t fakes[][4] = { { 0xFF, 0xFB, 0x90, 0x64 }, { 0xFF, 0xF3, 0x84, 0xC4 }, { 0xFF, 0xFB, 0x50, 0xC4 }, { 0xFF, 0xE3, 0x18, 0xC4 } };
    for (int i = 0; i + 4 < n; i += 97) memcpy(p + i, fakes[(i / 97) % 4], 4);
}

int main(int argc, char **argv)
{
    long n, n4;
    uint8_t *clean = load(argv[1], &n), *m4a = load(argv[2], &n4);
    track_meta_t m;

    /* 1. clean 32 kHz mono file: every frame, no errors, one rate, right duration */
    result_t a = decode_all(clean, n);
    printf("clean:   %d frames, %d errors, %d rate changes, %u Hz\n", a.frames, a.errors, a.rate_changes, a.first_rate);
    CHECK(a.errors == 0 && a.rate_changes == 0 && a.first_rate == 32000 && a.frames > 550, "clean decode");
    mem_t mc = { clean, n }; rd_t r = { mrd, &mc, (uint32_t)n };
    tags_read(&r, &m);
    printf("probe:   valid=%d %u Hz %u kbps ch=%u dur=%u ms fmt=%s\n", m.valid, m.samplerate, m.bitrate_kbps, m.channels, m.dur_ms, m.format ? m.format : "-");
    CHECK(m.valid && !m.format && m.samplerate == 32000 && m.channels == 1 && m.dur_ms > 19500 && m.dur_ms < 20600, "probe clean");

    /* 2. 40 kB of fake-header junk spliced into the middle, plus junk before the first frame */
    long half = n / 2, jn = 40000, pre = 3000;
    uint8_t *bad = malloc(n + jn + pre);
    fill_fake_headers(bad, (int)pre, 7);
    memcpy(bad + pre, clean, half);
    fill_fake_headers(bad + pre + half, (int)jn, 99);
    memcpy(bad + pre + half + jn, clean + half, n - half);
    result_t b = decode_all(bad, n + jn + pre);
    printf("junk:    %d frames, %d errors, %d rate changes, %u Hz\n", b.frames, b.errors, b.rate_changes, b.first_rate);
    CHECK(b.rate_changes == 0 && b.first_rate == 32000, "junk must never change the output rate");
    CHECK(b.frames >= a.frames - 4 && b.errors <= 4, "junk recovery: %d/%d frames, %d errors", b.frames, a.frames, b.errors);

    /* 3. junk before the first frame (no ID3): probe must skip it */
    mem_t mb = { bad, n + jn + pre }; rd_t rb = { mrd, &mb, (uint32_t)(n + jn + pre) };
    tags_read(&rb, &m);
    printf("probe2:  valid=%d %u Hz start=%u\n", m.valid, m.samplerate, m.audio_start);
    CHECK(m.valid && m.samplerate == 32000 && m.channels == 1, "probe skips leading junk");

    /* 4. M4A/AAC renamed to .mp3 is recognised */
    mem_t mm = { m4a, n4 }; rd_t rm = { mrd, &mm, (uint32_t)n4 };
    tags_read(&rm, &m);
    printf("m4a:     valid=%d fmt=%s\n", m.valid, m.format ? m.format : "-");
    CHECK(m.format && strstr(m.format, "MP4"), "m4a detected");

    /* 5. pure random data has no valid frames */
    uint8_t *rnd = malloc(200000); fill_fake_headers(rnd, 200000, 3);
    mem_t mr = { rnd, 200000 }; rd_t rr = { mrd, &mr, 200000 };
    tags_read(&rr, &m);
    CHECK(!m.valid, "random data rejected");

    printf(fails ? "%d MP3 CHECK(S) FAILED\n" : "all MP3 tests passed\n", fails);
    return fails != 0;
}
