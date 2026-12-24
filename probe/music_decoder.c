#include "music_decoder.h"
#include "music_nsf.h"
#include "music_psf.h"
#include "ff.h"

#include "minimp3.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_CRC
#include "dr_flac.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// Blargg SPC player hooks added in snes_apu_blargg.c by build-probe.sh.
extern bool S9xAPULoadSPC(const uint8_t *spc, size_t size);
extern void S9xAPUGenerateSPC(int16_t *stereo_out, unsigned frame_count);
extern void S9xAPUUnloadSPC(void);

enum {
    MP3_READ_BUF = 16384,
    RESAMP_IN_CAP = 2048,
    SPC_DEFAULT_SEC = 180,
    SPC_FADE_SEC = 5
};

static FIL stream_file;
static bool file_open;

static enum MusicFormat cur_format;
static struct MusicInfo cur_info;
static unsigned target_rate = 48000u;
static uint64_t output_frames_played;

// MP3 decoder state
static mp3dec_t mp3_dec;
static uint8_t *mp3_buf;
static size_t mp3_buf_pos, mp3_buf_len;
static uint32_t mp3_data_start, mp3_file_size;
static bool mp3_eof_file;
static int16_t mp3_pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
static unsigned mp3_pcm_pos, mp3_pcm_frames;
static unsigned mp3_pcm_ch;

// FLAC decoder state
static drflac *flac_dec;
static uint32_t flac_file_size;

// SPC decoder state
static uint8_t *spc_file_data;
static size_t spc_file_size;
static uint32_t spc_play_frames;
static uint32_t spc_fade_frames;
static uint32_t spc_total_frames;
static uint32_t spc_gen_frames;

// Linear resampler state (input stereo -> target_rate stereo)
static int16_t resamp_in[RESAMP_IN_CAP * 2];
static unsigned resamp_in_pos, resamp_in_len;
static int16_t resamp_prev_l, resamp_prev_r;
static uint32_t resamp_phase; // 16.16 fixed-point
static uint32_t resamp_step;
static bool resamp_eof_in;

// Synth silence detector (catches SPC/NSF/PSF tracks that end in silence or flat DC).
static int16_t sil_min_l, sil_max_l, sil_min_r, sil_max_r;
static unsigned sil_win_count;
static unsigned sil_win_target;
static unsigned sil_consec_windows;
static bool sil_had_sound;
static bool sil_triggered;
static bool sil_enabled;

static void silence_reset(unsigned sample_rate, bool enabled)
{
    sil_min_l = sil_min_r = 32767;
    sil_max_l = sil_max_r = -32768;
    sil_win_count = 0;
    sil_win_target = sample_rate >= 1000u ? (sample_rate / 10u) : 3200u; // 100 ms window
    sil_consec_windows = 0;
    sil_had_sound = false;
    sil_triggered = false;
    sil_enabled = enabled;
}

static void silence_feed(const int16_t *stereo, unsigned frames)
{
    if (!sil_enabled || sil_triggered) return;
    for (unsigned i = 0; i < frames; ++i) {
        int16_t l = stereo[i * 2u];
        int16_t r = stereo[i * 2u + 1u];
        if (l < sil_min_l) sil_min_l = l;
        if (l > sil_max_l) sil_max_l = l;
        if (r < sil_min_r) sil_min_r = r;
        if (r > sil_max_r) sil_max_r = r;
        if (++sil_win_count >= sil_win_target) {
            int32_t span_l = (int32_t)sil_max_l - (int32_t)sil_min_l;
            int32_t span_r = (int32_t)sil_max_r - (int32_t)sil_min_r;
            if (span_l <= 48 && span_r <= 48) {
                ++sil_consec_windows;
                if ((sil_had_sound && sil_consec_windows >= 35u) ||
                    (!sil_had_sound && sil_consec_windows >= 60u)) {
                    sil_triggered = true;
                    break;
                }
            } else {
                sil_had_sound = true;
                sil_consec_windows = 0;
            }
            sil_min_l = sil_min_r = 32767;
            sil_max_l = sil_max_r = -32768;
            sil_win_count = 0;
        }
    }
}

enum MusicFormat music_format_for_name(const char *name)
{
    if (!name) return MUSIC_FMT_NONE;
    const char *ext = strrchr(name, '.');
    if (!ext) return MUSIC_FMT_NONE;
    if (strcasecmp(ext, ".mp3") == 0) return MUSIC_FMT_MP3;
    if (strcasecmp(ext, ".flac") == 0) return MUSIC_FMT_FLAC;
    if (strcasecmp(ext, ".spc") == 0) return MUSIC_FMT_SPC;
    if (strcasecmp(ext, ".nsf") == 0) return MUSIC_FMT_NSF;
    if (strcasecmp(ext, ".psf") == 0 || strcasecmp(ext, ".minipsf") == 0) return MUSIC_FMT_PSF;
    if (strcasecmp(ext, ".m3u") == 0) return MUSIC_FMT_M3U;
    return MUSIC_FMT_NONE;
}

