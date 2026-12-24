#include "sd_expand.h"

#include "ff.h"
#include "diskio.h"
#include "model_s_lcd.h"
#include "model_s_sd.h"
#include "rg_system.h"
#include "tusb.h"
#include "ui_text.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char expand_flag_path[] = "0:/RGEXPAND.FLG";
static const char payload_path[] = "0:/RETROGO.BIN";

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void show_status(const char *line1, const char *line2)
{
    uint32_t *fb = lcd_draw_buffer();
    for (unsigned i = 0; i < LCD_WIDTH * LCD_HEIGHT; ++i) {
        fb[i] = 0x10141c;
    }
    ui_text(fb, 20, 92, LCD_WIDTH - 40, "Retro-Go for TRIMUI MODEL S", 1, 0x80c0ff);
    if (line1) {
        ui_text(fb, 20, 114, LCD_WIDTH - 40, line1, 1, 0xffffff);
    }
    if (line2) {
        ui_text(fb, 20, 132, LCD_WIDTH - 40, line2, 1, 0xc0c8d4);
    }
    lcd_present();
    for (unsigned i = 0; i < 4; ++i) {
        tud_task();
        lcd_poll();
        tusb_time_delay_ms_api(5);
    }
}

static void create_default_dirs(void)
{
    static const char *const dirs[] = {
        "0:/Roms",
        "0:/Roms/nes",
        "0:/Roms/gb",
        "0:/Roms/gbc",
        "0:/Roms/snes",
        "0:/Roms/gba",
        "0:/Roms/gg",
        "0:/Roms/sms",
        "0:/Roms/pce",
        "0:/Roms/md",
        "0:/Roms/music",
        "0:/bios",
    };
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        (void)f_mkdir(dirs[i]);
    }
}

