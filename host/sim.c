/* PC build of the real UI code: renders each tab to a PPM so the layout can be checked without hardware. */
#include "lvgl.h"
#include "app.h"
#include "dsp.h"
#include "ui.h"
#include "tags.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

app_state_t g_app; app_config_t g_cfg; dsp_params_t g_dsp; uint16_t *g_art_px;
static uint16_t fb[800 * 480];
static uint32_t now;

void app_cmd(uint8_t c, int32_t a) { (void)c; (void)a; }
void app_fatal(const char *w, const char *f, int l) { printf("%s at %s:%d\n", w, f, l); exit(1); }
void net_cmd(uint8_t c, int32_t a) { (void)c; (void)a; }
void app_str_get(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s); }
size_t utf8_clean(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s); return strlen(d); }
static const char *demo[] = { "01 - Midnight Drive.mp3", "02 - Glass Harbour.mp3", "03 - Paper Lanterns.mp3", "04 - Slow Orbit.mp3",
    "05 - Northern Line.mp3", "06 - Salt and Static.mp3", "07 - Copper Sky.mp3", "08 - Low Tide.mp3" };
int lib_count(void) { return 8; }
const char *lib_name(int i) { return demo[i]; }
const char *lib_path(int i) { return demo[i]; }

static uint32_t tick(void) { return now; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    int w = lv_area_get_width(a);
    for (int y = a->y1; y <= a->y2; y++, px += w * 2) memcpy(&fb[y * 800 + a->x1], px, (size_t)w * 2);
    lv_display_flush_ready(d);
}
static void run(int ms) { for (int i = 0; i < ms; i += 5) { now += 5; lv_timer_handler(); } }
static void shot(const char *name)
{
    FILE *f = fopen(name, "wb");
    fprintf(f, "P6\n800 480\n255\n");
    for (int i = 0; i < 800 * 480; i++) {
        uint16_t p = fb[i];
        fputc((p >> 11) << 3, f); fputc(((p >> 5) & 63) << 2, f); fputc((p & 31) << 3, f);
    }
    fclose(f);
}
static int frd(void *c, uint32_t off, void *b, uint32_t n) { fseek(c, (long)off, SEEK_SET); return (int)fread(b, 1, n, c); }

int main(int argc, char **argv)
{
    static uint8_t buf[800 * 48 * 2];
    static uint16_t art[ART_W * ART_H];
    g_art_px = art;
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(800, 480);
    lv_display_set_flush_cb(d, flush);
    lv_display_set_buffers(d, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_PARTIAL);

    g_cfg.n_stations = 5;
    const char *st[] = { "SomaFM Groove Salad", "SomaFM Drone Zone", "Radio Paradise", "KEXP Seattle", "Radio Swiss Jazz" };
    for (int i = 0; i < 5; i++) strcpy(g_cfg.stations[i].name, st[i]);
    strcpy(g_cfg.wifi_ssid, "HomeNet");
    g_app.volume = 55; g_app.sd_ok = 1;
    g_dsp.eq_on = 1; g_dsp.tone_on = 1; g_dsp.rev_on = 1;
    int8_t eq[10] = { 5, 4, 3, 1, -1, -1, 1, 3, 4, 5 }; memcpy(g_dsp.eq_gain, eq, 10);
    g_dsp.bass = 50; g_dsp.treble = 30; g_dsp.width = 40; g_dsp.rev_size = 60; g_dsp.rev_mix = 30;
    g_dsp.echo_time = 45; g_dsp.echo_fb = 35; g_dsp.echo_mix = 35;

    ui_splash("Reading SD card...");
    run(50); shot("shot_splash.ppm");
    ui_create();
    g_app.mode = MODE_FILE; g_app.state = PS_PLAYING; g_app.track = 2;
    strcpy(g_app.title, "Paper Lanterns"); strcpy(g_app.artist, "The Example Band"); strcpy(g_app.album, "Demo Album (2024)");
    g_app.pos_ms = 83000; g_app.dur_ms = 241000; g_app.samplerate = 44100; g_app.bitrate_kbps = 320; g_app.channels = 2;
    if (argc > 1) {                      /* MP3 with embedded cover: exercise tags + art decode */
        FILE *f = fopen(argv[1], "rb");
        if (f) {
            static track_meta_t m;
            fseek(f, 0, SEEK_END); rd_t r = { frd, f, (uint32_t)ftell(f) };
            tags_read(&r, &m);
            printf("title='%s' artist='%s' album='%s' dur=%u ms rate=%u br=%u ch=%u art=%u bytes jpeg=%u\n", m.title, m.artist, m.album,
                   m.dur_ms, m.samplerate, m.bitrate_kbps, m.channels, m.art_size, m.art_is_jpeg);
            if (m.art_size) { int rc = art_decode(&r, m.art_off, m.art_size, art, ART_W, ART_H); printf("art_decode=%d\n", rc); g_app.art_valid = rc == 0; }
        }
    }
    g_app.meta_seq = 1; g_app.art_seq = 1;
    strcpy(g_app.net_msg, "Wi-Fi connected"); strcpy(g_app.ip, "192.168.1.57"); g_app.net_state = NET_READY; g_app.net_seq = 1;
    for (int i = 0; i < SPECTRUM_BANDS; i++) g_app.spectrum[i] = (uint8_t)(200 - i * 4 + 40 * sin(i * 0.9));
    g_app.vu[0] = 190; g_app.vu[1] = 170;
    const char *names[] = { "player", "library", "radio", "eq", "effects", "setup" };
    for (int t = 0; t < 6; t++) {
        char fn[64];
        ui_show_tab(t); run(400);
        snprintf(fn, sizeof fn, "shot_%s.ppm", names[t]); shot(fn);
    }
    return 0;
}
