/* Shared definitions for the F769 MP3 player / internet radio. */
#ifndef APP_H
#define APP_H
#include <stdint.h>
#include <stddef.h>

#define AUDIO_BLOCK      1024     /* stereo frames per DMA half buffer (23 ms at 44.1 kHz) */
#define SPECTRUM_BANDS   32
#define EQ_BANDS         10
#define ART_W            200
#define ART_H            200
#define MAX_STATIONS     32
#define STR_MAX          96
#define STREAM_FIFO_SIZE (1024u * 1024u)
#define STREAM_PREBUF    (24u * 1024u)   /* bytes buffered before radio playback starts */

typedef enum { MODE_IDLE, MODE_FILE, MODE_RADIO } play_mode_t;
typedef enum { PS_STOPPED, PS_PLAYING, PS_PAUSED, PS_BUFFERING } play_state_t;
typedef enum {
    NET_INIT, NET_NO_MODULE, NET_NO_CONFIG, NET_JOINING, NET_JOIN_FAILED,
    NET_READY, NET_CONNECTING, NET_STREAMING, NET_ERROR
} net_state_t;

typedef struct {
    volatile uint8_t  mode, state;
    volatile int16_t  track, station;        /* current indexes, -1 = none */
    volatile uint32_t pos_ms, dur_ms;
    volatile uint32_t samplerate;
    volatile uint16_t bitrate_kbps;
    volatile uint8_t  channels;
    volatile uint8_t  volume;                /* 0..100, written by the UI */
    volatile uint8_t  shuffle, repeat;       /* repeat: 0 off, 1 all, 2 one */
    volatile uint8_t  vu[2];                 /* 0..255, dB scaled */
    volatile uint8_t  spectrum[SPECTRUM_BANDS];
    volatile uint32_t meta_seq;              /* bumped when title/artist/album change */
    volatile uint32_t art_seq;               /* bumped when album art changes */
    volatile uint8_t  art_valid;
    char title[STR_MAX], artist[STR_MAX], album[STR_MAX];
    volatile uint8_t  net_state;
    volatile uint32_t net_seq;               /* bumped when net_msg / ip change */
    char net_msg[64], ip[20];
    volatile uint8_t  buffer_pct;
    volatile uint8_t  sd_ok;
    volatile uint8_t  is_wav;                /* current file is WAV (PCM), not MP3 */
    char codec[8];                           /* "MP3", "WAV", "AAC", "HE-AAC" for the info line */
    char notice[80];                         /* why the last track could not play, shown while idle */
    volatile uint8_t  save_req;              /* UI asks the player task to save settings */
} app_state_t;

typedef struct { char name[40]; char url[160]; } station_t;

typedef struct {
    char      wifi_ssid[33], wifi_pass[65];
    uint32_t  esp_baud;
    station_t stations[MAX_STATIONS];
    int       n_stations;
} app_config_t;

enum { CMD_PLAY_TRACK, CMD_PLAY_STATION, CMD_TOGGLE, CMD_STOP, CMD_NEXT, CMD_PREV, CMD_SEEK };
enum { NETCMD_PLAY, NETCMD_STOP, NETCMD_REJOIN };

extern app_state_t  g_app;
extern app_config_t g_cfg;
extern uint16_t    *g_art_px;                /* ART_W x ART_H RGB565, shown by the UI */

void app_cmd(uint8_t cmd, int32_t arg);      /* UI  -> player task */
void net_cmd(uint8_t cmd, int32_t arg);      /* any -> network task */
void app_lock(void);
void app_unlock(void);
void app_str_set(char *dst, size_t dstsz, const char *src);   /* copies as valid UTF-8 */
size_t utf8_clean(char *dst, size_t dstsz, const char *src);
void ui_sanitize(char *s);
void app_str_get(char *dst, size_t dstsz, const char *src);
void app_log(const char *fmt, ...);

/* library.c */
int         lib_scan(void);
int         lib_count(void);
const char *lib_path(int i);
const char *lib_name(int i);

/* config.c */
void cfg_defaults(void);
int  cfg_load(void);
int  cfg_save(void);

/* tasks */
void player_init(void);
void player_task(void *arg);
void radio_task(void *arg);
void gui_task(void *arg);

/* board */
void *sdram_alloc(size_t bytes);

#endif
