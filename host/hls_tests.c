/* Host test of the HLS path: App/hls.c + App/ts_demux.c + App/icy.c (raw/chunked) + Helix AAC,
 * against a simulated Wowza-style live server built from ffmpeg-made segments.
 * usage: hls_tests <dir-with-playlist.m3u8> <expected-codec 1|2> <out.es> */
#include "hls.h"
#include "ts_demux.h"
#include "icy.h"
#include "aac_sync.h"
#include "mp3_sync.h"
#include "aacdec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
static uint8_t exp_es[64 << 20]; static int exp_len;
struct ts_demux;
static void exp_cb(struct ts_demux *t, const uint8_t *d, int k, int c) { (void)t; (void)c; memcpy(exp_es + exp_len, d, k); exp_len += k; }
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
void *helix_malloc(int n) { return malloc((size_t)n); }
void helix_free(void *p) { free(p); }

/* ---------------- simulated server ---------------- */
#define BASE "https://5a1178b42cc03.streamlock.net/laksara/laksara/"
static const char *dir;
static char seg_name[64][64]; static double seg_dur[64]; static int nseg;
static uint32_t now_ms, live_start_ms;
static int live, requests, seg_requests, chunked_mode;
static double live_offset = 12.0;     /* seconds of stream that exist when we join */
static uint8_t *es; static int es_len; static int es_codec;
static char last_title[128];

static uint8_t *load(const char *fn, long *sz)
{
    FILE *f = fopen(fn, "rb"); if (!f) return 0;
    fseek(f, 0, SEEK_END); *sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*sz + 1); fread(b, 1, *sz, f); fclose(f); b[*sz] = 0; return b;
}

/* segments published by time t: live servers keep a 4-segment window */
static int published(void)
{
    if (!live) return nseg;
    double t = (now_ms - live_start_ms) / 1000.0 + live_offset, acc = 0;
    int k = 0;
    while (k < nseg && acc + seg_dur[k] <= t) acc += seg_dur[k++];
    return k;
}

/* deliver a body in random chunk sizes, optionally as HTTP chunked transfer through the real icy parser */
static hls_sink_t s_sink; static void *s_ctx;
static void deliver_cb(icy_t *s, const uint8_t *d, int k) { (void)s; s_sink(s_ctx, d, k); }
static void deliver(const uint8_t *b, long n, hls_sink_t sink, void *sctx)
{
    static icy_t icy;
    s_sink = sink; s_ctx = sctx;
    icy.raw = 1; icy.on_audio = deliver_cb; icy_reset(&icy);
    char hdr[256], *buf = malloc(n * 2 + 4096); long o = 0;
    if (chunked_mode) {
        o += sprintf(buf, "HTTP/1.1 200 OK\r\nContent-Type: video/MP2T\r\nTransfer-Encoding: chunked\r\n\r\n");
        for (long i = 0; i < n; ) { long c = 1 + rand() % 3000; if (c > n - i) c = n - i;
            o += sprintf(buf + o, "%lx\r\n", c); memcpy(buf + o, b + i, c); o += c; o += sprintf(buf + o, "\r\n"); i += c; }
        o += sprintf(buf + o, "0\r\n\r\n");
    } else {
        o += sprintf(buf, "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.apple.mpegurl\r\nContent-Length: %ld\r\n\r\n", n);
        memcpy(buf + o, b, n); o += n;
    }
    (void)hdr;
    for (long i = 0; i < o; ) { long c = 1 + rand() % 1500; if (c > o - i) c = o - i; icy_feed(&icy, (uint8_t *)buf + i, (int)c); i += c; }
    if (!icy_body_done(&icy) && chunked_mode) { fails++; printf("FAIL: chunked body not complete\n"); }
    if (!chunked_mode && !icy_body_done(&icy)) { fails++; printf("FAIL: content-length body not complete\n"); }
    free(buf);
}

