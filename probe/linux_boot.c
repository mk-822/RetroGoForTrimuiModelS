#include "linux_boot.h"
#include "ff.h"
#include "resume.h"
#include "model_s_audio.h"
#include "model_s_lcd.h"
#include "model_s_sd.h"
#include "rg_system.h"
#include "tusb.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern const unsigned char linux_stub[], linux_stub_end[];
typedef void (*Entry)(const void *, unsigned, const void *) __attribute__((noreturn));

// The raw Image would overwrite Retro-Go at 0x80008000. Stage both files
// in the heap and execute the final copy from unused space below the BSS.
static void *read_image(const char *name, unsigned limit, unsigned *length)
{
    FIL file;
    if (f_open(&file, name, FA_READ) != FR_OK) return NULL;
    unsigned bytes = f_size(&file);
    uint8_t *data = bytes && bytes <= limit ? malloc(bytes) : NULL;
    for (unsigned pos = 0; data && pos < bytes;) {
        UINT n = 0;
        if (f_read(&file, data + pos, bytes-pos > 65536 ? 65536 : bytes-pos, &n) != FR_OK || !n) {
            free(data);
            data = NULL;
            break;
        }
        pos += n;
        tud_task();
        lcd_poll();
    }
    f_close(&file);
    *length = bytes;
    return data;
}

void linux_boot(const char *path, unsigned system, unsigned row, char *message, size_t size)
{
    static FATFS volume;
    FIL file;
    UINT n;
    unsigned len = 0, dtlen = 0;
    void *image = NULL, *dt = NULL;
    snprintf(message, size, "Missing RGApps runtime");
    if (f_mount(&volume, "0:", 1) != FR_OK || f_stat("0:/RGApps/init", NULL) != FR_OK) goto done;
    image = read_image("0:/RGApps/Image", 0x700000, &len);
    dt = read_image("0:/RGApps/board.dtb", 0x20000, &dtlen);
    if (!image || !dt || len < 1024 || (len & 3) || dtlen < 40 || memcmp(dt, "\xd0\x0d\xfe\xed", 4)) goto done;
    unsigned checks[2];
    snprintf(message, size, "Linux image checksum error");
    if (f_open(&file, "0:/RGApps/boot.crc", FA_READ) != FR_OK) goto done;
    FRESULT rc = f_read(&file, checks, sizeof(checks), &n);
    f_close(&file);
    if (rc != FR_OK || n != sizeof(checks) || checks[0] != rg_crc32(0, image, len) ||
        checks[1] != rg_crc32(0, dt, dtlen)) goto done;

    snprintf(message, size, "Game selection write failed");
    if (f_open(&file, "0:/RGApps/launch.txt", FA_WRITE|FA_CREATE_ALWAYS) != FR_OK) goto done;
    unsigned bytes = strlen(path + 2);
    rc = f_write(&file, path + 2, bytes, &n);
    if (f_close(&file) != FR_OK || rc != FR_OK || n != bytes) goto done;
    if (!resume_mark_linux(path, system, row)) goto done;
    // A missing Linux init record then distinguishes a kernel handoff failure
    // from a crash after the game has started.
    if (f_open(&file, "0:/RGApps/handoff.log", FA_WRITE|FA_CREATE_ALWAYS) == FR_OK) {
        char note[128];
        snprintf(note, sizeof(note), "kernel pending, dt=%08lx %s\n", (unsigned long)dt,
                 !strncasecmp(path+2, "/Roms/easyrpg/", 14) ? "easy" : "psx");
        f_write(&file, note, strlen(note), &n);
        f_close(&file);
    }
    f_mount(NULL,"0:",0);
    speaker_stop();
    sd_shutdown();
    lcd_shutdown();
    tud_disconnect();
    tusb_time_delay_ms_api(100);
    void *stub = (void *)0x80780000;
    memcpy(stub, linux_stub, linux_stub_end - linux_stub);
    // ARM926 has separate data and instruction caches. Make the copied
    // trampoline visible before fetching its very first instruction.
    __asm__ volatile (
        "1: mrc p15, 0, apsr_nzcv, c7, c10, 3\n"
        "bne 1b\n"
        "mov r0, #0\n"
        "mcr p15, 0, r0, c7, c10, 4\n"
        "mcr p15, 0, r0, c7, c5, 0\n"
        ::: "r0", "cc", "memory");
    ((Entry)stub)(image, len, dt);
done:
    f_mount(NULL,"0:",0);
    free(image);
    free(dt);
}
