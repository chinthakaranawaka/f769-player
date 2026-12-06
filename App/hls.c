#include "hls.h"
#include "ts_demux.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>

#define PLAYLIST_MAX   12288
#define MIN_SPACE      (256u * 1024u)      /* start a segment only with this much room in the buffer */
#define START_BACK     3                    /* live: begin this many segments before the newest */
#define MAX_FAILS      4

static char          *text;                /* PLAYLIST_MAX + 1 bytes, from io->alloc() */
static int            text_len, text_over;
static hls_playlist_t *plp;
#define pl (*plp)
static ts_demux_t     dmx;
static const hls_io_t *cur_io;
static uint32_t       seg_bytes;

/* ---------------------------------------------------------------- URLs */
int hls_is_url(const char *url)
{
    const char *q = strchr(url, '?'), *e = q ? q : url + strlen(url);
    return e - url >= 5 && !strncmp(e - 5, ".m3u8", 5);
}

int hls_resolve(const char *base, const char *ref, char *out, int outsz)
{
    if (!strncmp(ref, "http://", 7) || !strncmp(ref, "https://", 8)) {
        return snprintf(out, (size_t)outsz, "%s", ref) < outsz ? 0 : -1;
    }
    const char *hs = strstr(base, "://");
    if (!hs) return -1;
    const char *path = strchr(hs + 3, '/');
    int origin = path ? (int)(path - base) : (int)strlen(base);       /* "https://host:port" */
    if (ref[0] == '/' && ref[1] == '/') {                               /* scheme-relative */
        int sl = (int)(hs - base) + 1;
        return snprintf(out, (size_t)outsz, "%.*s%s", sl, base, ref) < outsz ? 0 : -1;
    }
    if (ref[0] == '/') return snprintf(out, (size_t)outsz, "%.*s%s", origin, base, ref) < outsz ? 0 : -1;
    /* relative: directory of the base path (query string removed) */
    int end = (int)strlen(base);
    const char *q = strchr(base, '?');
    if (q) end = (int)(q - base);
    int dir = end;
    while (dir > origin && base[dir - 1] != '/') dir--;
    if (dir <= origin) return snprintf(out, (size_t)outsz, "%.*s/%s", origin, base, ref) < outsz ? 0 : -1;
    return snprintf(out, (size_t)outsz, "%.*s%s", dir, base, ref) < outsz ? 0 : -1;
}

/* ---------------------------------------------------------------- playlist parsing */
static const char *attr(const char *line, const char *name, char *val, int vsz)
{
    size_t nl = strlen(name);
    for (const char *p = line; (p = strstr(p, name)); p += nl) {
        if (p != line && p[-1] != ',' && p[-1] != ':') continue;
        if (p[nl] != '=') continue;
        const char *v = p + nl + 1;
        int i = 0;
        if (*v == '"') { v++; while (*v && *v != '"' && i < vsz - 1) val[i++] = *v++; }
        else while (*v && *v != ',' && i < vsz - 1) val[i++] = *v++;
        val[i] = 0;
        return val;
    }
    return 0;
}

static uint32_t parse_ms(const char *s)          /* "10.007" -> 10007 */
{
    uint32_t ms = (uint32_t)atoi(s) * 1000u;
    const char *d = strchr(s, '.');
    if (d) { int f = 100; for (d++; isdigit((unsigned char)*d) && f; d++, f /= 10) ms += (uint32_t)(*d - '0') * (uint32_t)f; }
    return ms;
}

