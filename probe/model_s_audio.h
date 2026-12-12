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

#endif