void sd_expand_if_needed(void)
{
    static FATFS volume;
    if (f_mount(&volume, "0:", 1) != FR_OK) {
        f_mount(NULL, "0:", 0);
        return;
    }
    if (f_stat(expand_flag_path, NULL) != FR_OK) {
        f_mount(NULL, "0:", 0);
        return;
    }

    uint32_t total_sectors = sd_sector_count();
    uint8_t mbr[512];
    if (disk_read(0, mbr, 0, 1) != RES_OK || mbr[510] != 0x55 || mbr[511] != 0xaa) {
        f_unlink(expand_flag_path);
        f_mount(NULL, "0:", 0);
        return;
    }

    uint8_t *pte = mbr + 446;
    uint32_t start_lba = read_le32(pte + 8);
    uint32_t part_sectors = read_le32(pte + 12);

    /* Only expand when partition 1 starts safely after the 8 KiB SPL and there is room to grow */
    if (start_lba < 2048u || total_sectors <= start_lba + part_sectors + 4096u) {
        f_unlink(expand_flag_path);
        f_mount(NULL, "0:", 0);
        return;
    }

    // First-boot expansion needs its progress screen before normal startup.
    lcd_finish_wake();
    uint32_t card_mb = total_sectors / 2048u;
    char detail[64];
    snprintf(detail, sizeof(detail), "Target size: %lu MB (do not power off)", (unsigned long)card_mb);
    show_status("Expanding microSD partition...", detail);

    /* 1. Read RETROGO.BIN completely into heap before touching MBR/FAT */
    FIL file;
    if (f_open(&file, payload_path, FA_READ) != FR_OK) {
        f_mount(NULL, "0:", 0);
        show_status("SD expand skipped", "Could not read RETROGO.BIN");
        tusb_time_delay_ms_api(1500);
        return;
    }
    uint32_t payload_size = (uint32_t)f_size(&file);
    uint8_t *payload = (payload_size >= 16u && payload_size <= 8u * 1024u * 1024u)
                           ? (uint8_t *)malloc(payload_size)
                           : NULL;
    uint32_t read_off = 0;
    if (payload) {
        while (read_off < payload_size) {
            UINT chunk = (payload_size - read_off) > 32768u ? 32768u : (UINT)(payload_size - read_off);
            UINT got = 0;
            if (f_read(&file, payload + read_off, chunk, &got) != FR_OK || got == 0) {
                break;
            }
            read_off += got;
            tud_task();
            lcd_poll();
        }
    }
    f_close(&file);
    f_mount(NULL, "0:", 0);

    if (!payload || read_off != payload_size) {
        free(payload);
        show_status("SD expand aborted", "Payload backup failed");
        tusb_time_delay_ms_api(1500);
        return;
    }
    uint32_t payload_crc = rg_crc32(0, payload, payload_size);

    /* 2. Update partition 1 size in MBR (preserve start_lba >= 2048 and SPL at 8 KiB) */
    uint32_t new_sectors = total_sectors - start_lba;
    pte[1] = 0xfe;
    pte[2] = 0xff;
    pte[3] = 0xff;
    pte[4] = (new_sectors >= 131072u) ? 0x0cu : 0x06u; /* FAT32 LBA if >= 64 MB, else FAT16 */
    pte[5] = 0xfe;
    pte[6] = 0xff;
    pte[7] = 0xff;
    write_le32(pte + 12, new_sectors);

    if (disk_write(0, mbr, 0, 1) != RES_OK || disk_ioctl(0, CTRL_SYNC, NULL) != RES_OK) {
        free(payload);
        show_status("SD expand failed", "Could not update MBR");
        tusb_time_delay_ms_api(2000);
        return;
    }

    /* 3. Format expanded partition 1 cleanly with FatFs f_mkfs */
    show_status("Formatting microSD (FAT32)...", detail);
    void *work = malloc(32768u);
    if (!work) {
        free(payload);
        show_status("SD expand failed", "Out of memory");
        tusb_time_delay_ms_api(2000);
        return;
    }
    MKFS_PARM opt;
    memset(&opt, 0, sizeof(opt));
    opt.fmt = (new_sectors >= 131072u) ? FM_FAT32 : FM_FAT;
    opt.n_fat = 2;
    FRESULT mk_res = f_mkfs("0:", &opt, work, 32768u);
    free(work);
    if (mk_res != FR_OK) {
        free(payload);
        snprintf(detail, sizeof(detail), "f_mkfs error=%u", (unsigned)mk_res);
        show_status("SD format failed", detail);
        tusb_time_delay_ms_api(2500);
        return;
    }

    /* 4. Mount new filesystem, restore RETROGO.BIN, and verify CRC-32 */
    show_status("Restoring RETROGO.BIN...", detail);
    bool ok = false;
    if (f_mount(&volume, "0:", 1) == FR_OK &&
        f_open(&file, payload_path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        uint32_t wr_off = 0;
        while (wr_off < payload_size) {
            UINT chunk = (payload_size - wr_off) > 32768u ? 32768u : (UINT)(payload_size - wr_off);
            UINT put = 0;
            if (f_write(&file, payload + wr_off, chunk, &put) != FR_OK || put != chunk) {
                break;
            }
            wr_off += put;
            tud_task();
            lcd_poll();
        }
        if (f_close(&file) == FR_OK && wr_off == payload_size) {
            /* Read back and verify CRC */
            if (f_open(&file, payload_path, FA_READ) == FR_OK) {
                uint32_t verify_crc = 0;
                uint32_t v_off = 0;
                uint8_t *vbuf = (uint8_t *)malloc(32768u);
                if (vbuf) {
                    while (v_off < payload_size) {
                        UINT chunk = (payload_size - v_off) > 32768u ? 32768u : (UINT)(payload_size - v_off);
                        UINT got = 0;
                        if (f_read(&file, vbuf, chunk, &got) != FR_OK || got == 0) {
                            break;
                        }
                        verify_crc = rg_crc32(verify_crc, vbuf, got);
                        v_off += got;
                        tud_task();
                        lcd_poll();
                    }
                    free(vbuf);
                    ok = (v_off == payload_size && verify_crc == payload_crc);
                }
                f_close(&file);
            }
        }
    }
    free(payload);

    if (ok) {
        create_default_dirs();
        f_mount(NULL, "0:", 0);
        snprintf(detail, sizeof(detail), "Ready (%lu MB)", (unsigned long)card_mb);
        show_status("microSD expansion complete!", detail);
        tusb_time_delay_ms_api(600);
    } else {
        f_mount(NULL, "0:", 0);
        show_status("RETROGO.BIN verify failed!", "Re-flash image on PC");
        tusb_time_delay_ms_api(3000);
    }
}
