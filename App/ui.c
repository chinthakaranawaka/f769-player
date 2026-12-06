/* Touch UI (LVGL 9, 800x480): Player / Library / Radio / Equalizer / Effects / Settings tabs
 * above a permanent strip with spectrum analyser, VU meters and volume. */
#include "ui.h"
#include "app.h"
#include "dsp.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

#define C_BG      lv_color_hex(0x0e1217)
#define C_PANEL   lv_color_hex(0x1a2029)
#define C_PANEL2  lv_color_hex(0x252d38)
#define C_ACCENT  lv_color_hex(0x19c3ff)
#define C_ACCENT2 lv_color_hex(0xff4d8d)
#define C_TEXT    lv_color_hex(0xe9eef4)
#define C_DIM     lv_color_hex(0x8a97a8)
#define TAB_H     46
#define STRIP_H   108
#define STRIP_Y   (480 - STRIP_H)

static lv_obj_t *tv, *kb;
/* player tab */
static lv_obj_t *img_art, *lbl_art, *lbl_title, *lbl_artist, *lbl_album, *lbl_info;
static lv_obj_t *sld_seek, *lbl_pos, *lbl_dur, *lbl_play, *btn_shuf, *btn_rep, *lbl_rep;
static lv_image_dsc_t art_dsc;
/* radio tab */
static lv_obj_t *lbl_net, *lbl_rstation, *lbl_rtitle, *lbl_rstate, *bar_buf;
/* eq tab */
static lv_obj_t *eq_sld[EQ_BANDS], *eq_lbl[EQ_BANDS], *sld_pre, *lbl_pre;
/* strip */
static lv_obj_t *spec, *vu_bar[2], *sld_vol, *lbl_vol;
/* settings */
static lv_obj_t *ta_ssid, *ta_pass, *lbl_wifi;

static uint8_t  sp_val[SPECTRUM_BANDS], sp_peak[SPECTRUM_BANDS], sp_hold[SPECTRUM_BANDS];
static uint32_t seen_meta = ~0u, seen_art = ~0u, seen_net = ~0u, save_at;
static uint8_t  save_pending, seen_state = 0xff, seen_shuf = 0xff, seen_rep = 0xff;

typedef struct { uint8_t *val; lv_obj_t *lbl; } knob_t;
static knob_t knobs[8];
static int    n_knobs;

static void settings_changed(void) { save_pending = 1; save_at = lv_tick_get() + 3000; }
static void dsp_changed(void) { g_dsp.dirty = 1; settings_changed(); }

