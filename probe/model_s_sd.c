#include "model_s_sd.h"
#include "model_s_gpio.h"
#ifdef SD_BOOT_BUILD
uint32_t tusb_time_millis_api(void);
void tusb_time_delay_ms_api(uint32_t ms);
#else
#include "tusb.h"
#endif
#include "ff.h"
#include "diskio.h"

// SD0 wiring follows XBoot's TRIMUI board description and the stock boot log.
enum {
    CCU = 0x01c20000, SD0 = 0x01c0f000, DETECT = PIN(GPIO_E, 3),
    GCTL = 0x00, CLK = 0x04, TIMEOUT = 0x08, WIDTH = 0x0c,
    BLOCK_SIZE = 0x10, BYTE_COUNT = 0x14, CMD = 0x18, ARG = 0x1c,
    RESP0 = 0x20, IRQ_MASK = 0x30, IRQ_RAW = 0x38, STATUS = 0x3c, FIFO = 0x200,
    FIFO_EMPTY = 1u << 2, CARD_BUSY = 1u << 9,
    RESPONSE = 1u << 6, LONG_RESPONSE = 1u << 7, RESPONSE_CRC = 1u << 8,
    DATA = 1u << 9, WRITE = 1u << 10, AUTO_STOP = 1u << 12,
    WAIT_PREVIOUS = 1u << 13, SEND_CLOCKS = 1u << 15,
    UPDATE_CLOCK = 1u << 21, START = 1u << 31,
    COMMAND_DONE = 1u << 2, DATA_DONE = 1u << 3, AUTO_STOP_DONE = 1u << 14,
    IRQ_ERRORS = 0xbfc2, CARD_CLOCK = 1u << 16, AHB_FIFO = 1u << 31,
    SD0_GATE = 1u << 8, SECTOR_SIZE = 512
};

#define SD_REG(offset) MMIO32(SD0 + (offset))

static bool controller_on;
static bool block_addressing;
static uint32_t sectors;
#if !FF_FS_READONLY
static uint32_t card_rca;
#endif
static uint32_t error_irq;
static const char *stage = "off";

static bool wait_clear(unsigned reg, uint32_t mask, uint32_t timeout_ms)
{
    uint32_t start = tusb_time_millis_api();
    while (SD_REG(reg) & mask) {
        if (tusb_time_millis_api() - start >= timeout_ms) {
            error_irq = SD_REG(IRQ_RAW);
            return false;
        }
    }
    return true;
}

static bool card_present(void)
{
    gpio_function(DETECT, PIN_INPUT);
    gpio_pull(DETECT, PULL_UP);
    return (gpio_levels(GPIO_E) & (1u << 3)) == 0;
}

static bool set_clock(unsigned divider)
{
    SD_REG(CLK) = divider;
    SD_REG(CMD) = START | UPDATE_CLOCK | WAIT_PREVIOUS;
    if (!wait_clear(CMD, START, 20)) {
        return false;
    }
    SD_REG(CLK) = CARD_CLOCK | divider;
    SD_REG(CMD) = START | UPDATE_CLOCK | WAIT_PREVIOUS;
    return wait_clear(CMD, START, 20);
}

static bool command(unsigned index, uint32_t arg, uint32_t flags)
{
    SD_REG(IRQ_RAW) = UINT32_MAX;
    SD_REG(ARG) = arg;
    SD_REG(CMD) = START | flags | index;
    uint32_t start = tusb_time_millis_api();
    uint32_t irq;
    do {
        irq = SD_REG(IRQ_RAW);
        if ((irq & IRQ_ERRORS) || tusb_time_millis_api() - start >= 60) {
            error_irq = irq;
            return false;
        }
    } while (!(irq & COMMAND_DONE));
    return true;
}

