#include "rom_menu.h"
#include "display_test.h"
#include "model_s_games.h"
#include "model_s_lcd.h"
#include "resume.h"
#include "rom_files.h"
#include "tusb.h"
#include "ff.h"
#include "ui_text.h"
#include "ui_theme.h"
#include "battery.h"
#include "linux_boot.h"
#include "music_player.h"
#include "ui_settings.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { MENU_ROWS = 8, ROW_HEIGHT = 19, ENTRY_LIMIT = 128 };
static const char root[] = "0:/Roms";
static char directory[ROM_PATH_SIZE] = "0:/Roms";
static char message[80];
static struct Entry {
    char name[ROM_PATH_SIZE];
    bool folder, linux_game;
} entries[ENTRY_LIMIT];
static unsigned entry_count, cursor, first_row;
static bool truncated, opened;
static bool browse_folders;
static unsigned system_cursor;
static const struct {
    const char *folder, *alternate, *title;
} systems[] = {
    {"gb", NULL, "GAME BOY"},
    {"gbc", NULL, "GAME BOY COLOR"},
    {"gba", NULL, "GAME BOY ADVANCE"},
    {"nes", "fc", "NES"},
    {"snes", "sfc", "SUPER NES"},
    {"gg", NULL, "GAME GEAR"},
    {"sms", NULL, "MASTER SYSTEM"},
    {"md", "gen", "MEGA DRIVE"},
    {"pce", "tg16", "PC ENGINE"},
    {"psx", "ps", "PLAYSTATION"},
    {"easyrpg", NULL, "EasyRPG"},
    {"music", NULL, "MUSIC"},
    {"", NULL, "ALL FOLDERS"},
};
enum { SYSTEM_COUNT = sizeof(systems) / sizeof(systems[0]) };

static bool show_systems(void)
{
    return strcasecmp(ui_settings.theme, "default") == 0 && !browse_folders && strcmp(directory, root) == 0;
}

static void draw_system(void)
{
    ui_theme_load(systems[system_cursor].folder);
    uint32_t *screen = lcd_draw_buffer();
    ui_theme_draw_background(screen);
    unsigned top = (LCD_HEIGHT - 50) / 2;
    if (ui_theme_draw_brand(screen, top) != 2) {
        ui_text(screen, 51, top + 14, 260, systems[system_cursor].title, 3, ui_theme.text);
    }
    for (unsigned i = 0; i < SYSTEM_COUNT; ++i) {
        screen_rect(screen, (LCD_WIDTH - SYSTEM_COUNT * 10) / 2 + i * 10, LCD_HEIGHT - 9,
                    6, 2, i == system_cursor ? ui_theme.text : ui_theme.panel);
    }
    battery_draw(screen, 284, 8);
    lcd_present();
}

static int compare_entries(const void *a, const void *b)
{
    const struct Entry *left = a;
    const struct Entry *right = b;
    if (left->folder != right->folder) {
        return left->folder ? -1 : 1;
    }
    return strcasecmp(left->name, right->name);
}

