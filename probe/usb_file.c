#include "usb_file.h"

#include "ff.h"
#include "rg_system.h"
#include "rom_files.h"
#include "tusb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { BLOCK_BYTES = 384, IDLE_LIMIT_MS = 15000 };
static const char temporary[] = "0:/RGUPLOAD.TMP";
static const char firmware[] = "0:/RETROGO.BIN";
static const char firmware_backup[] = "0:/RETROGO.BAK";
static const char *replacement_backup(const char *path)
{
    if (!strcasecmp(path, firmware)) return firmware_backup;
    if (!strcasecmp(path, "0:/RGApps/init")) return "0:/RGApps/init.bak";
    if (!strcasecmp(path, "0:/RGApps/easyrpg-player")) return "0:/RGApps/player.bak";
    return NULL;
}
static FATFS volume;
static FIL file;
static char target[ROM_PATH_SIZE];
static uint32_t expected_size, expected_crc, offset, crc, activity;
static bool active;

bool usb_file_active(void)
{
    return active;
}

static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex32(const char *text, uint32_t *number)
{
    *number = 0;
    for (unsigned i = 0; i < 8; ++i) {
        int digit = hex_digit((unsigned char)text[i]);
        if (digit < 0) return false;
        *number = (*number << 4) | (uint32_t)digit;
    }
    return text[8] == ' ';
}

static bool allowed_path(const char *path)
{
    if (path[0] != '/' || strlen(path) >= sizeof(target) - 2 || strchr(path, '\\') || strchr(path, ':')) {
        return false;
    }
    for (const char *part = path + 1; part;) {
        const char *end = strchr(part, '/');
        size_t length = end ? (size_t)(end - part) : strlen(part);
        if (!length || part[0] == '.' || part[length - 1] == '.' || part[length - 1] == ' ') {
            return false;
        }
        part = end ? end + 1 : NULL;
    }
    return strcasecmp(path, "/RGUPLOAD.TMP") && strcasecmp(path, "/RETROGO.BAK") &&
           strcasecmp(path, "/RGRES0.BIN") && strcasecmp(path, "/RGRES1.BIN") &&
           strcasecmp(path, "/RGNOAUTO.FLG") && strcasecmp(path, "/RGUIPREF.BIN");
}

static void abandon(void)
{
    if (active) {
        f_close(&file);
        f_unlink(temporary);
        f_mount(NULL, "0:", 0);
        active = false;
    }
}

