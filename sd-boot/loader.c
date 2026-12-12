#include <stdint.h>

#include "ff.h"
#include "boot_info.h"
#include "model_s_gpio.h"
#include "model_s_sd.h"

enum {
    TIMER = 0x01c20c00,
    TIMER_CONTROL = TIMER + 0x10,
    TIMER_RELOAD = TIMER + 0x14,
    TIMER_CURRENT = TIMER + 0x18,
    PAYLOAD_LIMIT = 8 * 1024 * 1024,
    PAYLOAD_MAGIC = 0x4f475452, // RTGO
};

extern void sys_clock_init(void);
extern void sys_dram_init(void);

uint32_t tusb_time_millis_api(void)
{
    return (UINT32_MAX - MMIO32(TIMER_CURRENT)) / 24000u;
}

void tusb_time_delay_ms_api(uint32_t ms)
{
    uint32_t start = tusb_time_millis_api();
    while (tusb_time_millis_api() - start < ms) {
    }
}

static uint32_t crc32(const uint8_t *data, uint32_t size)
{
    static uint32_t table[256];
    static bool ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256u; ++i) {
            uint32_t c = i;
            for (unsigned j = 0; j < 8u; ++j) {
                c = (c & 1u) ? ((c >> 1) ^ 0xedb88320u) : (c >> 1);
            }
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = UINT32_MAX;
    while (size--) {
        crc = table[(crc ^ *data++) & 0xffu] ^ (crc >> 8);
    }
    return ~crc;
}

static bool load_image(const char *path, uint8_t *image)
{
    FIL file;
    struct { uint32_t magic, size, crc; } header;
    UINT count;
    if (f_open(&file, path, FA_READ) != FR_OK) {
        return false;
    }
    bool ok = f_read(&file, &header, sizeof(header), &count) == FR_OK &&
              count == sizeof(header) && header.magic == PAYLOAD_MAGIC &&
              header.size && header.size <= PAYLOAD_LIMIT && f_size(&file) == sizeof(header) + header.size &&
              f_read(&file, image, header.size, &count) == FR_OK && count == header.size &&
              crc32(image, header.size) == header.crc;
    f_close(&file);
    return ok;
}

void sd_boot(void)
{
    uint32_t ctrl;
    __asm__ volatile ("mrc p15, 0, %0, c1, c0, 0" : "=r"(ctrl));
    ctrl |= (1u << 12); // Enable ARM926 I-cache
    __asm__ volatile ("mcr p15, 0, %0, c1, c0, 0" :: "r"(ctrl));

    sys_clock_init();
    MMIO32(TIMER_CONTROL) = 0;
    MMIO32(TIMER_RELOAD) = UINT32_MAX;
    MMIO32(TIMER_CONTROL) = (1u << 2) | (1u << 1) | 1u;
    sys_dram_init();
    if ((MMIO32(0x5c) >> 24) != 'X') {
        return;
    }

    FATFS volume;
    uint8_t *const image = (void *)0x80000000;
    if (f_mount(&volume, "0:", 1) != FR_OK ||
        (!load_image("0:/RETROGO.BIN", image) && !load_image("0:/RETROGO.BAK", image))) {
        sd_shutdown();
        return;
    }
    sd_shutdown();
    SD_BOOT_INFO->loader_ms = tusb_time_millis_api();
    SD_BOOT_INFO->tag = SD_BOOT_TAG;
    MMIO32(TIMER_CONTROL) = 0;
    MMIO32(TIMER + 4) = 1;
    ((void (*)(void))(uintptr_t)image)();
}
