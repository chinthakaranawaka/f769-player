/* Feeds random (often invalid) UTF-8 text to LVGL labels in each long mode, under AddressSanitizer.
 * usage: label_fuzz <mode: dot|scroll|clip> <sanitize: 0|1> */
#include "lvgl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void app_fatal(const char *w, const char *f, int l) { printf("%s at %s:%d\n", w, f, l); exit(3); }
void ui_sanitize(char *s);   /* from App/textutil.c when testing the fix */
static uint32_t now; static uint32_t tick(void) { return now; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) { (void)a; (void)p; lv_display_flush_ready(d); }
int main(int argc, char **argv)
{
    static uint8_t buf[800 * 40 * 2];
    lv_label_long_mode_t mode = !strcmp(argv[1], "dot") ? LV_LABEL_LONG_DOT : !strcmp(argv[1], "scroll") ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_CLIP;
    int sanitize = atoi(argv[2]);
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(800, 480);
    lv_display_set_flush_cb(d, flush);
    lv_display_set_buffers(d, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_obj_t *l[4];
    for (int i = 0; i < 4; i++) {
        l[i] = lv_label_create(lv_screen_active());
        lv_obj_set_width(l[i], 60 + i * 90);
        lv_label_set_long_mode(l[i], mode);
        lv_obj_set_pos(l[i], 0, i * 30);
    }
    srand(1);
    static const char *pieces[] = { "Artist ", "\xE2\x80\x93", " Song", "\xE2\x80\x99", "Beyonc\xE9", "\x80", "\xC3", "\xE2\x80",
                                    "Caf\xC3\xA9", " (Live) ", "\xF0\x9F\x8E\xB5", "\xBF\xBF", "Radio", "\xE9\xE9\xE9" };
    for (int it = 0; it < 4000; it++) {
        char s[96] = "";
        int np = rand() % 8 + 1;
        for (int k = 0; k < np; k++) {
            const char *p = pieces[rand() % (sizeof pieces / sizeof *pieces)];
            if (strlen(s) + strlen(p) < sizeof s - 1) strcat(s, p);
        }
        if (sanitize) ui_sanitize(s);
        lv_label_set_text(l[it % 4], s);
        now += 30; lv_timer_handler();
    }
    printf("%s mode, sanitize=%d: no memory errors\n", argv[1], sanitize);
    return 0;
}
