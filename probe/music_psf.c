#include "music_psf.h"
#include "driver.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Hooks added to staged sexypsf/PsxInterpreter.c and sexypsf/Misc.c by build-probe.sh.
extern int sexy_run_chunk(void);
extern void sexy_shutdown(void);

volatile int sexy_chunk_ready = 0;

enum {
    PSF_RING_FRAMES = 4096, // Power of two; holds ~92 ms of 44.1 kHz stereo
    PSF_DEFAULT_SEC = 180,
    PSF_DEFAULT_FADE_SEC = 5
};

static bool psf_active;
static bool psf_ended;
static char psf_saved_path[256];
static PSFINFO *psf_info;
static int16_t psf_ring[PSF_RING_FRAMES * 2];
static unsigned psf_rpos, psf_wpos;
static uint32_t psf_play_frames;
static uint32_t psf_fade_frames;
static uint32_t psf_total_frames;
static uint32_t psf_gen_frames;

// Called by sexypsf SPUendflush() when ~256+ stereo frames have been mixed.
void sexyd_update(unsigned char *pSound, long lBytes)
{
    if (!pSound || lBytes <= 0) return;
    unsigned frames = (unsigned)(lBytes / 4);
    const int16_t *src = (const int16_t *)pSound;
    for (unsigned i = 0; i < frames; ++i) {
        if ((psf_wpos - psf_rpos) >= (PSF_RING_FRAMES - 1u)) {
            break;
        }
        unsigned idx = (psf_wpos++ & (PSF_RING_FRAMES - 1u)) * 2u;
        psf_ring[idx] = src[i * 2u];
        psf_ring[idx + 1u] = src[i * 2u + 1u];
    }
    sexy_chunk_ready = 1;
}

bool music_psf_open(const char *path, struct MusicInfo *info)
{
    music_psf_close();
    if (!path) return false;

    snprintf(psf_saved_path, sizeof(psf_saved_path), "%s", path);
    psf_rpos = psf_wpos = 0;
    psf_ended = false;
    sexy_chunk_ready = 0;

    psf_info = sexy_load(psf_saved_path);
    if (!psf_info) {
        psf_saved_path[0] = '\0';
        return false;
    }

    psf_active = true;

    // Determine duration: sexypsf uses stop == ~0 when no length tag is present.
    uint32_t stop_ms = psf_info->stop;
    uint32_t fade_ms = psf_info->fade;
    bool has_tag_len = (stop_ms != ~0u && stop_ms > 0);
    if (!has_tag_len) {
        stop_ms = PSF_DEFAULT_SEC * 1000u;
        fade_ms = PSF_DEFAULT_FADE_SEC * 1000u;
    } else if (fade_ms == 0) {
        fade_ms = PSF_DEFAULT_FADE_SEC * 1000u;
    }

    psf_play_frames = (uint32_t)(((uint64_t)stop_ms * 44100u) / 1000u);
    psf_fade_frames = (uint32_t)(((uint64_t)fade_ms * 44100u) / 1000u);
    psf_total_frames = psf_play_frames + psf_fade_frames;
    psf_gen_frames = 0;

    if (info) {
        info->format = MUSIC_FMT_PSF;
        info->sample_rate = 44100u;
        info->channels = 2;
        info->duration_sec = (stop_ms + fade_ms) / 1000u;
        snprintf(info->format_label, sizeof(info->format_label), "PSF 44.1k");
        if (psf_info->title && psf_info->title[0]) {
            snprintf(info->title, sizeof(info->title), "%s", psf_info->title);
        }
        if (psf_info->artist && psf_info->artist[0]) {
            snprintf(info->artist, sizeof(info->artist), "%s", psf_info->artist);
        } else if (psf_info->game && psf_info->game[0]) {
            snprintf(info->artist, sizeof(info->artist), "%s", psf_info->game);
        }
    }
    return true;
}

unsigned music_psf_read(int16_t *stereo_out, unsigned max_frames)
{
    if (!psf_active || max_frames == 0 || psf_ended || psf_gen_frames >= psf_total_frames) {
        return 0;
    }

    unsigned written = 0;
    unsigned safety = 0;
    while (written < max_frames && psf_gen_frames < psf_total_frames) {
        if (psf_rpos == psf_wpos) {
            if (psf_ended || safety++ >= 8u) break;
            if (!sexy_run_chunk()) {
                psf_ended = true;
                if (psf_rpos == psf_wpos) break;
            }
            if (psf_rpos == psf_wpos) continue;
        }
        unsigned idx = (psf_rpos++ & (PSF_RING_FRAMES - 1u)) * 2u;
        int32_t l = psf_ring[idx];
        int32_t r = psf_ring[idx + 1u];

        // If sexypsf itself had no tag length, apply smooth fade-out near default limit.
        if (psf_info && psf_info->stop == ~0u && psf_gen_frames >= psf_play_frames && psf_fade_frames > 0) {
            uint32_t left = psf_total_frames - psf_gen_frames;
            int32_t gain = (int32_t)((left << 8) / psf_fade_frames);
            l = (l * gain) >> 8;
            r = (r * gain) >> 8;
        }

        stereo_out[written * 2u] = (int16_t)l;
        stereo_out[written * 2u + 1u] = (int16_t)r;
        ++written;
        ++psf_gen_frames;
    }

    return written;
}

bool music_psf_rewind(void)
{
    if (!psf_saved_path[0]) return false;
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s", psf_saved_path);
    return music_psf_open(tmp, NULL);
}

void music_psf_close(void)
{
    if (psf_active) {
        sexy_shutdown();
        psf_active = false;
    }
    if (psf_info) {
        sexy_freepsfinfo(psf_info);
        psf_info = NULL;
    }
    psf_rpos = psf_wpos = 0;
    psf_ended = false;
    psf_gen_frames = 0;
}
