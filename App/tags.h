/* ID3 tag reader, MP3 stream probe and album-art (JPEG) thumbnail decoder.
 * All file access goes through rd_t so the code runs on FatFs or on a PC. */
#ifndef TAGS_H
#define TAGS_H
#include <stdint.h>

typedef struct {
    int (*read)(void *ctx, uint32_t off, void *buf, uint32_t n);   /* returns bytes read */
    void *ctx;
    uint32_t size;
} rd_t;

typedef struct {
    char title[96], artist[96], album[96];
    uint32_t audio_start;        /* first byte after the ID3v2 tag */
    uint32_t audio_bytes;
    uint32_t art_off, art_size;  /* embedded picture, 0 = none */
    uint8_t  art_is_jpeg;
    uint32_t dur_ms, samplerate;
    uint16_t bitrate_kbps;
    uint8_t  channels;
    uint8_t  valid;              /* a confirmed MP3 frame was found */
    const char *format;          /* set when the file is a known non-MP3 format */
} track_meta_t;

typedef struct {
    uint16_t fmt;                /* 1 = PCM, 3 = IEEE float */
    uint16_t channels, bits, block_align;
    uint32_t rate;
    uint32_t data_off, data_size;
} wav_info_t;

void tags_read(rd_t *r, track_meta_t *m);
/* parse a RIFF/WAVE header; fills wi and title/artist/album/dur/rate in m. 0 = playable PCM,
 * otherwise *why says what is unsupported */
int  wav_read(rd_t *r, wav_info_t *wi, track_meta_t *m, const char **why);
/* decode a JPEG at off/size into a dw x dh RGB565 buffer (centre crop, nearest neighbour). 0 = ok */
int  art_decode(rd_t *r, uint32_t off, uint32_t size, uint16_t *dst, int dw, int dh);
#endif
