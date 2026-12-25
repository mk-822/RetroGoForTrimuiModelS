#include "ui_settings.h"

#include "ff.h"
#include "model_s_audio.h"
#include "model_s_games.h"
#include "model_s_lcd.h"
#include "rg_system.h"

#include <stddef.h>
#include <string.h>

static const char settings_path[] = "0:/RGUIPREF.BIN";
static const uint32_t magic_v1 = 0x31554752; // RGU1
static const uint32_t magic_v2 = 0x32554752; // RGU2
static const uint32_t magic_v3 = 0x33554752; // RGU3
static const uint32_t magic_v4 = 0x34554752; // RGU4
static const uint32_t magic_v5 = 0x35554752; // RGU5
static const uint32_t magic_v6 = 0x36554752; // RGU6
static const uint32_t magic_v7 = 0x37554752; // RGU7

struct UiSettingsV1 {
    char theme[THEME_NAME_LENGTH];
    uint8_t scaling, filter, brightness, volume, variant;
};
struct UiSettingsV2 {
    char theme[THEME_NAME_LENGTH];
    uint8_t scaling, filter, brightness, volume, variant;
    uint8_t system_scaling[4];
    uint8_t system_filter[4];
};
struct UiSettingsV3 {
    char theme[THEME_NAME_LENGTH];
    uint8_t scaling, filter, brightness, volume, variant;
    uint8_t system_scaling[5];
    uint8_t system_filter[5];
};
struct SettingsFileV1 {
    uint32_t magic;
    struct UiSettingsV1 prefs;
    uint32_t crc;
};
struct SettingsFileV2 {
    uint32_t magic;
    struct UiSettingsV2 prefs;
    uint32_t crc;
};
struct SettingsFileV3 {
    uint32_t magic;
    struct UiSettingsV3 prefs;
    uint32_t crc;
};
struct SettingsFileV4 {
    uint32_t magic;
    struct {
        char theme[THEME_NAME_LENGTH];
        uint8_t scaling, filter, brightness, volume, variant;
        uint8_t system_scaling[7], system_filter[7];
    } prefs;
    uint32_t crc;
};
struct UiSettingsV5 {
    char theme[THEME_NAME_LENGTH];
    uint8_t scaling, filter, brightness, volume, variant;
    uint8_t system_scaling[UI_SYSTEM_COUNT];
    uint8_t system_filter[UI_SYSTEM_COUNT];
};
struct SettingsFileV5 {
    uint32_t magic;
    struct UiSettingsV5 prefs;
    uint32_t crc;
};
struct SettingsFileV7 {
    uint32_t magic;
    struct UiSettings prefs;
    uint32_t crc;
};

struct UiSettings ui_settings = {
    .theme = "Dusk",
    .brightness = 80,
    .volume = 60,
    .variant = 1,
    .screen_timeout = SCREEN_TIMEOUT_OFF,
    .screen_timeout_scope = TIMEOUT_SCOPE_MENU,
    .language = LANG_EN
};

uint32_t ui_settings_timeout_ms(void)
{
    switch (ui_settings.screen_timeout) {
        case SCREEN_TIMEOUT_30S: return 30000u;
        case SCREEN_TIMEOUT_1M: return 60000u;
        case SCREEN_TIMEOUT_5M: return 300000u;
        default: return 0u;
    }
}

bool ui_lang_ja(void)
{
    return ui_settings.language == LANG_JA;
}

static uint8_t migrate_brightness(uint8_t old_level)
{
    static const uint8_t map[6] = {30, 20, 40, 60, 80, 95};
    return old_level <= 5u ? map[old_level] : 80u;
}

static uint8_t migrate_volume(uint8_t old_level)
{
    static const uint8_t map[9] = {0, 30, 45, 55, 65, 75, 85, 95, 100};
    return old_level <= 8u ? map[old_level] : 60u;
}

void ui_settings_apply(void)
{
    lcd_set_brightness(ui_settings.brightness);
    speaker_set_volume(ui_settings.volume);
}

unsigned ui_settings_scaling(void)
{
    unsigned sys = (unsigned)model_s_game_system();
    return (sys > ROM_NONE && sys < UI_SYSTEM_COUNT) ? ui_settings.system_scaling[sys] : ui_settings.scaling;
}

