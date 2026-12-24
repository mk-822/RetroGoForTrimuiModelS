#ifndef MODEL_S_RESUME_H
#define MODEL_S_RESUME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool resume_boot(bool restore);
bool resume_autoboot_enabled(void);
bool resume_to_menu(void);
bool resume_mark_linux(const char *path, unsigned system, unsigned row);
bool resume_linux_selection(char *path, unsigned *system, unsigned *row);
void resume_game_started(const char *path);
void resume_poll(uint16_t buttons);
void resume_finish(void);
void resume_drain(void);
bool resume_save_now(void);
bool resume_save_start(void);
bool resume_writing(void);
bool resume_save_ok(void);
bool resume_load_current(void);
bool resume_reload_current(void);
bool resume_restart_current(void);
bool resume_last_path(char *out, size_t size);
void resume_status(char *reply, size_t size);

#endif