void rom_menu_draw(void)
{
    if (show_systems()) {
        draw_system();
        return;
    }
    const char *tab = strchr(directory + sizeof(root) - 1, '/');
    char system[32] = "";
    if (tab) {
        size_t length = strcspn(tab + 1, "/");
        if (length < sizeof(system)) {
            for (size_t i = 0; i < length; ++i) {
                char c = tab[i + 1];
                system[i] = c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c;
            }
        }
    }
    ui_theme_load(system);
    uint32_t *screen = lcd_draw_buffer();
    ui_theme_draw_background(screen);
    screen_rect(screen, 8, 8, 304, 32, ui_theme.panel);
    screen_rect(screen, 8, 39, 304, 1, ui_theme.accent);
    int brand = ui_theme_draw_brand(screen, 0);
    if (brand != 2) {
        ui_text(screen, brand ? 51 : 15, 13, 129, "RETRO-GO", 2, ui_theme.text);
        ui_text(screen, 165, 17, 109, directory + 2, 1, ui_theme.text);
    }
    battery_draw(screen, 278, 17);
    if (message[0]) {
        ui_text(screen, 14, 207, 292, message, 1, ui_theme.text);
    }
    if (!entry_count && !message[0]) {
        ui_text(screen, 14, 64, 292, ui_lang_ja() ? "対応ファイルがありません" : "No supported games", 1, ui_theme.text);
    }
    for (unsigned row = 0; row < MENU_ROWS && first_row + row < entry_count; ++row) {
        unsigned index = first_row + row;
        unsigned y = 51 + row * ROW_HEIGHT;
        const struct Entry *item = &entries[index];
        bool selected = index == cursor;
        uint32_t bg = selected ? ui_theme.selected_bg : ui_theme.list_bg;
        uint32_t fg = selected ? ui_theme.selected_fg : ui_theme.list_fg;
        if (bg != UI_TRANSPARENT) {
            screen_rect(screen, 8, y, 304, ROW_HEIGHT - 2, bg);
        }
        if (selected) {
            screen_rect(screen, 8, y + 2, 2, ROW_HEIGHT - 6, ui_theme.accent);
        }
        if (item->folder) {
        ui_text(screen, 15, y + 3, 8, "/", 1, fg);
        }
        ui_text(screen, 25, y + 3, 280, item->name, 1, fg);
    }
    screen_rect(screen, 8, 220, 304, 16, ui_theme.panel);
    ui_text(screen, 14, 222, 260,
            ui_lang_ja() ? "A 開く  B 戻る  MENU オプション" : "A Open    B Back    MENU Options",
            1, ui_theme.text);
    char count[24];
    snprintf(count, sizeof(count), "%u/%u%s", entry_count ? cursor + 1 : 0, entry_count, truncated ? "+" : "");
    ui_text(screen, 306 - ui_text_width(count), 222, 60, count, 1, ui_theme.text);
    lcd_present();
}

// One entry per request, limited to the game library.
void rom_menu_list(const char *request, char *reply, size_t size)
{
    char *path;
    unsigned long index = strtoul(request, &path, 10);
    snprintf(reply, size, "ls=error\r\n");
    if (path == request || strncmp(path, " /Roms", 6) || (path[6] && path[6] != '/') ||
        strstr(path, "..") || strpbrk(path, "\\:") || index > 4096) return;
    static FATFS volume;
    DIR list;
    if (f_mount(&volume, "0:", 1) == FR_OK && f_opendir(&list, path+1) == FR_OK) {
        FILINFO entry;
        while (f_readdir(&list, &entry) == FR_OK) {
            if (!entry.fname[0]) { snprintf(reply, size, "ls=end\r\n"); break; }
            if (!index--) {
                if (strlen(entry.fname) + 6 < size)
                    snprintf(reply, size, "%c %s\r\n", (entry.fattrib & AM_DIR) ? 'D' : 'F', entry.fname);
                else snprintf(reply, size, "ls=long\r\n");
                break;
            }
        }
        f_closedir(&list);
    }
    f_mount(NULL, "0:", 0);
}

