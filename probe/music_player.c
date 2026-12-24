#include "music_player.h"
#include "music_decoder.h"
#include "model_s_audio.h"
#include "model_s_usb_audio.h"
#include "model_s_buttons.h"
#include "model_s_lcd.h"
#include "display_test.h"
#include "battery.h"
#include "resume.h"
#include "rg_system.h"
#include "rom_files.h"
#include "rom_menu.h"
#include "ui_settings.h"
#include "ui_text.h"
#include "ui_theme.h"
#include "tusb.h"
#include "ff.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum {
    PLAYLIST_LIMIT = 256,
    LIST_VISIBLE_ROWS = 11,
    LIST_ROW_H = 18,
    DECODE_CHUNK = 256
};

enum PlayerFocus {
    FOCUS_LIST = 0,
    FOCUS_PANEL = 1,
    FOCUS_VOLUME = 2
};

enum LoopMode {
    LOOP_NONE = 0,
    LOOP_FOLDER = 1,
    LOOP_ONE = 2
};

static bool active;
static FATFS player_fs;
static bool player_fs_mounted;
static unsigned origin_system_tab;
static char folder_path[ROM_PATH_SIZE];
static char playlist[PLAYLIST_LIMIT][128];
static unsigned playlist_count;
static unsigned list_cursor;
static unsigned list_first_row;
static unsigned playing_idx;
static enum PlayerFocus focus;
static enum PlayerFocus prev_focus;
static unsigned focus_btn;
static enum LoopMode loop_mode = LOOP_FOLDER;
static uint8_t usb_vol_pct = 40;
static uint8_t spk_vol_pct = 75;
static bool playing;
static bool screen_off;
static bool prefs_dirty;
static uint32_t prefs_dirty_ms;
static bool needs_redraw;
static uint32_t last_draw_ms;
static struct MusicInfo track_info;
static char toast_text[48];
static uint32_t toast_until_ms;
static int16_t decode_buf[DECODE_CHUNK * 2];

static const char music_prefs_path[] = "0:/RGMUSIC.BIN";
static const uint32_t music_prefs_magic = 0x3153554du; // MUS1

struct MusicPrefsFile {
    uint32_t magic;
    uint8_t  usb_vol;
    uint8_t  spk_vol;
    uint8_t  loop_mode;
    uint8_t  reserved;
    uint32_t crc;
};

static void load_music_prefs(void)
{
    FIL f;
    struct MusicPrefsFile pf;
    UINT rd = 0;
    if (f_open(&f, music_prefs_path, FA_READ) == FR_OK) {
        bool ok = f_read(&f, &pf, sizeof(pf), &rd) == FR_OK && rd == sizeof(pf) &&
                  pf.magic == music_prefs_magic &&
                  pf.usb_vol <= 100u && pf.spk_vol <= 100u && pf.loop_mode <= LOOP_ONE &&
                  pf.crc == rg_crc32(0, (const uint8_t *)&pf, offsetof(struct MusicPrefsFile, crc));
        f_close(&f);
        if (ok) {
            usb_vol_pct = pf.usb_vol;
            spk_vol_pct = pf.spk_vol;
            loop_mode = (enum LoopMode)pf.loop_mode;
        }
    }
    music_audio_set_volume_pct(usb_vol_pct, spk_vol_pct);
}

