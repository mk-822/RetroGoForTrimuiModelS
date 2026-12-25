#include "ui_menu.h"

#include "display_test.h"
#include "model_s_audio.h"
#include "model_s_games.h"
#include "model_s_lcd.h"
#include "model_s_snes.h"
#include "resume.h"
#include "rgapps_setup.h"
#include "rom_menu.h"
#include "ui_settings.h"
#include "ui_text.h"
#include "ui_theme.h"
#include "battery.h"

#include <stdio.h>
#include <string.h>

enum MenuPage { CLOSED, GAME_MENU, OPTIONS, RESET_CONFIRM, RGAPPS_CONFIRM, RGAPPS_RESULT };
enum GameItem { CONTINUE, GAME_OPTIONS, RESET_GAME, QUIT };
enum OptionKind {
    OPT_SCALING,
    OPT_FILTER,
    OPT_BRIGHTNESS,
    OPT_VOLUME,
    OPT_THEME,
    OPT_COLORS,
    OPT_TIMEOUT,
    OPT_TIMEOUT_SCOPE,
    OPT_LANGUAGE,
    OPT_SNES_SOUND,
    OPT_RGAPPS_SETUP,
    OPT_BACK
};
enum UiMessage {
    MSG_NONE,
    MSG_SAVING,
    MSG_OK,
    MSG_SAVE_FAILED,
    MSG_SETTINGS_SAVE_ERR,
    MSG_BOOT_SAVE_ERR
};

static const enum OptionKind top_options[] = {
    OPT_BRIGHTNESS, OPT_VOLUME, OPT_THEME, OPT_COLORS,
    OPT_TIMEOUT, OPT_TIMEOUT_SCOPE, OPT_LANGUAGE, OPT_BACK
};
static const enum OptionKind top_options_rgapps[] = {
    OPT_BRIGHTNESS, OPT_VOLUME, OPT_THEME, OPT_COLORS,
    OPT_TIMEOUT, OPT_TIMEOUT_SCOPE, OPT_LANGUAGE, OPT_RGAPPS_SETUP, OPT_BACK
};
static const enum OptionKind game_options[] = {
    OPT_SCALING, OPT_FILTER, OPT_BRIGHTNESS, OPT_VOLUME,
    OPT_THEME, OPT_COLORS, OPT_BACK
};
static const enum OptionKind snes_options[] = {
    OPT_SCALING, OPT_FILTER, OPT_BRIGHTNESS, OPT_VOLUME,
    OPT_THEME, OPT_COLORS, OPT_SNES_SOUND, OPT_BACK
};

static const char *const scaling_names_en[] = {"Auto", "Native", "Fit", "Full", "Integer", "Aspect"};
static const char *const scaling_names_ja[] = {"自動", "等倍", "フィット", "フル", "整数倍", "アスペクト"};
static const char *const filter_names_en[] = {"Nearest", "Horizontal", "Bilinear"};
static const char *const filter_names_ja[] = {"ニアレスト", "水平", "バイリニア"};
static const char *const timeout_names_en[] = {"Off", "30s", "1m", "5m"};
static const char *const timeout_names_ja[] = {"なし", "30秒", "1分", "5分"};
static const char *const scope_names_en[] = {"MENU ONLY", "MENU & MUSIC", "ALWAYS"};
static const char *const scope_names_ja[] = {"メニューのみ", "メニューと音楽", "すべて"};
static const char *const language_names[] = {"English", "日本語"};
static const char *const snes_sound_names_en[] = {"Fast 16k", "Accurate 16k", "Accurate 32k"};
static const char *const snes_sound_names_ja[] = {"高速 16k", "正確 16k", "正確 32k"};

static uint32_t scene[LCD_WIDTH * LCD_HEIGHT];
static enum MenuPage page;
static unsigned cursor;
static bool game_context, settings_dirty, snes_sound_dirty, saving_in_menu;
static bool rgapps_ready, rgapps_result_ok;
static char rgapps_result_msg[96];
static enum UiMessage message;

