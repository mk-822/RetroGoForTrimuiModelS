#ifndef MODEL_S_GPIO_H
#define MODEL_S_GPIO_H

#include <stdbool.h>
#include <stdint.h>

enum { GPIO_A = 0, GPIO_D = 3, GPIO_E = 4, GPIO_F = 5 };
enum { PIN_INPUT = 0, PIN_OUTPUT = 1, PIN_LCD = 2, PIN_PWM = 3 };
enum { PULL_NONE = 0, PULL_UP = 1 };

#define PIN(bank, number) ((bank) * 32 + (number))
#define MMIO32(address) (*(volatile uint32_t *)(uintptr_t)(address))

static inline void update_register(uintptr_t address, uint32_t mask, uint32_t bits)
{
    MMIO32(address) = (MMIO32(address) & ~mask) | bits;
}

static inline uintptr_t gpio_bank(unsigned pin)
{
    return 0x01c20800u + (pin / 32) * 0x24;
}

static inline void gpio_function(unsigned pin, unsigned function)
{
    unsigned shift = (pin % 8) * 4;
    update_register(gpio_bank(pin) + ((pin % 32) / 8) * 4, 0xfu << shift, function << shift);
}

static inline void gpio_pull(unsigned pin, unsigned pull)
{
    unsigned shift = (pin % 16) * 2;
    update_register(gpio_bank(pin) + 0x1c + ((pin % 32) / 16) * 4, 3u << shift, pull << shift);
}

static inline void gpio_drive_strong(unsigned pin)
{
    unsigned shift = (pin % 16) * 2;
    update_register(gpio_bank(pin) + 0x14 + ((pin % 32) / 16) * 4, 3u << shift, 3u << shift);
}

static inline void gpio_write(unsigned pin, bool high)
{
    uint32_t bit = 1u << (pin % 32);
    update_register(gpio_bank(pin) + 0x10, bit, high ? bit : 0);
}

static inline uint32_t gpio_levels(unsigned bank)
{
    return MMIO32(gpio_bank(PIN(bank, 0)) + 0x10);
}

#endif