static void scan_select(const char *select_name)
{
    opened = true;
    static FATFS volume;
    DIR list;
    FRESULT result = f_mount(&volume, "0:", 1);
    if (result == FR_OK) {
        result = f_opendir(&list, directory);
    }
    entry_count = cursor = first_row = 0;
    truncated = false;
    message[0] = 0;
    if (result != FR_OK) {
        snprintf(message, sizeof(message), "%s",
                 ui_lang_ja() ? "SDまたはROMが見つかりません" : "MICROSD OR ROMS UNAVAILABLE");
    } else {
        size_t base = strlen(directory);
        for (;;) {
            FILINFO info;
            result = f_readdir(&list, &info);
            if (result != FR_OK || !info.fname[0]) {
                break;
            }
            tud_task();
            lcd_poll();
            bool folder = (info.fattrib & AM_DIR) != 0;
            bool easy = !strncasecmp(directory, "0:/Roms/easyrpg", 15) &&
                        (!directory[15] || directory[15] == '/');
            bool psx = !strncasecmp(directory, "0:/Roms/psx/", 12) ||
                       !strcasecmp(directory, "0:/Roms/psx") ||
                       !strncasecmp(directory, "0:/Roms/ps/", 11) ||
                       !strcasecmp(directory, "0:/Roms/ps");
            bool linux_game = false;
            if (base + 1 + strlen(info.fname) >= sizeof(directory)) continue;
            if (easy && folder) {
                if (!strcasecmp(info.fname, "rtp")) continue;
                char db[ROM_PATH_SIZE + 16];
                snprintf(db, sizeof(db), "%s/%s/RPG_RT.ldb", directory, info.fname);
                linux_game = f_stat(db, NULL) == FR_OK;
            } else if (psx && !folder) {
                const char *ext = strrchr(info.fname, '.');
                if (!ext) continue;
                bool raw = !strcasecmp(ext, ".img") || !strcasecmp(ext, ".bin");
                if (raw) {
                    char cue[ROM_PATH_SIZE + 8];
                    snprintf(cue, sizeof(cue), "%s/%.*s.cue", directory, (int)(ext-info.fname), info.fname);
                    if (f_stat(cue, NULL) == FR_OK) continue;
                }
                linux_game = raw || !strcasecmp(ext, ".cue") || !strcasecmp(ext, ".iso") || !strcasecmp(ext, ".pbp");
            }
            if (info.fname[0] == '.' || (info.fattrib & (AM_HID | AM_SYS)) ||
                (!folder && !linux_game && rom_system(info.fname) == ROM_NONE)) {
                continue;
            }
            if (entry_count == ENTRY_LIMIT) {
                truncated = true;
                break;
            }
            struct Entry *entry = &entries[entry_count++];
            strcpy(entry->name, info.fname);
            entry->folder = folder && !linux_game;
            entry->linux_game = linux_game;
        }
        f_closedir(&list);
        if (result != FR_OK) {
            snprintf(message, sizeof(message), "%s",
                     ui_lang_ja() ? "フォルダを読み込めません" : "DIRECTORY READ FAILED");
        }
        qsort(entries, entry_count, sizeof(entries[0]), compare_entries);
        if (select_name && select_name[0]) {
            for (unsigned i = 0; i < entry_count; ++i) {
                if (strcasecmp(entries[i].name, select_name) == 0) {
                    cursor = i;
                    if (cursor >= MENU_ROWS) {
                        first_row = cursor - MENU_ROWS + 1;
                    }
                    break;
                }
            }
        }
    }
    f_mount(NULL, "0:", 0);
    rom_menu_draw();
}

static void scan(void)
{
    scan_select(NULL);
}

static void restore_last_selection(void)
{
    char last[ROM_PATH_SIZE];
    unsigned tab = 0, row = 0;
    bool linux_selected = resume_linux_selection(last, &tab, &row);
    if ((linux_selected || resume_last_path(last, sizeof(last))) && strncmp(last, root, strlen(root)) == 0) {
        char *slash = strrchr(last, '/');
        if (slash && slash > last + strlen(root) - 1) {
            *slash = 0;
            const char *name = slash + 1;
            snprintf(directory, sizeof(directory), "%s", last);
            browse_folders = !linux_selected || tab >= SYSTEM_COUNT - 1;
            if (linux_selected && tab < SYSTEM_COUNT) system_cursor = tab;
            scan_select(name);
            if (linux_selected && row < MENU_ROWS && cursor >= row) {
                first_row = cursor - row;
                rom_menu_draw();
            }
            return;
        }
    }
    scan();
}

void rom_menu_open(void)
{
    restore_last_selection();
}

void rom_menu_return(void)
{
    if (opened) {
        rom_menu_draw();
    } else {
        restore_last_selection();
    }
}