static bool has_snes_sound_option(void)
{
    return game_context && model_s_game_system() == ROM_SNES;
}

static const enum OptionKind *active_options(unsigned *count)
{
    if (!game_context) {
        if (rgapps_ready) {
            *count = (unsigned)(sizeof(top_options_rgapps) / sizeof(top_options_rgapps[0]));
            return top_options_rgapps;
        }
        *count = (unsigned)(sizeof(top_options) / sizeof(top_options[0]));
        return top_options;
    }
    if (has_snes_sound_option()) {
        *count = (unsigned)(sizeof(snes_options) / sizeof(snes_options[0]));
        return snes_options;
    }
    *count = (unsigned)(sizeof(game_options) / sizeof(game_options[0]));
    return game_options;
}

static unsigned option_row_count(void)
{
    unsigned count = 0;
    active_options(&count);
    return count;
}

static enum OptionKind option_kind_at(unsigned row)
{
    unsigned count = 0;
    const enum OptionKind *list = active_options(&count);
    return row < count ? list[row] : OPT_BACK;
}

static const char *option_label(enum OptionKind kind)
{
    bool ja = ui_lang_ja();
    switch (kind) {
        case OPT_SCALING: return ja ? "スケーリング" : "Scaling";
        case OPT_FILTER: return ja ? "フィルタ" : "Filter";
        case OPT_BRIGHTNESS: return ja ? "明るさ" : "Brightness";
        case OPT_VOLUME: return ja ? "音量" : "Volume";
        case OPT_THEME: return ja ? "テーマ" : "Theme";
        case OPT_COLORS: return ja ? "カラー" : "Color variant";
        case OPT_TIMEOUT: return ja ? "画面タイムアウト" : "Screen timeout";
        case OPT_TIMEOUT_SCOPE: return ja ? "タイムアウト範囲" : "Timeout scope";
        case OPT_LANGUAGE: return ja ? "言語" : "Language";
        case OPT_SNES_SOUND: return ja ? "SNES音源" : "SNES Sound";
        case OPT_RGAPPS_SETUP: return ja ? "RGApps セットアップ" : "Setup RGApps";
        case OPT_BACK: return ja ? "戻る" : "Back";
        default: return "";
    }
}

static const char *option_value(enum OptionKind kind, char *buffer, size_t size)
{
    bool ja = ui_lang_ja();
    switch (kind) {
        case OPT_SCALING: {
            unsigned v = ui_settings_scaling();
            return (ja ? scaling_names_ja : scaling_names_en)[v < SCALE_COUNT ? v : 0u];
        }
        case OPT_FILTER: {
            unsigned v = ui_settings_filter();
            return (ja ? filter_names_ja : filter_names_en)[v < FILTER_COUNT ? v : 0u];
        }
        case OPT_THEME: return ui_settings.theme;
        case OPT_BRIGHTNESS: snprintf(buffer, size, "%u%%", ui_settings.brightness); break;
        case OPT_VOLUME: snprintf(buffer, size, "%u%%", ui_settings.volume); break;
        case OPT_COLORS: snprintf(buffer, size, "%u/4", ui_settings.variant); break;
        case OPT_TIMEOUT: {
            unsigned v = ui_settings.screen_timeout;
            return (ja ? timeout_names_ja : timeout_names_en)[v < SCREEN_TIMEOUT_COUNT ? v : 0u];
        }
        case OPT_TIMEOUT_SCOPE: {
            unsigned v = ui_settings.screen_timeout_scope;
            return (ja ? scope_names_ja : scope_names_en)[v < TIMEOUT_SCOPE_COUNT ? v : 0u];
        }
        case OPT_LANGUAGE: {
            unsigned v = ui_settings.language;
            return language_names[v < LANG_COUNT ? v : 0u];
        }
        case OPT_SNES_SOUND: {
            unsigned v = model_s_snes_sound_mode();
            return (ja ? snes_sound_names_ja : snes_sound_names_en)[v < SNES_SOUND_COUNT ? v : 0u];
        }
        case OPT_RGAPPS_SETUP:
            return ja ? "実行 >" : "Run >";
        default: return "";
    }
    return buffer;
}

