/* Player task: owns the SD card, the MP3 decoder, the DSP chain and the audio output.
 *
 *   file / stream FIFO -> Helix MP3 or AAC (radio) -> PCM staging -> DSP -> SAI DMA buffer
 */
#include "app.h"
#include "dsp.h"
#include "fifo.h"
#include "tags.h"
#include "mp3_sync.h"
#include "audio_out.h"
#include "mp3dec.h"
#include "aac_sync.h"
#include "icy.h"
/* Helix AAC: its header wants a platform define; the generic C build is selected with ESP_PLATFORM */
#define ESP_PLATFORM
#include "aacdec.h"
#undef ESP_PLATFORM
#include "ff.h"
#include "stm32f7xx_hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define INBUF_SIZE   8192
#define MIN_FRAME    1500           /* bytes that always contain one whole MP3 frame */
#define STAGE_FRAMES (AUDIO_BLOCK + 1152 * 4)

typedef struct { uint8_t cmd; int32_t arg; } cmd_t;

fifo_t            g_stream_fifo;
volatile uint8_t  g_stream_flush;     /* network task asks us to drop buffered stream data */
volatile uint8_t  g_stream_codec = ICY_CODEC_MP3;   /* format of the bytes in the stream FIFO */
uint16_t         *g_art_px;

static QueueHandle_t cmd_q;
static HMP3Decoder   dec;
static FIL           fil;
static uint8_t       file_open;
static uint8_t       inbuf[INBUF_SIZE];
static uint8_t      *rd = inbuf;
static int           left;
static uint8_t       src_eof;
static int16_t       stage[STAGE_FRAMES * 2];
static int           stage_frames;
static int16_t       last_s[2];
static float         fblk[AUDIO_BLOCK * 2];
static uint16_t     *art_tmp;
static uint64_t      frames_out;
static uint32_t      base_ms;
static uint32_t      audio_start, audio_bytes;
static uint8_t       skip_frames;
static uint8_t       applied_volume;
static float         fade = 0.0f;     /* current output gain, ramps towards 1 while playing */
static int           open_failures;
static uint32_t      decode_errors;
static wav_info_t    wav;             /* valid while g_app.is_wav */
static uint32_t      wav_left;        /* bytes of PCM data still to read */
static mp3_hdr_t     lock;            /* stream format, set by the first confirmed frame */
static uint8_t       locked;
static uint32_t      junk_bytes;      /* bytes skipped since the last good frame */
#define MAX_JUNK     (96u * 1024u)    /* give up on a file after this much undecodable data */
static uint32_t      blocks_made, worst_block_cyc, worst_read_cyc;
static int16_t       pcm[2048 * 2];   /* one decoded frame: MP3 1152 or HE-AAC 2048 samples per channel */
static HAACDecoder   aac;
#define AAC_MEM      (96u * 1024u)    /* decoder state incl. SBR, in SDRAM */
#define AAC_MIN      3200             /* bytes that always contain one whole stereo AAC frame */
static adts_hdr_t    alock;
static uint8_t       alocked;

/* Helix AAC calls these only from AACInitDecoder(); AACInitDecoderPre() is used instead */
void *helix_malloc(int size) { return sdram_alloc((size_t)size); }
void  helix_free(void *p)     { (void)p; }
extern volatile uint32_t g_sd_errors, g_sd_retries;

void app_cmd(uint8_t cmd, int32_t arg)
{
    cmd_t c = { cmd, arg };
    if (cmd_q) xQueueSend(cmd_q, &c, 0);
}

/* ---------------------------------------------------------------- file access for tags.c */
static int fil_read(void *ctx, uint32_t off, void *buf, uint32_t n)
{
    UINT got = 0;
    if (f_lseek((FIL *)ctx, off) != FR_OK) return 0;
    f_read((FIL *)ctx, buf, n, &got);
    return (int)got;
}

/* ---------------------------------------------------------------- output helpers */
static void set_rate(uint32_t rate)
{
    if (rate == audio_out_rate()) return;
    audio_out_start(rate, g_app.volume);
    applied_volume = g_app.volume;
    dsp_set_rate(rate);
}

