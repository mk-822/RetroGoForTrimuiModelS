#include "ui_theme.h"

#include "cJSON.h"
#include "display_test.h"
#include "ff.h"
#include "lodepng.h"
#include "model_s_lcd.h"
#include "tusb.h"
#include "ui_settings.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char base[] = "0:/retro-go/themes";
static const struct {
    const char *name;
    struct UiTheme theme;
} builtins[] = {
    {"Dusk", {0x101520, 0x202b40, 0x8ce6cf, 0xf4f8ff, UI_TRANSPARENT, 0xcbd8ea,
              0x8ce6cf, 0x0c2930, 0x202b40, 0xf4f8ff, 0x8ce6cf}},
    {"Amber", {0x241a17, 0x3b281e, 0xffc36b, 0xfff0de, UI_TRANSPARENT, 0xe5c6a4,
               0xffc36b, 0x312015, 0x3b281e, 0xfff0de, 0xffc36b}},
    {"Pocket", {0x1a2823, 0x293a2e, 0xc9df82, 0xf0f8d2, UI_TRANSPARENT, 0xc7d0ac,
                0xc9df82, 0x25351f, 0x293a2e, 0xf0f8d2, 0xc9df82}},
};

enum { THEME_LIMIT = 20 };
static char names[THEME_LIMIT][THEME_NAME_LENGTH];
static unsigned name_count;
static char loaded_name[THEME_NAME_LENGTH], loaded_tab[THEME_NAME_LENGTH];
static unsigned loaded_variant;
struct UiTheme ui_theme;

struct Asset {
    unsigned char *rgba;
    unsigned w, h;
};
static struct Asset background, banner, logo;

static int compare_names(const void *a, const void *b)
{
    return strcasecmp(a, b);
}

void ui_theme_scan(void)
{
    name_count = 0;
    for (unsigned i = 0; i < sizeof(builtins) / sizeof(builtins[0]); ++i) {
        strcpy(names[name_count++], builtins[i].name);
    }
    unsigned first = name_count;
    FATFS volume;
    DIR dir;
    if (f_mount(&volume, "0:", 1) == FR_OK && f_opendir(&dir, base) == FR_OK) {
        FILINFO info;
        while (name_count < THEME_LIMIT && f_readdir(&dir, &info) == FR_OK && info.fname[0]) {
            if (!(info.fattrib & AM_DIR) || info.fname[0] == '.' || strlen(info.fname) >= THEME_NAME_LENGTH) {
                continue;
            }
            bool duplicate = false;
            for (unsigned i = 0; i < name_count; ++i) {
                duplicate |= strcasecmp(names[i], info.fname) == 0;
            }
            if (!duplicate) {
                char path[96];
                snprintf(path, sizeof(path), "%s/%.31s/theme.json", base, info.fname);
                FIL check;
                if (f_open(&check, path, FA_READ) == FR_OK) {
                    strcpy(names[name_count++], info.fname);
                    f_close(&check);
                }
            }
        }
        f_closedir(&dir);
    }
    f_mount(NULL, "0:", 0);
    qsort(names + first, name_count - first, sizeof(names[0]), compare_names);
}

void ui_theme_choose(int direction)
{
    if (!name_count) {
        return;
    }
    unsigned current = 0;
    for (unsigned i = 0; i < name_count; ++i) {
        if (strcmp(names[i], ui_settings.theme) == 0) {
            current = i;
            break;
        }
    }
    strcpy(ui_settings.theme, names[(current + name_count + direction) % name_count]);
}

static uint32_t color(const cJSON *section, const char *key, uint32_t fallback, bool transparent)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(section, key);
    unsigned long value;
    if (cJSON_IsString(item)) {
        if (transparent && strcmp(item->valuestring, "transparent") == 0) {
            return UI_TRANSPARENT;
        }
        char *end;
        value = strtoul(item->valuestring, &end, 0);
        if (end == item->valuestring || *end) {
            return fallback;
        }
    } else if (cJSON_IsNumber(item) && item->valueint >= 0) {
        value = (unsigned)item->valueint;
    } else {
        return fallback;
    }
    if (value > 0xffff) {
        return fallback;
    }
    return ((value & 0xf800u) << 8) | ((value & 0x07e0u) << 5) | ((value & 0x001fu) << 3);
}

static unsigned char *read_asset(const char *path, unsigned limit, unsigned *size)
{
    FIL file;
    if (f_open(&file, path, FA_READ) != FR_OK) {
        return NULL;
    }
    *size = (unsigned)f_size(&file);
    unsigned char *data = *size && *size <= limit ? malloc(*size + 1) : NULL;
    for (unsigned offset = 0; data && offset < *size;) {
        UINT read, chunk = *size - offset;
        if (chunk > 4096) {
            chunk = 4096;
        }
        if (f_read(&file, data + offset, chunk, &read) != FR_OK || read != chunk) {
            free(data);
            data = NULL;
            break;
        }
        offset += chunk;
        tud_task();
        lcd_poll();
    }
    if (data) {
        data[*size] = 0;
    }
    f_close(&file);
    return data;
}

static bool load_png(struct Asset *asset, const char *path, unsigned max_w, unsigned max_h)
{
    unsigned size;
    unsigned char *data = read_asset(path, 512 * 1024, &size);
    if (!data) {
        return false;
    }
    LodePNGState png;
    lodepng_state_init(&png);
    png.info_raw.colortype = LCT_RGBA;
    png.info_raw.bitdepth = 8;
    png.decoder.read_text_chunks = 0;
    png.decoder.zlibsettings.max_output_size = (size_t)max_w * max_h * 8 + max_h * 7;
    unsigned w = 0, h = 0;
    bool ok = !lodepng_inspect(&w, &h, &png, data, size) && w && h && w <= max_w && h <= max_h;
    if (ok) {
        ok = lodepng_decode(&asset->rgba, &asset->w, &asset->h, &png, data, size) == 0;
    }
    lodepng_state_cleanup(&png);
    free(data);
    if (!ok) {
        free(asset->rgba);
        *asset = (struct Asset){0};
    }
    return ok;
}

