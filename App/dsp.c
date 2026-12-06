#include "dsp.h"
#include <math.h>
#include <string.h>

#define PI_F 3.14159265358979f
#define FFT_N 2048
#define FFT_LOG2 11
#define MAX_RATE 48000

dsp_params_t g_dsp;
const uint16_t dsp_eq_freqs[EQ_BANDS] = { 31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };

/* ---------------- biquads (transposed direct form II) ---------------- */
typedef struct { float b0, b1, b2, a1, a2; float z[2][2]; uint8_t on; } biquad_t;

static biquad_t eq[EQ_BANDS], shelf_lo, shelf_hi;
static float    fs = 44100.0f;
static dsp_params_t cur;          /* snapshot of the parameters in use */

static void bq_norm(biquad_t *q, float b0, float b1, float b2, float a0, float a1, float a2)
{ q->b0 = b0 / a0; q->b1 = b1 / a0; q->b2 = b2 / a0; q->a1 = a1 / a0; q->a2 = a2 / a0; }

static void bq_peak(biquad_t *q, float f, float gain_db, float Q)
{
    q->on = (gain_db != 0.0f) && (f < 0.45f * fs);
    if (!q->on) return;
    float A = powf(10.0f, gain_db / 40.0f), w = 2.0f * PI_F * f / fs;
    float al = sinf(w) / (2.0f * Q), c = cosf(w);
    bq_norm(q, 1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
}
static void bq_shelf(biquad_t *q, float f, float gain_db, int high)
{
    q->on = (gain_db != 0.0f) && (f < 0.45f * fs);
    if (!q->on) return;
    float A = powf(10.0f, gain_db / 40.0f), w = 2.0f * PI_F * f / fs;
    float c = cosf(w), al = sinf(w) / 2.0f * 1.41421356f, s = 2.0f * sqrtf(A) * al;
    if (!high)
        bq_norm(q, A * ((A + 1) - (A - 1) * c + s), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - s),
                (A + 1) + (A - 1) * c + s, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - s);
    else
        bq_norm(q, A * ((A + 1) + (A - 1) * c + s), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - s),
                (A + 1) - (A - 1) * c + s, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - s);
}
static void bq_run(biquad_t *q, float *x, int n)
{
    for (int ch = 0; ch < 2; ch++) {
        float z0 = q->z[ch][0], z1 = q->z[ch][1];
        float *p = x + ch;
        for (int i = 0; i < n; i++, p += 2) {
            float in = *p, out = q->b0 * in + z0;
            z0 = q->b1 * in - q->a1 * out + z1;
            z1 = q->b2 * in - q->a2 * out;
            *p = out;
        }
        /* flush denormals / tiny residue */
        if (fabsf(z0) < 1e-20f) z0 = 0;
        if (fabsf(z1) < 1e-20f) z1 = 0;
        q->z[ch][0] = z0; q->z[ch][1] = z1;
    }
}
static float bq_mag_db(const biquad_t *q, float f)
{
    if (!q->on) return 0.0f;
    float w = 2.0f * PI_F * f / fs, c1 = cosf(w), s1 = sinf(w), c2 = cosf(2 * w), s2 = sinf(2 * w);
    float nr = q->b0 + q->b1 * c1 + q->b2 * c2, ni = -q->b1 * s1 - q->b2 * s2;
    float dr = 1 + q->a1 * c1 + q->a2 * c2,     di = -q->a1 * s1 - q->a2 * s2;
    return 10.0f * log10f((nr * nr + ni * ni) / (dr * dr + di * di));
}

/* ---------------- echo ---------------- */
#define ECHO_MAX (MAX_RATE * 6 / 10)          /* 0.6 s */
static float *echo_buf;                        /* interleaved stereo */
static int    echo_pos, echo_len;
static float  echo_fb, echo_mix;