unsigned ui_settings_filter(void)
{
    unsigned sys = (unsigned)model_s_game_system();
    return (sys > ROM_NONE && sys < UI_SYSTEM_COUNT) ? ui_settings.system_filter[sys] : ui_settings.filter;
}

void ui_settings_set_scaling(unsigned value)
{
    if (value >= SCALE_COUNT) {
        return;
    }
    unsigned sys = (unsigned)model_s_game_system();
    if (sys > ROM_NONE && sys < UI_SYSTEM_COUNT) {
        ui_settings.system_scaling[sys] = (uint8_t)value;
    } else {
        ui_settings.scaling = (uint8_t)value;
    }
}

void ui_settings_set_filter(unsigned value)
{
    uint8_t v = (uint8_t)(value < FILTER_COUNT ? value : FILTER_NEAREST);
    unsigned sys = (unsigned)model_s_game_system();
    if (sys > ROM_NONE && sys < UI_SYSTEM_COUNT) {
        ui_settings.system_filter[sys] = v;
    } else {
        ui_settings.filter = v;
    }
}

static bool valid_common_pct(const char *theme, uint8_t scaling, uint8_t filter,
                             uint8_t brightness, uint8_t volume, uint8_t variant)
{
    return scaling < SCALE_COUNT && filter < FILTER_COUNT &&
           brightness >= UI_BRIGHTNESS_MIN && brightness <= UI_BRIGHTNESS_MAX &&
           volume <= UI_VOLUME_MAX && variant >= 1 && variant <= 4 &&
           memchr(theme, 0, THEME_NAME_LENGTH) &&
           !strpbrk(theme, "/\\:") && strcmp(theme, "..") != 0;
}

static bool valid_common_legacy(const char *theme, uint8_t scaling, uint8_t filter,
                                uint8_t brightness, uint8_t volume, uint8_t variant)
{
    return scaling < SCALE_COUNT && filter < FILTER_COUNT &&
           brightness >= 1 && brightness <= 5 &&
           volume <= 8 && variant >= 1 && variant <= 4 &&
           memchr(theme, 0, THEME_NAME_LENGTH) &&
           !strpbrk(theme, "/\\:") && strcmp(theme, "..") != 0;
}