void ui_theme_load(const char *tab)
{
    if (strcmp(loaded_name, ui_settings.theme) == 0 && loaded_variant == ui_settings.variant &&
        strcmp(loaded_tab, tab) == 0) {
        return;
    }
    strcpy(loaded_name, ui_settings.theme);
    snprintf(loaded_tab, sizeof(loaded_tab), "%s", tab);
    loaded_variant = ui_settings.variant;
    free(background.rgba);
    free(logo.rgba);
    free(banner.rgba);
    background = logo = banner = (struct Asset){0};
    ui_theme = builtins[0].theme;
    for (unsigned i = 0; i < sizeof(builtins) / sizeof(builtins[0]); ++i) {
        if (strcmp(loaded_name, builtins[i].name) == 0) {
            ui_theme = builtins[i].theme;
            if (loaded_variant == 2) {
                ui_theme.selected_bg = ui_theme.panel;
                ui_theme.selected_fg = ui_theme.accent;
            } else if (loaded_variant == 3) {
                ui_theme.selected_bg = ui_theme.text;
                ui_theme.selected_fg = ui_theme.background;
            } else if (loaded_variant == 4) {
                ui_theme.selected_bg = UI_TRANSPARENT;
                ui_theme.selected_fg = ui_theme.accent;
            }
            return;
        }
    }

    FATFS volume;
    if (f_mount(&volume, "0:", 1) == FR_OK) {
        char path[104];
        unsigned size;
        snprintf(path, sizeof(path), "%s/%s/theme.json", base, loaded_name);
        unsigned char *data = read_asset(path, 16384, &size);
        cJSON *json = data ? cJSON_Parse((const char *)data) : NULL;
        free(data);
        char variant[] = "launcher_1";
        variant[9] = (char)('0' + loaded_variant);
        const cJSON *launcher = cJSON_GetObjectItemCaseSensitive(json, variant);
        if (!launcher) {
            launcher = cJSON_GetObjectItemCaseSensitive(json, "launcher_1");
        }
        const cJSON *dialog = cJSON_GetObjectItemCaseSensitive(json, "dialog");
        ui_theme.background = color(launcher, "background", ui_theme.background, false);
        ui_theme.text = color(launcher, "foreground", ui_theme.text, false);
        ui_theme.list_bg = color(launcher, "list_standard_bg", ui_theme.list_bg, true);
        ui_theme.list_fg = color(launcher, "list_standard_fg", ui_theme.list_fg, false);
        ui_theme.selected_bg = color(launcher, "list_selected_bg", ui_theme.selected_bg, true);
        ui_theme.selected_fg = color(launcher, "list_selected_fg", ui_theme.selected_fg, false);
        ui_theme.dialog_bg = color(dialog, "background", ui_theme.dialog_bg, false);
        ui_theme.dialog_fg = color(dialog, "item_standard", color(dialog, "foreground", ui_theme.dialog_fg, false), false);
        ui_theme.dialog_border = color(dialog, "border", ui_theme.dialog_border, false);
        cJSON_Delete(json);

        snprintf(path, sizeof(path), "%s/%s/background_%s.png", base, loaded_name, loaded_tab);
        if (!load_png(&background, path, LCD_WIDTH, LCD_HEIGHT)) {
            snprintf(path, sizeof(path), "%s/%s/background.png", base, loaded_name);
            load_png(&background, path, LCD_WIDTH, LCD_HEIGHT);
        }
        if (loaded_tab[0]) {
            snprintf(path, sizeof(path), "%s/%s/banner_%s.png", base, loaded_name, loaded_tab);
            load_png(&banner, path, 272, 24);
            snprintf(path, sizeof(path), "%s/%s/logo_%s.png", base, loaded_name, loaded_tab);
            load_png(&logo, path, 46, 50);
        }
    }
    f_mount(NULL, "0:", 0);
}

static void draw_asset(uint32_t *pixels, const struct Asset *asset, unsigned left, unsigned top)
{
    if (!asset->rgba) {
        return;
    }
    for (unsigned y = 0; y < asset->h && top + y < LCD_HEIGHT; ++y) {
        for (unsigned x = 0; x < asset->w && left + x < LCD_WIDTH; ++x) {
            const unsigned char *c = asset->rgba + (y * asset->w + x) * 4;
            if (c[3] < 128 || (c[0] == 255 && c[1] == 0 && c[2] == 255)) {
                continue;
            }
            pixels[(top + y) * LCD_WIDTH + left + x] = (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
        }
    }
}

void ui_theme_draw_background(uint32_t *pixels)
{
    screen_rect(pixels, 0, 0, LCD_WIDTH, LCD_HEIGHT, ui_theme.background);
    if (background.rgba) {
        draw_asset(pixels, &background, 0, 0);
    } else {
        for (unsigned x = 6; x < LCD_WIDTH; x += 12) {
            for (unsigned y = 6; y < LCD_HEIGHT; y += 12) {
                pixels[y * LCD_WIDTH + x] = ui_theme.panel;
            }
        }
    }
}

int ui_theme_draw_brand(uint32_t *pixels, unsigned top)
{
    draw_asset(pixels, &banner, 47, top + 8);
    draw_asset(pixels, &logo, 0, top);
    return banner.rgba ? 2 : logo.rgba ? 1 : 0;
}