void hls_parse(char *t, hls_playlist_t *p)
{
    char v[64], vcodecs[96];
    long best_bw = -1;
    int best_audio_only = -1, want_uri = 0, cur_audio_only = 0;
    long cur_bw = 0;
    uint32_t next_dur = 0;
    uint32_t seq = 0, count = 0;
    char audio_media[HLS_URL_MAX] = "";
    memset(p, 0, sizeof *p);
    for (char *line = strtok(t, "\r\n"); line; line = strtok(0, "\r\n")) {
        while (*line == ' ' || *line == '\t') line++;
        if (!*line) continue;
        if (!strncmp(line, "#EXT-X-STREAM-INF:", 18)) {
            p->is_master = 1; want_uri = 1;
            cur_bw = attr(line + 18, "BANDWIDTH", v, sizeof v) ? atol(v) : 0;
            cur_audio_only = attr(line + 18, "CODECS", vcodecs, sizeof vcodecs) && strstr(vcodecs, "mp4a") &&
                             !strstr(vcodecs, "avc") && !strstr(vcodecs, "hvc") && !strstr(vcodecs, "hev");
        } else if (!strncmp(line, "#EXT-X-MEDIA:", 13)) {
            char ty[16], uri[HLS_URL_MAX];
            if (attr(line + 13, "TYPE", ty, sizeof ty) && !strcmp(ty, "AUDIO") && attr(line + 13, "URI", uri, sizeof uri)) {
                if (!audio_media[0] || (attr(line + 13, "DEFAULT", ty, sizeof ty) && !strcmp(ty, "YES")))
                    snprintf(audio_media, sizeof audio_media, "%s", uri);
            }
        } else if (!strncmp(line, "#EXT-X-TARGETDURATION:", 22)) {
            p->target_ms = (uint32_t)atoi(line + 22) * 1000u;
        } else if (!strncmp(line, "#EXT-X-MEDIA-SEQUENCE:", 22)) {
            seq = (uint32_t)strtoul(line + 22, 0, 10);
        } else if (!strncmp(line, "#EXTINF:", 8)) {
            next_dur = parse_ms(line + 8);
        } else if (!strncmp(line, "#EXT-X-ENDLIST", 14)) {
            p->endlist = 1;
        } else if (!strncmp(line, "#EXT-X-KEY:", 11)) {
            if (attr(line + 11, "METHOD", v, sizeof v) && strcmp(v, "NONE")) p->encrypted = 1;
        } else if (!strncmp(line, "#EXT-X-MAP:", 11)) {
            p->fmp4 = 1;
        } else if (line[0] == '#') {
            continue;
        } else if (want_uri) {                            /* variant URI after #EXT-X-STREAM-INF */
            want_uri = 0;
            /* prefer audio-only variants; among them the best one up to 320 kb/s, else the smallest */
            int better;
            if (best_bw < 0) better = 1;
            else if (cur_audio_only != best_audio_only) better = cur_audio_only;
            else if (cur_audio_only) better = (cur_bw <= 320000 && (best_bw > 320000 || cur_bw > best_bw)) || (best_bw > 320000 && cur_bw < best_bw);
            else better = cur_bw < best_bw;
            if (better) { best_bw = cur_bw; best_audio_only = cur_audio_only; snprintf(p->variant, sizeof p->variant, "%s", line); }
        } else if (!p->is_master) {                       /* media segment */
            if (p->nseg == HLS_MAX_SEG) {                 /* keep the newest */
                memmove(&p->seg[0], &p->seg[1], sizeof(hls_seg_t) * (HLS_MAX_SEG - 1));
                p->nseg--;
            }
            snprintf(p->seg[p->nseg].uri, sizeof p->seg[0].uri, "%s", line);
            p->seg[p->nseg].dur_ms = next_dur;
            p->nseg++;
            count++;
            next_dur = 0;
        }
    }
    if (p->is_master && audio_media[0]) snprintf(p->variant, sizeof p->variant, "%s", audio_media);
    p->first_seq = seq + (count > (uint32_t)p->nseg ? count - (uint32_t)p->nseg : 0);
    if (!p->target_ms) p->target_ms = 10000;
}

/* ---------------------------------------------------------------- fetching */
static void text_sink(void *c, const uint8_t *d, int n)
{
    (void)c;
    int k = n;
    if (text_len + k > PLAYLIST_MAX) { k = PLAYLIST_MAX - text_len; text_over = 1; }
    memcpy(text + text_len, d, (size_t)k);
    text_len += k;
}

static int fetch_playlist(const hls_io_t *io, const char *url, char *final_url)
{
    text_len = 0; text_over = 0;
    int st = io->get(io->ctx, url, text_sink, 0, final_url, HLS_URL_MAX);
    text[text_len] = 0;
    if (st != 200) return st < 0 ? st : -st;
    if (strncmp(text, "#EXTM3U", 7) && !strstr(text, "#EXT")) return -1;
    hls_parse(text, &pl);
    return 0;
}

static void dmx_audio(ts_demux_t *t, const uint8_t *d, int n, int codec) { (void)t; cur_io->audio(cur_io->ctx, d, n, codec); }
static void dmx_title(ts_demux_t *t, const char *s) { (void)t; if (cur_io->title) cur_io->title(cur_io->ctx, s); }
static void seg_sink(void *c, const uint8_t *d, int n) { (void)c; seg_bytes += (uint32_t)n; ts_feed(&dmx, d, n); }