/* ---------------- reverb (Freeverb style, 4 combs + 2 allpasses per channel) ---------------- */
#define N_COMB 4
#define N_AP   2
static const uint16_t comb_tune[N_COMB] = { 1116, 1188, 1277, 1356 };
static const uint16_t ap_tune[N_AP]     = { 556, 441 };
#define STEREO_SPREAD 23
typedef struct { float *buf; int len, pos; float store; } delay_t;
static delay_t comb[2][N_COMB], ap[2][N_AP];
static float  *rev_mem;
static float   rev_fb, rev_damp, rev_wet;
#define REV_MEM_FLOATS 16384

/* ---------------- limiter / meters / spectrum ---------------- */
static float lim_gain = 1.0f, lim_release;
static float pre_gain = 1.0f, side_gain = 1.0f;
static float vu_hold[2];

static float fft_re[FFT_N], fft_im[FFT_N], fft_win[FFT_N], fft_cos[FFT_N / 2], fft_sin[FFT_N / 2];
static float mono_hist[FFT_N];
static int   mono_pos;
static uint16_t bitrev[FFT_N];
static float band_bin[SPECTRUM_BANDS + 1];     /* fractional FFT bin of each band edge */

static void rev_layout(void)
{
    float *p = rev_mem;
    float k = fs / 44100.0f;
    for (int ch = 0; ch < 2; ch++) {
        for (int i = 0; i < N_COMB; i++) {
            delay_t *d = &comb[ch][i];
            d->len = (int)((comb_tune[i] + ch * STEREO_SPREAD) * k); d->buf = p; p += d->len; d->pos = 0; d->store = 0;
        }
        for (int i = 0; i < N_AP; i++) {
            delay_t *d = &ap[ch][i];
            d->len = (int)((ap_tune[i] + ch * STEREO_SPREAD) * k); d->buf = p; p += d->len; d->pos = 0; d->store = 0;
        }
    }
    memset(rev_mem, 0, REV_MEM_FLOATS * sizeof(float));
}

static void apply_params(void)
{
    cur = g_dsp;
    cur.dirty = 0;
    for (int i = 0; i < EQ_BANDS; i++)
        bq_peak(&eq[i], dsp_eq_freqs[i], cur.eq_on ? cur.eq_gain[i] : 0, 1.41f);
    bq_shelf(&shelf_lo, 100.0f,  cur.tone_on ? cur.bass   * 0.12f : 0, 0);
    bq_shelf(&shelf_hi, 8000.0f, cur.tone_on ? cur.treble * 0.12f : 0, 1);
    pre_gain  = cur.eq_on ? powf(10.0f, cur.preamp / 20.0f) : 1.0f;
    side_gain = cur.wide_on ? 1.0f + cur.width * 0.015f : 1.0f;
    echo_len  = (int)(fs * (0.05f + cur.echo_time * 0.0045f));
    if (echo_len > ECHO_MAX) echo_len = ECHO_MAX;
    if (echo_pos >= echo_len) echo_pos = 0;
    echo_fb   = cur.echo_fb * 0.0085f;
    echo_mix  = cur.echo_mix * 0.007f;
    rev_fb    = 0.72f + cur.rev_size * 0.0022f;      /* RT60 roughly 0.3 .. 3 s */
    rev_damp  = 0.25f;
    rev_wet   = cur.rev_mix * 0.01f;
}

void dsp_set_rate(uint32_t rate)
{
    if (rate < 8000) rate = 8000;
    if (rate > MAX_RATE) rate = MAX_RATE;
    fs = (float)rate;
    memset(echo_buf, 0, ECHO_MAX * 2 * sizeof(float));
    echo_pos = 0;
    rev_layout();
    for (int i = 0; i < EQ_BANDS; i++) memset(eq[i].z, 0, sizeof eq[i].z);
    memset(shelf_lo.z, 0, sizeof shelf_lo.z);
    memset(shelf_hi.z, 0, sizeof shelf_hi.z);
    lim_release = 1.0f - expf(-1.0f / (0.25f * fs));          /* 250 ms release */
    /* spectrum band edges: 40 Hz .. 16 kHz (or Nyquist), log spaced */
    float f_hi = fs * 0.45f < 16000.0f ? fs * 0.45f : 16000.0f, f_lo = 40.0f;
    for (int b = 0; b <= SPECTRUM_BANDS; b++)
        band_bin[b] = f_lo * powf(f_hi / f_lo, (float)b / SPECTRUM_BANDS) * FFT_N / fs;
    apply_params();
}

