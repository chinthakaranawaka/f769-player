/* Runs the real App/ui.c under AddressSanitizer while simulating a radio session and tab switching. */
#include "lvgl.h"
#include "app.h"
#include "dsp.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
app_state_t g_app; app_config_t g_cfg; dsp_params_t g_dsp; uint16_t *g_art_px;
void app_cmd(uint8_t c, int32_t a) { (void)c; (void)a; }
void net_cmd(uint8_t c, int32_t a) { (void)c; (void)a; }
void app_fatal(const char *w, const char *f, int l) { printf("%s at %s:%d\n", w, f, l); exit(3); }
void app_str_get(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s); }
size_t utf8_clean(char *dst, size_t dstsz, const char *src);
void app_str_set(char *d, size_t n, const char *s) { utf8_clean(d, n, s); }
static const char *names[] = { "01 - A.mp3", "chuttak.mp3", "output.mp3", "song.wav" };
int lib_count(void) { return 4; }
const char *lib_name(int i) { return names[i]; }
const char *lib_path(int i) { return names[i]; }
static uint32_t now; static uint32_t tick(void) { return now; }
/* scripted touch: a list of (x, y, pressed) samples replayed by the input driver */
static int tx, ty, tp;
static void touch_read(lv_indev_t *i, lv_indev_data_t *d) { (void)i; d->point.x = tx; d->point.y = ty; d->state = tp ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) { (void)a; (void)p; lv_display_flush_ready(d); }
int main(void)
{
    static uint8_t buf[800 * 48 * 2];
    static uint16_t art[ART_W * ART_H];
    g_art_px = art;
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(800, 480);
    lv_display_set_flush_cb(d, flush);
    lv_display_set_buffers(d, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    g_cfg.n_stations = 8;
    for (int i = 0; i < 8; i++) snprintf(g_cfg.stations[i].name, 40, "Station number %d with a long name", i);
    g_app.volume = 55; g_app.sd_ok = 1;
    ui_create();
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, touch_read);
    static const char *titles[] = { "Artist \xE2\x80\x93 A really long song title that scrolls (Live at Somewhere) [2024 Remaster]",
        "", "X", "Beyonc\xE9 - Halo", "\x80\x81\x82", "Short", "\xF0\x9F\x8E\xB5 emoji title \xF0\x9F\x8E\xB5" };
    static const char *msgs[] = { "Connecting...", "Streaming", "Stream lost, reconnecting...", "Wi-Fi connected", "HTTP error 404" };
    srand(5);
    for (int it = 0; it < 60000; it++) {
        if (it % 9 == 0) { app_str_set(g_app.artist, STR_MAX, titles[rand() % 7]); app_str_set(g_app.title, STR_MAX, g_cfg.stations[rand() % 8].name);
                           app_str_set(g_app.album, STR_MAX, titles[rand() % 7]); g_app.meta_seq++; }
        if (it % 13 == 0) { app_str_set(g_app.net_msg, sizeof g_app.net_msg, msgs[rand() % 5]); strcpy(g_app.ip, "192.168.1.57"); g_app.net_seq++; }
        g_app.mode = (it / 500) % 3 == 2 ? MODE_FILE : MODE_RADIO;
        g_app.state = rand() % 4; g_app.buffer_pct = (uint8_t)(rand() % 101);
        g_app.pos_ms += 33; g_app.dur_ms = g_app.mode == MODE_FILE ? 240000 : 0;
        g_app.samplerate = 44100; g_app.bitrate_kbps = 128; g_app.channels = 2;
        for (int b = 0; b < SPECTRUM_BANDS; b++) g_app.spectrum[b] = (uint8_t)rand();
        g_app.vu[0] = (uint8_t)rand(); g_app.vu[1] = (uint8_t)rand();
        /* touch script: tap tab bar, tap list items, drag lists and sliders */
        int ph = it % 120;
        if (ph == 0) { tx = 40 + (rand() % 6) * 133; ty = 22; tp = 1; }              /* tab bar */
        else if (ph == 4) tp = 0;
        else if (ph == 10) { tx = 30 + rand() % 360; ty = 60 + rand() % 300; tp = 1; } /* press somewhere */
        else if (ph > 10 && ph < 40 && tp) { ty += (rand() % 21) - 10; tx += (rand() % 11) - 5;   /* drag */
                                              if (ty < 50) ty = 50; if (ty > 470) ty = 470; if (tx < 0) tx = 0; if (tx > 799) tx = 799; }
        else if (ph == 40) tp = 0;
        else if (ph == 60) { tx = rand() % 800; ty = 50 + rand() % 430; tp = 1; }      /* tap anywhere */
        else if (ph == 63) tp = 0;
        if (it % 700 == 0) { app_str_set(g_app.notice, sizeof g_app.notice, "chuttak.mp3: WAV/RIFF \xE9"); g_app.mode = MODE_IDLE; g_app.meta_seq++; }
        now += 33; lv_timer_handler();
    }
    printf("ui fuzz: 20000 refreshes, no memory errors\n");
    return 0;
}
