/* Host unit tests: EQ response, spectrum/FFT, limiter, AT parser, ICY parser. */
#include "dsp.h"
#include "at_parser.h"
#include "icy.h"
#include "ts_demux.h"
#include "aac_sync.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d  ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

void *sdram_alloc(size_t n) { return calloc(1, n); }

static float buf[AUDIO_BLOCK * 2];
static uint8_t vu[2], sp[SPECTRUM_BANDS];

/* feed a sine for a few blocks, return output peak of the last block */
static float run_sine(float f, float amp, float fs)
{
    static double ph;
    float pk = 0;
    for (int blk = 0; blk < 12; blk++) {
        for (int i = 0; i < AUDIO_BLOCK; i++) { buf[2 * i] = buf[2 * i + 1] = amp * (float)sin(ph); ph += 2 * M_PI * f / fs; }
        dsp_process(buf, AUDIO_BLOCK, vu, sp);
        pk = 0;
        for (int i = 0; i < AUDIO_BLOCK * 2; i++) if (fabsf(buf[i]) > pk) pk = fabsf(buf[i]);
    }
    return pk;
}

static void test_dsp(void)
{
    dsp_init();
    memset(&g_dsp, 0, sizeof g_dsp); g_dsp.dirty = 1;
    float pk = run_sine(1000, 0.25f, 44100);
    CHECK(fabsf(pk - 0.25f) < 0.005f, "bypass gain: peak %.4f", pk);

    /* EQ: +9 dB at 1 kHz must measure about +9 dB there and about 0 dB two octaves away */
    g_dsp.eq_on = 1; g_dsp.eq_gain[5] = 9; g_dsp.dirty = 1;
    pk = run_sine(1000, 0.1f, 44100);
    float db = 20 * log10f(pk / 0.1f);
    CHECK(fabsf(db - 9.0f) < 0.3f, "EQ 1k +9 dB measured %.2f dB", db);
    CHECK(fabsf(dsp_eq_response_db(1000) - 9.0f) < 0.1f, "EQ model %.2f", dsp_eq_response_db(1000));
    pk = run_sine(4000, 0.1f, 44100); db = 20 * log10f(pk / 0.1f);
    CHECK(fabsf(db) < 1.2f, "EQ skirt at 4 kHz %.2f dB", db);
    pk = run_sine(250, 0.1f, 44100); db = 20 * log10f(pk / 0.1f);
    CHECK(fabsf(db) < 1.2f, "EQ skirt at 250 Hz %.2f dB", db);

    /* every band cut and boost lands where it should, at 44.1 and 48 kHz */
    for (int rate = 44100; rate <= 48000; rate += 3900) {
        dsp_set_rate((uint32_t)rate);
        for (int b = 0; b < EQ_BANDS; b++) {
            memset(g_dsp.eq_gain, 0, EQ_BANDS); g_dsp.eq_gain[b] = -12; g_dsp.dirty = 1;
            run_sine(100, 0, (float)rate);
            float r = dsp_eq_response_db(dsp_eq_freqs[b]);
            CHECK(fabsf(r + 12.0f) < 0.1f, "band %d at %d Hz: %.2f dB", b, rate, r);
        }
    }
    dsp_set_rate(44100);
    memset(g_dsp.eq_gain, 0, EQ_BANDS);

    /* bass shelf: +12 dB at 30 Hz, flat at 2 kHz */
    g_dsp.tone_on = 1; g_dsp.bass = 100; g_dsp.treble = 0; g_dsp.dirty = 1;
    run_sine(100, 0, 44100);
    CHECK(fabsf(dsp_eq_response_db(25) - 12.0f) < 1.0f, "bass shelf 25 Hz %.2f", dsp_eq_response_db(25));
    CHECK(fabsf(dsp_eq_response_db(2000)) < 0.3f, "bass shelf 2 kHz %.2f", dsp_eq_response_db(2000));
    g_dsp.tone_on = 0;

    /* limiter: a +12 dB boost on a near-full-scale tone must not exceed full scale */
    g_dsp.eq_gain[5] = 12; g_dsp.dirty = 1;
    pk = run_sine(1000, 0.9f, 44100);
    CHECK(pk <= 1.0f && pk > 0.9f, "limiter peak %.3f", pk);
    g_dsp.eq_gain[5] = 0; g_dsp.dirty = 1;
    for (int i = 0; i < 40; i++) run_sine(1000, 0.0f, 44100);       /* let the limiter recover */

    /* spectrum: a 1 kHz tone at -6 dBFS peaks in the right band at about the right level */
    pk = run_sine(1000, 0.5f, 44100);
    int best = 0;
    for (int b = 1; b < SPECTRUM_BANDS; b++) if (sp[b] > sp[best]) best = b;
    float f_lo = 40 * powf(16000 / 40.0f, (float)best / SPECTRUM_BANDS), f_hi = 40 * powf(16000 / 40.0f, (float)(best + 1) / SPECTRUM_BANDS);
    CHECK(f_lo <= 1000 && f_hi >= 1000, "spectrum peak band %d = %.0f..%.0f Hz", best, f_lo, f_hi);
    float lvl = sp[best] / 255.0f * 72.0f - 72.0f;
    CHECK(fabsf(lvl + 6.0f) < 2.0f, "spectrum level %.1f dBFS", lvl);
    CHECK(sp[2] < 40 && sp[SPECTRUM_BANDS - 2] < 40, "spectrum leakage %d %d", sp[2], sp[SPECTRUM_BANDS - 2]);
    float vdb = vu[0] / 255.0f * 48.0f - 48.0f;
    CHECK(fabsf(vdb + 6.0f) < 1.0f, "VU %.1f dBFS", vdb);

    /* echo: an impulse comes back after the configured delay with the configured mix */
    g_dsp.echo_on = 1; g_dsp.echo_time = 0; g_dsp.echo_fb = 0; g_dsp.echo_mix = 100; g_dsp.dirty = 1;   /* 50 ms */
    for (int i = 0; i < 40; i++) run_sine(1000, 0.0f, 44100);
    static float imp[8192 * 2]; memset(imp, 0, sizeof imp); imp[0] = imp[1] = 0.5f;
    for (int o = 0; o < 8192; o += AUDIO_BLOCK) dsp_process(imp + 2 * o, AUDIO_BLOCK, vu, sp);
    int at = 0; for (int i = 1; i < 8192; i++) if (fabsf(imp[2 * i]) > fabsf(imp[2 * at]) || at == 0) { if (fabsf(imp[2 * i]) > 0.01f && at == 0) at = i; }
    CHECK(at == 2205, "echo delay %d samples (want 2205)", at);
    CHECK(fabsf(imp[2 * at] - 0.35f) < 0.01f, "echo level %.3f", imp[2 * at]);
    g_dsp.echo_on = 0;

    /* reverb: produces a decaying tail and stays bounded */
    g_dsp.rev_on = 1; g_dsp.rev_size = 100; g_dsp.rev_mix = 100; g_dsp.dirty = 1;
    run_sine(440, 0.5f, 44100);
    float e1 = 0, e2 = 0;
    for (int blk = 0; blk < 60; blk++) {
        memset(buf, 0, sizeof buf); dsp_process(buf, AUDIO_BLOCK, vu, sp);
        float e = 0; for (int i = 0; i < AUDIO_BLOCK * 2; i++) e += buf[i] * buf[i];
        if (blk == 2) e1 = e;
        if (blk == 59) e2 = e;
    }
    CHECK(e1 > 1e-4f, "reverb tail energy %.6f", e1);
    CHECK(e2 < e1 * 0.05f, "reverb decays: %.6f -> %.6f", e1, e2);
    g_dsp.rev_on = 0; g_dsp.dirty = 1;

    /* stereo width leaves mono content untouched and widens side content */
    g_dsp.wide_on = 1; g_dsp.width = 100; g_dsp.dirty = 1;
    for (int i = 0; i < AUDIO_BLOCK; i++) { buf[2 * i] = 0.2f; buf[2 * i + 1] = -0.2f; }
    dsp_process(buf, AUDIO_BLOCK, vu, sp);
    CHECK(fabsf(buf[200] - 0.5f) < 0.01f && fabsf(buf[201] + 0.5f) < 0.01f, "width side %.3f %.3f", buf[200], buf[201]);
}