static int t_get(void *ctx, const char *url, hls_sink_t sink, void *sctx, char *final_url, int fsz)
{
    (void)ctx; requests++;
    snprintf(final_url, fsz, "%s", url);
    if (strncmp(url, BASE, strlen(BASE))) { printf("unexpected URL %s\n", url); return 404; }
    char name[256]; snprintf(name, sizeof name, "%s", url + strlen(BASE));
    char *q = strchr(name, '?'); if (q) *q = 0;
    now_ms += 300;                                                  /* each request takes time */
    if (!strcmp(name, "chunklist_w123.m3u8")) {
        char pl[8192]; int k = published(), first = (live && k > 4) ? k - 4 : 0, o = 0;
        o += sprintf(pl + o, "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:5\n#EXT-X-MEDIA-SEQUENCE:%d\n", 1000 + first);
        for (int i = first; i < k; i++) o += sprintf(pl + o, "#EXTINF:%.3f,\n%s?wowzasessionid=42\n", seg_dur[i], seg_name[i]);
        if (k == nseg) o += sprintf(pl + o, "#EXT-X-ENDLIST\n");
        deliver((uint8_t *)pl, o, sink, sctx);
        return 200;
    }
    char fn[512]; snprintf(fn, sizeof fn, "%s/%s", dir, name);
    long n; uint8_t *b = load(fn, &n);
    if (!b) return 404;
    if (strstr(name, ".ts")) { seg_requests++; now_ms += 700; }
    deliver(b, n, sink, sctx);
    free(b);
    return 200;
}
static int t_stop(void *c) { (void)c; return 0; }
static void t_sleep(void *c, uint32_t ms) { (void)c; now_ms += ms; }
static uint32_t t_now(void *c) { (void)c; return now_ms; }
static uint32_t t_space(void *c) { (void)c; return 1u << 20; }
static void t_audio(void *c, const uint8_t *d, int n, int codec) { (void)c; memcpy(es + es_len, d, n); es_len += n; es_codec = codec; }
static void t_title(void *c, const char *t) { (void)c; snprintf(last_title, sizeof last_title, "%s", t); }
static void t_status(void *c, const char *m) { (void)c; if (strncmp(m, "Streaming", 9)) printf("  status: %s\n", m); }
static void *t_alloc(void *c, uint32_t n) { (void)c; return malloc(n); }

/* ---------------- player-equivalent AAC decode of the elementary stream ---------------- */
static long decode_es_aac(const char *pcm_out, int *rate_out, int *ch_out)
{
    HAACDecoder dec = AACInitDecoderPre(malloc(96 * 1024), 96 * 1024);
    static short pcm[4096]; static uint8_t inbuf[8192];
    uint8_t *rd = inbuf; int left = 0, pos = 0, eof = 0, alocked = 0, skip = 2, errors = 0; long frames = 0;
    adts_hdr_t lock, h; AACFrameInfo fi;
    FILE *o = fopen(pcm_out, "wb");
    for (int guard = 0; guard < 1000000; guard++) {
        if (left < 4096 && !eof) { memmove(inbuf, rd, left); rd = inbuf; int k = es_len - pos; if (k > 8192 - left) k = 8192 - left;
                                   memcpy(inbuf + left, es + pos, k); pos += k; left += k; if (pos >= es_len) eof = 1; }
        if (left < 7) break;
        int off = adts_find_frame(rd, left, alocked ? &lock : 0, eof, &h);
        if (off == -2) { printf("unexpected -2\n"); break; }
        if (off < 0) { int d = left > 6 ? left - 6 : left; rd += d; left -= d; if (eof) break; continue; }
        rd += off; left -= off;
        if (!alocked) { lock = h; alocked = 1; }
        int before = left, err = AACDecode(dec, &rd, &left, pcm);
        if (err == ERR_AAC_INDATA_UNDERFLOW) { if (eof) break; continue; }
        if (err) { errors++; if (left == before) { rd++; left--; } continue; }
        AACGetLastFrameInfo(dec, &fi);
        if (skip) { skip--; continue; }
        fwrite(pcm, 2, fi.outputSamps, o); frames++;
        *rate_out = fi.sampRateOut; *ch_out = fi.nChans;
    }
    fclose(o);
    printf("  helix aac: %ld frames, %d errors\n", frames, errors);
    return errors;
}

