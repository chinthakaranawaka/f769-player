/* HTTP Live Streaming client for audio (hardware independent).
 * Master playlist -> audio variant -> live media playlist -> segments -> ts_demux -> audio bytes. */
#ifndef HLS_H
#define HLS_H
#include <stdint.h>

#define HLS_URL_MAX 384
#define HLS_MAX_SEG 24

typedef void (*hls_sink_t)(void *sctx, const uint8_t *d, int n);

typedef struct {
    void *ctx;
    /* GET url, following redirects; body bytes go to sink. Returns the HTTP status (200 = ok) or a
     * negative transport error. final_url receives the URL after redirects (base for relative URIs). */
    int      (*get)(void *ctx, const char *url, hls_sink_t sink, void *sctx, char *final_url, int final_sz);
    int      (*stop)(void *ctx);                           /* nonzero: return from hls_run() now */
    void     (*sleep_ms)(void *ctx, uint32_t ms);
    uint32_t (*now_ms)(void *ctx);
    uint32_t (*space)(void *ctx);                          /* free bytes in the audio buffer */
    void     (*audio)(void *ctx, const uint8_t *d, int n, int codec);
    void     (*title)(void *ctx, const char *title);
    void     (*status)(void *ctx, const char *msg);
    void    *(*alloc)(void *ctx, uint32_t bytes);          /* called once for the playlist buffers (~22 kB) */
} hls_io_t;

typedef struct { char uri[HLS_URL_MAX]; uint32_t dur_ms; } hls_seg_t;

typedef struct {
    int      is_master;
    char     variant[HLS_URL_MAX];   /* master: chosen media playlist (as written in the playlist) */
    uint32_t target_ms;
    uint32_t first_seq;              /* sequence number of seg[0] */
    int      nseg, endlist, encrypted, fmp4;
    hls_seg_t seg[HLS_MAX_SEG];      /* the last HLS_MAX_SEG segments of the playlist */
} hls_playlist_t;

/* returns 0 when stopped by io->stop() or at the end of a finished (VOD) playlist, <0 on error
 * (the reason was passed to io->status()) */
int  hls_run(const char *url, const hls_io_t *io);
/* resolve a playlist reference against the playlist's own URL */
int  hls_resolve(const char *base, const char *ref, char *out, int outsz);
/* parse playlist text (NUL terminated, modified in place) */
void hls_parse(char *text, hls_playlist_t *pl);
int  hls_is_url(const char *url);    /* URL path ends in .m3u8 */
#endif