void dsp_init(void)
{
    echo_buf = sdram_alloc(ECHO_MAX * 2 * sizeof(float));
    rev_mem  = sdram_alloc(REV_MEM_FLOATS * sizeof(float));
    for (int i = 0; i < FFT_N; i++) {
        fft_win[i] = 0.5f - 0.5f * cosf(2.0f * PI_F * i / (FFT_N - 1));
        unsigned r = 0;
        for (int b = 0; b < FFT_LOG2; b++) if (i & (1 << b)) r |= 1u << (FFT_LOG2 - 1 - b);
        bitrev[i] = (uint16_t)r;
    }
    for (int i = 0; i < FFT_N / 2; i++) {
        fft_cos[i] = cosf(2.0f * PI_F * i / FFT_N);
        fft_sin[i] = sinf(2.0f * PI_F * i / FFT_N);
    }
    dsp_set_rate(44100);
}

float dsp_eq_response_db(float f)
{
    float db = 20.0f * log10f(pre_gain);
    for (int i = 0; i < EQ_BANDS; i++) db += bq_mag_db(&eq[i], f);
    return db + bq_mag_db(&shelf_lo, f) + bq_mag_db(&shelf_hi, f);
}

static void fft_run(void)
{
    for (int len = 2, step = FFT_N / 2; len <= FFT_N; len <<= 1, step >>= 1) {
        int half = len >> 1;
        for (int i = 0; i < FFT_N; i += len) {
            for (int j = 0, k = 0; j < half; j++, k += step) {
                float wr = fft_cos[k], wi = -fft_sin[k];
                float *ar = &fft_re[i + j], *ai = &fft_im[i + j], *br = ar + half, *bi = ai + half;
                float tr = *br * wr - *bi * wi, ti = *br * wi + *bi * wr;
                *br = *ar - tr; *bi = *ai - ti; *ar += tr; *ai += ti;
            }
        }
    }
}

static uint8_t db_to_u8(float db, float floor_db)
{
    float v = (db - floor_db) / (-floor_db) * 255.0f;
    return v <= 0 ? 0 : v >= 255.0f ? 255 : (uint8_t)v;
}

static void spectrum_update(volatile uint8_t *out)
{
    /* newest sample is at mono_pos-1; unroll the history into bit-reversed order with the window */
    for (int i = 0; i < FFT_N; i++) {
        float v = mono_hist[(mono_pos + i) & (FFT_N - 1)] * fft_win[i];
        fft_re[bitrev[i]] = v; fft_im[bitrev[i]] = 0.0f;
    }
    fft_run();
    for (int i = 1; i < FFT_N / 2; i++)                       /* reuse fft_re as magnitude^2 */
        fft_re[i] = fft_re[i] * fft_re[i] + fft_im[i] * fft_im[i];
    const float ref = (FFT_N / 4.0f) * (FFT_N / 4.0f);         /* full-scale sine through a Hann window */
    for (int b = 0; b < SPECTRUM_BANDS; b++) {
        float lo = band_bin[b], hi = band_bin[b + 1], p;
        int ilo = (int)ceilf(lo), ihi = (int)floorf(hi);
        if (ihi >= FFT_N / 2) ihi = FFT_N / 2 - 1;
        if (ihi < ilo) {                                       /* band narrower than one bin: interpolate */
            float c = 0.5f * (lo + hi); int i0 = (int)c; float fr = c - i0;
            if (i0 < 1) { i0 = 1; fr = 0; }
            if (i0 >= FFT_N / 2 - 1) { i0 = FFT_N / 2 - 2; fr = 1; }
            p = fft_re[i0] * (1 - fr) + fft_re[i0 + 1] * fr;
        } else {
            p = 0;
            for (int i = ilo < 1 ? 1 : ilo; i <= ihi; i++) if (fft_re[i] > p) p = fft_re[i];
        }
        out[b] = db_to_u8(10.0f * log10f(p / ref + 1e-12f), -72.0f);
    }
}

