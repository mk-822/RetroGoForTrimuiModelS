#include "model_s_pce.h"
#include "model_s_buttons.h"
#include "model_s_audio.h"
#include "model_s_lcd.h"
#include "rom_files.h"
#include "pce.h"
#include "psg.h"
#include <stdlib.h>

static uint8_t pixels[XBUF_WIDTH * XBUF_HEIGHT + 32] __attribute__((aligned(4)));
static uint32_t palette[256], frames, draws, phase;
static unsigned width, height, seen;
static bool render;

uint8_t *osd_gfx_framebuffer(int w, int h)
{
    if (!render || w <= 0 || h <= 0 || w > XBUF_WIDTH - 16 || h > XBUF_HEIGHT)
        return NULL;
    width = w;
    height = h;
    return pixels + 16;
}

void model_s_pce_stop(void)
{
    ShutdownPCE();
    memset(&PCE, 0, sizeof(PCE));
}

bool model_s_pce_start(const char *path, char *reply, size_t size)
{
    size_t bytes = 0;
    uint8_t *rom = rom_file_load(path, &bytes, reply, size);
    if (!rom) return false;
    if (bytes < 8192 || (bytes % 8192 != 0 && bytes % 8192 != 512) ||
        bytes > 0x280200 || InitPCE(SPEAKER_SAMPLE_RATE, true) || LoadCard(rom, bytes)) {
        if (PCE.ROM != rom) free(rom);
        model_s_pce_stop();
        snprintf(reply, size, "game=error PCE-card\r\n");
        return false;
    }
    ResetPCE(true);
    if (!speaker_pcm_start()) {
        model_s_pce_stop();
        snprintf(reply, size, "game=error PCE-audio\r\n");
        return false;
    }
    for (unsigned i = 0; i < 256; ++i) {
        palette[i] = (((i >> 2) & 7) * 255 / 7 << 16) |
                     ((i >> 5) * 255 / 7 << 8) | ((i & 3) * 85);
    }
    memset(pixels, 0, sizeof(pixels));
    frames = draws = seen = phase = width = height = 0;
    snprintf(reply, size, "game=ok system=PCE crc=%08lx hz=60\r\n", (unsigned long)rom_file_crc());
    return true;
}

void model_s_pce_poll(uint16_t buttons)
{
    static const uint8_t pad[BUTTON_COUNT] = {
        [BUTTON_UP]=JOY_UP, [BUTTON_DOWN]=JOY_DOWN, [BUTTON_LEFT]=JOY_LEFT,
        [BUTTON_RIGHT]=JOY_RIGHT, [BUTTON_A]=JOY_A, [BUTTON_B]=JOY_B,
        [BUTTON_START]=JOY_RUN, [BUTTON_SELECT]=JOY_SELECT,
    };
    unsigned queued = speaker_pcm_queued();
    if (queued >= SPEAKER_SAMPLE_RATE / 20) return;
    seen |= buttons;
    PCE.Joypad.regs[0] = 0;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i)
        if (buttons & (1u << i)) PCE.Joypad.regs[0] |= pad[i];
    render = queued >= SPEAKER_SAMPLE_RATE / 30 || !(frames & 1);
    width = height = 0;
    pce_run();
    int16_t stereo[2 * (SPEAKER_SAMPLE_RATE / 60 + 1)];
    phase += SPEAKER_SAMPLE_RATE;
    unsigned count = phase / 60;
    phase %= 60;
    psg_update(stereo, count, 0x3f);
    for (unsigned i = 0; i < count; ++i)
        stereo[i] = ((int)stereo[2*i] + stereo[2*i+1]) / 2;
    speaker_pcm_submit(stereo, count);
    if (width && height) {
        lcd_poll();
        lcd_present_indexed(pixels + 16, width, height, XBUF_WIDTH, palette, 0);
        ++draws;
    }
    ++frames;
}

void model_s_pce_status(char *reply, size_t size)
{
    snprintf(reply, size, "game=running system=PCE frames=%lu drawn=%lu dac=%lu input=%04x under=%lu\r\n",
             (unsigned long)frames, (unsigned long)draws, (unsigned long)speaker_samples(),
             seen, (unsigned long)speaker_pcm_underruns());
}

bool model_s_pce_state(const char *file, bool save)
{
    return (save ? SaveState(file) : LoadState(file)) == 0;
}
