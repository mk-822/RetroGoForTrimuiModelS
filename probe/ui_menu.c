#include "ui_menu.h"

#include "display_test.h"
#include "model_s_audio.h"
#include "model_s_games.h"
#include "model_s_lcd.h"
#include "model_s_snes.h"
#include "resume.h"
#include "rom_menu.h"
#include "ui_settings.h"
#include "ui_text.h"
#include "ui_theme.h"
#include "battery.h"

#include <stdio.h>
#include <string.h>

enum MenuPage { CLOSED, GAME_MENU, OPTIONS, RESET_CONFIRM };
enum GameItem { CONTINUE, GAME_OPTIONS, RESET_GAME, QUIT };
enum OptionItem { SCALING, FILTER, BRIGHTNESS, VOLUME, THEME, COLORS, SNES_SOUND_OR_BACK, SNES_BACK };

static const char *const game_items[] = {
    "Continue", "Options", "Reset", "Quit"
};
static const char *const option_items[] = {
    "Scaling", "Filter", "Brightness", "Volume", "Theme", "Color variant", "Back"
};
static const char *const snes_option_items[] = {
    "Scaling", "Filter", "Brightness", "Volume", "Theme", "Color variant", "SNES Sound", "Back"
};
static const char *const scaling_names[] = {"Auto", "Native", "Fit", "Full", "Integer", "Aspect"};
static const char *const filter_names[] = {"Nearest", "Horizontal", "Bilinear"};
static uint32_t scene[LCD_WIDTH * LCD_HEIGHT];
static enum MenuPage page;
static unsigned cursor;
static bool game_context, settings_dirty, snes_sound_dirty, saving_in_menu;
static const char *message;

static bool has_snes_sound_option(void)
{
    return game_context && model_s_game_system() == ROM_SNES;
}

static unsigned option_row_count(void)
{
    return has_snes_sound_option() ? 8u : 7u;
}

static unsigned option_back_row(void)
{
    return has_snes_sound_option() ? (unsigned)SNES_BACK : (unsigned)SNES_SOUND_OR_BACK;
}

static const char *option_value(unsigned row, char *buffer, size_t size)
{
    switch (row) {
        case SCALING: return scaling_names[ui_settings_scaling()];
        case FILTER: return filter_names[ui_settings_filter() < FILTER_COUNT ? ui_settings_filter() : 0u];
        case THEME: return ui_settings.theme;
        case BRIGHTNESS: snprintf(buffer, size, "%u%%", ui_settings.brightness); break;
        case VOLUME: snprintf(buffer, size, "%u%%", ui_settings.volume); break;
        case COLORS: snprintf(buffer, size, "%u/4", ui_settings.variant); break;
        case SNES_SOUND_OR_BACK: {
            static const char *const snes_sound_names[] = {"Fast 16k", "Accurate 16k", "Accurate 32k"};
            return has_snes_sound_option() ? snes_sound_names[model_s_snes_sound_mode()] : "";
        }
        default: return "";
    }
    return buffer;
}

