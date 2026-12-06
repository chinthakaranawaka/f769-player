#ifndef UI_H
#define UI_H
void ui_splash(const char *msg);   /* one centred line, used while booting */
void ui_create(void);              /* build all screens and start the refresh timer */
void ui_show_tab(int idx);
#endif