static bool initialize_card(void)
{
    stage = "detect";
    if (!card_present()) {
        return false;
    }
    for (unsigned pin = PIN(GPIO_F, 0); pin <= PIN(GPIO_F, 5); ++pin) {
        gpio_pull(pin, pin == PIN(GPIO_F, 2) ? PULL_NONE : PULL_UP);
        gpio_drive_strong(pin);
        gpio_function(pin, 2);
    }
    MMIO32(CCU + 0x60) |= SD0_GATE;
    MMIO32(CCU + 0x2c0) |= SD0_GATE;
    MMIO32(CCU + 0x88) = 1u << 31; // 24 MHz oscillator
    controller_on = true;
    SD_REG(GCTL) = 7;
    stage = "reset";
    if (!wait_clear(GCTL, 7, 20)) {
        return false;
    }
    SD_REG(GCTL) = AHB_FIFO;
    SD_REG(TIMEOUT) = UINT32_MAX;
    SD_REG(IRQ_MASK) = 0;
    SD_REG(WIDTH) = 0;
    stage = "clock";
    if (!set_clock(30)) { // 400 kHz during card identification
        return false;
    }

    stage = "cmd0";
    if (!command(0, 0, SEND_CLOCKS)) {
        return false;
    }
    const uint32_t r1 = RESPONSE | RESPONSE_CRC;
    stage = "cmd8";
    bool v2 = command(8, 0x1aa, r1);
    if ((v2 && (SD_REG(RESP0) & 0xfffu) != 0x1aau) ||
        (!v2 && !(error_irq & (1u << 8)))) {
        return false;
    }
    uint32_t start = tusb_time_millis_api();
    uint32_t ocr;
    stage = "acmd41";
    do {
        if (!command(55, 0, r1) ||
            !command(41, 0x00ff8000u | (v2 ? 1u << 30 : 0), RESPONSE)) {
            return false;
        }
        ocr = SD_REG(RESP0);
        if (tusb_time_millis_api() - start >= 1000) {
            return false;
        }
        if (!(ocr & (1u << 31))) {
            tusb_time_delay_ms_api(10);
        }
    } while (!(ocr & (1u << 31)));
    block_addressing = (ocr & (1u << 30)) != 0;

    stage = "cmd2";
    if (!command(2, 0, r1 | LONG_RESPONSE)) {
        return false;
    }
    stage = "cmd3";
    if (!command(3, 0, r1)) {
        return false;
    }
    uint32_t rca = SD_REG(RESP0) & 0xffff0000u;
    if (!rca) {
        return false;
    }
#if !FF_FS_READONLY
    card_rca = rca;
#endif
    stage = "cmd9";
    if (!command(9, rca, r1 | LONG_RESPONSE)) {
        return false;
    }
    uint32_t csd2 = SD_REG(RESP0 + 8);
    uint32_t csd1 = SD_REG(RESP0 + 4);
    uint64_t capacity;
    if (block_addressing) {
        capacity = ((((csd2 & 63u) << 16) | (csd1 >> 16)) + 1ull) * 1024;
    } else {
        uint32_t size = ((csd2 & 1023u) << 2) | (csd1 >> 30);
        unsigned multiplier = ((csd1 >> 15) & 7u) + 2u;
        unsigned read_exp = (csd2 >> 16) & 15u;
        capacity = ((size + 1ull) << (multiplier + read_exp)) / SECTOR_SIZE;
    }
    if (!capacity || capacity > UINT32_MAX) {
        return false;
    }
    stage = "cmd7";
    if (!command(7, rca, r1) || !wait_clear(STATUS, CARD_BUSY, 100)) {
        return false;
    }
    if (!block_addressing && !command(16, SECTOR_SIZE, r1)) {
        stage = "cmd16";
        return false;
    }
    stage = "data-clock";
    if (!set_clock(0)) { // 24 MHz (default SD speed, divider=0)
        return false;
    }
    // Keep 1-bit operation on cards that reject the optional bus-width change.
    if (command(55, rca, r1) && command(6, 2, r1) && !(SD_REG(RESP0) & (1u << 22))) {
        SD_REG(WIDTH) = 1;
    }
    sectors = (uint32_t)capacity;
    stage = "ready";
    error_irq = 0;
    return true;
}

static bool read_sectors(uint8_t *buffer, uint32_t sector, unsigned count)
{
    bool multiple = count > 1u;
    unsigned bytes = count * SECTOR_SIZE;
    stage = multiple ? "cmd18" : "cmd17";
    SD_REG(BLOCK_SIZE) = SECTOR_SIZE;
    SD_REG(BYTE_COUNT) = bytes;
    if (!command(multiple ? 18u : 17u, block_addressing ? sector : sector * SECTOR_SIZE,
                 RESPONSE | RESPONSE_CRC | DATA | WAIT_PREVIOUS | (multiple ? AUTO_STOP : 0u))) {
        return false;
    }
    stage = "data";
    uint32_t start = tusb_time_millis_api();
    uint32_t done_mask = multiple ? AUTO_STOP_DONE : DATA_DONE;
    unsigned position = 0;
    bool aligned = (((uintptr_t)buffer) & 3u) == 0u;
    do {
        while (position < bytes && !(SD_REG(STATUS) & FIFO_EMPTY)) {
            uint32_t word = SD_REG(FIFO);
            if (aligned) {
                *(uint32_t *)(void *)(buffer + position) = word;
                position += 4u;
            } else {
                buffer[position++] = (uint8_t)(word);
                buffer[position++] = (uint8_t)(word >> 8);
                buffer[position++] = (uint8_t)(word >> 16);
                buffer[position++] = (uint8_t)(word >> 24);
            }
        }
        uint32_t irq = SD_REG(IRQ_RAW);
        if ((irq & IRQ_ERRORS) || tusb_time_millis_api() - start >= 500u) {
            error_irq = irq;
            return false;
        }
        if (position == bytes && (irq & done_mask)) {
            stage = "ready";
            return true;
        }
    } while (true);
}

void sd_shutdown(void)
{
    if (controller_on) {
        SD_REG(IRQ_MASK) = 0;
        SD_REG(CLK) = 0;
        SD_REG(CMD) = START | UPDATE_CLOCK | WAIT_PREVIOUS;
        wait_clear(CMD, START, 20);
        MMIO32(CCU + 0x2c0) &= ~SD0_GATE;
        MMIO32(CCU + 0x60) &= ~SD0_GATE;
        MMIO32(CCU + 0x88) = 0;
        controller_on = false;
    }
    sectors = 0;
}

