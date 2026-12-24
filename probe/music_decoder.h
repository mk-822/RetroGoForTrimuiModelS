#ifndef MODEL_S_MUSIC_DECODER_H
#define MODEL_S_MUSIC_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum MusicFormat {
    MUSIC_FMT_NONE = 0,
    MUSIC_FMT_MP3,
    MUSIC_FMT_FLAC,
    MUSIC_FMT_SPC,
    MUSIC_FMT_NSF,
    MUSIC_FMT_PSF,
    MUSIC_FMT_M3U
};

struct MusicInfo {
    enum MusicFormat format;
    char title[96];
    char artist[96];
    char format_label[20];
    uint32_t sample_rate;
    uint32_t duration_sec;
    uint8_t channels;
};

enum MusicFormat music_format_for_name(const char *name);
bool music_decoder_open(const char *path, unsigned output_rate, struct MusicInfo *info);
bool music_decoder_open_subtrack(const char *path, unsigned subtrack,
                                 unsigned dur_override_sec, unsigned fade_override_sec,
                                 const char *title_override,
                                 unsigned output_rate, struct MusicInfo *info);
void music_decoder_close(void);
bool music_decoder_rewind(void);
void music_decoder_set_output_rate(unsigned output_rate);
unsigned music_decoder_read(int16_t *stereo_out, unsigned max_frames, bool *eof_out);
uint32_t music_decoder_elapsed_sec(void);

#endif
