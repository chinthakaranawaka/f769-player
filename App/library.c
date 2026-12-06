/* Recursive scan of the SD card for *.mp3 and *.wav files. Paths live in SDRAM. */
#include "app.h"
#include "ff.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

#define MAX_TRACKS 2000
#define POOL_SIZE  (384u * 1024u)
#define MAX_DEPTH  5

static char  *pool;
static char **tracks;
static uint32_t pool_used;
static int    n_tracks;
static char   path[300];

static int ext_is(const char *n, const char *ext)
{
    size_t l = strlen(n), e = strlen(ext);
    if (l <= e || n[l - e - 1] != '.') return 0;
    for (size_t i = 0; i < e; i++) if (tolower((unsigned char)n[l - e + i]) != ext[i]) return 0;
    return 1;
}
static int is_audio(const char *n) { return ext_is(n, "mp3") || ext_is(n, "wav"); }

static void scan_dir(int depth)
{
    DIR dir; FILINFO fno;
    size_t base = strlen(path);
    if (f_opendir(&dir, path) != FR_OK) return;
    while (n_tracks < MAX_TRACKS && f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
        if (fno.fname[0] == '.' || (fno.fattrib & (AM_HID | AM_SYS))) continue;
        size_t nl = strlen(fno.fname);
        if (base + nl + 2 > sizeof path) continue;
        path[base] = '/'; memcpy(path + base + 1, fno.fname, nl + 1);
        if (fno.fattrib & AM_DIR) {
            if (depth < MAX_DEPTH) scan_dir(depth + 1);
        } else if (is_audio(fno.fname)) {
            size_t len = base + nl + 2;
            if (pool_used + len <= POOL_SIZE) {
                tracks[n_tracks] = pool + pool_used;
                memcpy(tracks[n_tracks++], path, len);
                pool_used += (uint32_t)len;
            }
        }
        path[base] = 0;
    }
    f_closedir(&dir);
}

static int cmp_path(const void *a, const void *b)
{
    const unsigned char *x = *(const unsigned char * const *)a, *y = *(const unsigned char * const *)b;
    for (;; x++, y++) {
        int cx = tolower(*x), cy = tolower(*y);
        if (cx != cy || !cx) return cx - cy;
    }
}

int lib_scan(void)
{
    if (!pool) { pool = sdram_alloc(POOL_SIZE); tracks = sdram_alloc(MAX_TRACKS * sizeof(char *)); }
    n_tracks = 0; pool_used = 0;
    strcpy(path, "0:");
    scan_dir(0);
    qsort(tracks, (size_t)n_tracks, sizeof(char *), cmp_path);
    return n_tracks;
}

int lib_count(void) { return n_tracks; }
const char *lib_path(int i) { return (i >= 0 && i < n_tracks) ? tracks[i] : ""; }
const char *lib_name(int i)
{
    const char *p = lib_path(i), *s = strrchr(p, '/');
    return s ? s + 1 : p;
}
