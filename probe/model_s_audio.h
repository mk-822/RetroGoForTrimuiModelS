#ifndef MODEL_S_AUDIO_H
#define MODEL_S_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

bool speaker_start(void);
void speaker_poll(uint32_t now);
void speaker_stop(void);
const char *speaker_status(void);
uint32_t speaker_samples(void);

enum { SPEAKER_SAMPLE_RATE = 16000 };
bool speaker_pcm_start(void);
void speaker_pcm_pause(bool paused);
void speaker_set_volume(unsigned volume);
unsigned speaker_pcm_queued(void);
void speaker_pcm_submit(const int16_t *samples, unsigned count);
uint32_t speaker_pcm_underruns(void);

// High-rate stereo audio backend for the music player (internal speaker or USB DAC).
bool music_audio_start(unsigned sample_rate, bool use_usb);
void music_audio_stop(void);
bool music_audio_set_route(unsigned sample_rate, bool use_usb);
void music_audio_set_paused(bool paused);
void music_audio_set_volume_pct(unsigned usb_pct, unsigned spk_pct);
void music_audio_clear(void);
unsigned music_audio_free_frames(void);
unsigned music_audio_queued_frames(void);
void music_audio_submit_stereo(const int16_t *stereo, unsigned frames);
unsigned music_audio_usb_pull(int16_t *stereo_out, unsigned max_frames);
void music_audio_get_levels(uint8_t out_bars[18], uint8_t out_peaks[18]);

#endif
