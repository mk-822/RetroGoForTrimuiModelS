#include "model_s_buttons.h"
#include "model_s_gpio.h"

// The installed stock kernel reports these 13 GPIOs in its boot log.
static const uint8_t button_pins[BUTTON_COUNT] = {
    [BUTTON_UP] = PIN(GPIO_A, 0),    [BUTTON_DOWN] = PIN(GPIO_E, 2),
    [BUTTON_LEFT] = PIN(GPIO_E, 4),  [BUTTON_RIGHT] = PIN(GPIO_E, 8),
    [BUTTON_A] = PIN(GPIO_D, 19),    [BUTTON_B] = PIN(GPIO_D, 12),
    [BUTTON_X] = PIN(GPIO_D, 2),     [BUTTON_Y] = PIN(GPIO_D, 17),
    [BUTTON_START] = PIN(GPIO_D, 13), [BUTTON_SELECT] = PIN(GPIO_D, 14),
    [BUTTON_MENU] = PIN(GPIO_E, 11),  [BUTTON_L] = PIN(GPIO_D, 0),
    [BUTTON_R] = PIN(GPIO_D, 1)
};

enum { POLL_MS = 1, DEBOUNCE_LOCK_MS = 10 };
static uint32_t last_poll;
static uint32_t lock_until[BUTTON_COUNT];
static struct ModelSButtons state;

void buttons_init(void)
{
    MMIO32(0x01c20068) |= 1u << 5; // PIO APB gate
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        gpio_function(button_pins[i], PIN_INPUT);
        gpio_pull(button_pins[i], PULL_UP);
    }
}

bool buttons_boot_menu_held(void)
{
    unsigned pin = button_pins[BUTTON_MENU];
    return (gpio_levels(pin / 32) & (1u << (pin % 32))) == 0;
}

bool buttons_poll(uint32_t now)
{
    if (now - last_poll < POLL_MS) {
        return false;
    }
    last_poll = now;

    uint32_t levels[5];
    levels[GPIO_A] = gpio_levels(GPIO_A);
    levels[GPIO_D] = gpio_levels(GPIO_D);
    levels[GPIO_E] = gpio_levels(GPIO_E);

    uint16_t before = state.held;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        if ((int32_t)(now - lock_until[i]) < 0) {
            continue;
        }
        unsigned pin = button_pins[i];
        uint16_t bit = (uint16_t)(1u << i);
        bool raw = (levels[pin / 32] & (1u << (pin % 32))) == 0;
        if (raw != ((state.held & bit) != 0)) {
            state.held ^= bit;
            lock_until[i] = now + DEBOUNCE_LOCK_MS;
            if (raw) {
                state.pressed |= bit;
            } else {
                state.released |= bit;
            }
        }
    }
    return before != state.held;
}

struct ModelSButtons buttons_state(void)
{
    return state;
}