static void trim_right(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && ((unsigned char)s[len - 1] <= ' ')) {
        s[--len] = '\0';
    }
}

static void fallback_title_from_path(const char *path, char *out, size_t out_size)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *dot = strrchr(base, '.');
    size_t len = (dot && dot > base) ? (size_t)(dot - base) : strlen(base);
    if (len >= out_size) len = out_size - 1;
    memcpy(out, base, len);
    out[len] = '\0';
}

static void append_utf8(char *dst, size_t dst_size, size_t *pos, uint32_t cp)
{
    if (cp == 0) return;
    if (cp < 0x80u) {
        if (*pos + 1 < dst_size) dst[(*pos)++] = (char)cp;
    } else if (cp < 0x800u) {
        if (*pos + 2 < dst_size) {
            dst[(*pos)++] = (char)(0xC0u | (cp >> 6));
            dst[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp < 0x10000u) {
        if (*pos + 3 < dst_size) {
            dst[(*pos)++] = (char)(0xE0u | (cp >> 12));
            dst[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

static void decode_id3_text(const uint8_t *data, size_t len, char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!data || len < 2) return;

    uint8_t enc = data[0];
    const uint8_t *p = data + 1;
    size_t n = len - 1;
    size_t pos = 0;

    if (enc == 0) {
        // ISO-8859-1 / ASCII
        for (size_t i = 0; i < n && p[i]; ++i) {
            append_utf8(out, out_size, &pos, p[i]);
        }
    } else if (enc == 3) {
        // UTF-8
        while (n > 0 && p[n - 1] == 0) --n;
        if (n >= out_size) n = out_size - 1;
        memcpy(out, p, n);
        pos = n;
    } else if (enc == 1 || enc == 2) {
        // UTF-16 (with or without BOM)
        bool le = (enc == 1);
        if (enc == 1 && n >= 2) {
            if (p[0] == 0xFF && p[1] == 0xFE) { le = true; p += 2; n -= 2; }
            else if (p[0] == 0xFE && p[1] == 0xFF) { le = false; p += 2; n -= 2; }
        }
        for (size_t i = 0; i + 1 < n; i += 2) {
            uint16_t u = le ? (uint16_t)(p[i] | (p[i + 1] << 8))
                            : (uint16_t)((p[i] << 8) | p[i + 1]);
            if (u == 0) break;
            if (u >= 0xD800u && u <= 0xDFFFu) continue;
            append_utf8(out, out_size, &pos, u);
        }
    }
    out[pos] = '\0';
    trim_right(out);
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t read_syncsafe32(const uint8_t *p)
{
    return ((uint32_t)(p[0] & 0x7fu) << 21) | ((uint32_t)(p[1] & 0x7fu) << 14) |
           ((uint32_t)(p[2] & 0x7fu) << 7) | (uint32_t)(p[3] & 0x7fu);
}

static void parse_mp3_tags_and_start(FIL *f, struct MusicInfo *info, uint32_t *data_start)
{
    *data_start = 0;
    uint8_t hdr[10];
    UINT rd = 0;
    if (f_lseek(f, 0) == FR_OK && f_read(f, hdr, 10, &rd) == FR_OK && rd == 10 &&
        memcmp(hdr, "ID3", 3) == 0 && hdr[3] >= 2 && hdr[3] <= 4) {
        uint8_t ver = hdr[3];
        uint32_t tag_size = read_syncsafe32(hdr + 6);
        *data_start = 10u + tag_size;
        if (hdr[5] & 0x10u) *data_start += 10u; // Footer present

        // Parse ID3v2 frames up to 64 KiB
        uint32_t parse_end = tag_size < 65536u ? (10u + tag_size) : (10u + 65536u);
        uint32_t pos = 10u;
        if (ver >= 3 && (hdr[5] & 0x40u)) {
            uint8_t ext[4];
            if (f_read(f, ext, 4, &rd) == FR_OK && rd == 4) {
                uint32_t ext_sz = (ver == 4) ? read_syncsafe32(ext) : read_be32(ext);
                pos += (ver == 4) ? ext_sz : (ext_sz + 4u);
            }
        }

        uint8_t fbuf[256];
        while (pos + (ver == 2 ? 6u : 10u) < parse_end) {
            if (f_lseek(f, pos) != FR_OK) break;
            uint8_t fhdr[10];
            unsigned hlen = (ver == 2) ? 6u : 10u;
            if (f_read(f, fhdr, hlen, &rd) != FR_OK || rd != hlen) break;
            if (fhdr[0] == 0) break;

            uint32_t fsz;
            bool is_title = false, is_artist = false;
            if (ver == 2) {
                fsz = ((uint32_t)fhdr[3] << 16) | ((uint32_t)fhdr[4] << 8) | fhdr[5];
                is_title = memcmp(fhdr, "TT2", 3) == 0;
                is_artist = memcmp(fhdr, "TP1", 3) == 0;
            } else {
                fsz = (ver == 4) ? read_syncsafe32(fhdr + 4) : read_be32(fhdr + 4);
                is_title = memcmp(fhdr, "TIT2", 4) == 0;
                is_artist = memcmp(fhdr, "TPE1", 4) == 0;
            }
            pos += hlen;
            if (fsz == 0 || pos + fsz > parse_end) break;

            if ((is_title && !info->title[0]) || (is_artist && !info->artist[0])) {
                uint32_t to_read = fsz < sizeof(fbuf) ? fsz : (uint32_t)sizeof(fbuf);
                if (f_read(f, fbuf, to_read, &rd) == FR_OK && rd == to_read) {
                    if (is_title) decode_id3_text(fbuf, rd, info->title, sizeof(info->title));
                    if (is_artist) decode_id3_text(fbuf, rd, info->artist, sizeof(info->artist));
                }
            }
            pos += fsz;
            if (info->title[0] && info->artist[0]) break;
        }
    }

    // Fallback to ID3v1 at end of file if title or artist is still empty.
    uint32_t fsize = (uint32_t)f_size(f);
    if ((!info->title[0] || !info->artist[0]) && fsize >= 128u) {
        uint8_t v1[128];
        if (f_lseek(f, fsize - 128u) == FR_OK && f_read(f, v1, 128, &rd) == FR_OK && rd == 128 &&
            memcmp(v1, "TAG", 3) == 0) {
            if (!info->title[0]) {
                char tmp[31];
                memcpy(tmp, v1 + 3, 30);
                tmp[30] = '\0';
                trim_right(tmp);
                snprintf(info->title, sizeof(info->title), "%s", tmp);
            }
            if (!info->artist[0]) {
                char tmp[31];
                memcpy(tmp, v1 + 33, 30);
                tmp[30] = '\0';
                trim_right(tmp);
                snprintf(info->artist, sizeof(info->artist), "%s", tmp);
            }
        }
    }
}

static uint32_t parse_mp3_xing_frames(const uint8_t *frame, size_t len)
{
    if (len < 48) return 0;
    for (size_t off = 13; off + 12 <= len && off <= 40; ++off) {
        if (memcmp(frame + off, "Xing", 4) == 0 || memcmp(frame + off, "Info", 4) == 0) {
            uint32_t flags = read_be32(frame + off + 4);
            if (flags & 1u) {
                return read_be32(frame + off + 8);
            }
            return 0;
        }
        if (memcmp(frame + off, "VBRI", 4) == 0 && off + 18 <= len) {
            return read_be32(frame + off + 14);
        }
    }
    return 0;
}

static void mp3_refill_buf(void)
{
    if (mp3_eof_file || !mp3_buf) return;
    if (mp3_buf_pos > 0) {
        size_t rem = mp3_buf_len - mp3_buf_pos;
        if (rem > 0) memmove(mp3_buf, mp3_buf + mp3_buf_pos, rem);
        mp3_buf_len = rem;
        mp3_buf_pos = 0;
    }
    size_t space = MP3_READ_BUF - mp3_buf_len;
    if (space < 4096) return;
    UINT rd = 0;
    if (f_read(&stream_file, mp3_buf + mp3_buf_len, (UINT)space, &rd) != FR_OK || rd == 0) {
        mp3_eof_file = true;
    } else {
        mp3_buf_len += rd;
    }
}

static bool open_mp3(void)
{
    mp3_file_size = (uint32_t)f_size(&stream_file);
    parse_mp3_tags_and_start(&stream_file, &cur_info, &mp3_data_start);
    if (mp3_data_start >= mp3_file_size) mp3_data_start = 0;

    mp3_buf = (uint8_t *)malloc(MP3_READ_BUF);
    if (!mp3_buf) return false;
    mp3_buf_pos = mp3_buf_len = 0;
    mp3_eof_file = false;
    mp3_pcm_pos = mp3_pcm_frames = 0;
    mp3dec_init(&mp3_dec);

    if (f_lseek(&stream_file, mp3_data_start) != FR_OK) return false;
    mp3_refill_buf();

    // Probe first valid MP3 frame to get sample rate, channels, bitrate, and Xing duration.
    mp3dec_frame_info_t finfo;
    memset(&finfo, 0, sizeof(finfo));
    unsigned guard = 0;
    while (guard++ < 32) {
        mp3_refill_buf();
        if (mp3_buf_pos >= mp3_buf_len) break;
        int samples = mp3dec_decode_frame(&mp3_dec, mp3_buf + mp3_buf_pos,
                                          (int)(mp3_buf_len - mp3_buf_pos), mp3_pcm, &finfo);
        if (finfo.frame_bytes <= 0) {
            if (mp3_eof_file) break;
            mp3_buf_pos = mp3_buf_len;
            continue;
        }
        uint32_t xing_frames = parse_mp3_xing_frames(mp3_buf + mp3_buf_pos + finfo.frame_offset,
                                                     (size_t)(finfo.frame_bytes - finfo.frame_offset));
        mp3_buf_pos += (size_t)finfo.frame_bytes;
        if (finfo.hz > 0 && finfo.channels > 0) {
            cur_info.sample_rate = (uint32_t)finfo.hz;
            cur_info.channels = (uint8_t)finfo.channels;
            if (xing_frames > 0) {
                uint32_t spf = samples > 0 ? (uint32_t)samples : 1152u;
                cur_info.duration_sec = (uint32_t)(((uint64_t)xing_frames * spf) / cur_info.sample_rate);
            } else if (finfo.bitrate_kbps > 0 && mp3_file_size > mp3_data_start) {
                uint32_t audio_bytes = mp3_file_size - mp3_data_start;
                cur_info.duration_sec = (uint32_t)(((uint64_t)audio_bytes * 8u) / ((uint64_t)finfo.bitrate_kbps * 1000u));
            }
            if (samples > 0) {
                mp3_pcm_frames = (unsigned)samples;
                mp3_pcm_pos = 0;
                mp3_pcm_ch = (unsigned)finfo.channels;
            }
            snprintf(cur_info.format_label, sizeof(cur_info.format_label),
                     cur_info.sample_rate == 44100u ? "MP3 44.1k" : "MP3 %lukHz",
                     (unsigned long)(cur_info.sample_rate / 1000u));
            return true;
        }
    }
    return false;
}

// FLAC callbacks over FatFs
static size_t flac_on_read(void *user, void *buffer, size_t bytes_to_read)
{
    (void)user;
    UINT rd = 0;
    if (f_read(&stream_file, buffer, (UINT)bytes_to_read, &rd) != FR_OK) {
        return 0;
    }
    return (size_t)rd;
}

static drflac_bool32 flac_on_seek(void *user, int offset, drflac_seek_origin origin)
{
    (void)user;
    FSIZE_t target = 0;
    if (origin == DRFLAC_SEEK_SET) {
        target = offset >= 0 ? (FSIZE_t)offset : 0;
    } else if (origin == DRFLAC_SEEK_CUR) {
        int64_t cur = (int64_t)f_tell(&stream_file) + offset;
        if (cur < 0) return DRFLAC_FALSE;
        target = (FSIZE_t)cur;
    } else {
        int64_t end = (int64_t)flac_file_size + offset;
        if (end < 0) return DRFLAC_FALSE;
        target = (FSIZE_t)end;
    }
    return f_lseek(&stream_file, target) == FR_OK ? DRFLAC_TRUE : DRFLAC_FALSE;
}

static drflac_bool32 flac_on_tell(void *user, drflac_int64 *cursor)
{
    (void)user;
    *cursor = (drflac_int64)f_tell(&stream_file);
    return DRFLAC_TRUE;
}

static void flac_on_meta(void *user, drflac_metadata *meta)
{
    struct MusicInfo *info = (struct MusicInfo *)user;
    if (meta->type != DRFLAC_METADATA_BLOCK_TYPE_VORBIS_COMMENT) {
        return;
    }
    drflac_vorbis_comment_iterator it;
    drflac_init_vorbis_comment_iterator(&it, meta->data.vorbis_comment.commentCount,
                                        meta->data.vorbis_comment.pComments);
    drflac_uint32 len = 0;
    const char *c;
    while ((c = drflac_next_vorbis_comment(&it, &len)) != NULL) {
        if (len > 6 && strncasecmp(c, "TITLE=", 6) == 0 && !info->title[0]) {
            size_t n = len - 6;
            if (n >= sizeof(info->title)) n = sizeof(info->title) - 1;
            memcpy(info->title, c + 6, n);
            info->title[n] = '\0';
            trim_right(info->title);
        } else if (len > 7 && strncasecmp(c, "ARTIST=", 7) == 0 && !info->artist[0]) {
            size_t n = len - 7;
            if (n >= sizeof(info->artist)) n = sizeof(info->artist) - 1;
            memcpy(info->artist, c + 7, n);
            info->artist[n] = '\0';
            trim_right(info->artist);
        }
    }
}

static bool open_flac(void)
{
    flac_file_size = (uint32_t)f_size(&stream_file);
    if (f_lseek(&stream_file, 0) != FR_OK) return false;
    flac_dec = drflac_open_with_metadata(flac_on_read, flac_on_seek, flac_on_tell,
                                         flac_on_meta, &cur_info, NULL);
    if (!flac_dec || flac_dec->sampleRate == 0 || flac_dec->channels == 0) {
        return false;
    }
    cur_info.sample_rate = flac_dec->sampleRate;
    cur_info.channels = (uint8_t)(flac_dec->channels > 2 ? 2 : flac_dec->channels);
    if (flac_dec->totalPCMFrameCount > 0) {
        cur_info.duration_sec = (uint32_t)(flac_dec->totalPCMFrameCount / flac_dec->sampleRate);
    }
    snprintf(cur_info.format_label, sizeof(cur_info.format_label),
             cur_info.sample_rate == 44100u ? "FLAC 44.1k" : "FLAC %lukHz",
             (unsigned long)(cur_info.sample_rate / 1000u));
    return true;
}

static void copy_fixed_str(const uint8_t *src, size_t max_len, char *dst, size_t dst_size)
{
    size_t n = 0;
    while (n < max_len && src[n] != 0) ++n;
    if (n >= dst_size) n = dst_size - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
    trim_right(dst);
}

static uint32_t parse_decimal_field(const uint8_t *src, size_t len)
{
    uint32_t v = 0;
    bool any = false;
    for (size_t i = 0; i < len; ++i) {
        if (src[i] >= '0' && src[i] <= '9') {
            v = v * 10u + (uint32_t)(src[i] - '0');
            any = true;
        } else if (src[i] == 0 || src[i] == ' ') {
            if (any) break;
        } else {
            return 0;
        }
    }
    return any ? v : 0;
}

static bool open_spc(void)
{
    FSIZE_t sz = f_size(&stream_file);
    if (sz < 0x10180u || sz > 256u * 1024u) {
        return false;
    }
    spc_file_data = (uint8_t *)malloc((size_t)sz);
    if (!spc_file_data) return false;

    UINT rd = 0;
    if (f_lseek(&stream_file, 0) != FR_OK ||
        f_read(&stream_file, spc_file_data, (UINT)sz, &rd) != FR_OK || rd != (UINT)sz) {
        return false;
    }
    spc_file_size = (size_t)sz;
    if (!S9xAPULoadSPC(spc_file_data, spc_file_size)) {
        return false;
    }

    // Parse ID666 metadata if present (offset 0x23 == 26).
    uint32_t play_sec = SPC_DEFAULT_SEC;
    uint32_t fade_ms = SPC_FADE_SEC * 1000u;
    if (spc_file_data[0x23] == 26) {
        copy_fixed_str(spc_file_data + 0x2E, 32, cur_info.title, sizeof(cur_info.title));
        char game[40] = {0};
        copy_fixed_str(spc_file_data + 0x4E, 32, game, sizeof(game));

        // Detect text vs binary ID666 format (date field / length field digits).
        bool text_fmt = true;
        for (unsigned i = 0; i < 3; ++i) {
            uint8_t c = spc_file_data[0xA9 + i];
            if (c != 0 && c != ' ' && (c < '0' || c > '9')) {
                text_fmt = false;
                break;
            }
        }
        if (text_fmt) {
            uint32_t ps = parse_decimal_field(spc_file_data + 0xA9, 3);
            uint32_t fm = parse_decimal_field(spc_file_data + 0xAC, 5);
            if (ps >= 2 && ps <= 999) play_sec = ps;
            if (fm > 0 && fm <= 60000) fade_ms = fm;
            copy_fixed_str(spc_file_data + 0xB1, 32, cur_info.artist, sizeof(cur_info.artist));
        } else {
            uint32_t ps = (uint32_t)spc_file_data[0xA9] |
                          ((uint32_t)spc_file_data[0xAA] << 8) |
                          ((uint32_t)spc_file_data[0xAB] << 16);
            uint32_t fm = (uint32_t)spc_file_data[0xAC] |
                          ((uint32_t)spc_file_data[0xAD] << 8) |
                          ((uint32_t)spc_file_data[0xAE] << 16) |
                          ((uint32_t)spc_file_data[0xAF] << 24);
            if (ps >= 2 && ps <= 999) play_sec = ps;
            if (fm > 0 && fm <= 60000) fade_ms = fm;
            copy_fixed_str(spc_file_data + 0xB0, 32, cur_info.artist, sizeof(cur_info.artist));
        }
        if (!cur_info.artist[0] && game[0]) {
            snprintf(cur_info.artist, sizeof(cur_info.artist), "%s", game);
        }
    }

    cur_info.sample_rate = 32000u;
    cur_info.channels = 2;
    spc_play_frames = play_sec * 32000u;
    spc_fade_frames = (fade_ms * 32u); // ms * 32 samples/ms
    if (spc_fade_frames < 32000u) spc_fade_frames = 32000u;
    spc_total_frames = spc_play_frames + spc_fade_frames;
    spc_gen_frames = 0;
    cur_info.duration_sec = spc_total_frames / 32000u;
    snprintf(cur_info.format_label, sizeof(cur_info.format_label), "SPC 32kHz");

    // SPC is fully in RAM; close the SD file handle early.
    f_close(&stream_file);
    file_open = false;
    return true;
}

static void reset_resampler(void)
{
    resamp_in_pos = resamp_in_len = 0;
    resamp_prev_l = resamp_prev_r = 0;
    resamp_phase = 0;
    resamp_eof_in = false;
    output_frames_played = 0;
    if (cur_info.sample_rate > 0 && target_rate > 0) {
        resamp_step = (uint32_t)(((uint64_t)cur_info.sample_rate << 16) / target_rate);
    } else {
        resamp_step = 1u << 16;
    }
}

void music_decoder_set_output_rate(unsigned output_rate)
{
    if (output_rate == 0) return;
    target_rate = output_rate;
    if (cur_format == MUSIC_FMT_NSF) {
        music_nsf_set_rate(output_rate);
        cur_info.sample_rate = output_rate;
    }
    if (cur_info.sample_rate > 0) {
        resamp_step = (uint32_t)(((uint64_t)cur_info.sample_rate << 16) / target_rate);
    }
}

static void close_internal(bool keep_nsf)
{
    if (flac_dec) {
        drflac_close(flac_dec);
        flac_dec = NULL;
    }
    if (mp3_buf) {
        free(mp3_buf);
        mp3_buf = NULL;
    }
    if (cur_format == MUSIC_FMT_SPC) {
        S9xAPUUnloadSPC();
    }
    if (!keep_nsf) {
        music_nsf_close();
    }
    if (cur_format == MUSIC_FMT_PSF) {
        music_psf_close();
    }
    if (spc_file_data) {
        free(spc_file_data);
        spc_file_data = NULL;
        spc_file_size = 0;
    }
    if (file_open) {
        f_close(&stream_file);
        file_open = false;
    }
    cur_format = MUSIC_FMT_NONE;
    output_frames_played = 0;
}

bool music_decoder_open_subtrack(const char *path, unsigned subtrack,
                                 unsigned dur_override_sec, unsigned fade_override_sec,
                                 const char *title_override,
                                 unsigned output_rate, struct MusicInfo *info)
{
    enum MusicFormat fmt = music_format_for_name(path);
    close_internal(fmt == MUSIC_FMT_NSF);
    if (fmt == MUSIC_FMT_NONE || fmt == MUSIC_FMT_M3U) return false;

    target_rate = output_rate ? output_rate : 48000u;
    memset(&cur_info, 0, sizeof(cur_info));
    cur_info.format = fmt;

    bool ok = false;
    if (fmt == MUSIC_FMT_NSF) {
        ok = music_nsf_open(path, subtrack, target_rate,
                            dur_override_sec, fade_override_sec,
                            title_override, &cur_info);
    } else if (fmt == MUSIC_FMT_PSF) {
        ok = music_psf_open(path, &cur_info);
    } else {
        // Caller (music_player) owns mounting "0:" for the duration of the session.
        if (f_open(&stream_file, path, FA_READ) != FR_OK) {
            close_internal(false);
            return false;
        }
        file_open = true;
        if (fmt == MUSIC_FMT_MP3) ok = open_mp3();
        else if (fmt == MUSIC_FMT_FLAC) ok = open_flac();
        else if (fmt == MUSIC_FMT_SPC) ok = open_spc();
    }

    if (!ok) {
        close_internal(false);
        return false;
    }

    if (!cur_info.title[0]) {
        fallback_title_from_path(path, cur_info.title, sizeof(cur_info.title));
    }
    if (!cur_info.artist[0]) {
        const char *def_art = "Unknown Artist";
        if (fmt == MUSIC_FMT_SPC) def_art = "SNES SPC700";
        else if (fmt == MUSIC_FMT_NSF) def_art = "NES NSF";
        else if (fmt == MUSIC_FMT_PSF) def_art = "PlayStation PSF";
        snprintf(cur_info.artist, sizeof(cur_info.artist), "%s", def_art);
    }

    cur_format = fmt;
    reset_resampler();
    bool synth = (fmt == MUSIC_FMT_SPC || fmt == MUSIC_FMT_NSF || fmt == MUSIC_FMT_PSF);
    silence_reset(cur_info.sample_rate, synth);
    if (info) *info = cur_info;
    return true;
}

bool music_decoder_open(const char *path, unsigned output_rate, struct MusicInfo *info)
{
    return music_decoder_open_subtrack(path, 0, 0, 0, NULL, output_rate, info);
}

void music_decoder_close(void)
{
    close_internal(false);
}

bool music_decoder_rewind(void)
{
    if (cur_format == MUSIC_FMT_NONE) return false;
    if (cur_format == MUSIC_FMT_MP3) {
        if (f_lseek(&stream_file, mp3_data_start) != FR_OK) return false;
        mp3_buf_pos = mp3_buf_len = 0;
        mp3_eof_file = false;
        mp3_pcm_pos = mp3_pcm_frames = 0;
        mp3dec_init(&mp3_dec);
        mp3_refill_buf();
    } else if (cur_format == MUSIC_FMT_FLAC) {
        if (!flac_dec || !drflac_seek_to_pcm_frame(flac_dec, 0)) return false;
    } else if (cur_format == MUSIC_FMT_SPC) {
        if (!spc_file_data || !S9xAPULoadSPC(spc_file_data, spc_file_size)) return false;
        spc_gen_frames = 0;
    } else if (cur_format == MUSIC_FMT_NSF) {
        if (!music_nsf_rewind()) return false;
    } else if (cur_format == MUSIC_FMT_PSF) {
        if (!music_psf_rewind()) return false;
    }
    reset_resampler();
    bool synth = (cur_format == MUSIC_FMT_SPC || cur_format == MUSIC_FMT_NSF || cur_format == MUSIC_FMT_PSF);
    silence_reset(cur_info.sample_rate, synth);
    return true;
}

static unsigned decode_native_stereo(int16_t *out, unsigned max_frames)
{
    if (cur_format == MUSIC_FMT_FLAC) {
        if (!flac_dec) return 0;
        unsigned ch = flac_dec->channels;
        if (ch == 2) {
            return (unsigned)drflac_read_pcm_frames_s16(flac_dec, max_frames, out);
        } else if (ch == 1) {
            int16_t mono[512];
            unsigned want = max_frames > 512u ? 512u : max_frames;
            unsigned got = (unsigned)drflac_read_pcm_frames_s16(flac_dec, want, mono);
            for (unsigned i = 0; i < got; ++i) {
                out[i * 2u] = mono[i];
                out[i * 2u + 1u] = mono[i];
            }
            return got;
        } else {
            // Multi-channel: take front L/R
            int16_t tmp[128 * 8];
            unsigned want = max_frames > 128u ? 128u : max_frames;
            if (ch > 8) ch = 8;
            unsigned got = (unsigned)drflac_read_pcm_frames_s16(flac_dec, want, tmp);
            for (unsigned i = 0; i < got; ++i) {
                out[i * 2u] = tmp[i * ch];
                out[i * 2u + 1u] = tmp[i * ch + 1u];
            }
            return got;
        }
    }

    if (cur_format == MUSIC_FMT_MP3) {
        unsigned produced = 0;
        while (produced < max_frames) {
            if (mp3_pcm_pos < mp3_pcm_frames) {
                unsigned take = mp3_pcm_frames - mp3_pcm_pos;
                if (take > max_frames - produced) take = max_frames - produced;
                if (mp3_pcm_ch >= 2) {
                    memcpy(out + produced * 2u, mp3_pcm + mp3_pcm_pos * mp3_pcm_ch,
                           take * 2u * sizeof(int16_t));
                } else {
                    for (unsigned i = 0; i < take; ++i) {
                        int16_t s = mp3_pcm[mp3_pcm_pos + i];
                        out[(produced + i) * 2u] = s;
                        out[(produced + i) * 2u + 1u] = s;
                    }
                }
                mp3_pcm_pos += take;
                produced += take;
                continue;
            }

            mp3_refill_buf();
            if (mp3_buf_pos >= mp3_buf_len) break;
            mp3dec_frame_info_t finfo;
            int samples = mp3dec_decode_frame(&mp3_dec, mp3_buf + mp3_buf_pos,
                                              (int)(mp3_buf_len - mp3_buf_pos), mp3_pcm, &finfo);
            if (finfo.frame_bytes <= 0) {
                if (mp3_eof_file) break;
                mp3_buf_pos = mp3_buf_len;
                continue;
            }
            mp3_buf_pos += (size_t)finfo.frame_bytes;
            if (samples > 0 && finfo.channels > 0) {
                mp3_pcm_pos = 0;
                mp3_pcm_frames = (unsigned)samples;
                mp3_pcm_ch = (unsigned)finfo.channels;
            }
        }
        return produced;
    }

    if (cur_format == MUSIC_FMT_SPC) {
        if (sil_triggered || spc_gen_frames >= spc_total_frames) {
            return 0;
        }
        unsigned want = max_frames;
        if (want > 512u) want = 512u;
        uint32_t rem = spc_total_frames - spc_gen_frames;
        if (want > rem) want = (unsigned)rem;
        S9xAPUGenerateSPC(out, want);

        // Boost SPC gain (~2x with saturation) to match MP3/FLAC loudness and visualizer response.
        for (unsigned i = 0; i < want; ++i) {
            int32_t l = (int32_t)out[i * 2u] * 2;
            int32_t r = (int32_t)out[i * 2u + 1u] * 2;
            if (l > 32767) l = 32767;
            else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767;
            else if (r < -32768) r = -32768;
            out[i * 2u] = (int16_t)l;
            out[i * 2u + 1u] = (int16_t)r;
        }

        silence_feed(out, want);

        // Apply smooth linear fade-out during the last spc_fade_frames.
        if (spc_gen_frames + want > spc_play_frames && spc_fade_frames > 0) {
            for (unsigned i = 0; i < want; ++i) {
                uint32_t pos = spc_gen_frames + i;
                if (pos >= spc_play_frames) {
                    uint32_t left = spc_total_frames - pos;
                    int32_t gain = (int32_t)((left << 8) / spc_fade_frames);
                    out[i * 2u] = (int16_t)(((int32_t)out[i * 2u] * gain) >> 8);
                    out[i * 2u + 1u] = (int16_t)(((int32_t)out[i * 2u + 1u] * gain) >> 8);
                }
            }
        }
        spc_gen_frames += want;
        return want;
    }

    if (cur_format == MUSIC_FMT_NSF) {
        if (sil_triggered) return 0;
        unsigned got = music_nsf_read(out, max_frames);
        if (got > 0) silence_feed(out, got);
        return got;
    }

    if (cur_format == MUSIC_FMT_PSF) {
        if (sil_triggered) return 0;
        unsigned got = music_psf_read(out, max_frames);
        if (got > 0) silence_feed(out, got);
        return got;
    }

    return 0;
}

unsigned music_decoder_read(int16_t *stereo_out, unsigned max_frames, bool *eof_out)
{
    if (eof_out) *eof_out = false;
    if (cur_format == MUSIC_FMT_NONE || max_frames == 0) {
        if (eof_out) *eof_out = true;
        return 0;
    }

    // Fast path: 1:1 native rate matches output rate.
    if (cur_info.sample_rate == target_rate) {
        unsigned got = decode_native_stereo(stereo_out, max_frames);
        output_frames_played += got;
        if (got == 0 && eof_out) *eof_out = true;
        return got;
    }

    // Linear interpolation resampler (fixed-point 16.16).
    unsigned written = 0;
    while (written < max_frames) {
        while (resamp_in_pos >= resamp_in_len && !resamp_eof_in) {
            resamp_in_pos = 0;
            resamp_in_len = decode_native_stereo(resamp_in, 512u);
            if (resamp_in_len == 0) {
                resamp_eof_in = true;
            }
        }
        if (resamp_in_pos >= resamp_in_len) {
            if (eof_out) *eof_out = true;
            break;
        }

        int32_t frac = (int32_t)(resamp_phase & 0xFFFFu);
        int32_t cur_l = resamp_in[resamp_in_pos * 2u];
        int32_t cur_r = resamp_in[resamp_in_pos * 2u + 1u];
        stereo_out[written * 2u] = (int16_t)(resamp_prev_l + (((cur_l - resamp_prev_l) * frac) >> 16));
        stereo_out[written * 2u + 1u] = (int16_t)(resamp_prev_r + (((cur_r - resamp_prev_r) * frac) >> 16));
        ++written;

        resamp_phase += resamp_step;
        uint32_t adv = resamp_phase >> 16;
        resamp_phase &= 0xFFFFu;
        while (adv > 0) {
            resamp_prev_l = resamp_in[resamp_in_pos * 2u];
            resamp_prev_r = resamp_in[resamp_in_pos * 2u + 1u];
            ++resamp_in_pos;
            --adv;
            if (resamp_in_pos >= resamp_in_len && !resamp_eof_in) {
                resamp_in_pos = 0;
                resamp_in_len = decode_native_stereo(resamp_in, 512u);
                if (resamp_in_len == 0) {
                    resamp_eof_in = true;
                    break;
                }
            }
        }
    }

    output_frames_played += written;
    return written;
}

uint32_t music_decoder_elapsed_sec(void)
{
    return target_rate ? (uint32_t)(output_frames_played / target_rate) : 0;
}
