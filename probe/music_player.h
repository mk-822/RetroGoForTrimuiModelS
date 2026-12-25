#ifndef MODEL_S_MUSIC_PLAYER_H
#define MODEL_S_MUSIC_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

bool music_player_start(const char *file_path, unsigned system_tab);
void music_player_stop(void);
bool music_player_active(void);
bool music_player_screen_off(void);
void music_player_set_screen_off(bool off);
void music_player_press(uint16_t newly_held);
void music_player_poll(void);

#endif