/* ---------------- AT parser ---------------- */
static char lines[16][64]; static int n_lines, n_prompt; static uint8_t data[4096]; static int n_data;
static void t_line(at_parser_t *p, const char *l) { (void)p; if (n_lines < 16) strncpy(lines[n_lines++], l, 63); }
static void t_data(at_parser_t *p, const uint8_t *d, int n) { (void)p; memcpy(data + n_data, d, (size_t)n); n_data += n; }
static void t_prompt(at_parser_t *p) { (void)p; n_prompt++; }

static void test_at(void)
{
    /* payload deliberately contains CR/LF, "OK" and "+IPD," so framing errors would show */
    static const char stream[] =
        "\r\nOK\r\nWIFI GOT IP\r\n+CIFSR:STAIP,\"192.168.1.57\"\r\n\r\nOK\r\nCONNECT\r\n\r\nOK\r\n> \r\nRecv 20 bytes\r\n\r\nSEND OK\r\n"
        "\r\n+IPD,26:ab\r\nOK\r\n+IPD,5:xyz\r\n>12345"
        "\r\n+IPD,3:\x00\xff\x7f" "CLOSED\r\n";
    int total = (int)sizeof stream - 1;
    for (int chunk = 1; chunk <= 64; chunk += 7) {             /* same result whatever the UART chunking */
        at_parser_t p = { t_line, t_data, t_prompt };
        at_parser_reset(&p); n_lines = n_prompt = n_data = 0;
        for (int o = 0; o < total; o += chunk) at_parser_feed(&p, (const uint8_t *)stream + o, total - o < chunk ? total - o : chunk);
        CHECK(n_lines == 9, "chunk %d: %d lines", chunk, n_lines);
        CHECK(!strcmp(lines[2], "+CIFSR:STAIP,\"192.168.1.57\"") && !strcmp(lines[8], "CLOSED") && !strcmp(lines[7], "SEND OK"), "chunk %d: lines", chunk);
        CHECK(n_prompt == 1, "chunk %d: %d prompts", chunk, n_prompt);
        CHECK(n_data == 29 && !memcmp(data, "ab\r\nOK\r\n+IPD,5:xyz\r\n>12345\x00\xff\x7f", 29), "chunk %d: %d data bytes", chunk, n_data);
    }
}