static const char *message_text(enum UiMessage msg)
{
    bool ja = ui_lang_ja();
    switch (msg) {
        case MSG_SAVING: return ja ? "保存中..." : "SAVING...";
        case MSG_OK: return ja ? "保存完了" : "OK";
        case MSG_SAVE_FAILED: return ja ? "保存失敗" : "SAVE FAILED";
        case MSG_SETTINGS_SAVE_ERR: return ja ? "設定を保存できません" : "Unable to save settings";
        case MSG_BOOT_SAVE_ERR: return ja ? "起動設定を保存できません" : "Unable to save menu boot setting";
        default: return NULL;
    }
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

    bool ja = ui_lang_ja();
    const char *title = "RETRO-GO";
    if (page == OPTIONS) {
        if (game_context) {
            switch (model_s_game_system()) {
                case ROM_NES: title = ja ? "オプション (NES)" : "OPTIONS (NES)"; break;
                case ROM_GB: title = ja ? "オプション (GB/GBC)" : "OPTIONS (GB/GBC)"; break;
                case ROM_SNES: title = ja ? "オプション (SNES)" : "OPTIONS (SNES)"; break;
                case ROM_GBA: title = ja ? "オプション (GBA)" : "OPTIONS (GBA)"; break;
                case ROM_GG: title = ja ? "オプション (GG/SMS)" : "OPTIONS (GG/SMS)"; break;
                case ROM_PCE: title = ja ? "オプション (PCE)" : "OPTIONS (PCE)"; break;
                case ROM_MD: title = ja ? "オプション (MD/GEN)" : "OPTIONS (MD/GEN)"; break;
                default: title = ja ? "オプション" : "OPTIONS"; break;
            }
        } else {
            title = ja ? "オプション" : "OPTIONS";
        }
    } else if (page == RESET_CONFIRM) {
        title = ja ? "ゲームを再起動しますか？" : "RESTART GAME?";
    } else if (page == RGAPPS_CONFIRM) {
        title = ja ? "RGApps セットアップ" : "SETUP RGAPPS?";
    } else if (page == RGAPPS_RESULT) {
        title = rgapps_result_ok
            ? (ja ? "セットアップ完了" : "SETUP COMPLETE")
            : (ja ? "セットアップ失敗" : "SETUP FAILED");
    }

    static const char *const game_items_en[] = {"Continue", "Options", "Reset", "Quit"};
    static const char *const game_items_ja[] = {"続ける", "オプション", "リセット", "終了"};
    static const char *const reset_items_en[] = {"Cancel", "Restart"};
    static const char *const reset_items_ja[] = {"キャンセル", "再起動"};
    static const char *const rgapps_items_en[] = {"Cancel", "Start setup"};
    static const char *const rgapps_items_ja[] = {"キャンセル", "開始する"};

    const char *subtext = NULL;
    if (page == RGAPPS_CONFIRM) {
        subtext = ja ? "展開後にルート直下の元ファイルを削除します"
                     : "Extracts files & deletes root setup files";
    } else if (page == RGAPPS_RESULT) {
        subtext = rgapps_result_ok
            ? (ja ? "元ファイルを削除しました" : "Ready! Root setup files removed.")
            : rgapps_result_msg;
    }

    unsigned rows = page == OPTIONS ? option_row_count()
                  : page == RESET_CONFIRM || page == RGAPPS_CONFIRM ? 2
                  : page == RGAPPS_RESULT ? 1
                  : 4;
    unsigned extra_h = subtext ? 18 : 0;
    unsigned w = subtext ? 268 : 224;
    unsigned x = (LCD_WIDTH - w) / 2;
    unsigned h = 44 + extra_h + 16 * rows;
    unsigned y = (LCD_HEIGHT - h) / 2;
    screen_rect(pixels, x + 4, y + 3, w, h, 0x090d13);
    screen_rect(pixels, x, y, w, h, ui_theme.dialog_border);
    screen_rect(pixels, x + 1, y + 1, w - 2, h - 2, ui_theme.dialog_bg);
    ui_text(pixels, x + 10, y + 5, w - 20, title, 1, ui_theme.dialog_fg);
    if (game_context) {
        battery_draw(pixels, x + w - 37, y + 5);
    }
    screen_rect(pixels, x + 8, y + 20, w - 16, 1, ui_theme.dialog_border);
    if (subtext) {
        ui_text(pixels, x + 10, y + 25, w - 20, subtext, 1, ui_theme.accent);
    }
    for (unsigned i = 0; i < rows; ++i) {
        unsigned row = y + 24 + extra_h + 16 * i;
        uint32_t fg = ui_theme.dialog_fg;
        if (i == cursor) {
            uint32_t bg = ui_theme.selected_bg;
            if (bg != UI_TRANSPARENT) {
                screen_rect(pixels, x + 8, row, w - 16, 15, bg);
                fg = ui_theme.selected_fg;
            }
            screen_rect(pixels, x + 8, row + 2, 2, 11, ui_theme.accent);
        }
        const char *label = page == OPTIONS
            ? option_label(option_kind_at(i))
            : page == RESET_CONFIRM
                ? (ja ? reset_items_ja : reset_items_en)[i]
                : page == RGAPPS_CONFIRM
                    ? (ja ? rgapps_items_ja : rgapps_items_en)[i]
                    : page == RGAPPS_RESULT
                        ? "OK"
                        : (ja ? game_items_ja : game_items_en)[i];
        ui_text(pixels, x + 14, row + 2, w - 28, label, 1, fg);
        if (page == OPTIONS) {
            char buffer[32];
            const char *value = option_value(option_kind_at(i), buffer, sizeof(buffer));
            unsigned width = ui_text_width(value);
            if (width > 110) {
                width = 110;
            }
            ui_text(pixels, x + w - 12 - width, row + 2, width, value, 1, fg);
        }
    }
    const char *footer = page == OPTIONS
        ? (ja ? "左右 変更  A 決定  B 戻る" : "Left/Right Change  A Select  B Back")
        : page == RGAPPS_RESULT
            ? (ja ? "A / B 戻る" : "A / B Back")
            : (ja ? "A 決定  B 戻る" : "A Select  B Back");
    ui_text(pixels, x + 10, y + h - 15, w - 20, footer, 1, ui_theme.dialog_fg);
    const char *msg = message_text(message);
    if (msg) {
        unsigned mw = ui_text_width(msg);
        if (mw > LCD_WIDTH - 12) {
            mw = LCD_WIDTH - 12;
        }
        screen_rect(pixels, 6, LCD_HEIGHT - 18, mw + 8, 14, ui_theme.dialog_bg);
        ui_text(pixels, 10, LCD_HEIGHT - 16, mw, msg, 1, ui_theme.accent);
    }
    lcd_present();
}