void dsp_process(float *x, int n, volatile uint8_t vu[2], volatile uint8_t *spectrum)
{
    if (g_dsp.dirty) apply_params();

    if (pre_gain != 1.0f) for (int i = 0; i < 2 * n; i++) x[i] *= pre_gain;
    for (int i = 0; i < EQ_BANDS; i++) if (eq[i].on) bq_run(&eq[i], x, n);
    if (shelf_lo.on) bq_run(&shelf_lo, x, n);
    if (shelf_hi.on) bq_run(&shelf_hi, x, n);

    if (side_gain != 1.0f)
        for (int i = 0; i < n; i++) {
            float m = 0.5f * (x[2 * i] + x[2 * i + 1]), s = 0.5f * (x[2 * i] - x[2 * i + 1]) * side_gain;
            x[2 * i] = m + s; x[2 * i + 1] = m - s;
        }

    if (cur.echo_on) {
        for (int i = 0; i < n; i++) {
            float *d = &echo_buf[2 * echo_pos];
            float dl = d[0], dr = d[1];
            d[0] = x[2 * i]     + dr * echo_fb;                /* cross feedback gives a ping-pong feel */
            d[1] = x[2 * i + 1] + dl * echo_fb;
            x[2 * i]     += dl * echo_mix;
            x[2 * i + 1] += dr * echo_mix;
            if (++echo_pos >= echo_len) echo_pos = 0;
        }
    }

    if (cur.rev_on) {
        for (int i = 0; i < n; i++) {
            float in = (x[2 * i] + x[2 * i + 1]) * 0.03f;
            for (int ch = 0; ch < 2; ch++) {
                float acc = 0;
                for (int c = 0; c < N_COMB; c++) {
                    delay_t *d = &comb[ch][c];
                    float y = d->buf[d->pos];
                    d->store = y * (1.0f - rev_damp) + d->store * rev_damp;
                    d->buf[d->pos] = in + d->store * rev_fb;
                    if (++d->pos >= d->len) d->pos = 0;
                    acc += y;
                }
                for (int a = 0; a < N_AP; a++) {
                    delay_t *d = &ap[ch][a];
                    float b = d->buf[d->pos], y = b - acc;
                    d->buf[d->pos] = acc + b * 0.5f;
                    if (++d->pos >= d->len) d->pos = 0;
                    acc = y;
                }
                x[2 * i + ch] += acc * rev_wet * 1.5f;
            }
        }
    }

    /* peak limiter (instant attack, slow release) keeps EQ/effect boosts from clipping */
    float pk[2] = { 0, 0 }, g = lim_gain;
    for (int i = 0; i < n; i++) {
        float l = x[2 * i], r = x[2 * i + 1];
        float a = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
        if (a * g > 0.98f) g = 0.98f / a; else g += (1.0f - g) * lim_release;
        l *= g; r *= g;
        x[2 * i] = l; x[2 * i + 1] = r;
        if (fabsf(l) > pk[0]) pk[0] = fabsf(l);
        if (fabsf(r) > pk[1]) pk[1] = fabsf(r);
        mono_hist[mono_pos] = 0.5f * (l + r);
        mono_pos = (mono_pos + 1) & (FFT_N - 1);
    }
    lim_gain = g;

    for (int ch = 0; ch < 2; ch++) {
        vu_hold[ch] *= 0.80f;                                   /* ballistic decay */
        if (pk[ch] > vu_hold[ch]) vu_hold[ch] = pk[ch];
        vu[ch] = db_to_u8(20.0f * log10f(vu_hold[ch] + 1e-9f), -48.0f);
    }
    spectrum_update(spectrum);
}
