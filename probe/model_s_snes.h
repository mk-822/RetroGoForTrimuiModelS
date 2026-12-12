#ifndef MODEL_S_SNES_H
#define MODEL_S_SNES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool model_s_snes_start(const char *path, char *reply, size_t size);
void model_s_snes_poll(uint16_t buttons);
void model_s_snes_status(char *reply, size_t size);
void model_s_snes_stop(void);
bool model_s_snes_state(const char *file, bool save);
void model_s_snes_save_sram(void);
bool model_s_snes_fast_sound(void);
void model_s_snes_set_fast_sound(bool fast);
bool model_s_snes_save_sound_pref(void);

#endif