/* drop queued audio before a track change / seek / long SD operation; the ISR plays silence meanwhile */
static void quiesce(void)
{
    audio_out_flush();
    fade = 0.0f;
}

static void reset_decode(void)
{
    rd = inbuf; left = 0; src_eof = 0; stage_frames = 0; skip_frames = 2;
    locked = 0; junk_bytes = 0; alocked = 0;
    last_s[0] = last_s[1] = 0;
    if (aac) AACFlushCodec(aac);
}

/* ---------------------------------------------------------------- decoding */
static void fill_input(void)
{
    if (left >= INBUF_SIZE / 2 || src_eof) return;
    memmove(inbuf, rd, (size_t)left);
    rd = inbuf;
    UINT got = 0, space = (UINT)(INBUF_SIZE - left);
    if (g_app.mode == MODE_FILE) {
        uint32_t t0 = DWT->CYCCNT;
        if (f_read(&fil, inbuf + left, space, &got) != FR_OK || got < space) src_eof = 1;
        t0 = DWT->CYCCNT - t0;
        if (t0 > worst_read_cyc) worst_read_cyc = t0;
    } else {
        got = fifo_read(&g_stream_fifo, inbuf + left, space);
    }
    left += (int)got;
}

/* append one decoded frame (n samples per channel) to the staging buffer, upsampling 12/24 kHz */
static void stage_pcm(const int16_t *f, int n, int nch, int up)
{
    if (stage_frames + n * up > STAGE_FRAMES) n = (STAGE_FRAMES - stage_frames) / up;
    int16_t *d = stage + stage_frames * 2;
    for (int i = 0; i < n; i++) {
        int16_t l = nch == 2 ? f[2 * i] : f[i];
        int16_t r = nch == 2 ? f[2 * i + 1] : f[i];
        for (int k = 1; k <= up; k++) {
            *d++ = (int16_t)(last_s[0] + (l - last_s[0]) * k / up);
            *d++ = (int16_t)(last_s[1] + (r - last_s[1]) * k / up);
        }
        last_s[0] = l; last_s[1] = r;
    }
    stage_frames += n * up;
}

/* AAC (ADTS) from the stream FIFO: same contract as decode_frame() */
static int decode_aac(void)
{
    adts_hdr_t h;
    AACFrameInfo fi;
    fill_input();
    if (left < AAC_MIN && !src_eof) return -2;
    if (left < 7) return -1;
    int off = adts_find_frame(rd, left, alocked ? &alock : 0, src_eof, &h);
    if (off == -2) return -2;
    if (off < 0) {
        int drop = left > 6 ? left - 6 : left;
        junk_bytes += (uint32_t)drop; rd += drop; left -= drop;
        return src_eof ? -1 : 0;
    }
    junk_bytes += (uint32_t)off;
    rd += off; left -= off;
    if (!alocked) {
        alock = h; alocked = 1;
        app_log("play: AAC stream, %lu Hz core, %u ch, profile %u\r\n", (unsigned long)h.rate, (unsigned)h.channels, (unsigned)h.profile);
    }
    int before = left;
    int err = AACDecode(aac, &rd, &left, pcm);
    if (err == ERR_AAC_INDATA_UNDERFLOW) return src_eof ? -1 : 0;
    if (err != ERR_AAC_NONE) {
        decode_errors++;
        if (left == before) { rd++; left--; junk_bytes++; }
        return 0;
    }
    AACGetLastFrameInfo(aac, &fi);
    if (fi.outputSamps <= 0 || fi.nChans < 1 || fi.nChans > 2) return 0;
    junk_bytes = 0;
    if (skip_frames) { skip_frames--; return 0; }       /* first frames: SBR may not be detected yet */

    int up = fi.sampRateOut == 24000 ? 2 : fi.sampRateOut == 12000 ? 4 : 1;
    uint32_t rate = (uint32_t)fi.sampRateOut * (uint32_t)up;
    if (rate != 8000 && rate != 11025 && rate != 16000 && rate != 22050 && rate != 32000 &&
        rate != 44100 && rate != 48000 && rate != 96000) { decode_errors++; return 0; }     /* codec cannot play it */
    if (rate != audio_out_rate()) { quiesce(); set_rate(rate); }
    g_app.samplerate = (uint32_t)fi.sampRateOut;
    g_app.channels = (uint8_t)fi.nChans;
    g_app.bitrate_kbps = (uint16_t)(fi.bitRate / 1000);
    const char *cn = fi.sampRateOut != fi.sampRateCore ? "HE-AAC" : "AAC";
    if (strcmp(g_app.codec, cn)) app_str_set(g_app.codec, sizeof g_app.codec, cn);
    stage_pcm(pcm, fi.outputSamps / fi.nChans, fi.nChans, up);
    return 1;
}

