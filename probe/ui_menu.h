#ifndef MODEL_S_UI_MENU_H
#define MODEL_S_UI_MENU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool ui_menu_active(void);
void ui_menu_open(bool in_game);
void ui_menu_refresh(void);
void ui_menu_poll(void);
void ui_menu_press(uint16_t pressed);
void ui_menu_status(char *reply, size_t size);

#endif
