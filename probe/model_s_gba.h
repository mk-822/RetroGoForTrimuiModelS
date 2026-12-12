#ifndef MODEL_S_GBA_H
#define MODEL_S_GBA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool model_s_gba_start(const char *path, char *reply, size_t size);
void model_s_gba_poll(uint16_t buttons);
void model_s_gba_status(char *reply, size_t size);
void model_s_gba_stop(void);
bool model_s_gba_state(const char *file, bool save);
void model_s_gba_save_sram(void);

#endif