/* returns 1 = frame decoded, 0 = try again, -1 = end of source, -2 = waiting for stream data */
static int decode_frame(void)
{
    MP3FrameInfo fi;
    mp3_hdr_t h;
    if (g_app.mode == MODE_RADIO && g_stream_codec == ICY_CODEC_AAC) return decode_aac();
    fill_input();
    if (left < MIN_FRAME && !src_eof) return -2;
    if (left < 4) return -1;
    if (g_app.mode == MODE_FILE && junk_bytes > MAX_JUNK) {
        app_log("play: no decodable MP3 data, skipping file\r\n");
        return -1;
    }
    int off = mp3_find_frame(rd, left, locked ? &lock : 0, src_eof, &h);
    if (off == -2) return -2;
    if (off < 0) {                                     /* nothing usable here: keep the tail, read more */
        int drop = left > 3 ? left - 3 : left;
        junk_bytes += (uint32_t)drop; rd += drop; left -= drop;
        return src_eof ? -1 : 0;
    }
    junk_bytes += (uint32_t)off;
    rd += off; left -= off;
    if (!locked) {
        lock = h; locked = 1;
        app_log("play: stream %lu Hz, %s, MPEG-%s\r\n", (unsigned long)h.rate, h.mono ? "mono" : "stereo",
                h.ver == 3 ? "1" : h.ver == 2 ? "2" : "2.5");
    }

    int before = left;
    int err = MP3Decode(dec, &rd, &left, pcm, 0);
    if (err == ERR_MP3_INDATA_UNDERFLOW) return src_eof ? -1 : 0;
    if (err != ERR_MP3_NONE) {                         /* corrupt frame or bit reservoir not filled yet */
        decode_errors++;
        if (left == before) { rd++; left--; junk_bytes++; }
        return 0;
    }
    MP3GetLastFrameInfo(dec, &fi);
    if (fi.outputSamps <= 0 || fi.nChans < 1 || (uint32_t)fi.samprate != lock.rate) return 0;
    junk_bytes = 0;
    if (skip_frames) { skip_frames--; return 0; }

    int n = fi.outputSamps / fi.nChans;
    /* the codec has no 12/24 kHz modes: interpolate those up to 48 kHz */
    int up = fi.samprate == 24000 ? 2 : fi.samprate == 12000 ? 4 : 1;
    uint32_t rate = (uint32_t)fi.samprate * (uint32_t)up;
    if (rate != audio_out_rate()) { quiesce(); set_rate(rate); }
    g_app.samplerate = (uint32_t)fi.samprate;
    g_app.channels = (uint8_t)fi.nChans;
    if (g_app.mode == MODE_RADIO || !g_app.bitrate_kbps) g_app.bitrate_kbps = (uint16_t)(fi.bitrate / 1000);

    if (g_app.mode == MODE_RADIO && strcmp(g_app.codec, "MP3")) app_str_set(g_app.codec, sizeof g_app.codec, "MP3");
    stage_pcm(pcm, n, fi.nChans, up);
    return 1;
}

