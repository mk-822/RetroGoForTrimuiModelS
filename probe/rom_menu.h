#ifndef MODEL_S_ROM_MENU_H
#define MODEL_S_ROM_MENU_H

#include <stddef.h>
#include <stdint.h>

void rom_menu_open(void);
void rom_menu_return(void);
void rom_menu_list(const char *request, char *reply, size_t size);
void rom_menu_draw(void);
void rom_menu_press(uint16_t pressed);
void rom_menu_status(char *reply, size_t size);

#endif