static bool make_parents(void)
{
    for (char *slash = strchr(target + 3, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        FRESULT result = f_mkdir(target);
        *slash = '/';
        if (result != FR_OK && result != FR_EXIST) return false;
    }
    return true;
}

static const char *start(const char *command, bool can_start)
{
    if (!can_start || active) return "busy";
    char *end;
    if (*command < '0' || *command > '9') return "arguments";
    unsigned long long size = strtoull(command, &end, 10);
    if (*end != ' ' || size > UINT32_MAX || !parse_hex32(end + 1, &expected_crc) || !allowed_path(end + 10)) {
        return "arguments";
    }
    expected_size = (uint32_t)size;
    snprintf(target, sizeof(target), "0:%s", end + 10);
    if (f_mount(&volume, "0:", 1) != FR_OK) {
        f_mount(NULL, "0:", 0);
        return "mount";
    }
    FRESULT exists = f_stat(target, NULL);
    if (exists == FR_OK && !replacement_backup(target)) {
        f_mount(NULL, "0:", 0);
        return "exists";
    }
    if (!make_parents() || f_open(&file, temporary, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
        f_mount(NULL, "0:", 0);
        return "open";
    }
    crc = offset = 0;
    active = true;
    return NULL;
}

static const char *receive(const char *command)
{
    uint32_t requested;
    if (!parse_hex32(command, &requested) || requested != offset) return "offset";
    const char *hex = command + 9;
    size_t length = strlen(hex);
    if (!length || (length & 1) || length > 2 * BLOCK_BYTES || length / 2 > expected_size - offset) {
        return "length";
    }
    uint8_t bytes[BLOCK_BYTES];
    UINT count = (UINT)(length / 2);
    for (unsigned i = 0; i < count; ++i) {
        int hi = hex_digit((unsigned char)hex[i * 2]);
        int lo = hex_digit((unsigned char)hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return "hex";
        bytes[i] = (uint8_t)(hi * 16 + lo);
    }
    UINT written;
    if (f_write(&file, bytes, count, &written) != FR_OK || written != count) {
        return "write";
    }
    crc = rg_crc32(crc, bytes, count);
    offset += count;
    return NULL;
}

static bool verify_disk(void)
{
    if (f_open(&file, temporary, FA_READ) != FR_OK) return false;
    uint8_t bytes[1024];
    uint32_t checked = 0, disk_crc = 0;
    bool valid = true;
    while (checked < expected_size) {
        UINT want = expected_size - checked > sizeof(bytes) ? sizeof(bytes) : expected_size - checked;
        UINT count;
        if (f_read(&file, bytes, want, &count) != FR_OK || count != want) {
            valid = false;
            break;
        }
        disk_crc = rg_crc32(disk_crc, bytes, count);
        checked += count;
        tud_task();
    }
    if (f_close(&file) != FR_OK) valid = false;
    return valid && disk_crc == expected_crc;
}

static const char *commit(void)
{
    if (offset != expected_size || crc != expected_crc) return "checksum";
    if (f_close(&file) != FR_OK) return "sync";
    if (!verify_disk()) return "readback";
    bool replaced = false;
    const char *backup = replacement_backup(target);
    if (backup && f_stat(target, NULL) == FR_OK) {
        FRESULT result = f_unlink(backup);
        if ((result != FR_OK && result != FR_NO_FILE) || f_rename(target, backup) != FR_OK) {
            return "backup";
        }
        replaced = true;
    }
    if (f_rename(temporary, target) != FR_OK) {
        if (replaced && f_rename(backup, target) != FR_OK) return "rollback";
        return "rename";
    }
    f_mount(NULL, "0:", 0);
    active = false;
    return NULL;
}

// Snapshot only named diagnostic files, without keeping FatFs mounted
// between commands. Read offsets let a client resume after a USB timeout.
static void read_log(const char *args, char *reply, size_t size)
{
    static const char *const names[] = {
        "launch.txt", "boot.log", "kernel.log", "easy.log", "psx.log", "handoff.log"
    };
    static unsigned char data[65536];
    static size_t length;
    static int selected = -1;
    char *end;
    unsigned long pos = strtoul(args, &end, 10);
    snprintf(reply, size, "log=error\r\n");
    if (args == end || *end != ' ' || pos > sizeof(data)) return;
    int id = 0;
    while (id < (int)(sizeof(names)/sizeof(names[0])) && strcmp(names[id], end+1)) ++id;
    if (id == (int)(sizeof(names)/sizeof(names[0]))) return;
    if (!pos || id != selected) {
        char path[48];
        snprintf(path, sizeof(path), "0:/RGApps/%s", names[id]);
        selected = -1;
        if (f_mount(&volume, "0:", 1) == FR_OK) {
            FRESULT rc = f_open(&file, path, FA_READ);
            if (rc == FR_OK) {
                UINT n = 0;
                if (f_size(&file) > sizeof(data)) rc = f_lseek(&file, f_size(&file) - sizeof(data));
                if (rc == FR_OK && f_read(&file, data, sizeof(data), &n) == FR_OK) {
                    selected = id;
                    length = n;
                }
                f_close(&file);
            } else if (rc == FR_NO_FILE || rc == FR_NO_PATH) {
                snprintf(reply, size, "log=missing\r\n");
            }
        }
        f_mount(NULL, "0:", 0);
    }
    if (selected != id || pos > length) return;
    static const char hex[] = "0123456789abcdef";
    // Keep each line in one full-speed CDC packet.
    if (size > 64) size = 64;
    int count = snprintf(reply, size, "log=%lu ", pos);
    while (pos < length && (size_t)count + 5 <= size) {
        unsigned byte = data[pos++];
        reply[count++] = hex[byte >> 4];
        reply[count++] = hex[byte & 15];
    }
    strcpy(reply + count, "\r\n");
}

bool usb_file_command(const char *command, bool can_start, char *reply, size_t size)
{
    const char *error = NULL;
    if (!active && !strncmp(command, "log ", 4)) {
        if (can_start) read_log(command + 4, reply, size);
        else snprintf(reply, size, "log=busy\r\n");
        return true;
    }
    if (strncmp(command, "put ", 4) == 0) {
        error = start(command + 4, can_start);
        if (!error) snprintf(reply, size, "put=ready\r\n");
    } else if (!active) {
        return false;
    } else if (strncmp(command, "data ", 5) == 0) {
        error = receive(command + 5);
        if (!error) snprintf(reply, size, "put=offset %lu\r\n", (unsigned long)offset);
    } else if (strcmp(command, "commit") == 0) {
        error = commit();
        if (!error) snprintf(reply, size, "put=ok %lu %08lx\r\n", (unsigned long)offset, (unsigned long)crc);
    } else if (strcmp(command, "abort") == 0) {
        abandon();
        snprintf(reply, size, "put=aborted\r\n");
    } else {
        error = "command";
    }
    if (error) {
        abandon();
        snprintf(reply, size, "put=error %s\r\n", error);
    }
    activity = tusb_time_millis_api();
    return true;
}

void usb_file_poll(uint32_t now, bool connected)
{
    if (active && (!connected || now - activity >= IDLE_LIMIT_MS)) {
        abandon();
    }
}