void ui_settings_load(void)
{
    FATFS volume;
    FIL file;
    if (f_mount(&volume, "0:", 1) == FR_OK && f_open(&file, settings_path, FA_READ) == FR_OK) {
        union {
            uint32_t magic;
            struct SettingsFileV1 v1;
            struct SettingsFileV2 v2;
            struct SettingsFileV3 v3;
            struct SettingsFileV4 v4;
            struct SettingsFileV5 v5;
            struct SettingsFileV7 v7;
        } record;
        UINT count = 0;
        if (f_read(&file, &record, sizeof(record), &count) == FR_OK) {
            if (count == sizeof(record.v7) && record.v7.magic == magic_v7 &&
                record.v7.crc == rg_crc32(0, (const uint8_t *)&record.v7, offsetof(struct SettingsFileV7, crc)) &&
                valid_common_pct(record.v7.prefs.theme, record.v7.prefs.scaling, record.v7.prefs.filter,
                                 record.v7.prefs.brightness, record.v7.prefs.volume, record.v7.prefs.variant) &&
                record.v7.prefs.screen_timeout < SCREEN_TIMEOUT_COUNT &&
                record.v7.prefs.screen_timeout_scope < TIMEOUT_SCOPE_COUNT &&
                record.v7.prefs.language < LANG_COUNT) {
                bool sys_ok = true;
                for (unsigned i = 0; i < UI_SYSTEM_COUNT; ++i) {
                    if (record.v7.prefs.system_scaling[i] >= SCALE_COUNT || record.v7.prefs.system_filter[i] >= FILTER_COUNT) {
                        sys_ok = false;
                    }
                }
                if (sys_ok) {
                    ui_settings = record.v7.prefs;
                }
            } else if (count == sizeof(record.v5) && record.v5.magic == magic_v6 &&
                record.v5.crc == rg_crc32(0, (const uint8_t *)&record.v5, offsetof(struct SettingsFileV5, crc)) &&
                valid_common_pct(record.v5.prefs.theme, record.v5.prefs.scaling, record.v5.prefs.filter,
                                 record.v5.prefs.brightness, record.v5.prefs.volume, record.v5.prefs.variant)) {
                bool sys_ok = true;
                for (unsigned i = 0; i < UI_SYSTEM_COUNT; ++i) {
                    if (record.v5.prefs.system_scaling[i] >= SCALE_COUNT || record.v5.prefs.system_filter[i] >= FILTER_COUNT) {
                        sys_ok = false;
                    }
                }
                if (sys_ok) {
                    memcpy(&ui_settings, &record.v5.prefs, sizeof(record.v5.prefs));
                    ui_settings.screen_timeout = SCREEN_TIMEOUT_OFF;
                    ui_settings.screen_timeout_scope = TIMEOUT_SCOPE_MENU;
                    ui_settings.language = LANG_EN;
                }
            } else if (count == sizeof(record.v5) && record.v5.magic == magic_v5 &&
                record.v5.crc == rg_crc32(0, (const uint8_t *)&record.v5, offsetof(struct SettingsFileV5, crc)) &&
                valid_common_legacy(record.v5.prefs.theme, record.v5.prefs.scaling, record.v5.prefs.filter,
                                    record.v5.prefs.brightness, record.v5.prefs.volume, record.v5.prefs.variant)) {
                bool sys_ok = true;
                for (unsigned i = 0; i < UI_SYSTEM_COUNT; ++i) {
                    if (record.v5.prefs.system_scaling[i] >= SCALE_COUNT || record.v5.prefs.system_filter[i] >= FILTER_COUNT) {
                        sys_ok = false;
                    }
                }
                if (sys_ok) {
                    memcpy(&ui_settings, &record.v5.prefs, sizeof(record.v5.prefs));
                    ui_settings.brightness = migrate_brightness(record.v5.prefs.brightness);
                    ui_settings.volume = migrate_volume(record.v5.prefs.volume);
                    ui_settings.screen_timeout = SCREEN_TIMEOUT_OFF;
                    ui_settings.screen_timeout_scope = TIMEOUT_SCOPE_MENU;
                    ui_settings.language = LANG_EN;
                }
            } else if (count == sizeof(record.v4) && record.v4.magic == magic_v4 &&
                record.v4.crc == rg_crc32(0, (const uint8_t *)&record.v4, offsetof(struct SettingsFileV4, crc)) &&
                valid_common_legacy(record.v4.prefs.theme, record.v4.prefs.scaling, record.v4.prefs.filter,
                                    record.v4.prefs.brightness, record.v4.prefs.volume, record.v4.prefs.variant)) {
                bool sys_ok = true;
                for (unsigned i = 0; i < 7; ++i) {
                    if (record.v4.prefs.system_scaling[i] >= SCALE_COUNT || record.v4.prefs.system_filter[i] >= FILTER_COUNT) {
                        sys_ok = false;
                    }
                }
                if (sys_ok) {
                    memcpy(&ui_settings, &record.v4.prefs, offsetof(struct UiSettings, system_scaling));
                    memcpy(ui_settings.system_scaling, record.v4.prefs.system_scaling, 7);
                    memcpy(ui_settings.system_filter, record.v4.prefs.system_filter, 7);
                    ui_settings.system_scaling[ROM_PCE] = ui_settings.scaling;
                    ui_settings.system_filter[ROM_PCE] = ui_settings.filter;
                    ui_settings.brightness = migrate_brightness(record.v4.prefs.brightness);
                    ui_settings.volume = migrate_volume(record.v4.prefs.volume);
                }
            } else if (count == sizeof(record.v3) && record.v3.magic == magic_v3 &&
                record.v3.crc == rg_crc32(0, (const uint8_t *)&record.v3, offsetof(struct SettingsFileV3, crc)) &&
                valid_common_legacy(record.v3.prefs.theme, record.v3.prefs.scaling, record.v3.prefs.filter,
                                    record.v3.prefs.brightness, record.v3.prefs.volume, record.v3.prefs.variant)) {
                bool sys_ok = true;
                for (unsigned i = 0; i < 5; ++i) {
                    if (record.v3.prefs.system_scaling[i] >= SCALE_COUNT || record.v3.prefs.system_filter[i] > 1) {
                        sys_ok = false;
                    }
                }
                if (sys_ok) {
                    memcpy(ui_settings.theme, record.v3.prefs.theme, THEME_NAME_LENGTH);
                    ui_settings.scaling = record.v3.prefs.scaling;
                    ui_settings.filter = record.v3.prefs.filter;
                    ui_settings.brightness = migrate_brightness(record.v3.prefs.brightness);
                    ui_settings.volume = migrate_volume(record.v3.prefs.volume);
                    ui_settings.variant = record.v3.prefs.variant;
                    for (unsigned i = 0; i < 5; ++i) {
                        ui_settings.system_scaling[i] = record.v3.prefs.system_scaling[i];
                        ui_settings.system_filter[i] = record.v3.prefs.system_filter[i];
                    }
                    for (unsigned i = 5; i < UI_SYSTEM_COUNT; ++i) {
                        ui_settings.system_scaling[i] = record.v3.prefs.scaling;
                        ui_settings.system_filter[i] = record.v3.prefs.filter;
                    }
                }
            } else if (count == sizeof(record.v2) && record.v2.magic == magic_v2 &&
                       record.v2.crc == rg_crc32(0, (const uint8_t *)&record.v2, offsetof(struct SettingsFileV2, crc)) &&
                       valid_common_legacy(record.v2.prefs.theme, record.v2.prefs.scaling, record.v2.prefs.filter,
                                           record.v2.prefs.brightness, record.v2.prefs.volume, record.v2.prefs.variant)) {
                bool sys_ok = true;
                for (unsigned i = 0; i < 4; ++i) {
                    if (record.v2.prefs.system_scaling[i] >= SCALE_COUNT || record.v2.prefs.system_filter[i] > 1) {
                        sys_ok = false;
                    }
                }
                if (sys_ok) {
                    memcpy(ui_settings.theme, record.v2.prefs.theme, THEME_NAME_LENGTH);
                    ui_settings.scaling = record.v2.prefs.scaling;
                    ui_settings.filter = record.v2.prefs.filter;
                    ui_settings.brightness = migrate_brightness(record.v2.prefs.brightness);
                    ui_settings.volume = migrate_volume(record.v2.prefs.volume);
                    ui_settings.variant = record.v2.prefs.variant;
                    for (unsigned i = 0; i < 4; ++i) {
                        ui_settings.system_scaling[i] = record.v2.prefs.system_scaling[i];
                        ui_settings.system_filter[i] = record.v2.prefs.system_filter[i];
                    }
                    ui_settings.system_scaling[4] = record.v2.prefs.scaling;
                    ui_settings.system_filter[4] = record.v2.prefs.filter;
                }
            } else if (count == sizeof(record.v1) && record.v1.magic == magic_v1 &&
                       record.v1.crc == rg_crc32(0, (const uint8_t *)&record.v1, offsetof(struct SettingsFileV1, crc)) &&
                       valid_common_legacy(record.v1.prefs.theme, record.v1.prefs.scaling, record.v1.prefs.filter,
                                           record.v1.prefs.brightness, record.v1.prefs.volume, record.v1.prefs.variant)) {
                memcpy(ui_settings.theme, record.v1.prefs.theme, THEME_NAME_LENGTH);
                ui_settings.scaling = record.v1.prefs.scaling;
                ui_settings.filter = record.v1.prefs.filter;
                ui_settings.brightness = migrate_brightness(record.v1.prefs.brightness);
                ui_settings.volume = migrate_volume(record.v1.prefs.volume);
                ui_settings.variant = record.v1.prefs.variant;
                for (unsigned i = 0; i < UI_SYSTEM_COUNT; ++i) {
                    ui_settings.system_scaling[i] = record.v1.prefs.scaling;
                    ui_settings.system_filter[i] = record.v1.prefs.filter;
                }
            }
        }
        f_close(&file);
    }
    f_mount(NULL, "0:", 0);
    ui_settings_apply();
}

bool ui_settings_save(void)
{
    FATFS volume;
    FIL file;
    bool ok = false;
    if (f_mount(&volume, "0:", 1) == FR_OK && f_open(&file, settings_path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        struct SettingsFileV7 record = {0};
        record.magic = magic_v7;
        record.prefs = ui_settings;
        record.crc = rg_crc32(0, (const uint8_t *)&record, offsetof(struct SettingsFileV7, crc));
        UINT count;
        ok = f_write(&file, &record, sizeof(record), &count) == FR_OK && count == sizeof(record);
        if (f_close(&file) != FR_OK) {
            ok = false;
        }
    }
    f_mount(NULL, "0:", 0);
    return ok;
}
