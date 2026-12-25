#ifndef MODEL_S_UI_SETTINGS_H
#define MODEL_S_UI_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

enum { SCALE_AUTO, SCALE_NATIVE, SCALE_FIT, SCALE_FULL, SCALE_INTEGER, SCALE_ASPECT, SCALE_COUNT };
enum { FILTER_NEAREST, FILTER_HORIZONTAL, FILTER_BILINEAR, FILTER_COUNT };
enum {
    SCREEN_TIMEOUT_OFF = 0,
    SCREEN_TIMEOUT_30S = 1,
    SCREEN_TIMEOUT_1M = 2,
    SCREEN_TIMEOUT_5M = 3,
    SCREEN_TIMEOUT_COUNT
};
enum {
    TIMEOUT_SCOPE_MENU = 0,
    TIMEOUT_SCOPE_MENU_MUSIC = 1,
    TIMEOUT_SCOPE_ALWAYS = 2,
    TIMEOUT_SCOPE_COUNT
};
enum {
    LANG_EN = 0,
    LANG_JA = 1,
    LANG_COUNT
};
enum {
    THEME_NAME_LENGTH = 32,
    UI_BRIGHTNESS_MIN = 5,
    UI_BRIGHTNESS_MAX = 100,
    UI_VOLUME_MAX = 100,
    UI_STEP_PCT = 5,
    UI_SYSTEM_COUNT = 8
};

struct UiSettings {
    char theme[THEME_NAME_LENGTH];
    uint8_t scaling, filter, brightness, volume, variant;
    uint8_t system_scaling[UI_SYSTEM_COUNT];
    uint8_t system_filter[UI_SYSTEM_COUNT];
    uint8_t screen_timeout;
    uint8_t screen_timeout_scope;
    uint8_t language;
};

extern struct UiSettings ui_settings;

void ui_settings_load(void);
bool ui_settings_save(void);
void ui_settings_apply(void);
unsigned ui_settings_scaling(void);
unsigned ui_settings_filter(void);
void ui_settings_set_scaling(unsigned value);
void ui_settings_set_filter(unsigned value);
uint32_t ui_settings_timeout_ms(void);
bool ui_lang_ja(void);

#endif