int hls_run(const char *url, const hls_io_t *io)
{
    static char media_url[HLS_URL_MAX], final_url[HLS_URL_MAX], seg_url[HLS_URL_MAX], msg[64];
    uint32_t next_seq = 0, max_seg = 0;
    int started = 0, fails = 0, st;
    cur_io = io;
    if (!text) { text = io->alloc(io->ctx, PLAYLIST_MAX + 1); plp = io->alloc(io->ctx, sizeof(hls_playlist_t)); }
    if (!text || !plp) { io->status(io->ctx, "Out of memory for HLS"); return -1; }
    dmx.on_audio = dmx_audio; dmx.on_title = dmx_title;
    ts_init(&dmx);

    io->status(io->ctx, "Loading HLS playlist...");
    if ((st = fetch_playlist(io, url, final_url)) != 0) {
        if (st == -1) snprintf(msg, sizeof msg, "Not a valid HLS playlist");
        else if (-st >= 100) snprintf(msg, sizeof msg, "Playlist HTTP error %d", -st);
        else snprintf(msg, sizeof msg, "Playlist download failed");
        io->status(io->ctx, msg);
        return -1;
    }
    if (pl.is_master) {
        if (!pl.variant[0] || hls_resolve(final_url, pl.variant, media_url, sizeof media_url)) { io->status(io->ctx, "No usable stream in playlist"); return -1; }
        if ((st = fetch_playlist(io, media_url, final_url)) != 0 || pl.is_master) {
            snprintf(msg, sizeof msg, "Stream playlist error %d", -st);
            io->status(io->ctx, msg);
            return -1;
        }
    }
    snprintf(media_url, sizeof media_url, "%s", final_url);
    if (pl.encrypted) { io->status(io->ctx, "Encrypted HLS is not supported"); return -1; }
    if (pl.fmp4)      { io->status(io->ctx, "fMP4 HLS segments are not supported"); return -1; }
    if (!pl.nseg)     { io->status(io->ctx, "HLS playlist has no segments"); return -1; }
    io->status(io->ctx, "Streaming (HLS)");

    for (;;) {
        if (!started) {
            next_seq = pl.first_seq;
            if (!pl.endlist && pl.nseg > START_BACK) next_seq = pl.first_seq + (uint32_t)(pl.nseg - START_BACK);
            started = 1;
        }
        uint32_t last_seq = pl.first_seq + (uint32_t)pl.nseg;
        if (next_seq < pl.first_seq) next_seq = pl.first_seq;                 /* fell behind the live window */
        if (next_seq > last_seq + 2) next_seq = pl.nseg > START_BACK ? last_seq - START_BACK : pl.first_seq;   /* sequence restarted */

        int got_new = 0;
        while (next_seq < last_seq) {
            if (io->stop(io->ctx)) return 0;
            uint32_t need = 2 * max_seg > MIN_SPACE ? 2 * max_seg : MIN_SPACE;
            while (io->space(io->ctx) < need) {                               /* buffer full: let the player catch up */
                if (io->stop(io->ctx)) return 0;
                io->sleep_ms(io->ctx, 200);
            }
            hls_seg_t *sg = &pl.seg[next_seq - pl.first_seq];
            if (hls_resolve(media_url, sg->uri, seg_url, sizeof seg_url)) { next_seq++; continue; }
            seg_bytes = 0;
            ts_segment_start(&dmx);
            st = io->get(io->ctx, seg_url, seg_sink, 0, final_url, sizeof final_url);
            ts_segment_end(&dmx);
            if (io->stop(io->ctx)) return 0;
            if (dmx.error[0]) { io->status(io->ctx, dmx.error); return -1; }
            if (st == 200 && seg_bytes) {
                fails = 0; got_new = 1;
                if (seg_bytes > max_seg) max_seg = seg_bytes;
                next_seq++;
            } else {
                snprintf(msg, sizeof msg, "Segment error %d, retrying", st);
                io->status(io->ctx, msg);
                if (++fails >= MAX_FAILS) { io->status(io->ctx, "HLS segments keep failing"); return -1; }
                if (st == 404 || st == 410) next_seq++;                       /* gone from the server: skip it */
                io->sleep_ms(io->ctx, 1000);
                break;
            }
            if (fails == 0) io->status(io->ctx, "Streaming (HLS)");
        }
        if (pl.endlist && next_seq >= pl.first_seq + (uint32_t)pl.nseg) return 0;

        /* reload the live playlist: soon if we just caught up, else about half a segment later */
        uint32_t wait = got_new ? 500 : pl.target_ms / 2;
        if (wait < 500) wait = 500;
        uint32_t t0 = io->now_ms(io->ctx);
        while (io->now_ms(io->ctx) - t0 < wait) {
            if (io->stop(io->ctx)) return 0;
            io->sleep_ms(io->ctx, 100);
        }
        if ((st = fetch_playlist(io, media_url, final_url)) != 0) {
            if (++fails >= MAX_FAILS) { io->status(io->ctx, "HLS playlist keeps failing"); return -1; }
            io->sleep_ms(io->ctx, 1000);
        }
    }
}
