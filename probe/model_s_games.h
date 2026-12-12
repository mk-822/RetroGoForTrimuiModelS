#ifndef MODEL_S_GAMES_H
#define MODEL_S_GAMES_H

#include "rom_files.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool model_s_game_start(const char *path, char *reply, size_t size);
bool model_s_game_running(void);
enum RomSystem model_s_game_system(void);
void model_s_game_poll(uint16_t buttons);
void model_s_game_status(char *reply, size_t size);
void model_s_game_audio_status(char *reply, size_t size);
void model_s_game_stop(void);
bool model_s_game_state(const char *file, bool save);
void model_s_game_save_sram(void);

#endif