/* ---------------- ICY parser ---------------- */
static uint8_t aud[8192]; static int n_aud; static char title[128];
static void i_audio(icy_t *s, const uint8_t *d, int n) { (void)s; memcpy(aud + n_aud, d, (size_t)n); n_aud += n; }
static void i_title(icy_t *s, const char *t) { (void)s; strncpy(title, t, 127); }

static void test_icy(void)
{
    int ssl, port; char host[64], path[128];
    CHECK(!icy_parse_url("http://ice1.somafm.com/groovesalad-128-mp3", &ssl, host, 64, &port, path, 128) && !ssl && port == 80 &&
          !strcmp(host, "ice1.somafm.com") && !strcmp(path, "/groovesalad-128-mp3"), "url 1: %s %d %s", host, port, path);
    CHECK(!icy_parse_url("https://example.org:8443/live?x=1", &ssl, host, 64, &port, path, 128) && ssl && port == 8443 && !strcmp(path, "/live?x=1"), "url 2");
    CHECK(!icy_parse_url("http://10.0.0.2:8000", &ssl, host, 64, &port, path, 128) && port == 8000 && !strcmp(path, "/"), "url 3");
    CHECK(icy_parse_url("ftp://x/y", &ssl, host, 64, &port, path, 128) != 0, "url 4");

    /* build a stream: headers, then audio with metadata every 100 bytes */
    static uint8_t s[4096]; int n = 0;
    n += sprintf((char *)s, "ICY 200 OK\r\nicy-name: Test FM\r\nContent-Type: audio/mpeg\r\nicy-br:128\r\nicy-metaint:100\r\n\r\n");
    uint8_t v = 0; int expect = 0;
    for (int blk = 0; blk < 5; blk++) {
        for (int i = 0; i < 100; i++) { s[n++] = v++; expect++; }
        if (blk == 1) { const char *m = "StreamTitle='Artist - It's a Song';StreamUrl='';"; int l = ((int)strlen(m) + 15) / 16;
                        s[n++] = (uint8_t)l; memset(s + n, 0, (size_t)l * 16); memcpy(s + n, m, strlen(m)); n += l * 16; }
        else s[n++] = 0;
    }
    for (int chunk = 1; chunk <= 200; chunk += 37) {
        icy_t y = { i_audio, i_title }; icy_reset(&y); n_aud = 0; title[0] = 0;
        for (int o = 0; o < n; o += chunk) icy_feed(&y, s + o, n - o < chunk ? n - o : chunk);
        int ok = n_aud == expect; for (int i = 0; ok && i < n_aud; i++) ok = aud[i] == (uint8_t)i;
        CHECK(y.phase == ICY_BODY && y.metaint == 100 && y.bitrate == 128 && !strcmp(y.name, "Test FM"), "chunk %d: headers", chunk);
        CHECK(ok, "chunk %d: audio bytes %d/%d intact", chunk, n_aud, expect);
        CHECK(!strcmp(title, "Artist - It's a Song"), "chunk %d: title '%s'", chunk, title);
    }
    const char *redir = "HTTP/1.1 302 Found\r\nLocation: http://other.example/stream.mp3\r\n\r\n";
    icy_t y = { i_audio, i_title }; icy_reset(&y); icy_feed(&y, (const uint8_t *)redir, (int)strlen(redir));
    CHECK(y.phase == ICY_REDIRECT && !strcmp(y.location, "http://other.example/stream.mp3"), "redirect");
    const char *pls = "HTTP/1.0 200 OK\r\nContent-Type: audio/x-scpls\r\n\r\n[playlist]\nNumberOfEntries=1\nFile1=http://s.example:8000/a\nTitle1=x\n";
    icy_reset(&y); icy_feed(&y, (const uint8_t *)pls, (int)strlen(pls));
    CHECK(y.phase == ICY_REDIRECT && !strcmp(y.location, "http://s.example:8000/a"), "pls -> %s", y.location);
    const char *m3u = "HTTP/1.0 200 OK\r\nContent-Type: audio/x-mpegurl\r\n\r\n#EXTM3U\r\n#EXTINF:-1,Name http://no\r\nhttp://m.example/b.mp3\r\n";
    icy_reset(&y); icy_feed(&y, (const uint8_t *)m3u, (int)strlen(m3u));
    CHECK(y.phase == ICY_REDIRECT && !strcmp(y.location, "http://m.example/b.mp3"), "m3u -> %s", y.location);
    const char *aac = "HTTP/1.0 200 OK\r\nContent-Type: audio/aacp\r\n\r\nxxxx";
    icy_reset(&y); n_aud = 0; icy_feed(&y, (const uint8_t *)aac, (int)strlen(aac));
    CHECK(y.phase == ICY_BODY && y.codec == ICY_CODEC_AAC && n_aud == 4, "aac accepted");
    const char *nf = "HTTP/1.0 404 Not Found\r\n\r\n";
    icy_reset(&y); icy_feed(&y, (const uint8_t *)nf, (int)strlen(nf));
    CHECK(y.phase == ICY_FAILED && strstr(y.error, "404"), "404");
}