/* WAV: read up to 1152 PCM frames into the staging buffer. 1 = ok, -1 = end of data */
static int wav_frames(void)
{
    static uint8_t raw[1152 * 8];
    uint32_t want = 1152u * wav.block_align;
    if (want > sizeof raw) want = sizeof raw - sizeof raw % wav.block_align;
    if (want > wav_left) want = wav_left;
    if (!want) return -1;
    UINT got = 0;
    uint32_t t0 = DWT->CYCCNT;
    if (f_read(&fil, raw, want, &got) != FR_OK || got == 0) { wav_left = 0; return -1; }
    t0 = DWT->CYCCNT - t0;
    if (t0 > worst_read_cyc) worst_read_cyc = t0;
    got -= got % wav.block_align;
    wav_left -= got;
    int n = (int)(got / wav.block_align);
    int up = wav.rate == 24000 ? 2 : wav.rate == 12000 ? 4 : 1;     /* codec has no 12/24 kHz modes */
    if (stage_frames + n * up > STAGE_FRAMES) n = (STAGE_FRAMES - stage_frames) / up;
    int16_t *d = stage + stage_frames * 2;
    const uint8_t *s = raw;
    int bps = wav.bits / 8;
    for (int i = 0; i < n; i++) {
        int16_t v[2];
        for (int c = 0; c < wav.channels; c++, s += bps) {
            if (wav.fmt == 3) {                                   /* 32-bit float */
                float f; memcpy(&f, s, 4);
                f = f > 1.0f ? 1.0f : f < -1.0f ? -1.0f : f;
                v[c] = (int16_t)(f * 32767.0f);
            } else if (bps == 1) v[c] = (int16_t)((s[0] - 128) << 8);   /* 8-bit is unsigned */
            else v[c] = (int16_t)(s[bps - 2] | (s[bps - 1] << 8));         /* top 16 bits, little endian */
        }
        if (wav.channels == 1) v[1] = v[0];
        for (int k = 1; k <= up; k++) {
            *d++ = (int16_t)(last_s[0] + (v[0] - last_s[0]) * k / up);
            *d++ = (int16_t)(last_s[1] + (v[1] - last_s[1]) * k / up);
        }
        last_s[0] = v[0]; last_s[1] = v[1];
    }
    stage_frames += n * up;
    return 1;
}

/* ---------------------------------------------------------------- transport */
static void close_source(void)
{
    if (file_open) { f_close(&fil); file_open = 0; }
    if (g_app.mode == MODE_RADIO) net_cmd(NETCMD_STOP, 0);
    g_app.mode = MODE_IDLE; g_app.state = PS_STOPPED; g_app.is_wav = 0;
    g_app.pos_ms = 0; g_app.dur_ms = 0; g_app.bitrate_kbps = 0; g_app.buffer_pct = 0;
    base_ms = 0; frames_out = 0;
}

static void maybe_save(void)
{
    if (g_app.save_req && g_app.sd_ok) { g_app.save_req = 0; cfg_save(); }
}

