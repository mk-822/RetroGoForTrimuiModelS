#include "storage_test.h"
#include "model_s_sd.h"
#include "model_s_lcd.h"
#include "tusb.h"
#include "ff.h"
#include "diskio.h"

#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

enum { SAMPLE_BYTES = 4096, MAX_PATH = 96, FULL_TEST_MAX = 4 * 1024 * 1024 };
static FATFS volume;
static uint8_t sample[SAMPLE_BYTES];

static uint32_t crc32_update(uint32_t crc, const uint8_t *bytes, size_t count)
{
    // ROMs and resume slots are both checked in full on the boot path.
    static uint32_t table[256];
    static bool ready;
    if (!ready) {
        for (unsigned i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (unsigned bit = 0; bit < 8; ++bit) {
                c = (c >> 1) ^ ((c & 1u) ? 0xedb88320u : 0);
            }
            table[i] = c;
        }
        ready = true;
    }
    while (count--) {
        crc = table[(crc ^ *bytes++) & 0xffu] ^ (crc >> 8);
    }
    return crc;
}

uint32_t rg_crc32(uint32_t crc, const uint8_t *data, size_t bytes)
{
    return ~crc32_update(~crc, data, bytes);
}

// The board uses its own bounded TLSF heap. Newlib's file stubs must not grow it.
void *_sbrk(ptrdiff_t increment)
{
    (void)increment;
    errno = ENOMEM;
    return (void *)-1;
}

static void storage_error(char *reply, size_t size, FRESULT error)
{
    snprintf(reply, size, "sd=error fs=%u stage=%s irq=%08lx\r\n",
             (unsigned)error, sd_last_stage(), (unsigned long)sd_last_irq());
}

void storage_test_card(char *reply, size_t size)
{
    FRESULT result = f_mount(&volume, "0:", 1);
    if (result != FR_OK) {
        storage_error(reply, size, result);
        return;
    }
    if (disk_read(0, sample, 0, 1) != RES_OK) {
        storage_error(reply, size, FR_DISK_ERR);
        return;
    }
    unsigned fat = volume.fs_type == FS_FAT32 ? 32 : volume.fs_type == FS_FAT16 ? 16 : 12;
    snprintf(reply, size, "sd=ok fat=%u sectors=%lu lba0crc=%08lx\r\n",
             fat, (unsigned long)sd_sector_count(),
             (unsigned long)~crc32_update(UINT32_MAX, sample, 512));
}

static bool rom_name(const char *name)
{
    const char *extension = strrchr(name, '.');
    static const char *const extensions[] = {
        ".nes", ".gb", ".gbc", ".gba", ".sfc", ".smc", ".md", ".sms",
        ".pce", ".ngp", ".ws", ".wsc", ".zip", ".chd", ".bin", ".iso"
    };
    if (extension) {
        char lower[5] = {0};
        size_t length = strlen(extension);
        if (length < sizeof(lower)) {
            for (size_t i = 0; i < length; ++i) {
                char ch = extension[i];
                lower[i] = ch >= 'A' && ch <= 'Z' ? (char)(ch - 'A' + 'a') : ch;
            }
            for (unsigned i = 0; i < sizeof(extensions) / sizeof(extensions[0]); ++i) {
                if (strcmp(lower, extensions[i]) == 0) {
                    return true;
                }
            }
        }
    }
    return false;
}

static FRESULT find_rom(char path[MAX_PATH], unsigned depth, unsigned *remaining)
{
    DIR directory;
    FRESULT result = f_opendir(&directory, path);
    if (result != FR_OK) {
        return result;
    }

    size_t base = strlen(path);
    bool found = false;
    while (*remaining) {
        FILINFO info;
        result = f_readdir(&directory, &info);
        if (result != FR_OK || !info.fname[0]) {
            break;
        }
        --*remaining;
        if (info.fattrib & (AM_HID | AM_SYS)) {
            continue;
        }
        const char *name = info.fname;
        if (base + 1 + strlen(name) >= MAX_PATH && info.altname[0]) {
            name = info.altname;
        }
        size_t length = strlen(name);
        if (base + 1 + length >= MAX_PATH || name[0] == '.') {
            continue;
        }
        path[base] = '/';
        memcpy(path + base + 1, name, length + 1);
        if (info.fattrib & AM_DIR) {
            if (depth) {
                result = find_rom(path, depth - 1, remaining);
                found = result == FR_OK;
                if (found || result != FR_NO_FILE) {
                    break;
                }
                result = FR_OK;
            }
        } else if (info.fsize && rom_name(name)) {
            found = true;
            break;
        }
        path[base] = '\0';
    }
    f_closedir(&directory);
    if (found) {
        return FR_OK;
    }
    path[base] = '\0';
    return result == FR_OK ? FR_NO_FILE : result;
}

void storage_test_rom(char *reply, size_t size, bool full_file)
{
    FRESULT result = f_mount(&volume, "0:", 1);
    if (result != FR_OK) {
        storage_error(reply, size, result);
        return;
    }
    char path[MAX_PATH] = "0:/Roms";
    unsigned remaining = 512;
    result = find_rom(path, 3, &remaining);
    if (result != FR_OK) {
        snprintf(reply, size, "rom=not-found fs=%u\r\n", (unsigned)result);
        return;
    }
    FIL file;
    result = f_open(&file, path, FA_READ);
    if (result != FR_OK) {
        storage_error(reply, size, result);
        return;
    }
    FSIZE_t file_size = f_size(&file);
    if (full_file && file_size > FULL_TEST_MAX) {
        f_close(&file);
        snprintf(reply, size, "rom=too-large size=%lu\r\n", (unsigned long)file_size);
        return;
    }
    FSIZE_t target = full_file || file_size < SAMPLE_BYTES ? file_size : SAMPLE_BYTES;
    unsigned long total = 0;
    uint32_t crc = UINT32_MAX;
    while (total < target) {
        UINT count = 0;
        FSIZE_t left = target - total;
        result = f_read(&file, sample, left < sizeof(sample) ? (UINT)left : sizeof(sample), &count);
        if (result != FR_OK || !count) {
            break;
        }
        total += count;
        crc = crc32_update(crc, sample, count);
        tud_task();
        lcd_poll();
    }
    f_close(&file);
    if (result != FR_OK || total != target) {
        storage_error(reply, size, result == FR_OK ? FR_DISK_ERR : result);
        return;
    }
    snprintf(reply, size, "rom=ok bytes=%lu crc=%08lx path=%s\r\n",
             total, (unsigned long)~crc, path + 2);
}
