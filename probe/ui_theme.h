#ifndef MODEL_S_UI_THEME_H
#define MODEL_S_UI_THEME_H

#include <stdint.h>

struct UiTheme {
    uint32_t background, panel, accent, text, list_bg, list_fg, selected_bg, selected_fg;
    uint32_t dialog_bg, dialog_fg, dialog_border;
};

#define UI_TRANSPARENT UINT32_C(0xffffffff)
extern struct UiTheme ui_theme;

void ui_theme_load(const char *tab);
void ui_theme_choose(int direction);
void ui_theme_scan(void);
void ui_theme_draw_background(uint32_t *pixels);
int ui_theme_draw_brand(uint32_t *pixels, unsigned top);

#endif
