#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool model_s_pce_start(const char *path, char *reply, size_t size);
void model_s_pce_stop(void);
void model_s_pce_poll(uint16_t buttons);
void model_s_pce_status(char *reply, size_t size);
bool model_s_pce_state(const char *file, bool save);
