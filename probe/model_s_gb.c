#include "model_s_gb.h"
#include "model_s_audio.h"
#include "model_s_buttons.h"
#include "model_s_lcd.h"
#include "rom_files.h"
#include "gnuboy.h"
#include "rg_system.h"
#include "state_stream.h"

#include <stdlib.h>

enum { GB_SRAM_MAX = 16 * 8192 + 48 };
static uint8_t *rom;
static char sram_rom_path[ROM_PATH_SIZE];
static bool initialized;
static bool present;
static bool color;
static uint16_t video[GB_WIDTH * GB_HEIGHT] __attribute__((aligned(4)));
static int16_t audio[512];
static uint32_t frames, draws, last_blank, submitted;
static unsigned input_seen;

static void video_ready(void *buffer)
{
    (void)buffer;
    present = true;
}

static void audio_ready(void *buffer, size_t samples)
{
    speaker_pcm_submit(buffer, (unsigned)samples);
    submitted += (uint32_t)samples;
}

bool model_s_gb_start(const char *path, char *reply, size_t size)
{
    size_t length = 0;
    rom = rom_file_load(path, &length, reply, size);
    if (!rom) {
        return false;
    }
    if (length < 512 || rom[0x148] > 8 || length < (32768u << rom[0x148])) {
        free(rom);
        rom = NULL;
        snprintf(reply, size, "game=error GB-header\r\n");
        return false;
    }
    if (!initialized) {
        initialized = gnuboy_init(SPEAKER_SAMPLE_RATE, GB_AUDIO_MONO_S16, GB_PIXEL_565_LE,
                                   video_ready, audio_ready) == 0;
    }
    if (!initialized) {
        free(rom);
        rom = NULL;
        snprintf(reply, size, "game=error GB-init\r\n");
        return false;
    }
    size_t cart_size = 32768u << rom[0x148];
    if (gnuboy_load_rom(rom, cart_size) < 0 || !speaker_pcm_start()) {
        model_s_gb_stop();
        snprintf(reply, size, "game=error GB-load\r\n");
        return false;
    }
    gnuboy_set_framebuffer(video);
    gnuboy_set_soundbuffer(audio, sizeof(audio) / sizeof(audio[0]));
    gnuboy_set_palette(GB_PALETTE_DMG);
    gnuboy_reset(true);
    snprintf(sram_rom_path, sizeof(sram_rom_path), "%s", path);
    uint8_t *sram_buf = malloc(GB_SRAM_MAX);
    if (sram_buf) {
        size_t got = 0;
        if (rom_sram_load(path, sram_buf, GB_SRAM_MAX, &got) && got > 0) {
            state_stream_begin(sram_buf, got, false);
            gnuboy_load_sram(MODEL_S_STATE_STREAM);
            state_stream_end();
        }
        free(sram_buf);
    }
    color = gnuboy_get_hwtype() == GB_HW_CGB;
    present = false;
    frames = draws = input_seen = submitted = 0;
    last_blank = lcd_vblanks();
    snprintf(reply, size, "game=ok system=%s crc=%08lx hz=60\r\n", color ? "GBC" : "GB",
             (unsigned long)rom_file_crc());
    return true;
}

void model_s_gb_poll(uint16_t buttons)
{
    static const unsigned pad_bits[BUTTON_COUNT] = {
        [BUTTON_UP] = GB_PAD_UP, [BUTTON_DOWN] = GB_PAD_DOWN,
        [BUTTON_LEFT] = GB_PAD_LEFT, [BUTTON_RIGHT] = GB_PAD_RIGHT,
        [BUTTON_A] = GB_PAD_A, [BUTTON_B] = GB_PAD_B,
        [BUTTON_START] = GB_PAD_START, [BUTTON_SELECT] = GB_PAD_SELECT,
    };
    uint32_t blank = lcd_vblanks();
    if (present && last_blank != blank) {
        lcd_present_rgb565(video, GB_WIDTH, GB_HEIGHT, GB_WIDTH);
        present = false;
        last_blank = blank;
        ++draws;
    }
    if (speaker_pcm_queued() >= 532) {
        return;
    }
    unsigned pad = 0;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        if (buttons & (1u << i)) {
            pad |= pad_bits[i];
        }
    }
    input_seen |= pad;
    gnuboy_set_pad((int)pad);
    uint32_t before = submitted;
    gnuboy_run(!present);
    if (submitted == before) {
        // Gnuboy can omit the audio callback while the emulated LCD is off.
        static const int16_t silence[266];
        speaker_pcm_submit(silence, sizeof(silence) / sizeof(silence[0]));
    }
    ++frames;
}

void model_s_gb_status(char *reply, size_t size)
{
    snprintf(reply, size, "game=running system=%s frames=%lu drawn=%lu dac=%lu input=%02x under=%lu\r\n",
             color ? "GBC" : "GB", (unsigned long)frames, (unsigned long)draws,
             (unsigned long)speaker_samples(), input_seen, (unsigned long)speaker_pcm_underruns());
}

void model_s_gb_save_sram(void)
{
    if (!rom || !sram_rom_path[0] || !gnuboy_sram_dirty()) {
        return;
    }
    uint8_t *sram_buf = malloc(GB_SRAM_MAX);
    if (!sram_buf) {
        return;
    }
    state_stream_begin(sram_buf, GB_SRAM_MAX, true);
    int res = gnuboy_save_sram(MODEL_S_STATE_STREAM, false);
    size_t bytes = state_stream_end();
    if (res == 0 && bytes > 0) {
        rom_sram_save(sram_rom_path, sram_buf, bytes);
    }
    free(sram_buf);
}

void model_s_gb_stop(void)
{
    model_s_gb_save_sram();
    speaker_stop();
    gnuboy_free_rom();
    free(rom);
    rom = NULL;
    sram_rom_path[0] = 0;
}

bool model_s_gb_state(const char *file, bool save)
{
    return (save ? gnuboy_save_state(file) : gnuboy_load_state(file)) == 0;
}