static int open_track(int idx)
{
    static track_meta_t m;
    quiesce();
    close_source();
    maybe_save();
    if (idx < 0 || idx >= lib_count()) return -1;
    if (f_open(&fil, lib_path(idx), FA_READ) != FR_OK) return -1;
    file_open = 1;

    rd_t r = { fil_read, &fil, f_size(&fil) };
    tags_read(&r, &m);
    const char *why = 0;
    int is_wav = m.format && !strcmp(m.format, "WAV/RIFF");
    if (is_wav) {
        char t[96], a[96], al[96];                        /* keep any ID3 text, let WAV INFO fill the gaps */
        memcpy(t, m.title, sizeof t); memcpy(a, m.artist, sizeof a); memcpy(al, m.album, sizeof al);
        memset(m.title, 0, sizeof m.title); memset(m.artist, 0, sizeof m.artist); memset(m.album, 0, sizeof m.album);
        if (wav_read(&r, &wav, &m, &why) != 0) m.valid = 0;
        if (t[0]) memcpy(m.title, t, sizeof t);
        if (a[0]) memcpy(m.artist, a, sizeof a);
        if (al[0]) memcpy(m.album, al, sizeof al);
        m.art_size = 0;
    } else if (m.format) {
        why = m.format;
    } else if (!m.valid) {
        why = "not a valid MP3 file";
    }
    if (why || !m.valid) {
        if (!why) why = "not playable";
        app_log("play: %s is %s, skipping\r\n", lib_name(idx), why);
        char note[STR_MAX];
        snprintf(note, sizeof note, "%s: %s", lib_name(idx), why);
        app_str_set(g_app.notice, sizeof g_app.notice, note);
        f_close(&fil); file_open = 0;
        return -1;
    }
    g_app.notice[0] = 0;
    g_app.is_wav = (uint8_t)is_wav;
    app_str_set(g_app.codec, sizeof g_app.codec, is_wav ? "WAV" : "MP3");
    if (!m.title[0]) {                                   /* no tag: use the file name without ".mp3" */
        snprintf(m.title, sizeof m.title, "%s", lib_name(idx));
        size_t l = strlen(m.title);
        if (l > 4) m.title[l - 4] = 0;
        for (char *c = m.title; *c; c++) if ((unsigned char)*c >= 0x80) *c = '?';   /* FAT code page, not UTF-8 */
    }
    int art = 0;
    if (m.art_size && m.art_is_jpeg && art_decode(&r, m.art_off, m.art_size, art_tmp, ART_W, ART_H) == 0) {
        memcpy(g_art_px, art_tmp, ART_W * ART_H * 2);
        art = 1;
    }
    app_str_set(g_app.title, STR_MAX, m.title);
    app_str_set(g_app.artist, STR_MAX, m.artist);
    app_str_set(g_app.album, STR_MAX, m.album);
    g_app.art_valid = (uint8_t)art; g_app.art_seq++;
    g_app.dur_ms = m.dur_ms; g_app.bitrate_kbps = m.bitrate_kbps;
    g_app.samplerate = m.samplerate; g_app.channels = m.channels;
    audio_start = m.audio_start; audio_bytes = m.audio_bytes;
    f_lseek(&fil, audio_start);

    reset_decode();
    skip_frames = 0;
    wav_left = audio_bytes;
    frames_out = 0; base_ms = 0;
    if (is_wav) {                                         /* PCM: set the codec rate now */
        uint32_t rate = wav.rate == 24000 ? 48000 : wav.rate == 12000 ? 48000 : wav.rate;
        if (rate != audio_out_rate()) set_rate(rate);
    }
    app_log("play: %s  (%s, %lu Hz, %u kbps, %u ch, %lu s)\r\n", lib_name(idx), is_wav ? "WAV" : "MP3", (unsigned long)m.samplerate,
            (unsigned)m.bitrate_kbps, (unsigned)m.channels, (unsigned long)(m.dur_ms / 1000));
    g_app.track = (int16_t)idx; g_app.station = -1;
    g_app.mode = MODE_FILE; g_app.state = PS_PLAYING;
    g_app.meta_seq++;
    return 0;
}

/* explicit: the user picked this file, so do not jump to a different one if it fails */
static void play_track(int idx, int explicit_pick)
{
    int n = lib_count();
    if (n <= 0) return;
    int tries = explicit_pick ? 1 : (n < 8 ? n : 8);
    for (open_failures = 0; open_failures < tries; open_failures++) {    /* auto-advance skips unreadable files */
        idx = ((idx % n) + n) % n;
        if (open_track(idx) == 0) return;
        idx++;
    }
    g_app.meta_seq++;                                     /* show the notice */
}

static void play_station(int idx)
{
    if (idx < 0 || idx >= g_cfg.n_stations) return;
    g_app.notice[0] = 0;
    quiesce();
    close_source();
    maybe_save();
    reset_decode();
    frames_out = 0; base_ms = 0;
    app_str_set(g_app.title, STR_MAX, g_cfg.stations[idx].name);
    app_str_set(g_app.artist, STR_MAX, "");
    app_str_set(g_app.album, STR_MAX, "Internet radio");
    app_str_set(g_app.codec, sizeof g_app.codec, "");
    g_app.art_valid = 0; g_app.art_seq++;
    g_app.station = (int16_t)idx; g_app.track = -1;
    g_app.mode = MODE_RADIO; g_app.state = PS_BUFFERING;
    g_app.meta_seq++;
    net_cmd(NETCMD_PLAY, idx);
}