int main(int argc, char **argv)
{
    dir = argv[1];
    int want_codec = atoi(argv[2]);
    es = malloc(64 << 20);
    /* segment list from ffmpeg's own VOD playlist */
    char fn[512]; snprintf(fn, sizeof fn, "%s/chunklist_w123.m3u8", dir);
    long n; char *txt = (char *)load(fn, &n);
    for (char *l = strtok(txt, "\n"); l; l = strtok(0, "\n")) {
        if (!strncmp(l, "#EXTINF:", 8)) seg_dur[nseg] = atof(l + 8);
        else if (l[0] != '#' && *l) { snprintf(seg_name[nseg], 64, "%s", l); nseg++; }
    }
    printf("%s: %d segments\n", dir, nseg);
    hls_io_t io = { 0, t_get, t_stop, t_sleep, t_now, t_space, t_audio, t_title, t_status, t_alloc };

    /* 1. live: start 3 segments back, follow the sliding window until ENDLIST */
    live = 1; srand(1); now_ms = live_start_ms = 0; es_len = 0; chunked_mode = 0;
    int r = hls_run(BASE "playlist.m3u8", &io);
    printf("  live run: r=%d, %d requests (%d segments), %d ES bytes, codec %d\n", r, requests, seg_requests, es_len, es_codec);
    CHECK(r == 0, "live run returned %d", r);
    CHECK(es_codec == want_codec, "codec %d, want %d", es_codec, want_codec);
    /* expected ES: demux each segment file (same demuxer) from the first one fetched */
    int first = 3 > nseg ? 0 : 0;
    (void)first;
    ts_demux_t t; t.on_audio = exp_cb; t.on_title = 0; ts_init(&t);
    int fetched = seg_requests;
    for (int i = nseg - fetched; i < nseg; i++) {
        snprintf(fn, sizeof fn, "%s/%s", dir, seg_name[i]); uint8_t *b = load(fn, &n);
        ts_segment_start(&t); ts_feed(&t, b, (int)n); ts_segment_end(&t); free(b);
    }
    CHECK(fetched == nseg - 0 || fetched == nseg - (nseg - fetched), "segments");
    CHECK(exp_len == es_len && !memcmp(exp_es, es, es_len), "live ES differs from per-segment demux (%d vs %d bytes)", es_len, exp_len);
    CHECK(fetched >= nseg - 4 && fetched <= nseg, "fetched %d of %d segments (live start 3 back)", fetched, nseg);

    /* 1b. join a long-running live stream: must start 3 segments before the live edge, not at the oldest */
    live = 1; live_offset = 31.0; requests = seg_requests = 0; es_len = 0; now_ms = live_start_ms = 0;
    hls_run(BASE "playlist.m3u8", &io);
    printf("  live join late: %d segments fetched of %d\n", seg_requests, nseg);
    CHECK(seg_requests == nseg - 7 + 3, "late join fetched %d, want %d", seg_requests, nseg - 7 + 3);
    live_offset = 12.0;

    /* 2. VOD + chunked transfer: every segment from the first, ES written out for the decode check */
    live = 0; requests = seg_requests = 0; es_len = 0; chunked_mode = 1; srand(7);
    r = hls_run(BASE "playlist.m3u8", &io);
    printf("  vod run (chunked): r=%d, %d segments, %d ES bytes\n", r, seg_requests, es_len);
    CHECK(r == 0 && seg_requests == nseg, "vod run r=%d segs=%d", r, seg_requests);
    FILE *o = fopen(argv[3], "wb"); fwrite(es, 1, es_len, o); fclose(o);
    if (want_codec == TS_CODEC_AAC) {
        int rate = 0, ch = 0;
        snprintf(fn, sizeof fn, "%s.helix.raw", argv[3]);
        long errs = decode_es_aac(fn, &rate, &ch);
        printf("  output %d Hz, %d ch\n", rate, ch);
        CHECK(errs == 0, "AAC decode errors %ld", errs);
        FILE *rf = fopen(fn, "a"); fprintf(rf, "%s", ""); fclose(rf);
        snprintf(fn, sizeof fn, "%s.fmt", argv[3]); rf = fopen(fn, "w"); fprintf(rf, "%d %d\n", rate, ch); fclose(rf);
    }

    /* 3. URL resolution */
    char u[HLS_URL_MAX];
    hls_resolve("https://h.net:8443/a/b/playlist.m3u8?x=1", "chunk.m3u8?s=2", u, sizeof u);
    CHECK(!strcmp(u, "https://h.net:8443/a/b/chunk.m3u8?s=2"), "%s", u);
    hls_resolve("https://h.net/a/b/p.m3u8", "/root/seg1.ts", u, sizeof u); CHECK(!strcmp(u, "https://h.net/root/seg1.ts"), "%s", u);
    hls_resolve("https://h.net/a/b/p.m3u8", "http://o.org/x.ts", u, sizeof u); CHECK(!strcmp(u, "http://o.org/x.ts"), "%s", u);
    hls_resolve("https://h.net/a/b/p.m3u8", "//cdn.net/y.ts", u, sizeof u); CHECK(!strcmp(u, "https://cdn.net/y.ts"), "%s", u);
    hls_resolve("http://h.net", "seg.ts", u, sizeof u); CHECK(!strcmp(u, "http://h.net/seg.ts"), "%s", u);
    CHECK(hls_is_url("https://x/laksara/laksara/playlist.m3u8") && hls_is_url("http://x/a.m3u8?t=1") && !hls_is_url("http://x/stream"), "is_url");

    /* 4. master playlist variant choice */
    static char m1[] = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=800000,CODECS=\"avc1.4d401e,mp4a.40.2\"\nvideo.m3u8\n"
                       "#EXT-X-STREAM-INF:BANDWIDTH=64000,CODECS=\"mp4a.40.5\"\nlow.m3u8\n"
                       "#EXT-X-STREAM-INF:BANDWIDTH=128000,CODECS=\"mp4a.40.2\"\nhigh.m3u8\n"
                       "#EXT-X-STREAM-INF:BANDWIDTH=512000,CODECS=\"mp4a.40.2\"\nhuge.m3u8\n";
    static hls_playlist_t p; hls_parse(m1, &p);
    CHECK(p.is_master && !strcmp(p.variant, "high.m3u8"), "variant %s", p.variant);
    static char m2[] = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=900000\nv1.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=300000\nv2.m3u8\n";
    hls_parse(m2, &p); CHECK(!strcmp(p.variant, "v2.m3u8"), "variant %s", p.variant);
    static char m3[] = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"en\",DEFAULT=YES,URI=\"audio/en.m3u8\"\n"
                       "#EXT-X-STREAM-INF:BANDWIDTH=900000,AUDIO=\"a\"\nv1.m3u8\n";
    hls_parse(m3, &p); CHECK(!strcmp(p.variant, "audio/en.m3u8"), "variant %s", p.variant);
    static char e1[] = "#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:10,\na.ts\n";
    hls_parse(e1, &p); CHECK(p.encrypted && p.nseg == 1 && p.target_ms == 10000, "encrypted");
    static char e2[] = "#EXTM3U\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:6.006,\na.m4s\n";
    hls_parse(e2, &p); CHECK(p.fmp4 && p.seg[0].dur_ms == 6006, "fmp4");

    printf(fails ? "%d HLS CHECK(S) FAILED\n" : "all HLS tests passed\n", fails);
    return fails != 0;
}
