#include "music_nsf.h"
#include "ff.h"

#include "neserr.h"
#include "handler.h"
#include "audiosys.h"
#include "songinfo.h"
#include "m_nsf.h"
#include "m_hes.h"
#include "m_kss.h"
#include "m_gbr.h"
#include "m_zxay.h"
#include "nsdout.h"
#include "nsdplay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Minimal stubs for nezplay components unused in NSF-only mode.
NSF_STATE nsf_state;
Uint NSD_out_mode = 0;

void NSDWrite(Uint device, Uint address, Uint value)
{
    (void)device; (void)address; (void)value;
}
Uint32 HESLoad(Uint8 *pData, Uint32 uSize) { (void)pData; (void)uSize; return NESERR_FORMAT; }
Uint32 KSSLoad(Uint8 *pData, Uint uSize)   { (void)pData; (void)uSize; return NESERR_FORMAT; }
Uint32 GBRLoad(Uint8 *pData, Uint32 uSize) { (void)pData; (void)uSize; return NESERR_FORMAT; }
Uint   ZXAYLoad(Uint8 *pData, Uint uSize)  { (void)pData; (void)uSize; return NESERR_FORMAT; }
Uint   NSDPlayerInstall(Uint8 *pData, Uint uSize) { (void)pData; (void)uSize; return NESERR_FORMAT; }
int    dasm6502(char *dst, Uint pc) { if (dst) dst[0] = '\0'; (void)pc; return 1; }

enum {
    NSF_DEFAULT_SEC = 180,
    NSF_DEFAULT_FADE_SEC = 5
};

static bool nsf_loaded;
static char nsf_loaded_path[256];
static uint8_t *nsf_file_buf;
static size_t nsf_file_size;
static uint8_t nsf_total_songs;
static uint8_t nsf_start_song;
static uint8_t nsf_ext_chips;
static char nsf_hdr_title[40];
static char nsf_hdr_artist[40];
static unsigned nsf_cur_song = 1;
static unsigned nsf_rate = 48000;
static uint32_t nsf_play_frames;
static uint32_t nsf_fade_frames;
static uint32_t nsf_total_frames;
static uint32_t nsf_gen_frames;

static void copy_nsf_str(const uint8_t *src, size_t max_len, char *dst, size_t dst_sz)
{
    if (!dst || dst_sz == 0) return;
    size_t n = 0;
    while (n < max_len && src[n] != 0) ++n;
    if (n >= dst_sz) n = dst_sz - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
    while (n > 0 && (unsigned char)dst[n - 1] <= ' ') dst[--n] = '\0';
}

static void format_nsf_label(uint8_t ext, char *out, size_t out_sz)
{
    if (ext & 0x02u)      snprintf(out, out_sz, "NSF VRC7");
    else if (ext & 0x01u) snprintf(out, out_sz, "NSF VRC6");
    else if (ext & 0x04u) snprintf(out, out_sz, "NSF FDS");
    else if (ext & 0x08u) snprintf(out, out_sz, "NSF MMC5");
    else if (ext & 0x10u) snprintf(out, out_sz, "NSF N163");
    else if (ext & 0x20u) snprintf(out, out_sz, "NSF S5B");
    else                  snprintf(out, out_sz, "NSF 2A03");
}

bool music_nsf_probe_header(const char *path, uint8_t *total_songs, uint8_t *start_song,
                            char *title_out, size_t title_sz,
                            char *artist_out, size_t artist_sz,
                            uint8_t *ext_chips)
{
    FIL f;
    uint8_t hdr[0x80];
    UINT rd = 0;
    if (!path || f_open(&f, path, FA_READ) != FR_OK) return false;
    bool ok = f_read(&f, hdr, sizeof(hdr), &rd) == FR_OK && rd == sizeof(hdr) &&
              memcmp(hdr, "NESM\x1a", 5) == 0;
    f_close(&f);
    if (!ok) return false;

    if (total_songs) *total_songs = hdr[0x06] ? hdr[0x06] : 1u;
    if (start_song)  *start_song  = hdr[0x07] ? hdr[0x07] : 1u;
    if (ext_chips)   *ext_chips   = hdr[0x7b];
    if (title_out)   copy_nsf_str(hdr + 0x0e, 32, title_out, title_sz);
    if (artist_out)  copy_nsf_str(hdr + 0x2e, 32, artist_out, artist_sz);
    return true;
}