static void draw(void)
{
    if (!game_context) {
        rom_menu_draw();
    }
    uint32_t *pixels = lcd_draw_buffer();
    if (game_context) {
        for (unsigned i = 0; i < LCD_WIDTH * LCD_HEIGHT; ++i) {
            pixels[i] = (scene[i] >> 1) & 0x7f7f7fu;
        }
    }

    const char *title = "RETRO-GO";
    if (page == OPTIONS) {
        switch (model_s_game_system()) {
            case ROM_NES: title = "OPTIONS (NES)"; break;
            case ROM_GB: title = "OPTIONS (GB/GBC)"; break;
            case ROM_SNES: title = "OPTIONS (SNES)"; break;
            case ROM_GBA: title = "OPTIONS (GBA)"; break;
            case ROM_GG: title = "OPTIONS (GG/SMS)"; break;
            case ROM_PCE: title = "OPTIONS (PCE)"; break;
            case ROM_MD: title = "OPTIONS (MD/GEN)"; break;
            default: title = "OPTIONS"; break;
        }
    } else if (page == RESET_CONFIRM) {
        title = "RESTART GAME?";
    }
    static const char *const reset_items[] = {"Cancel", "Restart"};
    const char *const *items = page == OPTIONS ? (has_snes_sound_option() ? snes_option_items : option_items) : page == RESET_CONFIRM ? reset_items : game_items;
    unsigned rows = page == OPTIONS ? option_row_count() : page == RESET_CONFIRM ? 2 : 4;
    unsigned w = 224;
    unsigned x = (LCD_WIDTH - w) / 2;
    unsigned h = 44 + 16 * rows;
    unsigned y = (LCD_HEIGHT - h) / 2;
    screen_rect(pixels, x + 4, y + 3, w, h, 0x090d13);
    screen_rect(pixels, x, y, w, h, ui_theme.dialog_border);
    screen_rect(pixels, x + 1, y + 1, w - 2, h - 2, ui_theme.dialog_bg);
    ui_text(pixels, x + 10, y + 5, w - 20, title, 1, ui_theme.dialog_fg);
    battery_draw(pixels, x + w - 37, y + 5);
    screen_rect(pixels, x + 8, y + 20, w - 16, 1, ui_theme.dialog_border);
    for (unsigned i = 0; i < rows; ++i) {
        unsigned row = y + 24 + 16 * i;
        uint32_t fg = ui_theme.dialog_fg;
        if (i == cursor) {
            uint32_t bg = ui_theme.selected_bg;
            if (bg != UI_TRANSPARENT) {
                screen_rect(pixels, x + 8, row, w - 16, 15, bg);
                fg = ui_theme.selected_fg;
            }
            screen_rect(pixels, x + 8, row + 2, 2, 11, ui_theme.accent);
        }
        ui_text(pixels, x + 14, row + 2, w - 28, items[i], 1, fg);
        if (page == OPTIONS) {
            char buffer[16];
            const char *value = option_value(i, buffer, sizeof(buffer));
            unsigned width = ui_text_width(value);
            if (width > 110) {
                width = 110;
            }
            ui_text(pixels, x + w - 12 - width, row + 2, width, value, 1, fg);
        }
    }
    ui_text(pixels, x + 10, y + h - 15, w - 20,
            page == OPTIONS ? "Left/Right Change  B Back" : "A Select  B Back", 1, ui_theme.dialog_fg);
    if (message) {
        unsigned mw = ui_text_width(message);
        if (mw > LCD_WIDTH - 12) {
            mw = LCD_WIDTH - 12;
        }
        screen_rect(pixels, 6, LCD_HEIGHT - 18, mw + 8, 14, ui_theme.dialog_bg);
        ui_text(pixels, 10, LCD_HEIGHT - 16, mw, message, 1, ui_theme.accent);
    }
    lcd_present();
}

static void open_options(void)
{
    resume_drain();
    page = OPTIONS;
    cursor = 0;
    ui_theme_scan();
}

void ui_menu_open(bool in_game)
{
    game_context = in_game;
    message = NULL;
    saving_in_menu = false;
    cursor = 0;
    if (in_game) {
        speaker_pcm_pause(true);
        resume_drain();
        lcd_copy_visible(scene);
        page = GAME_MENU;
        ui_theme_load("");
        saving_in_menu = resume_save_start();
        message = saving_in_menu ? "SAVING..." : "SAVE FAILED";
    } else {
        open_options();
    }
    draw();
}

void ui_menu_refresh(void)
{
    if (page != CLOSED) draw();
}

void ui_menu_poll(void)
{
    if (page != CLOSED && saving_in_menu && !resume_writing()) {
        saving_in_menu = false;
        message = resume_save_ok() ? "OK" : "SAVE FAILED";
        draw();
    }
}

static void close_menu(bool leave_game)
{
    resume_drain();
    saving_in_menu = false;
    page = CLOSED;
    speaker_pcm_pause(false);
    if (leave_game) {
        model_s_game_stop();
    }
    if (!model_s_game_running()) {
        rom_menu_return();
    }
}

static bool back(void)
{
    if (page == OPTIONS && (settings_dirty || snes_sound_dirty)) {
        resume_drain();
        bool ok = true;
        if (settings_dirty) {
            ok = ui_settings_save();
            settings_dirty = false;
        }
        if (snes_sound_dirty) {
            ok = model_s_snes_save_sound_pref() && ok;
            snes_sound_dirty = false;
        }
        if (!ok) {
            message = "Unable to save settings";
            return false;
        }
    }
    if (page == RESET_CONFIRM || (page == OPTIONS && game_context)) {
        cursor = page == RESET_CONFIRM ? RESET_GAME : GAME_OPTIONS;
        page = GAME_MENU;
    } else {
        close_menu(false);
    }
    return true;
}

