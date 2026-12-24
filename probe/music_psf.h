#ifndef MODEL_S_MUSIC_PSF_H
#define MODEL_S_MUSIC_PSF_H

#include "music_decoder.h"
#include <stdbool.h>
#include <stdint.h>

bool music_psf_open(const char *path, struct MusicInfo *info);
unsigned music_psf_read(int16_t *stereo_out, unsigned max_frames);
bool music_psf_rewind(void);
void music_psf_close(void);

#endif
