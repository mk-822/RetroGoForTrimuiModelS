#include "battery.h"
#include "display_test.h"

#define REG(a) (*(volatile uint32_t *)(a))
static unsigned samples[10], total, count;
static uint32_t last;

void battery_init(void)
{
    // F1C200S LRADC, same continuous conversion as the Model S Linux driver.
    REG(0x01c20068) |= 1u << 3;
    REG(0x01c202d0) |= 1u << 3;
    REG(0x01c23404) = 0;
    REG(0x01c23400) = 0x4d;
}

void battery_poll(uint32_t now)
{
    if (now - last < 100) return;
    last = now;
    unsigned raw = REG(0x01c2340c) & 63;
    if (!raw || raw == 63) return;
    total -= samples[count % 10];
    samples[count++ % 10] = raw;
    total += raw;
}

unsigned battery_adc(void)
{
    return count ? total / (count < 10 ? count : 10) : 0;
}

unsigned battery_bars(void)
{
    // Model S MinUI thresholds. ADC voltage is only an estimate of charge.
    unsigned v = battery_adc();
    return v < 41 ? 0 : v < 43 ? 1 : v < 44 ? 2 : v < 46 ? 3 : 4;
}

void battery_draw(uint32_t *pixels, unsigned x, unsigned y)
{
    unsigned bars = battery_bars();
    screen_rect(pixels, x, y, 28, 14, 0x111820);
    screen_rect(pixels, x+2, y+2, 22, 10, 0xffffff);
    screen_rect(pixels, x+24, y+5, 2, 4, 0xffffff);
    screen_rect(pixels, x+3, y+3, 20, 8, 0x111820);
    for (unsigned i = 0; i < bars; ++i)
        screen_rect(pixels, x+4+i*5, y+4, 3, 6, bars == 1 ? 0xff9933 : 0x6be298);
    if (!bars) screen_rect(pixels, x+5, y+6, 16, 2, count ? 0xff4040 : 0x909090);
}