void rom_menu_press(uint16_t pressed)
{
    if (show_systems() && pressed) {
        if (pressed & ((1u << BUTTON_UP) | (1u << BUTTON_LEFT) | (1u << BUTTON_L))) {
            system_cursor = (system_cursor + SYSTEM_COUNT - 1) % SYSTEM_COUNT;
        } else if (pressed & ((1u << BUTTON_DOWN) | (1u << BUTTON_RIGHT) | (1u << BUTTON_R))) {
            system_cursor = (system_cursor + 1) % SYSTEM_COUNT;
        } else if (pressed & ((1u << BUTTON_A) | (1u << BUTTON_START))) {
            const char *folder = systems[system_cursor].folder;
            const char *alternate = systems[system_cursor].alternate;
            unsigned pick = entry_count;
            for (unsigned i = 0; folder[0] && i < entry_count; ++i) {
                if (!entries[i].folder) {
                    continue;
                }
                if (strcasecmp(entries[i].name, folder) == 0) {
                    pick = i;
                    break;
                }
                if (alternate && strcasecmp(entries[i].name, alternate) == 0) {
                    pick = i;
                }
            }
            if (pick < entry_count) {
                strcpy(directory, root);
                strcat(directory, "/");
                strcat(directory, entries[pick].name);
                scan();
                return;
            }
            browse_folders = true;
        } else if (pressed & (1u << BUTTON_SELECT)) {
            scan();
            return;
        }
        rom_menu_draw();
        return;
    }
    if (pressed & (1u << BUTTON_SELECT)) {
        scan();
    } else if ((pressed & (1u << BUTTON_B)) && strlen(directory) > strlen(root)) {
        char child[ROM_PATH_SIZE] = "";
        char *slash = strrchr(directory, '/');
        if (slash) {
            snprintf(child, sizeof(child), "%s", slash + 1);
            *slash = 0;
        }
        scan_select(child);
    } else if ((pressed & (1u << BUTTON_B)) && browse_folders && strcasecmp(ui_settings.theme, "default") == 0) {
        browse_folders = false;
        rom_menu_draw();
    } else if ((pressed & ((1u << BUTTON_A) | (1u << BUTTON_START))) && entry_count) {
        char path[ROM_PATH_SIZE];
        snprintf(path, sizeof(path), "%s/%s", directory, entries[cursor].name);
        if (entries[cursor].linux_game) {
            strcpy(message, ui_lang_ja() ? "Linuxを起動中..." : "Starting Linux...");
            rom_menu_draw();
            linux_boot(path, system_cursor, cursor - first_row, message, sizeof(message));
            rom_menu_draw();
        } else if (entries[cursor].folder) {
            strcpy(directory, path);
            scan();
        } else if (rom_system(entries[cursor].name) == ROM_MUSIC) {
            strcpy(message, ui_lang_ja() ? "読み込み中..." : "LOADING");
            rom_menu_draw();
            if (!music_player_start(path, system_cursor)) {
                strcpy(message, ui_lang_ja() ? "音声を開けませんでした" : "COULD NOT OPEN AUDIO");
                rom_menu_draw();
            }
        } else {
            strcpy(message, ui_lang_ja() ? "読み込み中..." : "LOADING");
            rom_menu_draw();
            char reply[112];
            if (!model_s_game_start(path, reply, sizeof(reply))) {
                strcpy(message, ui_lang_ja() ? "ROMを開けませんでした" : "COULD NOT OPEN ROM");
                rom_menu_draw();
            } else {
                resume_load_current();
            }
        }
    } else if (entry_count && (pressed & ((1u << BUTTON_UP) | (1u << BUTTON_DOWN)))) {
        if (pressed & (1u << BUTTON_UP)) {
            cursor = cursor > 0 ? cursor - 1 : entry_count - 1;
        } else {
            cursor = (cursor + 1) % entry_count;
        }
        if (cursor < first_row) {
            first_row = cursor;
        } else if (cursor >= first_row + MENU_ROWS) {
            first_row = cursor - MENU_ROWS + 1;
        }
        rom_menu_draw();
    }
}

void rom_menu_status(char *reply, size_t size)
{
    snprintf(reply, size, "menu=ready entries=%u cursor=%u path=%.72s\r\n",
             entry_count, cursor, directory + 2);
}
