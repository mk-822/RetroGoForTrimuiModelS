#ifndef MODEL_S_GB_H
#define MODEL_S_GB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool model_s_gb_start(const char *path, char *reply, size_t size);
void model_s_gb_poll(uint16_t buttons);
void model_s_gb_status(char *reply, size_t size);
void model_s_gb_stop(void);
bool model_s_gb_state(const char *file, bool save);
void model_s_gb_save_sram(void);

#endif
