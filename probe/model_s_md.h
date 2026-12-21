#ifndef MODEL_S_MD_H
#define MODEL_S_MD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool model_s_md_start(const char *path, char *reply, size_t size);
void model_s_md_poll(uint16_t buttons);
void model_s_md_status(char *reply, size_t size);
void model_s_md_perf(char *reply, size_t size);
void model_s_md_pause(void);
void model_s_md_last(char *reply, size_t size);
void model_s_md_stop(void);
bool model_s_md_state(const char *file, bool save);
void model_s_md_save_sram(void);

#endif
