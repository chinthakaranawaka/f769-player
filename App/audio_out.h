/* Audio output: a ring of decoded blocks (in DTCM) drained by the SAI DMA interrupt.
 * The ring absorbs SD card / decoder stalls of up to AUDIO_RING_BLOCKS-1 blocks (~160 ms). */
#ifndef AUDIO_OUT_H
#define AUDIO_OUT_H
#include <stdint.h>
#include "app.h"

#define AUDIO_RING_BLOCKS 8

typedef struct {
    int16_t  pcm[AUDIO_BLOCK * 2];
    uint32_t pos_ms;                    /* playback position at the start of this block */
    uint8_t  vu[2];
    uint8_t  spectrum[SPECTRUM_BANDS];  /* published to the UI when the block is played */
} audio_blk_t;

int          audio_out_start(uint32_t rate, uint8_t volume);  /* (re)start codec + SAI, empties the ring */
audio_blk_t *audio_out_get_free(uint32_t timeout_ms);         /* next block to fill, NULL if the ring stayed full */
void         audio_out_commit(void);                          /* queue the block returned by audio_out_get_free */
void         audio_out_flush(void);                           /* drop queued blocks, output silence */
void         audio_out_set_volume(uint8_t volume);
uint32_t     audio_out_rate(void);
uint32_t     audio_out_underruns(void);
#endif