static void open_options(void)
{
    resume_drain();
    page = OPTIONS;
    cursor = 0;
    rgapps_ready = !game_context && rgapps_setup_available();
    ui_theme_scan();
}

void ui_menu_open(bool in_game)
{
    game_context = in_game;
    message = MSG_NONE;
    saving_in_menu = false;
    cursor = 0;
    if (in_game) {
        speaker_pcm_pause(true);
        resume_drain();
        lcd_copy_visible(scene);
        page = GAME_MENU;
        ui_theme_load("");
        saving_in_menu = resume_save_start();
        message = saving_in_menu ? MSG_SAVING : MSG_SAVE_FAILED;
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
        message = resume_save_ok() ? MSG_OK : MSG_SAVE_FAILED;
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
            message = MSG_SETTINGS_SAVE_ERR;
            return false;
        }
    }
    if (page == RGAPPS_CONFIRM || page == RGAPPS_RESULT) {
        page = OPTIONS;
        if (cursor >= option_row_count()) {
            cursor = option_row_count() - 1u;
        }
        return true;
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
    switch (option_kind_at(cursor)) {
        case OPT_SCALING:
            ui_settings_set_scaling(cycle(ui_settings_scaling(), SCALE_COUNT, direction));
            break;
        case OPT_FILTER:
            ui_settings_set_filter(cycle(ui_settings_filter(), FILTER_COUNT, direction));
            break;
        case OPT_BRIGHTNESS:
            ui_settings.brightness = step_pct(ui_settings.brightness, direction,
                                              UI_BRIGHTNESS_MIN, UI_BRIGHTNESS_MAX, wrap_pct);
            break;
        case OPT_VOLUME:
            ui_settings.volume = step_pct(ui_settings.volume, direction,
                                          0, UI_VOLUME_MAX, wrap_pct);
            break;
        case OPT_THEME:
            ui_theme_choose(direction);
            break;
        case OPT_COLORS:
            ui_settings.variant = (uint8_t)(cycle(ui_settings.variant - 1u, 4u, direction) + 1u);
            break;
        case OPT_TIMEOUT:
            ui_settings.screen_timeout = (uint8_t)cycle(ui_settings.screen_timeout, SCREEN_TIMEOUT_COUNT, direction);
            break;
        case OPT_TIMEOUT_SCOPE:
            ui_settings.screen_timeout_scope = (uint8_t)cycle(ui_settings.screen_timeout_scope, TIMEOUT_SCOPE_COUNT, direction);
            break;
        case OPT_LANGUAGE:
            ui_settings.language = (uint8_t)cycle(ui_settings.language, LANG_COUNT, direction);
            break;
        case OPT_SNES_SOUND:
            if (has_snes_sound_option()) {
                model_s_snes_set_sound_mode(cycle(model_s_snes_sound_mode(), SNES_SOUND_COUNT, direction));
                snes_sound_dirty = true;
            }
            return;
        default:
            return;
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
                message = MSG_BOOT_SAVE_ERR;
            }
            break;
    }
}