static void save_music_prefs(void)
{
    if (!player_fs_mounted) return;
    struct MusicPrefsFile pf = {
        .magic = music_prefs_magic,
        .usb_vol = usb_vol_pct,
        .spk_vol = spk_vol_pct,
        .loop_mode = (uint8_t)loop_mode,
        .reserved = 0,
        .crc = 0
    };
    pf.crc = rg_crc32(0, (const uint8_t *)&pf, offsetof(struct MusicPrefsFile, crc));
    FIL f;
    UINT bw = 0;
    if (f_open(&f, music_prefs_path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        f_write(&f, &pf, sizeof(pf), &bw);
        f_close(&f);
    }
    prefs_dirty = false;
}

// Pixel-art icons (15x9 for the 6 control buttons, small icons for header/list)
static const char *const icon_prev[9] = {
    "...............",
    ".##....##...##.",
    ".##...###..###.",
    ".##..####.####.",
    ".##.##########.",
    ".##..####.####.",
    ".##...###..###.",
    ".##....##...##.",
    "..............."
};
static const char *const icon_pause[9] = {
    "...............",
    "...###...###...",
    "...###...###...",
    "...###...###...",
    "...###...###...",
    "...###...###...",
    "...###...###...",
    "...###...###...",
    "..............."
};
static const char *const icon_play[9] = {
    "...............",
    "....##.........",
    "....####.......",
    "....######.....",
    "....########...",
    "....######.....",
    "....####.......",
    "....##.........",
    "..............."
};
static const char *const icon_next[9] = {
    "...............",
    ".##...##....##.",
    ".###..###...##.",
    ".####.####..##.",
    ".##########.##.",
    ".####.####..##.",
    ".###..###...##.",
    ".##...##....##.",
    "..............."
};
static const char *const icon_loop_none[9] = {
    "...............",
    ".........#.....",
    "..........##...",
    ".###########...",
    ".############..",
    ".###########...",
    "..........##...",
    ".........#.....",
    "..............."
};
static const char *const icon_loop_folder[9] = {
    "..........#....",
    "..#########....",
    ".##.......##...",
    ".##.......#....",
    "...............",
    "....#.......##.",
    "...##.......##.",
    "....#########..",
    "....#.........."
};
static const char *const icon_loop_one[9] = {
    "..........#....",
    "..#########....",
    ".##...#...##...",
    ".##..##........",
    "......#........",
    "......#.....##.",
    "...##.#.....##.",
    "....#########..",
    "....#.........."
};
static const char *const icon_screen_off[9] = {
    ".....####......",
    "...#####.......",
    "..#####........",
    "..####.........",
    "..####.........",
    "..#####....#...",
    "...########....",
    "....######.....",
    "..............."
};
static const char *const icon_exit[9] = {
    "...............",
    "..######..#....",
    "..##.......##..",
    "..##...######..",
    "..##...#######.",
    "..##...######..",
    "..##.......##..",
    "..######..#....",
    "..............."
};
static const char *const icon_note_sm[6] = {
    "...###",
    "...#.#",
    "...#..",
    ".###..",
    "####..",
    ".##..."
};
static const char *const icon_play_sm[7] = {
    "#....",
    "##...",
    "###..",
    "####.",
    "###..",
    "##...",
    "#...."
};
static const char *const icon_vol_sm[7] = {
    "...#..#",
    "..##.#.",
    "####..#",
    "####.#.",
    "####..#",
    "..##.#.",
    "...#..#"
};
static const char *const icon_vol_mute[7] = {
    "...#...",
    "..##.#.",
    "####...",
    "####.#.",
    "####...",
    "..##.#.",
    "...#..."
};
static const char *const icon_arrow_l[5] = {
    "..#",
    ".##",
    "###",
    ".##",
    "..#"
};
static const char *const icon_arrow_r[5] = {
    "#..",
    "##.",
    "###",
    "##.",
    "#.."
};

static uint32_t blend_rgb(uint32_t a, uint32_t b, unsigned pct_b)
{
    unsigned pct_a = 100u - pct_b;
    unsigned r = (((a >> 16) & 0xffu) * pct_a + ((b >> 16) & 0xffu) * pct_b) / 100u;
    unsigned g = (((a >> 8) & 0xffu) * pct_a + ((b >> 8) & 0xffu) * pct_b) / 100u;
    unsigned bl = ((a & 0xffu) * pct_a + (b & 0xffu) * pct_b) / 100u;
    return (r << 16) | (g << 8) | bl;
}

static void draw_frame(uint32_t *px, unsigned x, unsigned y, unsigned w, unsigned h, uint32_t color)
{
    screen_rect(px, x, y, w, 1, color);
    screen_rect(px, x, y + h - 1, w, 1, color);
    screen_rect(px, x, y, 1, h, color);
    screen_rect(px, x + w - 1, y, 1, h, color);
}

static void draw_bitmap(uint32_t *px, unsigned x, unsigned y, const char *const *rows, unsigned h, uint32_t color)
{
    for (unsigned dy = 0; dy < h; ++dy) {
        const char *row = rows[dy];
        for (unsigned dx = 0; row[dx]; ++dx) {
            if (row[dx] == '#') {
                screen_rect(px, x + dx, y + dy, 1, 1, color);
            }
        }
    }
}

static void draw_text_ellipsis(uint32_t *px, unsigned x, unsigned y, unsigned max_w,
                               const char *text, uint32_t color)
{
    if (!text || !text[0]) return;
    if (ui_text_width(text) <= max_w) {
        ui_text(px, x, y, max_w, text, 1, color);
        return;
    }
    const char *ell = "\xe2\x80\xa6"; // U+2026 '…'
    unsigned ell_w = ui_text_width(ell);
    if (max_w <= ell_w) {
        ui_text(px, x, y, max_w, ell, 1, color);
        return;
    }
    char buf[160];
    size_t out_len = 0;
    const char *p = text;
    unsigned used = 0;
    while (*p && out_len + 4 < sizeof(buf)) {
        // Measure one UTF-8 character.
        const unsigned char *u = (const unsigned char *)p;
        size_t clen = 1;
        if (*u >= 0xf0) clen = 4;
        else if (*u >= 0xe0) clen = 3;
        else if (*u >= 0xc0) clen = 2;
        char ch[5] = {0};
        for (size_t i = 0; i < clen && p[i]; ++i) ch[i] = p[i];
        unsigned cw = ui_text_width(ch);
        if (used + cw + ell_w > max_w) {
            break;
        }
        memcpy(buf + out_len, ch, strlen(ch));
        out_len += strlen(ch);
        used += cw;
        p += strlen(ch);
    }
    memcpy(buf + out_len, ell, 3);
    buf[out_len + 3] = '\0';
    ui_text(px, x, y, max_w, buf, 1, color);
}

static void show_toast(const char *msg, uint32_t duration_ms)
{
    snprintf(toast_text, sizeof(toast_text), "%s", msg ? msg : "");
    toast_until_ms = tusb_time_millis_api() + duration_ms;
    needs_redraw = true;
}

static int cmp_names(const void *a, const void *b)
{
    return strcasecmp((const char *)a, (const char *)b);
}

static bool scan_folder(const char *file_path)
{
    const char *slash = strrchr(file_path, '/');
    if (!slash || slash <= file_path + 1) return false;
    size_t dir_len = (size_t)(slash - file_path);
    if (dir_len >= sizeof(folder_path)) return false;
    memcpy(folder_path, file_path, dir_len);
    folder_path[dir_len] = '\0';
    const char *target_name = slash + 1;

    playlist_count = 0;
    DIR dir;
    if (f_opendir(&dir, folder_path) == FR_OK) {
        FILINFO info;
        while (playlist_count < PLAYLIST_LIMIT && f_readdir(&dir, &info) == FR_OK && info.fname[0]) {
            if ((info.fattrib & (AM_DIR | AM_HID | AM_SYS)) || info.fname[0] == '.') {
                continue;
            }
            if (music_format_for_name(info.fname) == MUSIC_FMT_NONE) {
                continue;
            }
            snprintf(playlist[playlist_count], sizeof(playlist[0]), "%s", info.fname);
            ++playlist_count;
        }
        f_closedir(&dir);
    }

    if (playlist_count == 0) return false;
    qsort(playlist, playlist_count, sizeof(playlist[0]), cmp_names);

    playing_idx = 0;
    for (unsigned i = 0; i < playlist_count; ++i) {
        if (strcasecmp(playlist[i], target_name) == 0) {
            playing_idx = i;
            break;
        }
    }
    list_cursor = playing_idx;
    list_first_row = list_cursor >= LIST_VISIBLE_ROWS ? list_cursor - LIST_VISIBLE_ROWS + 1 : 0;
    return true;
}

static void sync_list_scroll(void)
{
    if (list_cursor < list_first_row) {
        list_first_row = list_cursor;
    } else if (list_cursor >= list_first_row + LIST_VISIBLE_ROWS) {
        list_first_row = list_cursor - LIST_VISIBLE_ROWS + 1;
    }
}

static bool open_track(unsigned idx, bool autoplay)
{
    if (idx >= playlist_count) return false;
    char full_path[ROM_PATH_SIZE];
    snprintf(full_path, sizeof(full_path), "%s/%s", folder_path, playlist[idx]);

    music_audio_set_paused(true);
    music_audio_clear();

    unsigned out_rate = usb_audio_connected() ? usb_audio_sample_rate() : 48000u;
    if (!music_decoder_open(full_path, out_rate, &track_info)) {
        show_toast("読込エラー", 2000);
        playing = false;
        return false;
    }

    playing_idx = idx;
    list_cursor = idx;
    sync_list_scroll();

    // Persist last opened track immediately so powering off mid-playback remembers this file.
    if (strncmp(full_path, "0:/Roms/", 8) == 0) {
        resume_mark_linux(full_path, origin_system_tab, 0);
    }
    if (prefs_dirty) {
        save_music_prefs();
    }

    // Pre-fill audio ring buffer before unpausing so playback starts glitch-free.
    unsigned prefill = 0;
    while (prefill < 2048u && music_audio_free_frames() >= DECODE_CHUNK) {
        bool eof = false;
        unsigned got = music_decoder_read(decode_buf, DECODE_CHUNK, &eof);
        if (got > 0) {
            music_audio_submit_stereo(decode_buf, got);
            prefill += got;
        }
        if (eof || got == 0) break;
    }

    playing = autoplay;
    music_audio_set_paused(!playing);
    needs_redraw = true;
    return true;
}

static void draw_player(void)
{
    if (screen_off) return;

    uint32_t *px = lcd_draw_buffer();
    uint32_t bg = ui_theme.background;
    uint32_t panel = ui_theme.panel;
    uint32_t panel_dim = blend_rgb(bg, panel, 45);
    uint32_t border = blend_rgb(panel, ui_theme.text, 22);
    uint32_t accent = ui_theme.accent;
    uint32_t accent_dark = blend_rgb(panel, accent, 18);
    uint32_t text = ui_theme.text;
    uint32_t list_fg = ui_theme.list_fg;
    uint32_t muted = blend_rgb(panel, text, 52);
    uint32_t sel_bg = ui_theme.selected_bg != UI_TRANSPARENT ? ui_theme.selected_bg : accent;
    uint32_t sel_fg = ui_theme.selected_fg;
    uint32_t usb_bg = blend_rgb(bg, accent, 22);
    uint32_t spk_fg = 0xffc36bu;
    uint32_t spk_bg = blend_rgb(bg, spk_fg, 22);

    screen_rect(px, 0, 0, LCD_WIDTH, LCD_HEIGHT, bg);

    // Header bar (y=5..26, h=22)
    screen_rect(px, 6, 5, 308, 22, panel);
    screen_rect(px, 6, 26, 308, 1, accent);
    draw_bitmap(px, 12, 12, icon_note_sm, 6, accent);
    const char *disp_folder = strncmp(folder_path, "0:", 2) == 0 ? folder_path + 2 : folder_path;
    draw_text_ellipsis(px, 22, 10, 180, disp_folder, text);

    // Focusable Volume box left of battery (x=208..277, y=9, w=70, h=14)
    bool is_usb_hdr = usb_audio_connected();
    unsigned cur_vol = is_usb_hdr ? usb_vol_pct : spk_vol_pct;
    char vtxt[16];
    snprintf(vtxt, sizeof(vtxt), "VOL %u%%", cur_vol);
    unsigned vtw = ui_text_width(vtxt);
    if (focus == FOCUS_VOLUME) {
        screen_rect(px, 208, 9, 70, 14, sel_bg);
        draw_frame(px, 208, 9, 70, 14, text);
        draw_bitmap(px, 211, 14, icon_arrow_l, 5, sel_fg);
        draw_bitmap(px, 272, 14, icon_arrow_r, 5, sel_fg);
        ui_text(px, 208 + (70 - vtw) / 2, 11, 56, vtxt, 1, sel_fg);
    } else {
        screen_rect(px, 208, 9, 70, 14, panel_dim);
        draw_frame(px, 208, 9, 70, 14, border);
        unsigned total_w = 7 + 3 + vtw;
        unsigned sx = 208 + (total_w < 68 ? (70 - total_w) / 2 : 2);
        draw_bitmap(px, sx, 13, cur_vol == 0 ? icon_vol_mute : icon_vol_sm,
                    7, cur_vol > 0 ? accent : muted);
        ui_text(px, sx + 10, 11, 56, vtxt, 1, text);
    }
    battery_draw(px, 282, 9);

    // Left Pane: File list (x=6..155, y=31..234, w=150, h=204 -> 11 rows)
    screen_rect(px, 6, 31, 150, 204, panel_dim);
    draw_frame(px, 6, 31, 150, 204, focus == FOCUS_LIST ? accent : border);

    for (unsigned row = 0; row < LIST_VISIBLE_ROWS && list_first_row + row < playlist_count; ++row) {
        unsigned idx = list_first_row + row;
        unsigned ry = 34 + row * LIST_ROW_H;
        bool is_sel = (idx == list_cursor);
        bool is_play = (idx == playing_idx);
        uint32_t fg = is_play ? accent : list_fg;
        if (is_sel) {
            if (focus == FOCUS_LIST) {
                screen_rect(px, 8, ry, 142, LIST_ROW_H - 1, sel_bg);
                screen_rect(px, 8, ry + 2, 2, LIST_ROW_H - 5, bg);
                fg = sel_fg;
            } else {
                screen_rect(px, 8, ry, 142, LIST_ROW_H - 1, panel);
                screen_rect(px, 8, ry + 2, 2, LIST_ROW_H - 5, accent);
                fg = text;
            }
        }
        if (is_play) {
            draw_bitmap(px, 12, ry + 5, icon_play_sm, 7, fg);
        }
        draw_text_ellipsis(px, 20, ry + 3, 128, playlist[idx], fg);
    }

    // Scrollbar
    screen_rect(px, 152, 34, 2, 198, bg);
    if (playlist_count > 0) {
        unsigned sb_h = playlist_count <= LIST_VISIBLE_ROWS
            ? 198u
            : (198u * LIST_VISIBLE_ROWS) / playlist_count;
        if (sb_h < 16u) sb_h = 16u;
        unsigned max_first = playlist_count > LIST_VISIBLE_ROWS ? playlist_count - LIST_VISIBLE_ROWS : 1u;
        unsigned sb_y = 34u + ((198u - sb_h) * list_first_row) / max_first;
        screen_rect(px, 152, sb_y, 2, sb_h, focus == FOCUS_LIST ? accent : border);
    }

    // Right Pane Top: Info & Visualizer (x=160..313, y=31..146, w=154, h=116)
    screen_rect(px, 160, 31, 154, 116, panel);
    draw_frame(px, 160, 31, 154, 116, border);

    bool is_usb = usb_audio_connected();
    const char *badge = is_usb ? "USB DAC" : "SPEAKER";
    screen_rect(px, 166, 37, 54, 14, is_usb ? usb_bg : spk_bg);
    draw_frame(px, 166, 37, 54, 14, is_usb ? accent : spk_fg);
    unsigned bw = ui_text_width(badge);
    ui_text(px, 166 + (54 - bw) / 2, 38, 52, badge, 1, is_usb ? accent : spk_fg);

    unsigned fw = ui_text_width(track_info.format_label);
    ui_text(px, 308 - fw, 38, 84, track_info.format_label, 1, muted);

    draw_text_ellipsis(px, 166, 56, 142, track_info.title, text);
    draw_text_ellipsis(px, 166, 71, 142, track_info.artist, list_fg);

    // 18-band real-time visualizer (x=166..307, y=88..113, w=142, h=26)
    screen_rect(px, 166, 88, 142, 26, bg);
    uint8_t bars[18];
    music_audio_get_levels(bars);
    for (unsigned bi = 0; bi < 18u; ++bi) {
        unsigned bx = 169u + bi * 7u + (bi / 2u);
        if (bx + 5u > 306u) break;
        unsigned bh = bars[bi];
        for (unsigned seg = 0; seg < bh; seg += 3u) {
            unsigned sy = 88u + 26u - 3u - seg;
            screen_rect(px, bx, sy, 5, 2, seg >= 17u ? spk_fg : accent);
        }
    }

    // Time & Seek Bar
    uint32_t elapsed = music_decoder_elapsed_sec();
    uint32_t dur = track_info.duration_sec;
    if (dur > 0 && elapsed > dur) elapsed = dur;
    char t_cur[12], t_dur[12];
    snprintf(t_cur, sizeof(t_cur), "%02lu:%02lu", (unsigned long)(elapsed / 60u), (unsigned long)(elapsed % 60u));
    if (dur > 0) {
        snprintf(t_dur, sizeof(t_dur), "%02lu:%02lu", (unsigned long)(dur / 60u), (unsigned long)(dur % 60u));
    } else {
        strcpy(t_dur, "--:--");
    }
    ui_text(px, 166, 119, 48, t_cur, 1, text);
    ui_text(px, 308 - ui_text_width(t_dur), 119, 48, t_dur, 1, muted);

    screen_rect(px, 166, 135, 142, 4, bg);
    unsigned fill_w = (dur > 0) ? (unsigned)((142u * elapsed) / dur) : 0u;
    if (fill_w > 142u) fill_w = 142u;
    if (fill_w > 0) {
        screen_rect(px, 166, 135, fill_w, 4, accent);
    }
    screen_rect(px, 166 + (fill_w > 0 ? fill_w - 1u : 0u), 134, 3, 6, text);

    // Right Pane Bottom: 6-button grid (3 cols x 2 rows, 50x40 each)
    static const char *const loop_labels[3] = {"順再生", "全曲", "1曲"};
    const char *const *loop_icons[3] = {icon_loop_none, icon_loop_folder, icon_loop_one};

    const char *const *btn_icons[6] = {
        icon_prev,
        playing ? icon_pause : icon_play,
        icon_next,
        loop_icons[loop_mode],
        icon_screen_off,
        icon_exit
    };
    const char *btn_labels[6] = {
        "前へ",
        playing ? "停止" : "再生",
        "次へ",
        loop_labels[loop_mode],
        "消灯",
        "終了"
    };
    bool btn_active[6] = {false, playing, false, loop_mode != LOOP_NONE, false, false};

    for (unsigned idx = 0; idx < 6u; ++idx) {
        unsigned col = idx % 3u;
        unsigned row = idx / 3u;
        unsigned bx = 160u + col * 52u;
        unsigned by = 151u + row * 44u;
        bool selected = (focus == FOCUS_PANEL && idx == focus_btn);

        uint32_t b_bg = selected ? sel_bg : (btn_active[idx] ? accent_dark : panel);
        uint32_t b_fg = selected ? sel_fg : (btn_active[idx] ? accent : text);
        uint32_t b_bd = selected ? text : (btn_active[idx] ? accent : border);

        screen_rect(px, bx, by, 50, 40, b_bg);
        draw_frame(px, bx, by, 50, 40, b_bd);
        draw_bitmap(px, bx + (50 - 15) / 2, by + 8, btn_icons[idx], 9, b_fg);
        unsigned lw = ui_text_width(btn_labels[idx]);
        ui_text(px, bx + (lw < 48 ? (50 - lw) / 2 : 1), by + 23, 48, btn_labels[idx], 1, b_fg);
    }

    // Toast overlay (USB plug/unplug etc.)
    if (toast_text[0] && tusb_time_millis_api() < toast_until_ms) {
        unsigned mw = ui_text_width(toast_text) + 16u;
        if (mw > 300u) mw = 300u;
        unsigned mx = (LCD_WIDTH - mw) / 2u;
        screen_rect(px, mx, 106, mw, 26, bg);
        draw_frame(px, mx, 106, mw, 26, accent);
        ui_text(px, mx + 8, 113, mw - 16, toast_text, 1, text);
    }

    lcd_present();
    last_draw_ms = tusb_time_millis_api();
    needs_redraw = false;
}

static void adjust_volume(int delta_steps)
{
    uint8_t *slot = usb_audio_connected() ? &usb_vol_pct : &spk_vol_pct;
    int v = (int)(*slot) + delta_steps * 5;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if ((uint8_t)v != *slot) {
        *slot = (uint8_t)v;
        music_audio_set_volume_pct(usb_vol_pct, spk_vol_pct);
        prefs_dirty = true;
        prefs_dirty_ms = tusb_time_millis_api();
        needs_redraw = true;
    }
}

static void activate_panel_button(unsigned idx)
{
    switch (idx) {
        case 0: // Prev / Restart track
            if (music_decoder_elapsed_sec() >= 3u) {
                music_audio_set_paused(true);
                music_audio_clear();
                music_decoder_rewind();
                music_audio_set_paused(!playing);
                needs_redraw = true;
            } else if (playlist_count > 0) {
                unsigned prev = playing_idx > 0 ? playing_idx - 1u : playlist_count - 1u;
                open_track(prev, true);
            }
            break;
        case 1: // Play / Pause
            playing = !playing;
            music_audio_set_paused(!playing);
            needs_redraw = true;
            break;
        case 2: // Next
            if (playlist_count > 0) {
                open_track((playing_idx + 1u) % playlist_count, true);
            }
            break;
        case 3: // Loop mode cycle
            loop_mode = (enum LoopMode)((loop_mode + 1u) % 3u);
            prefs_dirty = true;
            prefs_dirty_ms = tusb_time_millis_api();
            needs_redraw = true;
            break;
        case 4: // Screen off (wake only via MENU)
            screen_off = true;
            lcd_set_backlight(false);
            break;
        case 5: // Exit to Retro-Go launcher (restoring cursor to the last played track)
            music_player_stop();
            rom_menu_open();
            break;
        default:
            break;
    }
}

bool music_player_start(const char *file_path, unsigned system_tab)
{
    if (!file_path || music_format_for_name(file_path) == MUSIC_FMT_NONE) {
        return false;
    }
    if (f_mount(&player_fs, "0:", 1) != FR_OK) {
        return false;
    }
    player_fs_mounted = true;
    origin_system_tab = system_tab;

    if (!scan_folder(file_path)) {
        f_mount(NULL, "0:", 0);
        player_fs_mounted = false;
        return false;
    }

    speaker_stop();
    load_music_prefs();
    focus = FOCUS_PANEL;
    prev_focus = FOCUS_PANEL;
    focus_btn = 1; // Pause/Play
    screen_off = false;
    prefs_dirty = false;
    toast_text[0] = '\0';
    toast_until_ms = 0;

    // Enter USB Host mode to detect attached USB-C DAC / BT transmitter.
    usb_audio_enter(music_audio_usb_pull);
    // Give already-attached USB DACs a brief window to enumerate before first audio output.
    uint32_t probe_start = tusb_time_millis_api();
    while (tusb_time_millis_api() - probe_start < 320u) {
        if (usb_audio_poll() == USB_AUDIO_EVENT_CONNECTED) {
            break;
        }
        tusb_time_delay_ms_api(5);
    }

    bool use_usb = usb_audio_connected();
    unsigned out_rate = use_usb ? usb_audio_sample_rate() : 48000u;
    if (!music_audio_start(out_rate, use_usb)) {
        usb_audio_exit();
        f_mount(NULL, "0:", 0);
        player_fs_mounted = false;
        return false;
    }

    active = true;
    if (!open_track(playing_idx, true)) {
        music_player_stop();
        return false;
    }
    draw_player();
    return true;
}

void music_player_stop(void)
{
    if (!active) return;
    if (screen_off) {
        screen_off = false;
        lcd_set_backlight(true);
    }
    music_audio_stop();
    music_decoder_close();
    usb_audio_exit();
    active = false;
    playing = false;

    if (player_fs_mounted) {
        if (prefs_dirty) {
            save_music_prefs();
        }
        // Save last USB audio diagnostic line to 0:/USBAUDIO.LOG for easy inspection.
        char diag[160];
        usb_audio_diag(diag, sizeof(diag));
        FIL lf;
        if (f_open(&lf, "0:/USBAUDIO.LOG", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
            UINT bw = 0;
            f_write(&lf, diag, (UINT)strlen(diag), &bw);
            f_write(&lf, "\r\n", 2, &bw);
            f_close(&lf);
        }
        f_mount(NULL, "0:", 0);
        player_fs_mounted = false;
    }
}

bool music_player_active(void)
{
    return active;
}

void music_player_press(uint16_t newly_held)
{
    if (!active || !newly_held) return;

    // While screen is off, ONLY MENU wakes the display (prevents pocket mis-taps).
    if (screen_off) {
        if (newly_held & (1u << BUTTON_MENU)) {
            screen_off = false;
            lcd_set_backlight(true);
            needs_redraw = true;
            draw_player();
        }
        return;
    }

    // Implicit L / R volume adjustment anywhere.
    if (newly_held & (1u << BUTTON_L)) {
        adjust_volume(-1);
    }
    if (newly_held & (1u << BUTTON_R)) {
        adjust_volume(1);
    }

    if (focus == FOCUS_VOLUME) {
        if (newly_held & (1u << BUTTON_LEFT)) {
            adjust_volume(-1);
        } else if (newly_held & (1u << BUTTON_RIGHT)) {
            adjust_volume(1);
        } else if (newly_held & ((1u << BUTTON_DOWN) | (1u << BUTTON_B))) {
            focus = prev_focus;
            needs_redraw = true;
        }
    } else if (focus == FOCUS_LIST) {
        if (newly_held & (1u << BUTTON_UP)) {
            if (list_cursor == 0) {
                prev_focus = FOCUS_LIST;
                focus = FOCUS_VOLUME;
            } else {
                --list_cursor;
                sync_list_scroll();
            }
            needs_redraw = true;
        } else if (newly_held & (1u << BUTTON_DOWN)) {
            if (list_cursor + 1u < playlist_count) {
                ++list_cursor;
                sync_list_scroll();
                needs_redraw = true;
            }
        } else if (newly_held & (1u << BUTTON_RIGHT)) {
            focus = FOCUS_PANEL;
            needs_redraw = true;
        } else if (newly_held & ((1u << BUTTON_A) | (1u << BUTTON_START))) {
            open_track(list_cursor, true);
        }
    } else if (focus == FOCUS_PANEL) {
        unsigned col = focus_btn % 3u;
        unsigned row = focus_btn / 3u;
        if (newly_held & (1u << BUTTON_LEFT)) {
            if (col == 0) focus = FOCUS_LIST;
            else --focus_btn;
            needs_redraw = true;
        } else if (newly_held & (1u << BUTTON_RIGHT)) {
            if (col < 2u) {
                ++focus_btn;
                needs_redraw = true;
            }
        } else if (newly_held & (1u << BUTTON_UP)) {
            if (row == 0) {
                prev_focus = FOCUS_PANEL;
                focus = FOCUS_VOLUME;
            } else {
                focus_btn -= 3u;
            }
            needs_redraw = true;
        } else if (newly_held & (1u << BUTTON_DOWN)) {
            if (row < 1u) {
                focus_btn += 3u;
                needs_redraw = true;
            }
        } else if (newly_held & ((1u << BUTTON_A) | (1u << BUTTON_START))) {
            activate_panel_button(focus_btn);
            if (!active) return;
        }
    }

    if (needs_redraw && !screen_off) {
        draw_player();
    }
}

void music_player_poll(void)
{
    if (!active) return;

    // 1. Poll USB DAC plug / unplug events.
    enum UsbAudioEvent ev = usb_audio_poll();
    if (ev == USB_AUDIO_EVENT_CONNECTED) {
        unsigned rate = usb_audio_sample_rate();
        music_decoder_set_output_rate(rate);
        music_audio_set_route(rate, true);
        show_toast("USB DAC 接続", 1800);
    } else if (ev == USB_AUDIO_EVENT_DISCONNECTED) {
        music_decoder_set_output_rate(48000u);
        music_audio_set_route(48000u, false);
        if (playing) {
            playing = false;
            music_audio_set_paused(true);
            show_toast("USB 抜去：一時停止", 2200);
        } else {
            show_toast("USB DAC 抜去", 1600);
        }
    }

    // 2. Keep audio ring buffer topped up when playing.
    if (playing) {
        unsigned chunks = 0;
        while (chunks < 4u && music_audio_free_frames() >= DECODE_CHUNK) {
            bool eof = false;
            unsigned got = music_decoder_read(decode_buf, DECODE_CHUNK, &eof);
            if (got > 0) {
                music_audio_submit_stereo(decode_buf, got);
            }
            if (eof) {
                if (loop_mode == LOOP_ONE) {
                    music_decoder_rewind();
                } else if (loop_mode == LOOP_FOLDER) {
                    open_track((playing_idx + 1u) % playlist_count, true);
                } else if (playing_idx + 1u < playlist_count) {
                    open_track(playing_idx + 1u, true);
                } else {
                    playing = false;
                    music_audio_set_paused(true);
                    needs_redraw = true;
                }
                break;
            }
            if (got == 0) break;
            ++chunks;
        }
    }

    // 3. Flush dirty volume/loop prefs after 800 ms idle so sudden power-off preserves them.
    if (prefs_dirty && (tusb_time_millis_api() - prefs_dirty_ms >= 800u)) {
        save_music_prefs();
    }

    // 4. Refresh UI (~15 fps while visible so visualizer & timer stay smooth).
    if (!screen_off) {
        uint32_t now = tusb_time_millis_api();
        if (needs_redraw || (now - last_draw_ms >= 66u)) {
            draw_player();
        }
    }
}
