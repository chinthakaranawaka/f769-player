/* HTTP / SHOUTcast (ICY) response parser for MP3 and AAC radio streams, plus a raw mode used
 * for HLS playlists and segments (hardware independent). */
#ifndef ICY_H
#define ICY_H
#include <stdint.h>

typedef enum { ICY_HEADERS, ICY_BODY, ICY_PLAYLIST, ICY_REDIRECT, ICY_FAILED, ICY_HLS } icy_phase_t;
enum { ICY_CODEC_MP3 = 1, ICY_CODEC_AAC = 2 };     /* same values as TS_CODEC_* */

typedef struct icy {
    void (*on_audio)(struct icy *s, const uint8_t *d, int n);
    void (*on_title)(struct icy *s, const char *title);
    void *user;
    icy_phase_t phase;
    int   status;
    int   metaint, audio_left, meta_left, meta_len;
    int   bitrate;
    int   llen, first_line;
    char  line[256];
    char  meta[256];
    char  name[64];
    char  location[256];     /* redirect target (Location header or first URL in a playlist) */
    char  error[48];
    char  ctype[40];
    int   is_playlist;
    uint8_t raw;             /* set before the request: plain HTTP body, no ICY/content-type handling */
    uint8_t codec;           /* ICY_CODEC_* for a stream response */
    int   content_length;    /* -1 = not given */
    uint32_t body_bytes;     /* body bytes delivered so far */
    uint8_t chunked, chunk_state;
    uint32_t chunk_left;
} icy_t;

void icy_reset(icy_t *s);          /* keeps callbacks, user and raw */
int  icy_body_done(const icy_t *s);   /* the whole body (Content-Length or last chunk) arrived */
void icy_feed(icy_t *s, const uint8_t *d, int n);
/* splits "http[s]://host[:port]/path"; returns 0 on success */
int  icy_parse_url(const char *url, int *ssl, char *host, int hostsz, int *port, char *path, int pathsz);
#endif