/* ------------------------------------------------------------------ helpers */
static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, C_PANEL, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 10, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static lv_obj_t *label(lv_obj_t *parent, const char *txt, const lv_font_t *font, lv_color_t col, int x, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_obj_set_pos(l, x, y);
    return l;
}
static lv_obj_t *button(lv_obj_t *parent, const char *txt, int x, int y, int w, int h, lv_event_cb_t cb, void *user, lv_obj_t **lbl_out)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, C_PANEL2, 0);
    lv_obj_set_style_bg_color(b, C_ACCENT, LV_STATE_PRESSED);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, C_TEXT, 0);
    lv_obj_center(l);
    if (lbl_out) *lbl_out = l;
    return b;
}
static void style_slider(lv_obj_t *s)
{
    lv_obj_set_style_bg_color(s, C_PANEL2, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, C_TEXT, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 5, LV_PART_KNOB);
}
static void fmt_time(char *b, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    snprintf(b, n, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}
static lv_obj_t *page(const char *name)
{
    lv_obj_t *p = lv_tabview_add_tab(tv, name);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

/* ------------------------------------------------------------------ player tab */
static void cmd_cb(lv_event_t *e) { app_cmd((uint8_t)(uintptr_t)lv_event_get_user_data(e), 0); }
static void shuffle_cb(lv_event_t *e) { (void)e; g_app.shuffle = !g_app.shuffle; settings_changed(); }
static void repeat_cb(lv_event_t *e) { (void)e; g_app.repeat = (uint8_t)((g_app.repeat + 1) % 3); settings_changed(); }
static void seek_cb(lv_event_t *e) { app_cmd(CMD_SEEK, lv_slider_get_value(lv_event_get_target(e))); }

static void build_player(lv_obj_t *p)
{
    lv_obj_t *frame = panel(p, 16, 14, ART_W + 8, ART_H + 8);
    lbl_art = label(frame, LV_SYMBOL_AUDIO, &lv_font_montserrat_48, C_PANEL2, 0, 0);
    lv_obj_center(lbl_art);
    art_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    art_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    art_dsc.header.w = ART_W; art_dsc.header.h = ART_H; art_dsc.header.stride = ART_W * 2;
    art_dsc.data = (const uint8_t *)g_art_px; art_dsc.data_size = ART_W * ART_H * 2;
    img_art = lv_image_create(frame);
    lv_image_set_src(img_art, &art_dsc);
    lv_obj_set_pos(img_art, 4, 4);
    lv_obj_add_flag(img_art, LV_OBJ_FLAG_HIDDEN);

    int x = 248, w = 800 - x - 16;
    lbl_title = label(p, "Nothing playing", &lv_font_montserrat_28, C_TEXT, x, 14);
    lv_obj_set_width(lbl_title, w); lv_label_set_long_mode(lbl_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lbl_artist = label(p, "Pick a track in Library or a station in Radio", &lv_font_montserrat_20, C_ACCENT, x, 54);
    lv_obj_set_width(lbl_artist, w); lv_label_set_long_mode(lbl_artist, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lbl_album = label(p, "", &lv_font_montserrat_16, C_DIM, x, 86);
    lv_obj_set_width(lbl_album, w); lv_label_set_long_mode(lbl_album, LV_LABEL_LONG_CLIP);
    lbl_info = label(p, "", &lv_font_montserrat_14, C_DIM, x, 112);

    sld_seek = lv_slider_create(p);
    lv_obj_set_pos(sld_seek, x + 6, 150); lv_obj_set_size(sld_seek, w - 12, 10);
    lv_slider_set_range(sld_seek, 0, 1000);
    style_slider(sld_seek);
    lv_obj_add_event_cb(sld_seek, seek_cb, LV_EVENT_RELEASED, NULL);
    lbl_pos = label(p, "0:00", &lv_font_montserrat_14, C_DIM, x, 172);
    lbl_dur = label(p, "0:00", &lv_font_montserrat_14, C_DIM, 0, 172);
    lv_obj_set_width(lbl_dur, 60); lv_obj_set_x(lbl_dur, 800 - 16 - 60);
    lv_obj_set_style_text_align(lbl_dur, LV_TEXT_ALIGN_RIGHT, 0);

    int y = 212, cx = x + w / 2;
    btn_shuf = button(p, LV_SYMBOL_SHUFFLE, cx - 230, y + 8, 64, 48, shuffle_cb, NULL, NULL);
    button(p, LV_SYMBOL_PREV, cx - 150, y + 4, 80, 56, cmd_cb, (void *)(uintptr_t)CMD_PREV, NULL);
    lv_obj_t *bp = button(p, LV_SYMBOL_PLAY, cx - 52, y - 6, 104, 76, cmd_cb, (void *)(uintptr_t)CMD_TOGGLE, &lbl_play);
    lv_obj_set_style_bg_color(bp, C_ACCENT, 0);
    lv_obj_set_style_bg_color(bp, C_ACCENT2, LV_STATE_PRESSED);
    lv_obj_set_style_text_font(lbl_play, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl_play, C_BG, 0);
    button(p, LV_SYMBOL_NEXT, cx + 70, y + 4, 80, 56, cmd_cb, (void *)(uintptr_t)CMD_NEXT, NULL);
    btn_rep = button(p, LV_SYMBOL_LOOP, cx + 166, y + 8, 64, 48, repeat_cb, NULL, &lbl_rep);
    button(p, LV_SYMBOL_STOP, 16 + (ART_W + 8 - 64) / 2, 240, 64, 44, cmd_cb, (void *)(uintptr_t)CMD_STOP, NULL);
}

/* ------------------------------------------------------------------ library tab */
static void track_cb(lv_event_t *e)
{
    uint32_t row, col;
    lv_table_get_selected_cell(lv_event_get_target(e), &row, &col);
    if (row == LV_TABLE_CELL_NONE) return;
    app_cmd(CMD_PLAY_TRACK, (int32_t)row);
    ui_show_tab(0);
}
static void build_library(lv_obj_t *p)
{
    int n = lib_count();
    if (n <= 0) {
        lv_obj_t *l = label(p, g_app.sd_ok ? "No MP3 files found on the SD card" : "No SD card - insert a FAT32 card and reset",
                            &lv_font_montserrat_20, C_DIM, 0, 0);
        lv_obj_center(l);
        return;
    }
    lv_obj_t *t = lv_table_create(p);
    lv_obj_set_pos(t, 8, 6); lv_obj_set_size(t, 784, 480 - TAB_H - STRIP_H - 12);
    lv_table_set_column_count(t, 1);
    lv_table_set_column_width(t, 0, 760);
    lv_table_set_row_count(t, (uint32_t)n);
    lv_obj_set_style_bg_color(t, C_BG, 0);
    lv_obj_set_style_border_width(t, 0, 0);
    lv_obj_set_style_bg_color(t, C_PANEL, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(t, C_ACCENT, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(t, C_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_border_color(t, C_BG, LV_PART_ITEMS);
    lv_obj_set_style_pad_ver(t, 11, LV_PART_ITEMS);
    char name[80];
    for (int i = 0; i < n; i++) {
        snprintf(name, sizeof name, "%s", lib_name(i));
        size_t l = strlen(name);
        if (l > 4 && name[l - 4] == '.') name[l - 4] = 0;
        for (char *c = name; *c; c++) if ((unsigned char)*c >= 0x80) *c = '?';   /* names arrive in the FAT code page, not UTF-8 */
        lv_table_set_cell_value(t, (uint32_t)i, 0, name);
    }
    lv_obj_add_event_cb(t, track_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* ------------------------------------------------------------------ radio tab */
static void station_cb(lv_event_t *e) { app_cmd(CMD_PLAY_STATION, (int32_t)(intptr_t)lv_event_get_user_data(e)); }

static void build_radio(lv_obj_t *p)
{
    lv_obj_t *list = lv_list_create(p);
    lv_obj_set_pos(list, 8, 6); lv_obj_set_size(list, 384, 480 - TAB_H - STRIP_H - 12);
    lv_obj_set_style_bg_color(list, C_PANEL, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    for (int i = 0; i < g_cfg.n_stations; i++) {
        lv_obj_t *b = lv_list_add_button(list, LV_SYMBOL_AUDIO, g_cfg.stations[i].name);
        lv_obj_set_style_bg_color(b, C_PANEL, 0);
        lv_obj_set_style_bg_color(b, C_ACCENT, LV_STATE_PRESSED);
        lv_obj_set_style_text_color(b, C_TEXT, 0);
        lv_obj_set_style_pad_ver(b, 13, 0);
        lv_obj_add_event_cb(b, station_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    lv_obj_t *r = panel(p, 400, 6, 392, 480 - TAB_H - STRIP_H - 12);
    lbl_net = label(r, LV_SYMBOL_WIFI "  ...", &lv_font_montserrat_14, C_DIM, 16, 14);
    lv_obj_set_width(lbl_net, 360); lv_label_set_long_mode(lbl_net, LV_LABEL_LONG_CLIP);
    lbl_rstation = label(r, "No station selected", &lv_font_montserrat_20, C_TEXT, 16, 50);
    lv_obj_set_width(lbl_rstation, 360); lv_label_set_long_mode(lbl_rstation, LV_LABEL_LONG_CLIP);
    lbl_rtitle = label(r, "", &lv_font_montserrat_16, C_ACCENT, 16, 84);
    lv_obj_set_width(lbl_rtitle, 360); lv_label_set_long_mode(lbl_rtitle, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lbl_rstate = label(r, "", &lv_font_montserrat_14, C_DIM, 16, 130);
    bar_buf = lv_bar_create(r);
    lv_obj_set_pos(bar_buf, 16, 158); lv_obj_set_size(bar_buf, 360, 8);
    lv_obj_set_style_bg_color(bar_buf, C_PANEL2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_buf, C_ACCENT2, LV_PART_INDICATOR);
    button(r, LV_SYMBOL_STOP "  Stop", 16, 250, 130, 46, cmd_cb, (void *)(uintptr_t)CMD_STOP, NULL);
    button(r, LV_SYMBOL_PREV, 196, 250, 80, 46, cmd_cb, (void *)(uintptr_t)CMD_PREV, NULL);
    button(r, LV_SYMBOL_NEXT, 292, 250, 80, 46, cmd_cb, (void *)(uintptr_t)CMD_NEXT, NULL);
}

/* ------------------------------------------------------------------ equalizer tab */
static const char *preset_names = "Flat\nRock\nPop\nJazz\nClassical\nBass boost\nTreble boost\nVocal\nDance";
static const int8_t presets[][EQ_BANDS] = {
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 5, 4, 3, 1, -1, -1, 1, 3, 4, 5 },
    { -2, -1, 0, 2, 4, 4, 2, 0, -1, -2 },
    { 3, 2, 1, 2, -2, -2, 0, 1, 2, 3 },
    { 4, 3, 2, 1, -1, -1, 0, 2, 3, 4 },
    { 8, 7, 5, 3, 1, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 1, 3, 5, 7, 8 },
    { -3, -2, 0, 2, 4, 4, 3, 1, 0, -2 },
    { 6, 5, 3, 0, -1, -2, 0, 2, 4, 4 },
};
static void eq_refresh(void)
{
    for (int i = 0; i < EQ_BANDS; i++) {
        lv_slider_set_value(eq_sld[i], g_dsp.eq_gain[i], LV_ANIM_OFF);
        lv_label_set_text_fmt(eq_lbl[i], "%+d", g_dsp.eq_gain[i]);
    }
    lv_slider_set_value(sld_pre, g_dsp.preamp, LV_ANIM_OFF);
    lv_label_set_text_fmt(lbl_pre, "Preamp %+d dB", g_dsp.preamp);
}
static void eq_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    g_dsp.eq_gain[i] = (int8_t)lv_slider_get_value(lv_event_get_target(e));
    lv_label_set_text_fmt(eq_lbl[i], "%+d", g_dsp.eq_gain[i]);
    dsp_changed();
}
static void pre_cb(lv_event_t *e)
{
    g_dsp.preamp = (int8_t)lv_slider_get_value(lv_event_get_target(e));
    lv_label_set_text_fmt(lbl_pre, "Preamp %+d dB", g_dsp.preamp);
    dsp_changed();
}
static void preset_cb(lv_event_t *e)
{
    uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= sizeof presets / sizeof presets[0]) return;
    memcpy(g_dsp.eq_gain, presets[i], EQ_BANDS);
    eq_refresh(); dsp_changed();
}
static void flag_cb(lv_event_t *e)
{
    uint8_t *f = lv_event_get_user_data(e);
    *f = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    dsp_changed();
}
static lv_obj_t *toggle(lv_obj_t *parent, int x, int y, uint8_t *flag)
{
    lv_obj_t *s = lv_switch_create(parent);
    lv_obj_set_pos(s, x, y); lv_obj_set_size(s, 52, 28);
    lv_obj_set_style_bg_color(s, C_PANEL2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, C_ACCENT, LV_PART_INDICATOR | LV_STATE_CHECKED);
    if (*flag) lv_obj_add_state(s, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s, flag_cb, LV_EVENT_VALUE_CHANGED, flag);
    return s;
}
static void build_eq(lv_obj_t *p)
{
    label(p, "EQ", &lv_font_montserrat_20, C_TEXT, 20, 18);
    toggle(p, 60, 16, &g_dsp.eq_on);
    lv_obj_t *dd = lv_dropdown_create(p);
    lv_dropdown_set_options(dd, preset_names);
    lv_obj_set_pos(dd, 134, 10); lv_obj_set_size(dd, 190, 40);
    lv_obj_set_style_bg_color(dd, C_PANEL2, 0);
    lv_obj_set_style_text_color(dd, C_TEXT, 0);
    lv_obj_set_style_border_width(dd, 0, 0);
    lv_obj_add_event_cb(dd, preset_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lbl_pre = label(p, "", &lv_font_montserrat_14, C_DIM, 350, 20);
    sld_pre = lv_slider_create(p);
    lv_obj_set_pos(sld_pre, 490, 24); lv_obj_set_size(sld_pre, 280, 10);
    lv_slider_set_range(sld_pre, -12, 6);
    style_slider(sld_pre);
    lv_obj_add_event_cb(sld_pre, pre_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *box = panel(p, 8, 62, 784, 480 - TAB_H - STRIP_H - 68);
    static const char *names[EQ_BANDS] = { "31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k" };
    for (int i = 0; i < EQ_BANDS; i++) {
        int cx = 40 + i * 78;
        eq_lbl[i] = label(box, "0", &lv_font_montserrat_14, C_ACCENT, cx - 20, 8);
        lv_obj_set_width(eq_lbl[i], 40); lv_obj_set_style_text_align(eq_lbl[i], LV_TEXT_ALIGN_CENTER, 0);
        eq_sld[i] = lv_slider_create(box);
        lv_obj_set_pos(eq_sld[i], cx - 6, 36); lv_obj_set_size(eq_sld[i], 12, 180);
        lv_slider_set_range(eq_sld[i], -12, 12);
        style_slider(eq_sld[i]);
        lv_obj_set_ext_click_area(eq_sld[i], 24);
        lv_obj_add_event_cb(eq_sld[i], eq_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
        lv_obj_t *n = label(box, names[i], &lv_font_montserrat_14, C_DIM, cx - 20, 228);
        lv_obj_set_width(n, 40); lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
    }
    eq_refresh();
}

/* ------------------------------------------------------------------ effects tab */
static void knob_cb(lv_event_t *e)
{
    knob_t *k = lv_event_get_user_data(e);
    *k->val = (uint8_t)lv_arc_get_value(lv_event_get_target(e));
    lv_label_set_text_fmt(k->lbl, "%d", *k->val);
    dsp_changed();
}
static void knob(lv_obj_t *parent, int x, int y, const char *name, uint8_t *val)
{
    knob_t *k = &knobs[n_knobs++];
    lv_obj_t *a = lv_arc_create(parent);
    lv_obj_set_pos(a, x, y); lv_obj_set_size(a, 84, 84);
    lv_arc_set_rotation(a, 135); lv_arc_set_bg_angles(a, 0, 270);
    lv_arc_set_range(a, 0, 100); lv_arc_set_value(a, *val);
    lv_obj_set_style_arc_width(a, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(a, C_PANEL2, LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(a, C_TEXT, LV_PART_KNOB);
    lv_obj_set_style_pad_all(a, 3, LV_PART_KNOB);
    k->val = val;
    k->lbl = lv_label_create(a);
    lv_label_set_text_fmt(k->lbl, "%d", *val);
    lv_obj_set_style_text_color(k->lbl, C_TEXT, 0);
    lv_obj_center(k->lbl);
    lv_obj_add_event_cb(a, knob_cb, LV_EVENT_VALUE_CHANGED, k);
    lv_obj_t *n = label(parent, name, &lv_font_montserrat_14, C_DIM, x - 8, y + 86);
    lv_obj_set_width(n, 100); lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
}
static lv_obj_t *fx_card(lv_obj_t *p, int col, int row, const char *title, uint8_t *flag)
{
    int h = (480 - TAB_H - STRIP_H - 18) / 2;
    lv_obj_t *c = panel(p, 8 + col * 396, 6 + row * (h + 6), 388, h);
    label(c, title, &lv_font_montserrat_16, C_TEXT, 14, 12);
    toggle(c, 14, 44, flag);
    return c;
}
static void build_fx(lv_obj_t *p)
{
    lv_obj_t *c = fx_card(p, 0, 0, "Tone", &g_dsp.tone_on);
    knob(c, 150, 16, "Bass", &g_dsp.bass);
    knob(c, 270, 16, "Treble", &g_dsp.treble);
    c = fx_card(p, 1, 0, "Stereo", &g_dsp.wide_on);
    knob(c, 210, 16, "Width", &g_dsp.width);
    c = fx_card(p, 0, 1, "Reverb", &g_dsp.rev_on);
    knob(c, 150, 16, "Room size", &g_dsp.rev_size);
    knob(c, 270, 16, "Mix", &g_dsp.rev_mix);
    c = fx_card(p, 1, 1, "Echo", &g_dsp.echo_on);
    knob(c, 90, 16, "Time", &g_dsp.echo_time);
    knob(c, 190, 16, "Feedback", &g_dsp.echo_fb);
    knob(c, 290, 16, "Mix", &g_dsp.echo_mix);
}

/* ------------------------------------------------------------------ settings tab */
static void ta_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_FOCUSED) {
        lv_keyboard_set_textarea(kb, lv_event_get_target(e));
        lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);
    } else if (code == LV_EVENT_DEFOCUSED || code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_state(lv_event_get_target(e), LV_STATE_FOCUSED);
    }
}
static void kb_cb(lv_event_t *e) { (void)e; lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN); }
static void wifi_cb(lv_event_t *e)
{
    (void)e;
    snprintf(g_cfg.wifi_ssid, sizeof g_cfg.wifi_ssid, "%s", lv_textarea_get_text(ta_ssid));
    snprintf(g_cfg.wifi_pass, sizeof g_cfg.wifi_pass, "%s", lv_textarea_get_text(ta_pass));
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    net_cmd(NETCMD_REJOIN, 0);
    settings_changed();
}
static lv_obj_t *textarea(lv_obj_t *p, int x, int y, int w, const char *txt, int pw, int maxlen)
{
    lv_obj_t *t = lv_textarea_create(p);
    lv_obj_set_pos(t, x, y); lv_obj_set_size(t, w, 42);
    lv_textarea_set_one_line(t, true);
    lv_textarea_set_max_length(t, (uint32_t)maxlen);
    lv_textarea_set_password_mode(t, pw);
    lv_textarea_set_text(t, txt);
    lv_obj_set_style_bg_color(t, C_PANEL2, 0);
    lv_obj_set_style_text_color(t, C_TEXT, 0);
    lv_obj_set_style_border_color(t, C_ACCENT, LV_STATE_FOCUSED);
    lv_obj_add_event_cb(t, ta_cb, LV_EVENT_ALL, NULL);
    return t;
}
static void build_settings(lv_obj_t *p)
{
    label(p, "Wi-Fi network", &lv_font_montserrat_14, C_DIM, 20, 12);
    ta_ssid = textarea(p, 20, 32, 300, g_cfg.wifi_ssid, 0, 32);
    label(p, "Password", &lv_font_montserrat_14, C_DIM, 340, 12);
    ta_pass = textarea(p, 340, 32, 300, g_cfg.wifi_pass, 1, 64);
    button(p, "Connect", 660, 30, 120, 46, wifi_cb, NULL, NULL);
    lbl_wifi = label(p, "", &lv_font_montserrat_16, C_ACCENT, 20, 92);
    char info[320];
    snprintf(info, sizeof info,
        "SD card: %s   |   %d tracks   |   %d stations\n"
        "Settings are stored in player.cfg, stations in stations.txt (Name|URL per line).\n"
        "Radio plays MP3 streams; settings are written when playback is stopped or paused.",
        g_app.sd_ok ? "mounted" : "not found", lib_count(), g_cfg.n_stations);
    lv_obj_t *l = label(p, info, &lv_font_montserrat_14, C_DIM, 20, 136);
    lv_obj_set_width(l, 760);
    lv_obj_set_style_text_line_space(l, 8, 0);

    kb = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(kb, 800, 236);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(kb, kb_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, kb_cb, LV_EVENT_CANCEL, NULL);
}

/* ------------------------------------------------------------------ bottom strip */
static void spec_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a, r;
    lv_obj_get_coords(o, &a);
    int w = lv_area_get_width(&a), h = lv_area_get_height(&a), bw = w / SPECTRUM_BANDS;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    for (int b = 0; b < SPECTRUM_BANDS; b++) {
        int bh = sp_val[b] * h / 255, ph = sp_peak[b] * h / 255;
        r.x1 = a.x1 + b * bw; r.x2 = r.x1 + bw - 4;
        if (bh > 1) {
            d.bg_color = lv_color_hsv_to_rgb((uint16_t)(190 + b * 140 / SPECTRUM_BANDS), 85, 100);
            r.y2 = a.y2; r.y1 = a.y2 - bh;
            lv_draw_rect(layer, &d, &r);
        }
        d.bg_color = C_TEXT;
        r.y1 = a.y2 - ph - 2; r.y2 = r.y1 + 2;
        if (r.y1 < a.y1) { r.y1 = a.y1; r.y2 = a.y1 + 2; }
        lv_draw_rect(layer, &d, &r);
    }
    d.bg_color = C_BG;                                  /* thin gaps give the LED-segment look */
    for (int y = a.y2 - 6; y > a.y1; y -= 6) {
        r.x1 = a.x1; r.x2 = a.x2; r.y1 = y; r.y2 = y;
        lv_draw_rect(layer, &d, &r);
    }
}
static void vol_show(void)
{
    lv_label_set_text_fmt(lbl_vol, LV_SYMBOL_VOLUME_MAX "  %d", g_app.volume);
    settings_changed();
}
static void vol_cb(lv_event_t *e)
{
    g_app.volume = (uint8_t)lv_slider_get_value(lv_event_get_target(e));
    vol_show();
}
static void vol_step_cb(lv_event_t *e)
{
    int v = g_app.volume + (int)(intptr_t)lv_event_get_user_data(e);
    g_app.volume = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
    lv_slider_set_value(sld_vol, g_app.volume, LV_ANIM_OFF);
    vol_show();
}
static void build_strip(lv_obj_t *scr)
{
    lv_obj_t *s = panel(scr, 0, STRIP_Y, 800, STRIP_H);
    lv_obj_set_style_radius(s, 0, 0);
    spec = lv_obj_create(s);
    lv_obj_remove_style_all(spec);
    lv_obj_set_pos(spec, 12, 8); lv_obj_set_size(spec, 576, STRIP_H - 16);
    lv_obj_add_event_cb(spec, spec_draw, LV_EVENT_DRAW_MAIN, NULL);
    for (int ch = 0; ch < 2; ch++) {
        vu_bar[ch] = lv_bar_create(s);
        lv_obj_set_pos(vu_bar[ch], 604 + ch * 22, 8); lv_obj_set_size(vu_bar[ch], 14, STRIP_H - 34);
        lv_bar_set_range(vu_bar[ch], 0, 255);
        lv_obj_set_style_radius(vu_bar[ch], 3, LV_PART_MAIN);
        lv_obj_set_style_radius(vu_bar[ch], 3, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(vu_bar[ch], C_PANEL2, LV_PART_MAIN);
        lv_obj_set_style_bg_color(vu_bar[ch], lv_color_hex(0x35e08a), LV_PART_INDICATOR);
        lv_obj_set_style_bg_grad_color(vu_bar[ch], C_ACCENT2, LV_PART_INDICATOR);
        lv_obj_set_style_bg_grad_dir(vu_bar[ch], LV_GRAD_DIR_VER, LV_PART_INDICATOR);
        lv_obj_t *l = label(s, ch ? "R" : "L", &lv_font_montserrat_14, C_DIM, 604 + ch * 22, STRIP_H - 22);
        lv_obj_set_width(l, 14); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    }
    lbl_vol = label(s, "", &lv_font_montserrat_16, C_TEXT, 664, 6);
    lv_label_set_text_fmt(lbl_vol, LV_SYMBOL_VOLUME_MAX "  %d", g_app.volume);
    sld_vol = lv_slider_create(s);
    lv_obj_set_pos(sld_vol, 672, 38); lv_obj_set_size(sld_vol, 108, 16);
    lv_slider_set_range(sld_vol, 0, 100);
    lv_slider_set_value(sld_vol, g_app.volume, LV_ANIM_OFF);
    style_slider(sld_vol);
    lv_obj_set_style_pad_all(sld_vol, 8, LV_PART_KNOB);
    lv_obj_set_ext_click_area(sld_vol, 16);
    button(s, LV_SYMBOL_MINUS, 662, 66, 56, 36, vol_step_cb, (void *)(intptr_t)-5, NULL);
    button(s, LV_SYMBOL_PLUS,  730, 66, 56, 36, vol_step_cb, (void *)(intptr_t)5, NULL);
    lv_obj_add_event_cb(sld_vol, vol_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* ------------------------------------------------------------------ periodic refresh */
static void set_btn_on(lv_obj_t *b, int on) { lv_obj_set_style_bg_color(b, on ? C_ACCENT : C_PANEL2, 0); }

static void refresh(lv_timer_t *t)
{
    (void)t;
    char a[STR_MAX], b[64];

    for (int i = 0; i < SPECTRUM_BANDS; i++) {
        uint8_t v = g_app.spectrum[i];
        sp_val[i] = v > sp_val[i] ? v : (uint8_t)(sp_val[i] > 12 ? sp_val[i] - 12 : 0);
        if (sp_val[i] >= sp_peak[i]) { sp_peak[i] = sp_val[i]; sp_hold[i] = 18; }
        else if (sp_hold[i]) sp_hold[i]--;
        else sp_peak[i] = (uint8_t)(sp_peak[i] > 4 ? sp_peak[i] - 4 : 0);
    }
    lv_obj_invalidate(spec);
    lv_bar_set_value(vu_bar[0], g_app.vu[0], LV_ANIM_OFF);
    lv_bar_set_value(vu_bar[1], g_app.vu[1], LV_ANIM_OFF);

    uint32_t pos = g_app.pos_ms, dur = g_app.dur_ms;
    fmt_time(b, sizeof b, pos); lv_label_set_text(lbl_pos, b);
    if (g_app.mode == MODE_RADIO) lv_label_set_text(lbl_dur, "LIVE");
    else { fmt_time(b, sizeof b, dur); lv_label_set_text(lbl_dur, b); }
    if (!lv_obj_has_state(sld_seek, LV_STATE_PRESSED))
        lv_slider_set_value(sld_seek, dur ? (int32_t)((uint64_t)pos * 1000 / dur) : 0, LV_ANIM_OFF);

    if (g_app.meta_seq != seen_meta) {
        seen_meta = g_app.meta_seq;
        if (g_app.mode == MODE_IDLE && g_app.notice[0]) {
            app_str_get(a, sizeof a, g_app.notice);
            lv_label_set_text(lbl_title, "Can't play this file");
            lv_label_set_text(lbl_artist, a);
            lv_label_set_text(lbl_album, "");
        } else if (g_app.mode == MODE_IDLE) {
            lv_label_set_text(lbl_title, "Nothing playing");
            lv_label_set_text(lbl_artist, "Pick a track in Library or a station in Radio");
            lv_label_set_text(lbl_album, "");
        } else {
            app_str_get(a, sizeof a, g_app.title);  lv_label_set_text(lbl_title, a);
            if (g_app.mode == MODE_RADIO) lv_label_set_text(lbl_rstation, a);
            app_str_get(a, sizeof a, g_app.artist); lv_label_set_text(lbl_artist, a);
            if (g_app.mode == MODE_RADIO) lv_label_set_text(lbl_rtitle, a);
            app_str_get(a, sizeof a, g_app.album);  lv_label_set_text(lbl_album, a);
        }
    }
    if (g_app.art_seq != seen_art) {
        seen_art = g_app.art_seq;
        if (g_app.art_valid) {
            lv_image_set_src(img_art, &art_dsc);
            lv_obj_remove_flag(img_art, LV_OBJ_FLAG_HIDDEN);
            lv_obj_invalidate(img_art);
        } else lv_obj_add_flag(img_art, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_app.state != seen_state) {
        seen_state = g_app.state;
        lv_label_set_text(lbl_play, (seen_state == PS_PLAYING || seen_state == PS_BUFFERING) ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    }
    if (g_app.shuffle != seen_shuf) { seen_shuf = g_app.shuffle; set_btn_on(btn_shuf, seen_shuf); }
    if (g_app.repeat != seen_rep) {
        seen_rep = g_app.repeat; set_btn_on(btn_rep, seen_rep);
        lv_label_set_text(lbl_rep, seen_rep == 2 ? LV_SYMBOL_LOOP " 1" : LV_SYMBOL_LOOP);
    }

    if (g_app.mode == MODE_IDLE) b[0] = 0;
    else snprintf(b, sizeof b, "%s  |  %u.%u kHz  |  %u kbps  |  %s", g_app.codec[0] ? g_app.codec : "...",
                  (unsigned)(g_app.samplerate / 1000),
                  (unsigned)(g_app.samplerate % 1000 / 100), (unsigned)g_app.bitrate_kbps, g_app.channels == 1 ? "Mono" : "Stereo");
    if (strcmp(lv_label_get_text(lbl_info), b)) lv_label_set_text(lbl_info, b);

    if (g_app.net_seq != seen_net) {
        seen_net = g_app.net_seq;
        char m[64], ip[20];
        app_str_get(m, sizeof m, g_app.net_msg); app_str_get(ip, sizeof ip, g_app.ip);
        lv_label_set_text_fmt(lbl_net, LV_SYMBOL_WIFI "  %s%s%s", m, ip[0] ? "  -  " : "", ip);
        lv_label_set_text_fmt(lbl_wifi, "%s%s%s", m, ip[0] ? "  -  IP " : "", ip);
    }
    if (g_app.mode == MODE_RADIO) {
        if (g_app.state == PS_PLAYING) snprintf(b, sizeof b, "Playing  -  %u kbps", (unsigned)g_app.bitrate_kbps);
        else snprintf(b, sizeof b, "Buffering %u%%", (unsigned)g_app.buffer_pct);
        lv_bar_set_value(bar_buf, g_app.state == PS_PLAYING ? 100 : g_app.buffer_pct, LV_ANIM_OFF);
    } else { snprintf(b, sizeof b, "Stopped"); lv_bar_set_value(bar_buf, 0, LV_ANIM_OFF); }
    if (strcmp(lv_label_get_text(lbl_rstate), b)) lv_label_set_text(lbl_rstate, b);

    if (save_pending && (int32_t)(lv_tick_get() - save_at) >= 0) { save_pending = 0; g_app.save_req = 1; }
}

/* ------------------------------------------------------------------ entry points */
void ui_show_tab(int idx) { lv_tabview_set_active(tv, (uint32_t)idx, LV_ANIM_OFF); }

void ui_splash(const char *msg)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, C_BG, 0);
    lv_obj_t *l = label(scr, msg, &lv_font_montserrat_28, C_ACCENT, 0, 0);
    lv_obj_center(l);
}

void ui_create(void)
{
    lv_display_t *disp = lv_display_get_default();
    lv_display_set_theme(disp, lv_theme_default_init(disp, C_ACCENT, C_ACCENT2, true, &lv_font_montserrat_16));
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, C_BG, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    tv = lv_tabview_create(scr);
    lv_obj_set_pos(tv, 0, 0); lv_obj_set_size(tv, 800, STRIP_Y);
    lv_tabview_set_tab_bar_position(tv, LV_DIR_TOP);
    lv_tabview_set_tab_bar_size(tv, TAB_H);
    lv_obj_set_style_bg_color(tv, C_BG, 0);
    lv_obj_t *bar = lv_tabview_get_tab_bar(tv);
    lv_obj_set_style_bg_color(bar, C_PANEL, 0);
    lv_obj_set_style_text_color(bar, C_DIM, 0);
    lv_obj_remove_flag(lv_tabview_get_content(tv), LV_OBJ_FLAG_SCROLLABLE);   /* no swipe: sliders need drags */

    build_player(page(LV_SYMBOL_PLAY "  Player"));
    build_library(page(LV_SYMBOL_LIST "  Library"));
    build_radio(page(LV_SYMBOL_WIFI "  Radio"));
    build_eq(page(LV_SYMBOL_BARS "  EQ"));
    build_fx(page(LV_SYMBOL_SHUFFLE "  Effects"));
    build_settings(page(LV_SYMBOL_SETTINGS "  Setup"));
    build_strip(scr);
    lv_timer_create(refresh, 33, NULL);
}
