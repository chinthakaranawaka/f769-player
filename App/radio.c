/* Network task: Wi-Fi join, the HTTP/ICY stream client and the HLS client that feed the stream FIFO. */
#include "app.h"
#include "esp_at.h"
#include "icy.h"
#include "hls.h"
#include "fifo.h"
#include "stm32f7xx_hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include <stdio.h>
#include <string.h>

#define MAX_REDIRECTS   5
#define STALL_MS        12000
#define RETRY_MS        3000

typedef struct { uint8_t cmd; int32_t arg; } ncmd_t;

extern fifo_t           g_stream_fifo;
extern volatile uint8_t g_stream_flush;
extern volatile uint8_t g_stream_codec;

static QueueHandle_t q;
static icy_t   icy;
static uint32_t last_rx_tick, dropped;
static int     want_station = -1;     /* station that should be playing, -1 = none */
static uint8_t joined, have_module;

void net_cmd(uint8_t cmd, int32_t arg)
{
    ncmd_t c = { cmd, arg };
    if (q) xQueueSend(q, &c, 0);
}

static void set_state(net_state_t st, const char *msg)
{
    app_str_set(g_app.net_msg, sizeof g_app.net_msg, msg);
    g_app.net_state = (uint8_t)st;
    g_app.net_seq++;
}

static void on_audio(icy_t *s, const uint8_t *d, int n)
{
    if (s->codec && s->codec != g_stream_codec) g_stream_codec = s->codec;   /* FIFO is empty at stream start */
    uint32_t w = fifo_write(&g_stream_fifo, d, (uint32_t)n);
    dropped += (uint32_t)n - w;                     /* FIFO full: player stalled or clock drift */
    last_rx_tick = HAL_GetTick();
}
static void on_title(icy_t *s, const char *t)
{
    (void)s;
    if (g_app.mode != MODE_RADIO) return;
    app_str_set(g_app.artist, STR_MAX, t);
    g_app.meta_seq++;
}
static void on_rx(const uint8_t *d, int n) { icy_feed(&icy, d, n); }

static int cmd_pending(void)
{
    ncmd_t c;
    return xQueuePeek(q, &c, 0) == pdTRUE;
}

/* ---------------------------------------------------------------- plain HTTP GET (HLS playlists and segments) */
static hls_sink_t get_sink;
static void      *get_sctx;
static void raw_body(icy_t *s, const uint8_t *d, int n) { (void)s; last_rx_tick = HAL_GetTick(); if (get_sink) get_sink(get_sctx, d, n); }

static int http_get(void *ctx, const char *url_in, hls_sink_t sink, void *sctx, char *final_url, int final_sz)
{
    static char url[HLS_URL_MAX], host[100], path[HLS_URL_MAX], tmp[HLS_URL_MAX], req[HLS_URL_MAX + 160];
    int ssl, port;
    (void)ctx;
    snprintf(url, sizeof url, "%s", url_in);
    for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
        if (icy_parse_url(url, &ssl, host, sizeof host, &port, path, sizeof path) != 0) return -1;
        icy.raw = 1; icy.on_audio = raw_body;
        icy_reset(&icy);
        get_sink = sink; get_sctx = sctx;
        if (esp_tcp_open(host, port, ssl) != 0) return -2;
        int n = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: F769Radio/1.0\r\nAccept: */*\r\n"
                         "Connection: close\r\n\r\n", path, host);
        if (n >= (int)sizeof req || esp_tcp_send(req, n) != 0) { esp_tcp_close(); return -3; }
        uint32_t last = HAL_GetTick();
        for (;;) {
            int got = esp_poll();
            if (got) last = HAL_GetTick();
            if (icy.phase == ICY_REDIRECT || icy.phase == ICY_FAILED || icy_body_done(&icy)) break;
            if (got) continue;
            if (!esp_tcp_is_open()) break;                    /* server closed: body complete */
            if (HAL_GetTick() - last > 15000) { esp_tcp_close(); return -4; }
            if (cmd_pending()) { esp_tcp_close(); return -5; }
            vTaskDelay(1);
        }
        esp_tcp_close();
        get_sink = 0;
        if (icy.phase == ICY_REDIRECT) {
            if (hls_resolve(url, icy.location, tmp, sizeof tmp)) return -1;
            snprintf(url, sizeof url, "%s", tmp);
            continue;
        }
        snprintf(final_url, (size_t)final_sz, "%s", url);
        if (icy.phase == ICY_BODY) return icy.status;
        return icy.status ? icy.status : -6;
    }
    return -7;
}

