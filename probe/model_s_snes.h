#ifndef MODEL_S_SNES_H
#define MODEL_S_SNES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool model_s_snes_start(const char *path, char *reply, size_t size);
void model_s_snes_poll(uint16_t buttons);
void model_s_snes_status(char *reply, size_t size);
void model_s_snes_perf(char *reply, size_t size);
void model_s_snes_stop(void);
bool model_s_snes_state(const char *file, bool save);
enum { SNES_SOUND_FAST_16K = 0, SNES_SOUND_ACC_16K = 1, SNES_SOUND_ACC_32K = 2, SNES_SOUND_COUNT = 3 };

void model_s_snes_save_sram(void);
unsigned model_s_snes_sound_mode(void);
void model_s_snes_set_sound_mode(unsigned mode);
bool model_s_snes_save_sound_pref(void);

#endif
