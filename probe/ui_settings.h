#ifndef MODEL_S_UI_SETTINGS_H
#define MODEL_S_UI_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

enum { SCALE_AUTO, SCALE_NATIVE, SCALE_FIT, SCALE_FULL, SCALE_INTEGER, SCALE_ASPECT, SCALE_COUNT };
enum { FILTER_NEAREST, FILTER_HORIZONTAL, FILTER_BILINEAR, FILTER_COUNT };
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
};

extern struct UiSettings ui_settings;

void ui_settings_load(void);
bool ui_settings_save(void);
void ui_settings_apply(void);
unsigned ui_settings_scaling(void);
unsigned ui_settings_filter(void);
void ui_settings_set_scaling(unsigned value);
void ui_settings_set_filter(unsigned value);

#endif
