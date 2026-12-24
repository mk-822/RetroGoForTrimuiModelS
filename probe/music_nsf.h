#ifndef MODEL_S_MUSIC_NSF_H
#define MODEL_S_MUSIC_NSF_H

#include "music_decoder.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool music_nsf_probe_header(const char *path, uint8_t *total_songs, uint8_t *start_song,
                            char *title_out, size_t title_sz,
                            char *artist_out, size_t artist_sz,
                            uint8_t *ext_chips);

bool music_nsf_open(const char *path, unsigned song_1based, unsigned output_rate,
                    unsigned dur_override_sec, unsigned fade_override_sec,
                    const char *title_override, struct MusicInfo *info);

unsigned music_nsf_read(int16_t *stereo_out, unsigned max_frames);
bool music_nsf_rewind(void);
void music_nsf_set_rate(unsigned output_rate);
void music_nsf_close(void);

#endif