void ui_menu_press(uint16_t pressed)
{
    if (!pressed) {
        return;
    }
    if (!saving_in_menu && message != MSG_NONE && message != MSG_OK) {
        message = MSG_NONE;
    }
    unsigned count = page == OPTIONS ? option_row_count()
                   : page == RESET_CONFIRM || page == RGAPPS_CONFIRM ? 2
                   : page == RGAPPS_RESULT ? 1
                   : 4;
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
        } else if (page == OPTIONS && option_kind_at(cursor) == OPT_RGAPPS_SETUP) {
            page = RGAPPS_CONFIRM;
            cursor = 0;
        } else if (page == OPTIONS && option_kind_at(cursor) != OPT_BACK) {
            change_option(1, true);
        } else if (page == RESET_CONFIRM && cursor == 1) {
            close_menu(!resume_restart_current());
        } else if (page == RGAPPS_CONFIRM && cursor == 1) {
            rgapps_result_ok = rgapps_setup_run(rgapps_result_msg, sizeof(rgapps_result_msg));
            rgapps_ready = rgapps_setup_available();
            page = RGAPPS_RESULT;
            cursor = 0;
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
    snprintf(reply, size,
             "ui=%s cursor=%u scale=%s filter=%u theme=%.24s var=%u br=%u vol=%u to=%u sc=%u lang=%s\r\n",
             page == OPTIONS ? "options" : page == GAME_MENU ? "game" : page == RESET_CONFIRM ? "reset" : "closed",
             cursor, scaling_names_en[ui_settings_scaling()], ui_settings_filter(), ui_settings.theme,
             ui_settings.variant, ui_settings.brightness, ui_settings.volume,
             ui_settings.screen_timeout, ui_settings.screen_timeout_scope,
             ui_lang_ja() ? "ja" : "en");
}
