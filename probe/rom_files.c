#include "rom_files.h"
#include "rg_system.h"
#include "model_s_lcd.h"
#include "tusb.h"
#include "ff.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t loaded_crc;

uint32_t rom_file_crc(void)
{
    return loaded_crc;
}

void rom_file_set_crc(uint32_t crc)
{
    loaded_crc = crc;
}

enum RomSystem rom_system(const char *name)
{
    const char *ext = strrchr(name, '.');
    char lower[12] = {0};
    if (!ext || strlen(ext) >= sizeof(lower)) {
        return ROM_NONE;
    }
    for (unsigned i = 0; ext[i]; ++i) {
        char c = ext[i];
        lower[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    if (!strcmp(lower, ".mp3") || !strcmp(lower, ".flac") || !strcmp(lower, ".spc") ||
        !strcmp(lower, ".nsf") || !strcmp(lower, ".m3u") ||
        !strcmp(lower, ".psf") || !strcmp(lower, ".minipsf")) {
        return ROM_MUSIC;
    }
    if (!strcmp(lower, ".pce")) return ROM_PCE;
    if (strcmp(lower, ".nes") == 0) {
        return ROM_NES;
    }
    if (strcmp(lower, ".gb") == 0 || strcmp(lower, ".gbc") == 0) {
        return ROM_GB;
    }
    if (strcmp(lower, ".smc") == 0 || strcmp(lower, ".sfc") == 0) {
        return ROM_SNES;
    }
    if (strcmp(lower, ".gba") == 0) {
        return ROM_GBA;
    }
    if (strcmp(lower, ".gg") == 0 || strcmp(lower, ".sms") == 0) {
        return ROM_GG;
    }
    if (strcmp(lower, ".md") == 0 || strcmp(lower, ".gen") == 0 || strcmp(lower, ".smd") == 0) {
        return ROM_MD;
    }
    return ROM_NONE;
}

uint8_t *rom_file_load(const char *path, size_t *length, char *reply, size_t reply_size)
{
    static FATFS volume;
    FIL file;
    FRESULT result = f_mount(&volume, "0:", 1);
    if (result == FR_OK) {
        result = f_open(&file, path, FA_READ);
    }
    if (result != FR_OK) {
        f_mount(NULL, "0:", 0);
        snprintf(reply, reply_size, "game=error open=%u\r\n", (unsigned)result);
        return NULL;
    }

    *length = f_size(&file);
    uint8_t *data = *length >= 16 && *length <= 12 * 1024 * 1024 ? malloc(*length) : NULL;
    size_t offset = 0;
    if (data) {
        while (offset < *length) {
            size_t left = *length - offset;
            UINT count = 0;
            result = f_read(&file, data + offset, left < 32768 ? (UINT)left : 32768, &count);
            if (result != FR_OK || !count) {
                break;
            }
            offset += count;
            tud_task();
            lcd_poll();
        }
    }
    f_close(&file);
    f_mount(NULL, "0:", 0);
    if (!data || offset != *length) {
        free(data);
        snprintf(reply, reply_size, "game=error read=%u bytes=%lu\r\n",
                 (unsigned)result, (unsigned long)offset);
        return NULL;
    }
    loaded_crc = rg_crc32(0, data, *length);
    return data;
}

static bool sram_path_for(const char *rom_path, char *out, size_t out_size)
{
    if (!rom_path || !rom_path[0]) {
        return false;
    }
    const char *dot = strrchr(rom_path, '.');
    const char *slash = strrchr(rom_path, '/');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - rom_path) : strlen(rom_path);
    if (stem + 5 > out_size) {
        return false;
    }
    memcpy(out, rom_path, stem);
    memcpy(out + stem, ".srm", 5);
    return true;
}

bool rom_sram_load(const char *rom_path, uint8_t *buffer, size_t max_size, size_t *loaded_size)
{
    char sram_path[ROM_PATH_SIZE];
    if (!buffer || !max_size || !sram_path_for(rom_path, sram_path, sizeof(sram_path))) {
        return false;
    }
    static FATFS volume;
    FIL file;
    FRESULT result = f_mount(&volume, "0:", 1);
    if (result == FR_OK) {
        result = f_open(&file, sram_path, FA_READ);
    }
    if (result != FR_OK) {
        f_mount(NULL, "0:", 0);
        return false;
    }
    size_t want = f_size(&file);
    if (want > max_size) {
        want = max_size;
    }
    size_t offset = 0;
    while (offset < want) {
        size_t left = want - offset;
        UINT count = 0;
        result = f_read(&file, buffer + offset, left < 4096 ? (UINT)left : 4096, &count);
        if (result != FR_OK || !count) {
            break;
        }
        offset += count;
        tud_task();
        lcd_poll();
    }
    f_close(&file);
    f_mount(NULL, "0:", 0);
    if (loaded_size) {
        *loaded_size = offset;
    }
    return offset > 0;
}

bool rom_sram_save(const char *rom_path, const uint8_t *buffer, size_t size)
{
    char sram_path[ROM_PATH_SIZE];
    if (!buffer || !size || !sram_path_for(rom_path, sram_path, sizeof(sram_path))) {
        return false;
    }
    static FATFS volume;
    FIL file;
    FRESULT result = f_mount(&volume, "0:", 1);
    if (result == FR_OK) {
        result = f_open(&file, sram_path, FA_WRITE | FA_CREATE_ALWAYS);
    }
    if (result != FR_OK) {
        f_mount(NULL, "0:", 0);
        return false;
    }
    size_t offset = 0;
    while (offset < size) {
        size_t left = size - offset;
        UINT count = 0;
        result = f_write(&file, buffer + offset, left < 4096 ? (UINT)left : 4096, &count);
        if (result != FR_OK || count != (left < 4096 ? (UINT)left : 4096)) {
            break;
        }
        offset += count;
        tud_task();
        lcd_poll();
    }
    bool ok = offset == size && f_sync(&file) == FR_OK;
    if (f_close(&file) != FR_OK) {
        ok = false;
    }
    f_mount(NULL, "0:", 0);
    return ok;
}
