/* Audio extraction from HLS segments (hardware independent).
 * Handles MPEG-TS segments (PAT -> PMT -> audio PES, AAC/ADTS or MPEG audio) and packed audio
 * segments (optional ID3 tag followed by raw ADTS or MP3 frames). Song titles are taken from
 * ID3 timed metadata (TIT2/TPE1) when the stream carries it. */
#ifndef TS_DEMUX_H
#define TS_DEMUX_H
#include <stdint.h>

enum { TS_CODEC_NONE = 0, TS_CODEC_MP3 = 1, TS_CODEC_AAC = 2 };

typedef struct ts_demux {
    void (*on_audio)(struct ts_demux *t, const uint8_t *d, int n, int codec);
    void (*on_title)(struct ts_demux *t, const char *title);
    void *user;
    /* kept across segments */
    int  pmt_pid, audio_pid, meta_pid, codec;
    char error[48];                  /* set for streams that cannot be played (e.g. LATM AAC) */
    /* per segment */
    int  mode;                       /* 0 = detect, 1 = TS, 2 = packed audio */
    uint8_t pkt[188];
    int  pkt_len;
    uint8_t head[10];                /* packed audio: first bytes, to find an ID3 tag */
    int  head_len;
    uint32_t skip;                   /* packed audio: bytes of ID3 tag still to skip */
    uint8_t meta[2048];              /* one metadata PES */
    int  meta_len, meta_on;
    uint32_t packets, resyncs;
} ts_demux_t;

void ts_init(ts_demux_t *t);              /* new stream: forget PIDs */
void ts_segment_start(ts_demux_t *t);     /* each new segment */
void ts_feed(ts_demux_t *t, const uint8_t *d, int n);
void ts_segment_end(ts_demux_t *t);       /* flushes pending metadata */
#endif