DSTATUS disk_status(BYTE drive)
{
    if (drive != 0 || !card_present()) {
        sectors = 0;
        return STA_NODISK | STA_NOINIT | STA_PROTECT;
    }
    return (sectors ? 0 : STA_NOINIT) | (FF_FS_READONLY ? STA_PROTECT : 0);
}

DSTATUS disk_initialize(BYTE drive)
{
    if (drive != 0 || !card_present()) {
        stage = "detect";
        return STA_NODISK | STA_NOINIT | STA_PROTECT;
    }
    if (!sectors) {
        sd_shutdown();
        error_irq = 0;
        if (!initialize_card()) {
            return STA_NOINIT | STA_PROTECT;
        }
    }
    return FF_FS_READONLY ? STA_PROTECT : 0;
}

DRESULT disk_read(BYTE drive, BYTE *buffer, LBA_t sector, UINT count)
{
    if (disk_status(drive) & STA_NOINIT) {
        return RES_NOTRDY;
    }
    if (!count || sector >= sectors || count > sectors - sector) {
        return RES_PARERR;
    }
    for (UINT done = 0; done < count;) {
        unsigned chunk = (unsigned)(count - done);
        if (chunk > 64u) {
            chunk = 64u;
        }
        if (!read_sectors(buffer + done * SECTOR_SIZE, sector + done, chunk)) {
            sectors = 0;
            return RES_ERROR;
        }
        done += chunk;
    }
    return RES_OK;
}

#if !FF_FS_READONLY
static bool write_sectors(const uint8_t *buffer, uint32_t sector, unsigned count)
{
    enum { FIFO_FULL = 1u << 3, CARD_ERRORS = 0xfdffe008u };
    unsigned bytes = count * SECTOR_SIZE;
    bool multiple = count > 1;
    stage = multiple ? "cmd25" : "cmd24";
    SD_REG(BLOCK_SIZE) = SECTOR_SIZE;
    SD_REG(BYTE_COUNT) = bytes;
    if (!command(multiple ? 25 : 24, block_addressing ? sector : sector * SECTOR_SIZE,
                 RESPONSE | RESPONSE_CRC | DATA | WRITE | WAIT_PREVIOUS | (multiple ? AUTO_STOP : 0)) ||
        (SD_REG(RESP0) & CARD_ERRORS)) {
        return false;
    }
    stage = "write-data";
    uint32_t start = tusb_time_millis_api();
    unsigned position = 0;
    do {
        uint32_t irq = SD_REG(IRQ_RAW);
        if ((irq & IRQ_ERRORS) || tusb_time_millis_api() - start >= 250) {
            error_irq = irq;
            return false;
        }
        if (position == bytes && (irq & (multiple ? AUTO_STOP_DONE : DATA_DONE))) {
            stage = "write-sync";
            if (!wait_clear(STATUS, CARD_BUSY, 250) ||
                !command(13, card_rca, RESPONSE | RESPONSE_CRC) ||
                (SD_REG(RESP0) & CARD_ERRORS)) {
                return false;
            }
            stage = "ready";
            return true;
        }
        if (position < bytes && !(SD_REG(STATUS) & FIFO_FULL)) {
            const uint8_t *p = buffer + position;
            SD_REG(FIFO) = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
            position += 4;
        }
    } while (true);
}

DRESULT disk_write(BYTE drive, const BYTE *buffer, LBA_t sector, UINT count)
{
    if (disk_status(drive) & STA_NOINIT) {
        return RES_NOTRDY;
    }
    if (!count || sector >= sectors || count > sectors - sector) {
        return RES_PARERR;
    }
    while (count) {
        UINT chunk = count > 8 ? 8 : count;
        if (!write_sectors(buffer, sector, chunk)) {
            sectors = 0;
            return RES_ERROR;
        }
        buffer += chunk * SECTOR_SIZE;
        sector += chunk;
        count -= chunk;
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE drive, BYTE command_code, void *buffer)
{
    if (disk_status(drive) & STA_NOINIT) {
        return RES_NOTRDY;
    }
    if (command_code == CTRL_SYNC) {
        return wait_clear(STATUS, CARD_BUSY, 250) ? RES_OK : RES_ERROR;
    }
    if (command_code == GET_SECTOR_COUNT) {
        *(LBA_t *)buffer = sectors;
        return RES_OK;
    }
    if (command_code == GET_BLOCK_SIZE) {
        *(DWORD *)buffer = 1;
        return RES_OK;
    }
    return RES_PARERR;
}

#if FF_MULTI_PARTITION
PARTITION VolToPart[FF_VOLUMES] = {
    {0, 1}
};
#endif
#endif

uint32_t sd_sector_count(void)
{
    return sectors;
}

const char *sd_last_stage(void)
{
    return stage;
}

uint32_t sd_last_irq(void)
{
    return error_irq;
}
