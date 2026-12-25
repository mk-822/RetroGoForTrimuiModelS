#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp/board_api.h"
#include "boot_info.h"
#include "display_test.h"
#include "model_s_audio.h"
#include "model_s_games.h"
#include "model_s_lcd.h"
#include "model_s_snes.h"
#include "model_s_md.h"
#include "battery.h"
#include "ff.h"
#include "linux_boot.h"
#include "model_s_sd.h"
#include "model_s_usb_audio.h"
#include "music_player.h"
#include "rom_menu.h"
#include "rom_files.h"
#include "resume.h"
#include "sd_expand.h"
#include "storage_test.h"
#include "tusb.h"
#include "ui_menu.h"
#include "ui_settings.h"
#include "usb_file.h"

static const char banner[] = "TRIMUI MODEL S RAM probe ready\r\n";
enum { MAX_REPLY = 144 };
_Static_assert(CFG_TUD_CDC_TX_BUFSIZE >= MAX_REPLY, "CDC TX FIFO must fit one probe reply");
extern void jump_to_bootrom_fel(void) __attribute__((noreturn));

static void send_line(const char *line)
{
    tud_cdc_write_str(line);
    tud_cdc_write_flush();
}

static void return_to_fel(void)
{
    resume_finish();
    music_player_stop();
    model_s_game_stop();
    speaker_stop();
    sd_shutdown();
    lcd_shutdown();
    tud_disconnect();
    tusb_time_delay_ms_api(300);
    jump_to_bootrom_fel();
}