/* ---------------------------------------------------------------- HLS glue */
static int      hls_stop(void *c)                { (void)c; return cmd_pending(); }
static void     hls_sleep(void *c, uint32_t ms)  { (void)c; vTaskDelay(pdMS_TO_TICKS(ms)); }
static uint32_t hls_now(void *c)                 { (void)c; return HAL_GetTick(); }
static uint32_t hls_space(void *c)               { (void)c; return fifo_space(&g_stream_fifo); }
static void hls_audio(void *c, const uint8_t *d, int n, int codec)
{
    (void)c;
    if (codec != g_stream_codec) {                    /* format change: drop what the player has of the old one */
        if (fifo_count(&g_stream_fifo)) {
            g_stream_flush = 1;
            for (int i = 0; i < 500 && g_stream_flush; i++) vTaskDelay(1);
        }
        g_stream_codec = (uint8_t)codec;
    }
    uint32_t w = fifo_write(&g_stream_fifo, d, (uint32_t)n);
    dropped += (uint32_t)n - w;
    last_rx_tick = HAL_GetTick();
}
static void hls_title(void *c, const char *t) { (void)c; on_title(&icy, t); }
static void *hls_alloc(void *c, uint32_t n)   { (void)c; return sdram_alloc(n); }
static void hls_status(void *c, const char *msg)
{
    (void)c;
    if (!strncmp(msg, "Streaming", 9)) set_state(NET_STREAMING, msg);
    else set_state(g_app.net_state == NET_STREAMING ? NET_STREAMING : NET_CONNECTING, msg);
}

/* blocks until the stream ends, fails, or a command arrives. 1 = stopped by a command, -1 = failed */
static int run_hls(const char *url)
{
    static const hls_io_t io = { 0, http_get, hls_stop, hls_sleep, hls_now, hls_space, hls_audio, hls_title, hls_status, hls_alloc };
    char m[64];
    set_state(NET_CONNECTING, "Loading HLS playlist...");
    int r = hls_run(url, &io);
    esp_tcp_close();
    icy.raw = 0; icy.on_audio = on_audio;
    icy_reset(&icy); icy.phase = ICY_FAILED;
    if (cmd_pending()) return 1;
    app_str_get(m, sizeof m, g_app.net_msg);
    if (r < 0) set_state(NET_ERROR, m);
    else set_state(NET_CONNECTING, "Stream ended, reconnecting...");
    return -1;
}

static int bring_up(void)
{
    char ip[20];
    if (!have_module) {
        set_state(NET_INIT, "Looking for ESP-01...");
        if (esp_init(g_cfg.esp_baud) != 0) { set_state(NET_NO_MODULE, "ESP-01 not responding"); return -1; }
        have_module = 1;
        esp_set_rx_cb(on_rx);
    }
    if (!g_cfg.wifi_ssid[0]) { set_state(NET_NO_CONFIG, "Set Wi-Fi name and password"); return -1; }
    set_state(NET_JOINING, "Joining Wi-Fi...");
    if (esp_join(g_cfg.wifi_ssid, g_cfg.wifi_pass, ip, sizeof ip) != 0) {
        set_state(NET_JOIN_FAILED, "Wi-Fi join failed");
        return -1;
    }
    app_str_set(g_app.ip, sizeof g_app.ip, ip);
    joined = 1;
    set_state(NET_READY, "Wi-Fi connected");
    return 0;
}

/* open the station URL, follow redirects/playlists, leave the parser in ICY_BODY. 0 = streaming,
 * 2 = the server answered with an HLS playlist (URL in hls_url), -1 = failed */