/* ---------------- AAC / HLS detection, packed audio + ID3 title ---------------- */
static char tsd_title[128]; static uint8_t tsd_out[4096]; static int tsd_len, tsd_codec;
static void tsd_audio(ts_demux_t *t, const uint8_t *d, int n, int c) { (void)t; memcpy(tsd_out + tsd_len, d, (size_t)n); tsd_len += n; tsd_codec = c; }
static void tsd_t(ts_demux_t *t, const char *s) { (void)t; snprintf(tsd_title, sizeof tsd_title, "%s", s); }

static void test_aac_hls(void)
{
    icy_t y = { i_audio, i_title };
    const char *aacp = "ICY 200 OK\r\nContent-Type: audio/aacp\r\nicy-metaint:0\r\n\r\n\xFF\xF1";
    icy_reset(&y); icy_feed(&y, (const uint8_t *)aacp, (int)strlen(aacp));
    CHECK(y.phase == ICY_BODY && y.codec == ICY_CODEC_AAC, "aacp accepted as AAC");
    const char *mp3 = "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n\r\n";
    icy_reset(&y); icy_feed(&y, (const uint8_t *)mp3, (int)strlen(mp3));
    CHECK(y.phase == ICY_BODY && y.codec == ICY_CODEC_MP3, "mpeg is MP3");
    const char *hls = "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.apple.mpegurl\r\n\r\n#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-STREAM-INF:BANDWIDTH=1\nc.m3u8\n";
    icy_reset(&y); icy_feed(&y, (const uint8_t *)hls, (int)strlen(hls));
    CHECK(y.phase == ICY_HLS, "HLS playlist detected without .m3u8 in the URL");
    const char *m3u = "HTTP/1.0 200 OK\r\nContent-Type: audio/x-mpegurl\r\n\r\n#EXTM3U\nhttp://s.example/live.mp3\n";
    icy_reset(&y); icy_feed(&y, (const uint8_t *)m3u, (int)strlen(m3u));
    CHECK(y.phase == ICY_REDIRECT, "plain m3u still a redirect");

    /* ADTS: 3 frames of 20 bytes, 44.1 kHz stereo LC; junk before; a fake header of another rate inside junk */
    uint8_t b[200]; memset(b, 0x55, sizeof b);
    uint8_t h[7] = { 0xFF, 0xF1, 0x50, 0x80, 0x02, 0x9F, 0xFC };        /* LC, sf 4, ch 2, len 20 */
    b[3] = 0xFF; b[4] = 0xF1; b[5] = 0x58; b[6] = 0x80; b[7] = 0x02; b[8] = 0x9F;   /* fake: sf 6 */
    for (int i = 0; i < 3; i++) memcpy(b + 40 + i * 20, h, 7);
    adts_hdr_t ah;
    int off = adts_find_frame(b, 200, 0, 1, &ah);
    CHECK(off == 40 && ah.rate == 44100 && ah.channels == 2 && ah.len == 20 && ah.profile == 1, "adts find %d", off);

    /* packed audio segment: ID3v2.4 with TPE1 + TIT2, then ADTS bytes */
    uint8_t seg[300]; int o = 0;
    const char *a = "Artist", *t = "Song Title";
    int fl = (int)(11 + strlen(a) + 11 + strlen(t));
    memcpy(seg, "ID3\x04\x00\x00", 6); o = 6;
    seg[o++] = 0; seg[o++] = 0; seg[o++] = (uint8_t)(fl >> 7); seg[o++] = (uint8_t)(fl & 0x7F);
    memcpy(seg + o, "TPE1", 4); o += 4; seg[o++] = 0; seg[o++] = 0; seg[o++] = 0; seg[o++] = (uint8_t)(strlen(a) + 1); seg[o++] = 0; seg[o++] = 0;
    seg[o++] = 3; memcpy(seg + o, a, strlen(a)); o += (int)strlen(a);
    memcpy(seg + o, "TIT2", 4); o += 4; seg[o++] = 0; seg[o++] = 0; seg[o++] = 0; seg[o++] = (uint8_t)(strlen(t) + 1); seg[o++] = 0; seg[o++] = 0;
    seg[o++] = 3; memcpy(seg + o, t, strlen(t)); o += (int)strlen(t);
    for (int i = 0; i < 3; i++) { memcpy(seg + o, h, 7); memset(seg + o + 7, i, 13); o += 20; }
    ts_demux_t d; d.on_audio = tsd_audio; d.on_title = tsd_t; ts_init(&d);
    for (int chunk = 1; chunk <= 64; chunk *= 2) {
        tsd_len = 0; tsd_title[0] = 0; ts_init(&d); ts_segment_start(&d);
        for (int i = 0; i < o; i += chunk) ts_feed(&d, seg + i, o - i < chunk ? o - i : chunk);
        ts_segment_end(&d);
        CHECK(tsd_len == 60 && !memcmp(tsd_out, seg + o - 60, 60) && tsd_codec == TS_CODEC_AAC, "packed audio chunk %d: %d bytes", chunk, tsd_len);
        CHECK(!strcmp(tsd_title, "Artist - Song Title"), "ID3 title '%s'", tsd_title);
    }
}

int main(void)
{
    test_dsp(); test_at(); test_icy(); test_aac_hls();
    printf(fails ? "%d CHECK(S) FAILED\n" : "all host tests passed\n", fails);
    return fails != 0;
}
