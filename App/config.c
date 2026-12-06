/* Settings (/player.cfg) and station list (/stations.txt) on the SD card. */
#include "app.h"
#include "dsp.h"
#include "ff.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

app_config_t g_cfg;
static char  io[4096];

static const station_t default_stations[] = {
    { "SomaFM Groove Salad",  "http://ice1.somafm.com/groovesalad-128-mp3" },
    { "SomaFM Drone Zone",    "http://ice1.somafm.com/dronezone-128-mp3" },
    { "SomaFM Secret Agent",  "http://ice1.somafm.com/secretagent-128-mp3" },
    { "Radio Paradise",       "http://stream.radioparadise.com/mp3-128" },
    { "KEXP Seattle",         "http://live-mp3-128.kexp.org/kexp128.mp3" },
    { "Radio Swiss Jazz",     "http://stream.srg-ssr.ch/m/rsj/mp3_128" },
};

void cfg_defaults(void)
{
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.esp_baud = 921600;
    g_cfg.n_stations = sizeof default_stations / sizeof default_stations[0];
    memcpy(g_cfg.stations, default_stations, sizeof default_stations);
    memset(&g_dsp, 0, sizeof g_dsp);
    g_dsp.eq_on = 1;
    g_dsp.bass = 50; g_dsp.treble = 30; g_dsp.width = 40;
    g_dsp.echo_time = 45; g_dsp.echo_fb = 35; g_dsp.echo_mix = 35;
    g_dsp.rev_size = 60; g_dsp.rev_mix = 30;
    g_dsp.dirty = 1;
    g_app.volume = 80;                 /* codec scale is in dB steps: 80 -> about -7 dB, 100 -> +6 dB */
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static int read_file(const char *path)
{
    FIL f; UINT n = 0;
    if (f_open(&f, path, FA_READ) != FR_OK) return -1;
    f_read(&f, io, sizeof io - 1, &n);
    f_close(&f);
    io[n] = 0;
    return (int)n;
}

/* iterate lines in io[]; strips CR/LF and surrounding blanks */
static char *next_line(char **ctx)
{
    char *l = *ctx;
    if (!l || !*l) return 0;
    char *e = l + strcspn(l, "\r\n");
    *ctx = *e ? e + 1 : e;
    *e = 0;
    while (*l == ' ' || *l == '\t' || (unsigned char)*l == 0xEF || (unsigned char)*l == 0xBB || (unsigned char)*l == 0xBF) l++;
    while (e > l && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
    return l;
}

static void load_stations(void)
{
    if (read_file("0:/stations.txt") <= 0) return;
    int n = 0;
    char *ctx = io, *l;
    while ((l = next_line(&ctx)) && n < MAX_STATIONS) {
        char *bar = strchr(l, '|');
        if (*l == '#' || !bar) continue;
        *bar++ = 0;
        while (*bar == ' ') bar++;
        if (strncmp(bar, "http", 4)) continue;
        utf8_clean(g_cfg.stations[n].name, sizeof g_cfg.stations[n].name, l);
        snprintf(g_cfg.stations[n].url, sizeof g_cfg.stations[n].url, "%s", bar);
        n++;
    }
    if (n) g_cfg.n_stations = n;
}

int cfg_load(void)
{
    load_stations();
    if (read_file("0:/player.cfg") <= 0) return -1;
    char *ctx = io, *l;
    while ((l = next_line(&ctx))) {
        char *v = strchr(l, '=');
        if (*l == '#' || !v) continue;
        *v++ = 0;
        int i = atoi(v);
        if (!strcmp(l, "wifi_ssid")) snprintf(g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid, "%s", v);
        else if (!strcmp(l, "wifi_pass")) snprintf(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, "%s", v);
        else if (!strcmp(l, "esp_baud")) g_cfg.esp_baud = (uint32_t)clampi(i, 9600, 2000000);
        else if (!strcmp(l, "volume"))   g_app.volume  = (uint8_t)clampi(i, 0, 100);
        else if (!strcmp(l, "shuffle"))  g_app.shuffle = (uint8_t)clampi(i, 0, 1);
        else if (!strcmp(l, "repeat"))   g_app.repeat  = (uint8_t)clampi(i, 0, 2);
        else if (!strcmp(l, "eq_on"))    g_dsp.eq_on   = (uint8_t)clampi(i, 0, 1);
        else if (!strcmp(l, "preamp"))   g_dsp.preamp  = (int8_t)clampi(i, -12, 6);
        else if (!strcmp(l, "eq")) {
            for (int b = 0; b < EQ_BANDS && v; b++) {
                g_dsp.eq_gain[b] = (int8_t)clampi(atoi(v), -12, 12);
                v = strchr(v, ','); if (v) v++;
            }
        }
        else if (!strcmp(l, "tone_on"))  g_dsp.tone_on  = (uint8_t)clampi(i, 0, 1);
        else if (!strcmp(l, "bass"))     g_dsp.bass     = (uint8_t)clampi(i, 0, 100);
        else if (!strcmp(l, "treble"))   g_dsp.treble   = (uint8_t)clampi(i, 0, 100);
        else if (!strcmp(l, "wide_on"))  g_dsp.wide_on  = (uint8_t)clampi(i, 0, 1);
        else if (!strcmp(l, "width"))    g_dsp.width    = (uint8_t)clampi(i, 0, 100);
        else if (!strcmp(l, "echo_on"))  g_dsp.echo_on  = (uint8_t)clampi(i, 0, 1);
        else if (!strcmp(l, "echo_time")) g_dsp.echo_time = (uint8_t)clampi(i, 0, 100);
        else if (!strcmp(l, "echo_fb"))  g_dsp.echo_fb  = (uint8_t)clampi(i, 0, 100);
        else if (!strcmp(l, "echo_mix")) g_dsp.echo_mix = (uint8_t)clampi(i, 0, 100);
        else if (!strcmp(l, "rev_on"))   g_dsp.rev_on   = (uint8_t)clampi(i, 0, 1);
        else if (!strcmp(l, "rev_size")) g_dsp.rev_size = (uint8_t)clampi(i, 0, 100);
        else if (!strcmp(l, "rev_mix"))  g_dsp.rev_mix  = (uint8_t)clampi(i, 0, 100);
    }
    g_dsp.dirty = 1;
    return 0;
}

int cfg_save(void)
{
    FIL f; UINT w;
    const dsp_params_t *d = &g_dsp;
    int n = snprintf(io, sizeof io,
        "# F769 player settings (rewritten by the player)\r\n"
        "wifi_ssid=%s\r\nwifi_pass=%s\r\nesp_baud=%lu\r\n"
        "volume=%d\r\nshuffle=%d\r\nrepeat=%d\r\n"
        "eq_on=%d\r\npreamp=%d\r\neq=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\r\n"
        "tone_on=%d\r\nbass=%d\r\ntreble=%d\r\nwide_on=%d\r\nwidth=%d\r\n"
        "echo_on=%d\r\necho_time=%d\r\necho_fb=%d\r\necho_mix=%d\r\n"
        "rev_on=%d\r\nrev_size=%d\r\nrev_mix=%d\r\n",
        g_cfg.wifi_ssid, g_cfg.wifi_pass, (unsigned long)g_cfg.esp_baud,
        g_app.volume, g_app.shuffle, g_app.repeat,
        d->eq_on, d->preamp, d->eq_gain[0], d->eq_gain[1], d->eq_gain[2], d->eq_gain[3], d->eq_gain[4],
        d->eq_gain[5], d->eq_gain[6], d->eq_gain[7], d->eq_gain[8], d->eq_gain[9],
        d->tone_on, d->bass, d->treble, d->wide_on, d->width,
        d->echo_on, d->echo_time, d->echo_fb, d->echo_mix, d->rev_on, d->rev_size, d->rev_mix);
    if (f_open(&f, "0:/player.cfg", FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return -1;
    FRESULT r = f_write(&f, io, (UINT)n, &w);
    f_close(&f);
    return (r == FR_OK && w == (UINT)n) ? 0 : -1;
}