static void step(int dir, int auto_advance)
{
    if (g_app.mode == MODE_RADIO) {
        int n = g_cfg.n_stations;
        if (n > 0) play_station(((g_app.station + dir) % n + n) % n);
        return;
    }
    int n = lib_count(), idx = g_app.track;
    if (n <= 0) return;
    if (auto_advance && g_app.repeat == 2) { play_track(idx, 0); return; }
    if (g_app.shuffle && n > 1) { int j; do j = rand() % n; while (j == idx); idx = j; }
    else idx += dir;
    if (auto_advance && idx >= n && g_app.repeat == 0) { quiesce(); close_source(); g_app.meta_seq++; return; }
    play_track(idx, 0);
}

static void seek_to(int permille)
{
    if (g_app.mode != MODE_FILE || !file_open) return;
    if (permille < 0) permille = 0;
    if (permille > 995) permille = 995;
    quiesce();
    uint32_t off = (uint32_t)((uint64_t)audio_bytes * (uint32_t)permille / 1000);
    if (g_app.is_wav) { off -= off % wav.block_align; wav_left = audio_bytes - off; }
    f_lseek(&fil, audio_start + off);
    reset_decode();
    frames_out = 0;
    base_ms = (uint32_t)((uint64_t)g_app.dur_ms * (uint32_t)permille / 1000);
    g_app.pos_ms = base_ms;
}

static void handle_cmd(const cmd_t *c)
{
    switch (c->cmd) {
    case CMD_PLAY_TRACK:   play_track(c->arg, 1); break;
    case CMD_PLAY_STATION: play_station(c->arg); break;
    case CMD_NEXT:         step(+1, 0); break;
    case CMD_PREV:
        if (g_app.mode == MODE_FILE && g_app.pos_ms > 4000) seek_to(0); else step(-1, 0);
        break;
    case CMD_SEEK:         seek_to(c->arg); break;
    case CMD_STOP:         quiesce(); close_source(); g_app.meta_seq++; maybe_save(); break;
    case CMD_TOGGLE:
        if (g_app.state == PS_PLAYING || g_app.state == PS_BUFFERING) {
            if (g_app.mode == MODE_RADIO) { quiesce(); close_source(); g_app.meta_seq++; }   /* live stream: pause = stop */
            else g_app.state = PS_PAUSED;
        } else if (g_app.state == PS_PAUSED) g_app.state = PS_PLAYING;
        else if (g_app.station >= 0) play_station(g_app.station);
        else play_track(g_app.track >= 0 ? g_app.track : 0, 0);
        break;
    }
}

/* ---------------------------------------------------------------- one audio block */
static void produce(audio_blk_t *blk)
{
    int ended = 0, want = 0;

    if (g_app.mode == MODE_RADIO) {
        if (g_stream_flush) { fifo_flush(&g_stream_fifo); reset_decode(); g_stream_flush = 0; }
        if (g_app.net_state != NET_STREAMING) {
            if (g_app.state == PS_PLAYING) g_app.state = PS_BUFFERING;
            g_app.buffer_pct = 0;
        } else if (g_app.state == PS_BUFFERING) {
            uint32_t c = fifo_count(&g_stream_fifo);
            g_app.buffer_pct = (uint8_t)(c >= STREAM_PREBUF ? 100 : c * 100 / STREAM_PREBUF);
            if (c >= STREAM_PREBUF) g_app.state = PS_PLAYING;
        }
    }

    int run    = g_app.state == PS_PLAYING;
    int fading = g_app.state == PS_PAUSED && fade > 0.0f;          /* one more block to fade out */
    if (run || fading) {
        for (int guard = 0; stage_frames < AUDIO_BLOCK && guard < 64; guard++) {
            int r = g_app.is_wav && g_app.mode == MODE_FILE ? wav_frames() : decode_frame();
            if (r == -1) { ended = run; break; }
            if (r == -2) {
                if (g_app.mode == MODE_RADIO && stage_frames < AUDIO_BLOCK) g_app.state = PS_BUFFERING;
                break;
            }
        }
        want = stage_frames < AUDIO_BLOCK ? stage_frames : AUDIO_BLOCK;
        if (g_app.state == PS_BUFFERING) { want = 0; run = 0; }
    }

    /* int16 -> float with a one-block gain ramp so pause/resume/track changes do not click */
    float target = (run && want) ? 1.0f : 0.0f, g = fade, dg = (target - fade) / AUDIO_BLOCK;
    for (int i = 0; i < want; i++) {
        g += dg;
        fblk[2 * i]     = stage[2 * i]     * (g / 32768.0f);
        fblk[2 * i + 1] = stage[2 * i + 1] * (g / 32768.0f);
    }
    memset(fblk + 2 * want, 0, (size_t)(AUDIO_BLOCK - want) * 2 * sizeof(float));
    fade = target;
    if (want) {
        stage_frames -= want;
        memmove(stage, stage + want * 2, (size_t)stage_frames * 2 * sizeof(int16_t));
        if (target > 0.0f) frames_out += (uint64_t)want;
    }
    blk->pos_ms = base_ms + (uint32_t)(frames_out * 1000 / audio_out_rate());

    dsp_process(fblk, AUDIO_BLOCK, blk->vu, blk->spectrum);
    int16_t *out = blk->pcm;

    for (int i = 0; i < AUDIO_BLOCK * 2; i++) {
        float v = fblk[i] * 32767.0f;
        out[i] = v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int16_t)v;
    }

    if (ended && stage_frames == 0) {
        if (g_app.mode == MODE_FILE) step(+1, 1);
        else g_app.state = PS_BUFFERING;
    }
}

