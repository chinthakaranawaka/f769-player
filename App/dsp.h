/* Audio DSP chain: preamp -> 10-band EQ -> tone -> stereo width -> echo -> reverb -> limiter,
 * plus level meters and a log-band spectrum analyser. */
#ifndef DSP_H
#define DSP_H
#include <stdint.h>
#include "app.h"

typedef struct {
    volatile uint8_t dirty;         /* set by the UI after changing anything below */
    uint8_t eq_on;
    int8_t  eq_gain[EQ_BANDS];      /* dB, -12..+12 */
    int8_t  preamp;                 /* dB, -12..+6  */
    uint8_t tone_on, bass, treble;  /* 0..100 -> 0..+12 dB shelves at 100 Hz / 8 kHz */
    uint8_t wide_on, width;         /* 0..100 -> side gain 1.0..2.5 */
    uint8_t echo_on, echo_time, echo_fb, echo_mix;  /* 0..100 */
    uint8_t rev_on, rev_size, rev_mix;              /* 0..100 */
} dsp_params_t;

extern dsp_params_t g_dsp;
extern const uint16_t dsp_eq_freqs[EQ_BANDS];

void dsp_init(void);
void dsp_set_rate(uint32_t rate);
/* in-place, interleaved stereo float in -1..1; n = frames. Updates vu[]/spectrum[]. */
void dsp_process(float *x, int n, volatile uint8_t vu[2], volatile uint8_t *spectrum);
/* magnitude response of the EQ+tone section at f Hz, in dB (used by tests / UI curve) */
float dsp_eq_response_db(float f);
#endif