int main(void)
{
    bool from_sd = SD_BOOT_INFO->tag == SD_BOOT_TAG;
    uint32_t loader_ms = from_sd ? SD_BOOT_INFO->loader_ms : 0;
    SD_BOOT_INFO->tag = 0;
    board_init();
    buttons_init();
    battery_init();
    lcd_begin_wake();
    const tusb_rhport_init_t usb = {
        .role = TUSB_ROLE_DEVICE,
        .speed = TUSB_SPEED_FULL
    };
    if (!tusb_init(0, &usb)) {
        return 1;
    }
    board_init_after_tusb();
    bool suppress_boot_menu = from_sd && buttons_boot_menu_held();
    if (from_sd) {
        sd_expand_if_needed();
    }
    ui_settings_load();
    bool autoboot = resume_autoboot_enabled();
    bool resumed = resume_boot(from_sd && !suppress_boot_menu && autoboot);
    lcd_finish_wake();
    battery_poll(tusb_time_millis_api());
    if (!resumed) {
        rom_menu_open();
    }
    uint32_t menu_ms = tusb_time_millis_api();

    bool announced = false;
    bool overflow = false;
    bool diagnostic = false;
    bool wait_release = false;
    bool system_sleeping = false;
    bool sleep_paused_game = false;
    uint32_t last_activity_ms = menu_ms;
    uint16_t previous_buttons = 0;
    uint16_t repeat_key = 0;
    uint32_t repeat_next_ms = 0;
    const uint16_t dpad_mask = (1u << BUTTON_UP) | (1u << BUTTON_DOWN) |
                               (1u << BUTTON_LEFT) | (1u << BUTTON_RIGHT);
    char command[ROM_PATH_SIZE + 6];
    size_t length = 0;
    while (true) {
        if (!music_player_active()) {
            tud_task();
        }
        lcd_poll();
        uint32_t now = tusb_time_millis_api();
        speaker_poll(now);
        battery_poll(now);
        if (!music_player_active()) {
            usb_file_poll(now, tud_cdc_ready());
        }
        if (suppress_boot_menu && !buttons_boot_menu_held()) {
            suppress_boot_menu = false;
        }
        bool in_menu = music_player_active() || ui_menu_active() ||
                       (!model_s_game_running() && !diagnostic);
        bool key_changed = (music_player_active() || !usb_file_active()) && buttons_poll(now);
        if (key_changed) {
            struct ModelSButtons keys = buttons_state();
            uint16_t newly_held = keys.held & ~previous_buttons;
            if (suppress_boot_menu) {
                newly_held &= ~(1u << BUTTON_MENU);
            }
            const uint16_t fel_buttons = (1u << BUTTON_L) | (1u << BUTTON_R) | (1u << BUTTON_MENU);
            if ((keys.held & fel_buttons) == fel_buttons) {
                return_to_fel();
            }
            if (system_sleeping) {
                repeat_key = 0;
                if (newly_held & (1u << BUTTON_MENU)) {
                    system_sleeping = false;
                    lcd_set_backlight(true);
                    if (sleep_paused_game) {
                        speaker_pcm_pause(false);
                        sleep_paused_game = false;
                    }
                    wait_release = true;
                    last_activity_ms = now;
                }
                previous_buttons = keys.held;
                if (!keys.held) {
                    wait_release = false;
                }
            } else {
                last_activity_ms = now;
                if (in_menu && (newly_held & dpad_mask)) {
                    // Track most recently pressed D-pad direction for key repeat.
                    uint16_t d = newly_held & dpad_mask;
                    repeat_key = (uint16_t)(d & (uint16_t)(0u - d));
                    repeat_next_ms = now + 320u;
                } else if (!in_menu || (repeat_key && !(keys.held & repeat_key))) {
                    repeat_key = 0;
                }
                if (music_player_active()) {
                    music_player_press(newly_held);
                } else if (ui_menu_active()) {
                    ui_menu_press(newly_held);
                    wait_release = !ui_menu_active();
                } else if (model_s_game_running()) {
                    if (newly_held & (1u << BUTTON_MENU)) {
                        if (model_s_game_system() == ROM_MD || model_s_game_system() == ROM_GG)
                            model_s_md_pause();
                        ui_menu_open(true);
                    }
                } else if (diagnostic && (newly_held & (1u << BUTTON_MENU))) {
                    diagnostic = false;
                    rom_menu_draw();
                } else if (diagnostic) {
                    if (newly_held & (1u << BUTTON_START)) {
                        speaker_start();
                    }
                    display_test_draw(keys);
                } else if (newly_held & (1u << BUTTON_X)) {
                    diagnostic = true;
                    display_test_draw(keys);
                } else if (newly_held & (1u << BUTTON_MENU)) {
                    ui_menu_open(false);
                } else {
                    rom_menu_press(newly_held);
                }
                previous_buttons = keys.held;
                if (!keys.held) {
                    wait_release = false;
                }
            }
        } else if (!system_sleeping && repeat_key && in_menu && !wait_release &&
                   (music_player_active() || !usb_file_active()) &&
                   (previous_buttons & repeat_key) &&
                   (int32_t)(now - repeat_next_ms) >= 0) {
            last_activity_ms = now;
            repeat_next_ms = now + 75u;
            if (music_player_active()) {
                music_player_press(repeat_key);
            } else if (ui_menu_active()) {
                ui_menu_press(repeat_key);
            } else {
                rom_menu_press(repeat_key);
            }
        } else if (!in_menu || system_sleeping) {
            repeat_key = 0;
        }
        if (!system_sleeping && previous_buttons != 0) {
            last_activity_ms = now;
        }

        uint32_t timeout_ms = ui_settings_timeout_ms();
        if (timeout_ms == 0 || system_sleeping || usb_file_active() || resume_writing()) {
            last_activity_ms = now;
        } else if (music_player_active()) {
            bool allow_music = ui_settings.screen_timeout_scope == TIMEOUT_SCOPE_MENU_MUSIC ||
                               ui_settings.screen_timeout_scope == TIMEOUT_SCOPE_ALWAYS;
            if (!allow_music || music_player_screen_off()) {
                last_activity_ms = now;
            } else if (now - last_activity_ms >= timeout_ms) {
                music_player_set_screen_off(true);
                last_activity_ms = now;
            }
        } else {
            bool in_game_play = model_s_game_running() && !ui_menu_active();
            bool allow = (in_game_play || diagnostic)
                ? (ui_settings.screen_timeout_scope == TIMEOUT_SCOPE_ALWAYS)
                : true;
            if (!allow) {
                last_activity_ms = now;
            } else if (now - last_activity_ms >= timeout_ms) {
                system_sleeping = true;
                repeat_key = 0;
                if (in_game_play) {
                    if (model_s_game_system() == ROM_MD || model_s_game_system() == ROM_GG) {
                        model_s_md_pause();
                    }
                    speaker_pcm_pause(true);
                    sleep_paused_game = true;
                } else {
                    sleep_paused_game = false;
                }
                lcd_set_backlight(false);
                last_activity_ms = now;
            }
        }

        if (music_player_active()) {
            music_player_poll();
            continue;
        }
        if (!ui_menu_active() && !system_sleeping) {
            uint16_t game_buttons = wait_release ? 0 : previous_buttons;
            model_s_game_poll(game_buttons);
        }
        resume_poll(0);
        ui_menu_poll();
        static unsigned displayed = 99;
        unsigned level = battery_adc() ? battery_bars() : 5;
        if (!diagnostic && !usb_file_active() && !resume_writing() && !system_sleeping && displayed != level) {
            displayed = level;
            if (ui_menu_active()) ui_menu_refresh();
            else if (!model_s_game_running()) rom_menu_draw();
        }
        if (!tud_cdc_ready()) {
            announced = false;
            overflow = false;
            length = 0;
            continue;
        }
        if (!announced) {
            send_line(banner);
            announced = true;
        }
        if (!tud_cdc_available() || tud_cdc_write_available() < MAX_REPLY) {
            continue;
        }

        int ch = tud_cdc_read_char();
        if (ch == '\r' || ch == '\n') {
            if (length == 0) {
                continue;
            }
            command[length] = '\0';
            char file_reply[MAX_REPLY];
            if (!overflow && usb_file_command(command, !model_s_game_running() && !ui_menu_active() && !diagnostic,
                                               file_reply, sizeof(file_reply))) {
                send_line(file_reply);
            } else if (usb_file_active()) {
                send_line("put=error line\r\n");
            } else if (!overflow && strcmp(command, "ping") == 0) {
                send_line("pong\r\n");
            } else if (!overflow && !model_s_game_running() && !ui_menu_active() && !diagnostic &&
                       (!strncmp(command, "linux /Roms/easyrpg/", 20) || !strncmp(command, "linux /Roms/psx/", 16)) &&
                       !strstr(command, "..") && !strpbrk(command, "\\:") && strlen(command + 6) < ROM_PATH_SIZE-2) {
                char path[ROM_PATH_SIZE], problem[96];
                memcpy(path, "0:", 2);
                strcpy(path+2, command+6);
                send_line("linux=starting\r\n");
                linux_boot(path, ~0u, 0, problem, sizeof(problem));
                send_line(problem);
                send_line("\r\n");
            } else if (!overflow && strcmp(command, "battery") == 0) {
                char result[48];
                snprintf(result, sizeof(result), "battery adc=%u bars=%u\r\n", battery_adc(), battery_bars());
                send_line(result);
            } else if (!overflow && !model_s_game_running() && !usb_file_active() &&
                       !strncmp(command, "ls ", 3)) {
                char result[MAX_REPLY];
                rom_menu_list(command + 3, result, sizeof(result));
                send_line(result);
            } else if (!overflow && strcmp(command, "uptime") == 0) {
                char reply[40];
                snprintf(reply, sizeof(reply), "uptime_ms=%lu\r\n",
                         (unsigned long)tusb_time_millis_api());
                send_line(reply);
            } else if (!overflow && strcmp(command, "boot") == 0) {
                char reply[72];
                snprintf(reply, sizeof(reply), "boot=%s loader_ms=%lu menu_ms=%lu\r\n",
                         from_sd ? "sd" : "ram", (unsigned long)loader_ms, (unsigned long)menu_ms);
                send_line(reply);
            } else if (!overflow && strcmp(command, "lcd") == 0) {
                char reply[48];
                snprintf(reply, sizeof(reply), "lcd=320x240 vblanks=%lu frame=%08lx\r\n",
                         (unsigned long)lcd_vblanks(), (unsigned long)lcd_frame_hash());
                send_line(reply);
            } else if (!overflow && strcmp(command, "lcdinfo") == 0) {
                char reply[64];
                uint32_t debug = lcd_debug_status();
                snprintf(reply, sizeof(reply), "lcdinfo line=%u fifo_under=%u\r\n",
                         (unsigned)((debug >> 16) & 0x3ff), (unsigned)(debug >> 31));
                send_line(reply);
            } else if (!overflow && strcmp(command, "input") == 0) {
                char reply[48];
                struct ModelSButtons keys = buttons_state();
                snprintf(reply, sizeof(reply), "held=%04x pressed=%04x released=%04x\r\n",
                         (unsigned)keys.held, (unsigned)keys.pressed, (unsigned)keys.released);
                send_line(reply);
            } else if (!overflow && strcmp(command, "tone") == 0) {
                if (model_s_game_running()) {
                    send_line("tone=game-running\r\n");
                } else {
                    send_line(speaker_start() ? "tone=started\r\n" : "tone=error\r\n");
                }
            } else if (!overflow && strcmp(command, "audio") == 0) {
                char reply[64];
                snprintf(reply, sizeof(reply), "audio=%s samples=%lu\r\n",
                         speaker_status(), (unsigned long)speaker_samples());
                send_line(reply);
            } else if (!overflow && strcmp(command, "usbaudio") == 0) {
                char reply[MAX_REPLY], diag[136];
                usb_audio_diag(diag, sizeof(diag));
                snprintf(reply, sizeof(reply), "%s\r\n", diag);
                send_line(reply);
            } else if (!overflow && strncmp(command, "usbcfg ", 7) == 0) {
                unsigned off = (unsigned)strtoul(command + 7, NULL, 10);
                uint16_t clen = 0;
                const uint8_t *cfg = usb_audio_last_cfg(&clen);
                if (off >= clen) {
                    send_line("usbcfg=end\r\n");
                } else {
                    char reply[MAX_REPLY];
                    unsigned n = clen - off;
                    if (n > 48u) n = 48u;
                    int pos = snprintf(reply, sizeof(reply), "usbcfg %u/%u ", off, (unsigned)clen);
                    for (unsigned i = 0; i < n && pos + 3 < (int)sizeof(reply); ++i) {
                        pos += snprintf(reply + pos, sizeof(reply) - (size_t)pos, "%02x", cfg[off + i]);
                    }
                    snprintf(reply + pos, sizeof(reply) - (size_t)pos, "\r\n");
                    send_line(reply);
                }
            } else if (!overflow && strcmp(command, "usblog") == 0) {
                static FATFS logfs;
                FIL lf;
                char buf[MAX_REPLY - 4];
                if (f_mount(&logfs, "0:", 1) == FR_OK && f_open(&lf, "0:/USBAUDIO.LOG", FA_READ) == FR_OK) {
                    UINT rd = 0;
                    f_read(&lf, buf, sizeof(buf) - 1, &rd);
                    buf[rd] = '\0';
                    f_close(&lf);
                    f_mount(NULL, "0:", 0);
                    send_line(buf[0] ? buf : "usblog=empty\r\n");
                } else {
                    f_mount(NULL, "0:", 0);
                    send_line("usblog=missing\r\n");
                }
            } else if (!overflow && (strcmp(command, "sd") == 0 || strcmp(command, "rom") == 0 ||
                                     strcmp(command, "romfull") == 0)) {
                char reply[MAX_REPLY];
                if (model_s_game_running()) {
                    snprintf(reply, sizeof(reply), "sd=game-running\r\n");
                } else if (command[0] == 's') {
                    speaker_stop();
                    storage_test_card(reply, sizeof(reply));
                } else {
                    speaker_stop();
                    storage_test_rom(reply, sizeof(reply), strcmp(command, "romfull") == 0);
                }
                send_line(reply);
            } else if (!overflow && strcmp(command, "game") == 0) {
                char reply[MAX_REPLY];
                model_s_game_start("0:/Roms/nes/Gimmick!.nes", reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strncmp(command, "play /Roms/", 11) == 0) {
                char reply[MAX_REPLY];
                char path[ROM_PATH_SIZE];
                size_t length_path = strlen(command + 5);
                if (length_path + 2 >= sizeof(path)) {
                    send_line("game=error path\r\n");
                } else {
                    path[0] = '0';
                    path[1] = ':';
                    memcpy(path + 2, command + 5, length_path + 1);
                    if (!model_s_game_start(path, reply, sizeof(reply))) {
                        rom_menu_return();
                    }
                    send_line(reply);
                }
            } else if (!overflow && strcmp(command, "gameinfo") == 0) {
                char reply[MAX_REPLY];
                model_s_game_status(reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strcmp(command, "snesperf") == 0 && model_s_game_system() == ROM_SNES) {
                char reply[MAX_REPLY];
                model_s_snes_perf(reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strcmp(command, "mdlast") == 0) {
                char reply[MAX_REPLY];
                model_s_md_last(reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strcmp(command, "mdperf") == 0 &&
                       (model_s_game_system() == ROM_MD || model_s_game_system() == ROM_GG)) {
                char reply[MAX_REPLY];
                model_s_md_perf(reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strcmp(command, "gameaudio") == 0) {
                char reply[MAX_REPLY];
                model_s_game_audio_status(reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strcmp(command, "resume") == 0) {
                char reply[MAX_REPLY];
                resume_status(reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strcmp(command, "restore") == 0 && !model_s_game_running()) {
                send_line(resume_boot(true) ? "restore=ok\r\n" : "restore=unavailable\r\n");
            } else if (!overflow && strcmp(command, "menu") == 0) {
                char reply[MAX_REPLY];
                rom_menu_status(reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strcmp(command, "ui") == 0) {
                char reply[MAX_REPLY];
                ui_menu_status(reply, sizeof(reply));
                send_line(reply);
            } else if (!overflow && strcmp(command, "fel") == 0) {
                send_line("returning to FEL\r\n");
                tusb_time_delay_ms_api(100);
                return_to_fel();
            } else {
                send_line("commands: ping, boot, lcd, input, sd, game, play, gameinfo, resume, restore, menu, ui, fel\r\n");
            }
            length = 0;
            overflow = false;
        } else if (ch >= 0 && length < sizeof(command) - 1) {
            command[length++] = (char)ch;
        } else if (ch >= 0) {
            overflow = true;
        }
    }
}