void player_init(void)
{
    static uint8_t *fifo_mem;
    cmd_q    = xQueueCreate(8, sizeof(cmd_t));
    fifo_mem = sdram_alloc(STREAM_FIFO_SIZE);
    fifo_init(&g_stream_fifo, fifo_mem, STREAM_FIFO_SIZE);
    g_art_px = sdram_alloc(ART_W * ART_H * 2);
    art_tmp  = sdram_alloc(ART_W * ART_H * 2);
    memset(g_art_px, 0, ART_W * ART_H * 2);
    g_app.track = -1; g_app.station = -1;
    dsp_init();
    aac = AACInitDecoderPre(sdram_alloc(AAC_MEM), (int)AAC_MEM);
    if (!aac) app_log("player: AAC decoder init failed\r\n");
}

void player_task(void *arg)
{
    (void)arg;
    cmd_t c;
    uint32_t stats_at = 0;
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;      /* DWT cycle counter for timing */
    DWT->LAR = 0xC5ACCE55;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    app_log("player: task started\r\n");
    dec = MP3InitDecoder();
    if (!dec) app_log("player: MP3InitDecoder failed (C heap too small)\r\n");
    applied_volume = g_app.volume;
    if (audio_out_start(44100, g_app.volume) != 0) app_log("audio: codec init failed\r\n");

    for (;;) {
        while (xQueueReceive(cmd_q, &c, 0) == pdTRUE) handle_cmd(&c);
        if (g_app.volume != applied_volume) { applied_volume = g_app.volume; audio_out_set_volume(applied_volume); }
        /* settings are written only while nothing is playing: an SD write would cause a dropout */
        if (g_app.state != PS_PLAYING) maybe_save();
        audio_blk_t *blk = audio_out_get_free(100);
        if (blk) {
            uint32_t t0 = DWT->CYCCNT;
            produce(blk);
            audio_out_commit();
            t0 = DWT->CYCCNT - t0;
            if (t0 > worst_block_cyc) worst_block_cyc = t0;
            blocks_made++;
        }
        /* quiet health report: once a minute, and only if something went wrong */
        if (HAL_GetTick() - stats_at >= 60000) {
            static uint32_t last_sum;
            uint32_t sum = audio_out_underruns() + g_sd_errors + g_sd_retries + decode_errors;
            stats_at = HAL_GetTick();
            if (sum != last_sum)
                app_log("health: underruns=%lu sd_err=%lu sd_retry=%lu dec_err=%lu worst_block=%luus\r\n",
                        (unsigned long)audio_out_underruns(), (unsigned long)g_sd_errors, (unsigned long)g_sd_retries,
                        (unsigned long)decode_errors, (unsigned long)(worst_block_cyc / (SystemCoreClock / 1000000u)));
            last_sum = sum;
            worst_block_cyc = worst_read_cyc = 0;
        }
    }
}