static char hls_url[HLS_URL_MAX];
static int connect_station(int idx)
{
    static char url[256], host[100], path[200], req[420];
    int ssl, port;
    snprintf(url, sizeof url, "%s", g_cfg.stations[idx].url);
    for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
        if (icy_parse_url(url, &ssl, host, sizeof host, &port, path, sizeof path) != 0) {
            set_state(NET_ERROR, "Bad station URL"); return -1;
        }
        set_state(NET_CONNECTING, "Connecting...");
        icy.raw = 0; icy.on_audio = on_audio;
        icy_reset(&icy);
        if (esp_tcp_open(host, port, ssl) != 0) { set_state(NET_ERROR, ssl ? "TLS connect failed" : "Connect failed"); return -1; }
        int n = snprintf(req, sizeof req,
            "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: F769Radio/1.0\r\nAccept: */*\r\n"
            "Icy-MetaData: 1\r\nConnection: close\r\n\r\n", path, host);
        if (esp_tcp_send(req, n) != 0) { esp_tcp_close(); set_state(NET_ERROR, "Send failed"); return -1; }
        uint32_t t0 = HAL_GetTick();
        while ((icy.phase == ICY_HEADERS || icy.phase == ICY_PLAYLIST) && HAL_GetTick() - t0 < 8000) {
            if (!esp_poll()) {
                if (!esp_tcp_is_open()) break;
                vTaskDelay(1);
            }
        }
        if (icy.phase == ICY_BODY) {
            if (icy.name[0] && g_app.mode == MODE_RADIO) { app_str_set(g_app.album, STR_MAX, icy.name); g_app.meta_seq++; }
            last_rx_tick = HAL_GetTick();
            set_state(NET_STREAMING, "Streaming");
            return 0;
        }
        esp_tcp_close();
        if (icy.phase == ICY_HLS) { snprintf(hls_url, sizeof hls_url, "%s", url); return 2; }
        if (icy.phase == ICY_REDIRECT) {
            static char tmp[256];
            if (hls_resolve(url, icy.location, tmp, sizeof tmp) == 0) snprintf(url, sizeof url, "%s", tmp);
            else snprintf(url, sizeof url, "%s", icy.location);
            continue;
        }
        set_state(NET_ERROR, icy.phase == ICY_FAILED ? icy.error : "No response from station");
        return -1;
    }
    set_state(NET_ERROR, "Too many redirects");
    return -1;
}

static void stop_stream(void)
{
    if (have_module) esp_tcp_close();
    icy_reset(&icy);
    icy.phase = ICY_FAILED;                           /* swallow any late bytes */
}

void radio_task(void *arg)
{
    (void)arg;
    ncmd_t c;
    uint32_t retry_at = 0;
    q = xQueueCreate(4, sizeof(ncmd_t));
    icy.on_audio = on_audio; icy.on_title = on_title;
    icy_reset(&icy); icy.phase = ICY_FAILED;
    bring_up();

    for (;;) {
        int streaming = g_app.net_state == NET_STREAMING;
        if (xQueueReceive(q, &c, streaming ? 0 : pdMS_TO_TICKS(50)) == pdTRUE) {
            switch (c.cmd) {
            case NETCMD_STOP:
                want_station = -1;
                stop_stream();
                if (joined) set_state(NET_READY, "Wi-Fi connected");
                break;
            case NETCMD_REJOIN:
                stop_stream(); joined = 0; want_station = -1;
                bring_up();
                break;
            case NETCMD_PLAY:
                want_station = c.arg;
                stop_stream();
                retry_at = HAL_GetTick();
                if (joined) set_state(NET_CONNECTING, "Connecting...");
                break;
            }
            continue;
        }

        if (streaming) {
            if (!esp_poll()) vTaskDelay(2);
            if (!esp_tcp_is_open() || HAL_GetTick() - last_rx_tick > STALL_MS) {
                stop_stream();
                set_state(NET_CONNECTING, "Stream lost, reconnecting...");
                retry_at = HAL_GetTick() + RETRY_MS;
            }
            continue;
        }

        if (have_module) esp_poll();
        if (want_station >= 0 && (int32_t)(HAL_GetTick() - retry_at) >= 0) {
            if (!joined && bring_up() != 0) { retry_at = HAL_GetTick() + 10000; continue; }
            /* the player drops stale stream bytes before we write new ones */
            g_stream_flush = 1;
            for (int i = 0; i < 500 && g_stream_flush; i++) vTaskDelay(1);
            dropped = 0;
            const char *su = g_cfg.stations[want_station].url;
            int r = hls_is_url(su) ? run_hls(su) : connect_station(want_station);
            if (r == 2) r = run_hls(hls_url);
            if (r < 0) retry_at = HAL_GetTick() + RETRY_MS * 2;
        }
    }
}