static unsigned cycle(unsigned value, unsigned count, int direction)
{
    return (value + count + direction) % count;
}

static uint8_t step_pct(uint8_t value, int direction, uint8_t min_v, uint8_t max_v, bool wrap)
{
    int next = (int)value + direction * (int)UI_STEP_PCT;
    if (next < (int)min_v) {
        return wrap ? max_v : min_v;
    }
    if (next > (int)max_v) {
        return wrap ? min_v : max_v;
    }
    return (uint8_t)next;
}

static void change_option(int direction, bool wrap_pct)
{
    switch (cursor) {
        case SCALING: ui_settings_set_scaling(cycle(ui_settings_scaling(), SCALE_COUNT, direction)); break;
        case FILTER: ui_settings_set_filter(cycle(ui_settings_filter(), FILTER_COUNT, direction)); break;
        case BRIGHTNESS:
            ui_settings.brightness = step_pct(ui_settings.brightness, direction,
                                              UI_BRIGHTNESS_MIN, UI_BRIGHTNESS_MAX, wrap_pct);
            break;
        case VOLUME:
            ui_settings.volume = step_pct(ui_settings.volume, direction,
                                          0, UI_VOLUME_MAX, wrap_pct);
            break;
        case THEME: ui_theme_choose(direction); break;
        case COLORS: ui_settings.variant = cycle(ui_settings.variant - 1, 4, direction) + 1; break;
        case SNES_SOUND_OR_BACK:
            if (has_snes_sound_option()) {
                model_s_snes_set_sound_mode(cycle(model_s_snes_sound_mode(), SNES_SOUND_COUNT, direction));
                snes_sound_dirty = true;
            }
            return;
        default: return;
    }
    settings_dirty = true;
    ui_settings_apply();
    if (game_context) {
        ui_theme_load("");
    }
}

static void select_game_item(void)
{
    switch (cursor) {
        case CONTINUE: close_menu(false); break;
        case GAME_OPTIONS: open_options(); break;
        case RESET_GAME: page = RESET_CONFIRM; cursor = 0; break;
        case QUIT:
            if (resume_to_menu()) {
                close_menu(true);
            } else {
                message = "Unable to save menu boot setting";
            }
            break;
    }
}

void ui_menu_press(uint16_t pressed)
{
    if (!pressed) {
        return;
    }
    if (!saving_in_menu && message && strcmp(message, "OK") != 0) {
        message = NULL;
    }
    unsigned count = page == OPTIONS ? option_row_count() : page == RESET_CONFIRM ? 2 : 4;
    if (pressed & ((1u << BUTTON_MENU) | (1u << BUTTON_B))) {
        back();
    } else if (pressed & (1u << BUTTON_UP)) {
        cursor = cycle(cursor, count, -1);
    } else if (pressed & (1u << BUTTON_DOWN)) {
        cursor = cycle(cursor, count, 1);
    } else if (page == OPTIONS && (pressed & ((1u << BUTTON_LEFT) | (1u << BUTTON_RIGHT)))) {
        change_option(pressed & (1u << BUTTON_LEFT) ? -1 : 1, false);
    } else if (pressed & ((1u << BUTTON_A) | (1u << BUTTON_START))) {
        if (page == GAME_MENU) {
            select_game_item();
        } else if (page == OPTIONS && cursor != option_back_row()) {
            change_option(1, true);
        } else if (page == RESET_CONFIRM && cursor == 1) {
            close_menu(!resume_restart_current());
        } else {
            back();
        }
    }
    if (page != CLOSED) {
        draw();
    }
}

bool ui_menu_active(void)
{
    return page != CLOSED;
}

void ui_menu_status(char *reply, size_t size)
{
    snprintf(reply, size, "ui=%s cursor=%u scale=%s filter=%u theme=%.31s variant=%u brightness=%u volume=%u\r\n",
             page == OPTIONS ? "options" : page == GAME_MENU ? "game" : page == RESET_CONFIRM ? "reset" : "closed",
             cursor, scaling_names[ui_settings_scaling()], ui_settings_filter(), ui_settings.theme,
             ui_settings.variant, ui_settings.brightness, ui_settings.volume);
}