bool music_nsf_open(const char *path, unsigned song_1based, unsigned output_rate,
                    unsigned dur_override_sec, unsigned fade_override_sec,
                    const char *title_override, struct MusicInfo *info)
{
    if (!path) return false;
    nsf_rate = output_rate ? output_rate : 48000u;

    // Reload file only when switching to a different NSF file.
    if (!nsf_loaded || strcmp(nsf_loaded_path, path) != 0) {
        music_nsf_close();
        FIL f;
        if (f_open(&f, path, FA_READ) != FR_OK) return false;
        FSIZE_t sz = f_size(&f);
        if (sz < 0x80u || sz > 2u * 1024u * 1024u) {
            f_close(&f);
            return false;
        }
        nsf_file_buf = (uint8_t *)malloc((size_t)sz);
        if (!nsf_file_buf) {
            f_close(&f);
            return false;
        }
        UINT rd = 0;
        bool rd_ok = f_read(&f, nsf_file_buf, (UINT)sz, &rd) == FR_OK && rd == (UINT)sz;
        f_close(&f);
        if (!rd_ok || memcmp(nsf_file_buf, "NESM\x1a", 5) != 0) {
            music_nsf_close();
            return false;
        }
        nsf_file_size = (size_t)sz;
        nsf_total_songs = nsf_file_buf[0x06] ? nsf_file_buf[0x06] : 1u;
        nsf_start_song = nsf_file_buf[0x07] ? nsf_file_buf[0x07] : 1u;
        nsf_ext_chips = nsf_file_buf[0x7b];
        copy_nsf_str(nsf_file_buf + 0x0e, 32, nsf_hdr_title, sizeof(nsf_hdr_title));
        copy_nsf_str(nsf_file_buf + 0x2e, 32, nsf_hdr_artist, sizeof(nsf_hdr_artist));

        NESAudioFrequencySet(nsf_rate);
        NESAudioChannelSet(2);
        NESAudioFilterSet(NES_AUDIO_FILTER_LOWPASS);
        if (NSFLoad(nsf_file_buf, (Uint)nsf_file_size) != NESERR_NOERROR) {
            music_nsf_close();
            return false;
        }
        snprintf(nsf_loaded_path, sizeof(nsf_loaded_path), "%s", path);
        nsf_loaded = true;
    } else {
        NESAudioFrequencySet(nsf_rate);
        NESAudioChannelSet(2);
    }

    if (song_1based == 0) song_1based = nsf_start_song;
    if (song_1based > nsf_total_songs) song_1based = 1u;
    nsf_cur_song = song_1based;

    SONGINFO_SetSongNo(nsf_cur_song);
    NESReset();

    unsigned play_sec = dur_override_sec ? dur_override_sec : NSF_DEFAULT_SEC;
    unsigned fade_sec = fade_override_sec ? fade_override_sec : NSF_DEFAULT_FADE_SEC;
    nsf_play_frames = play_sec * nsf_rate;
    nsf_fade_frames = fade_sec * nsf_rate;
    nsf_total_frames = nsf_play_frames + nsf_fade_frames;
    nsf_gen_frames = 0;

    if (info) {
        info->format = MUSIC_FMT_NSF;
        info->sample_rate = nsf_rate;
        info->channels = 2;
        info->duration_sec = play_sec + fade_sec;
        format_nsf_label(nsf_ext_chips, info->format_label, sizeof(info->format_label));
        if (title_override && title_override[0]) {
            snprintf(info->title, sizeof(info->title), "%s", title_override);
        } else if (nsf_hdr_title[0]) {
            snprintf(info->title, sizeof(info->title), "%s #%02u", nsf_hdr_title, nsf_cur_song);
        } else {
            snprintf(info->title, sizeof(info->title), "Track #%02u", nsf_cur_song);
        }
        if (nsf_hdr_artist[0]) {
            snprintf(info->artist, sizeof(info->artist), "%s", nsf_hdr_artist);
        } else if (nsf_hdr_title[0]) {
            snprintf(info->artist, sizeof(info->artist), "%s", nsf_hdr_title);
        } else {
            snprintf(info->artist, sizeof(info->artist), "NES NSF");
        }
    }
    return true;
}

unsigned music_nsf_read(int16_t *stereo_out, unsigned max_frames)
{
    if (!nsf_loaded || max_frames == 0 || nsf_gen_frames >= nsf_total_frames) {
        return 0;
    }
    unsigned want = max_frames;
    uint32_t rem = nsf_total_frames - nsf_gen_frames;
    if (want > rem) want = (unsigned)rem;

    NESAudioRender(stereo_out, want);

    // Apply modest gain (+50% with saturation) and fade-out near end.
    for (unsigned i = 0; i < want; ++i) {
        int32_t l = ((int32_t)stereo_out[i * 2u] * 3) >> 1;
        int32_t r = ((int32_t)stereo_out[i * 2u + 1u] * 3) >> 1;
        if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767; else if (r < -32768) r = -32768;

        uint32_t pos = nsf_gen_frames + i;
        if (pos >= nsf_play_frames && nsf_fade_frames > 0) {
            uint32_t left = nsf_total_frames - pos;
            int32_t gain = (int32_t)((left << 8) / nsf_fade_frames);
            l = (l * gain) >> 8;
            r = (r * gain) >> 8;
        }
        stereo_out[i * 2u] = (int16_t)l;
        stereo_out[i * 2u + 1u] = (int16_t)r;
    }

    nsf_gen_frames += want;
    return want;
}

bool music_nsf_rewind(void)
{
    if (!nsf_loaded) return false;
    SONGINFO_SetSongNo(nsf_cur_song);
    NESReset();
    nsf_gen_frames = 0;
    return true;
}

void music_nsf_set_rate(unsigned output_rate)
{
    if (!output_rate || output_rate == nsf_rate) return;
    uint32_t elapsed_sec = nsf_rate ? (nsf_gen_frames / nsf_rate) : 0;
    uint32_t play_sec = nsf_rate ? (nsf_play_frames / nsf_rate) : NSF_DEFAULT_SEC;
    uint32_t fade_sec = nsf_rate ? (nsf_fade_frames / nsf_rate) : NSF_DEFAULT_FADE_SEC;
    nsf_rate = output_rate;
    nsf_play_frames = play_sec * nsf_rate;
    nsf_fade_frames = fade_sec * nsf_rate;
    nsf_total_frames = nsf_play_frames + nsf_fade_frames;
    nsf_gen_frames = elapsed_sec * nsf_rate;
    if (nsf_loaded) {
        NESAudioFrequencySet(nsf_rate);
    }
}

void music_nsf_close(void)
{
    if (nsf_loaded) {
        NESTerminate();
        nsf_loaded = false;
    }
    if (nsf_file_buf) {
        free(nsf_file_buf);
        nsf_file_buf = NULL;
        nsf_file_size = 0;
    }
    nsf_loaded_path[0] = '\0';
    nsf_gen_frames = 0;
}
