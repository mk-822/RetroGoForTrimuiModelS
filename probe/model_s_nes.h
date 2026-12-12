#ifndef MODEL_S_NES_H
#define MODEL_S_NES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool model_s_nes_start(const char *path, char *reply, size_t size);
bool model_s_nes_running(void);
void model_s_nes_poll(uint16_t buttons);
void model_s_nes_status(char *reply, size_t size);
void model_s_nes_audio_status(char *reply, size_t size);
void model_s_nes_stop(void);
bool model_s_nes_state(const char *file, bool save);
void model_s_nes_save_sram(void);

#endif
