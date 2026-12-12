#ifndef MODEL_S_BUTTONS_H
#define MODEL_S_BUTTONS_H

#include <stdbool.h>
#include <stdint.h>

enum ModelSButton {
    BUTTON_UP, BUTTON_DOWN, BUTTON_LEFT, BUTTON_RIGHT,
    BUTTON_A, BUTTON_B, BUTTON_X, BUTTON_Y,
    BUTTON_START, BUTTON_SELECT, BUTTON_MENU, BUTTON_L, BUTTON_R,
    BUTTON_COUNT
};

struct ModelSButtons {
    uint16_t held;
    uint16_t pressed;
    uint16_t released;
};

void buttons_init(void);
bool buttons_boot_menu_held(void);
bool buttons_poll(uint32_t now);
struct ModelSButtons buttons_state(void);

#endif
