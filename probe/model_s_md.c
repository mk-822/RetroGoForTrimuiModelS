#include "model_s_md.h"
#include "model_s_audio.h"
#include "model_s_buttons.h"
#include "model_s_lcd.h"
#include "rg_system.h"
#include "rom_files.h"
#include "tusb.h"

/* Avoid button macro clashes between model_s_buttons.h and Genesis-Plus-GX input.h */
enum {
    MS_BTN_UP = BUTTON_UP,
    MS_BTN_DOWN = BUTTON_DOWN,
    MS_BTN_LEFT = BUTTON_LEFT,
    MS_BTN_RIGHT = BUTTON_RIGHT,
    MS_BTN_A = BUTTON_A,
    MS_BTN_B = BUTTON_B,
    MS_BTN_X = BUTTON_X,
    MS_BTN_Y = BUTTON_Y,
    MS_BTN_L = BUTTON_L,
    MS_BTN_R = BUTTON_R,
    MS_BTN_START = BUTTON_START,
    MS_BTN_SELECT = BUTTON_SELECT
};

#include "shared.h"
#include "md_ntsc.h"
#include "sms_ntsc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    MD_FB_W = 360,
    MD_FB_H = 288,
    MD_AUDIO_RATE = 16000,
    MD_AUDIO_CAP = 2048
};

t_config config;
md_ntsc_t *md_ntsc = NULL;
sms_ntsc_t *sms_ntsc = NULL;
uint8_t cart_size = 0;

char GG_ROM[256] = "";
char AR_ROM[256] = "";
char SK_ROM[256] = "";
char SK_UPMEM[256] = "";
char GG_BIOS[256] = "";
char MD_BIOS[256] = "";
char CD_BIOS_EU[256] = "";
char CD_BIOS_US[256] = "";
char CD_BIOS_JP[256] = "";
char MS_BIOS_US[256] = "";
char MS_BIOS_EU[256] = "";
char MS_BIOS_JP[256] = "";

static uint16_t *fb;
static int16_t stereo_buf[MD_AUDIO_CAP * 2];
static int16_t mono_buf[MD_AUDIO_CAP];
static uint8_t *pending_rom;
static size_t pending_rom_len;
static bool running;
static uint16_t cur_buttons, input_seen;
static uint32_t frames, draws;
static unsigned skipped_frames;
static uint32_t frame_due_ms;
static uint32_t frame_accum;
static char sram_rom_path[ROM_PATH_SIZE];
static uint32_t sram_saved_crc;

int load_archive(char *filename, unsigned char *buffer, int maxsize, char *extension)
{
    if (!pending_rom || !pending_rom_len || (int)pending_rom_len > maxsize) {
        return 0;
    }
    memcpy(buffer, pending_rom, pending_rom_len);
    if (extension && filename) {
        size_t len = strlen(filename);
        if (len >= 3u) {
            extension[0] = filename[len - 3u];
            extension[1] = filename[len - 2u];
            extension[2] = filename[len - 1u];
            extension[3] = 0;
        } else {
            memset(extension, 0, 4);
        }
    }
    return (int)pending_rom_len;
}

void osd_input_update(void)
{
    uint16_t pad = 0;
    if (cur_buttons & (1u << MS_BTN_UP))    pad |= INPUT_UP;
    if (cur_buttons & (1u << MS_BTN_DOWN))  pad |= INPUT_DOWN;
    if (cur_buttons & (1u << MS_BTN_LEFT))  pad |= INPUT_LEFT;
    if (cur_buttons & (1u << MS_BTN_RIGHT)) pad |= INPUT_RIGHT;

    if ((system_hw & SYSTEM_PBC) == SYSTEM_MD) {
        /* 6-button Mega Drive layout: Y=A, B=B, A=C, L=X, X=Y, R=Z, START=START, SELECT=MODE */
        if (cur_buttons & (1u << MS_BTN_Y))      pad |= INPUT_A;
        if (cur_buttons & (1u << MS_BTN_B))      pad |= INPUT_B;
        if (cur_buttons & (1u << MS_BTN_A))      pad |= INPUT_C;
        if (cur_buttons & (1u << MS_BTN_L))      pad |= INPUT_X;
        if (cur_buttons & (1u << MS_BTN_X))      pad |= INPUT_Y;
        if (cur_buttons & (1u << MS_BTN_R))      pad |= INPUT_Z;
        if (cur_buttons & (1u << MS_BTN_START))  pad |= INPUT_START;
        if (cur_buttons & (1u << MS_BTN_SELECT)) pad |= INPUT_MODE;
    } else {
        /* Game Gear / Master System layout */
        if (cur_buttons & ((1u << MS_BTN_B) | (1u << MS_BTN_Y))) pad |= INPUT_BUTTON1;
        if (cur_buttons & ((1u << MS_BTN_A) | (1u << MS_BTN_X))) pad |= INPUT_BUTTON2;
        if (cur_buttons & (1u << MS_BTN_START))                  pad |= INPUT_START;
    }
    input.pad[0] = pad;
}

static const char *system_label(void)
{
    if ((system_hw & SYSTEM_PBC) == SYSTEM_MD) {
        return "MD";
    }
    if (system_hw == SYSTEM_GG || system_hw == SYSTEM_GGMS) {
        return "GG";
    }
    return "SMS";
}

void model_s_md_save_sram(void)
{
    if (!running || !sram.on || !sram_rom_path[0]) {
        return;
    }
    uint32_t crc = rg_crc32(0, sram.sram, 0x10000u);
    if (crc == sram_saved_crc) {
        return;
    }
    if (rom_sram_save(sram_rom_path, sram.sram, 0x10000u)) {
        sram_saved_crc = crc;
    }
}

void model_s_md_stop(void)
{
    if (running) {
        model_s_md_save_sram();
        audio_shutdown();
        running = false;
    }
    if (fb) {
        free(fb);
        fb = NULL;
    }
#ifdef USE_DYNAMIC_ALLOC
    if (ext) {
        free(ext);
        ext = NULL;
    }
#endif
    sram_rom_path[0] = 0;
}

bool model_s_md_start(const char *path, char *reply, size_t size)
{
    model_s_md_stop();

    size_t length = 0;
    uint8_t *rom = rom_file_load(path, &length, reply, size);
    if (!rom) {
        return false;
    }
    uint32_t rom_crc = rom_file_crc();

    fb = calloc(MD_FB_W * MD_FB_H, sizeof(uint16_t));
    if (!fb) {
        free(rom);
        snprintf(reply, size, "game=error MD-oom\r\n");
        return false;
    }

    memset(&config, 0, sizeof(config));
    config.psg_preamp     = 150;
    config.fm_preamp      = 100;
    config.cdda_volume    = 100;
    config.pcm_volume     = 100;
    config.hq_fm          = 0;
    config.hq_psg         = 0;
    config.filter         = 0;
    config.lp_range       = 0x9999;
    config.low_freq       = 880;
    config.high_freq      = 5000;
    config.lg             = 100;
    config.mg             = 100;
    config.hg             = 100;
    config.ym2612         = YM2612_DISCRETE;
    config.ym2413         = 1;
    config.mono           = 1;
    config.system         = 0; /* Auto */
    config.region_detect  = 0; /* Auto */
    config.vdp_mode       = 0; /* Auto */
    config.master_clock   = 0; /* Auto */
    config.force_dtack    = 0;
    config.addr_error     = 0;
    config.bios           = 0;
    config.lock_on        = 0;
    config.add_on         = HW_ADDON_NONE;
    config.overscan       = 0;
    config.gg_extra       = 0;
    config.left_border    = 0;
    config.render         = 0;
    config.no_sprite_limit = 0;
    config.input[0].padtype = DEVICE_PAD6B;
    config.input[1].padtype = DEVICE_PAD3B;

    memset(&bitmap, 0, sizeof(bitmap));
    bitmap.width  = MD_FB_W;
    bitmap.height = MD_FB_H;
    bitmap.pitch  = MD_FB_W * 2;
    bitmap.data   = (uint8_t *)fb;

    pending_rom = rom;
    pending_rom_len = length;
    int loaded = load_rom((char *)path);
    pending_rom = NULL;
    pending_rom_len = 0;
    free(rom);

    if (!loaded) {
        model_s_md_stop();
        snprintf(reply, size, "game=error MD-load\r\n");
        return false;
    }

    input.system[0] = SYSTEM_GAMEPAD;
    input.system[1] = NO_SYSTEM;

    audio_init(MD_AUDIO_RATE, vdp_pal ? 50.0 : 60.0);
    system_init();
    system_reset();

    if (!speaker_pcm_start()) {
        model_s_md_stop();
        snprintf(reply, size, "game=error MD-audio\r\n");
        return false;
    }

    sram_rom_path[0] = 0;
    if (sram.on) {
        rom_sram_load(path, sram.sram, 0x10000u, NULL);
        sram_saved_crc = rg_crc32(0, sram.sram, 0x10000u);
        snprintf(sram_rom_path, sizeof(sram_rom_path), "%s", path);
    }

    running = true;
    cur_buttons = input_seen = 0;
    frames = draws = 0;
    skipped_frames = 0;
    frame_due_ms = tusb_time_millis_api();
    frame_accum = 0;

    snprintf(reply, size, "game=ok system=%s crc=%08lx hz=%d\r\n",
             system_label(), (unsigned long)rom_crc, vdp_pal ? 50 : 60);
    return true;
}

void model_s_md_poll(uint16_t buttons)
{
    if (!running) {
        return;
    }
    unsigned fps = vdp_pal ? 50u : 60u;
    unsigned count = MD_AUDIO_RATE / fps;
    unsigned queued = speaker_pcm_queued();
    if (queued >= 3u * count) {
        return;
    }

    uint32_t now = tusb_time_millis_api();
    int32_t lag = (int32_t)(now - frame_due_ms);
    if (lag > 120 || lag < -120) {
        frame_due_ms = now;
        frame_accum = 0;
        lag = 0;
    }

    cur_buttons = buttons;
    input_seen |= buttons;

    bool behind = (lag >= 28) || (queued < (count / 4u) && frames > 8u);
    int skip = (behind && skipped_frames < 2u) ? 1 : 0;
    if (skip) {
        ++skipped_frames;
    } else {
        skipped_frames = 0;
    }

    if ((system_hw & SYSTEM_PBC) == SYSTEM_MD) {
        system_frame_gen(skip);
    } else {
        system_frame_sms(skip);
    }

    if (!skip) {
        int vwidth  = bitmap.viewport.w + (bitmap.viewport.x * 2);
        int vheight = bitmap.viewport.h + (bitmap.viewport.y * 2);
        if (vwidth > 0 && vheight > 0) {
            unsigned vw = (unsigned)vwidth > MD_FB_W ? MD_FB_W : (unsigned)vwidth;
            unsigned vh = (unsigned)vheight > MD_FB_H ? MD_FB_H : (unsigned)vheight;
            lcd_poll();
            lcd_present_rgb565(fb, vw, vh, MD_FB_W);
            ++draws;
        }
    }

    int samples = audio_update(stereo_buf);
    if (samples > MD_AUDIO_CAP) {
        samples = MD_AUDIO_CAP;
    }
    if (samples > 0) {
        for (int i = 0; i < samples; ++i) {
            mono_buf[i] = (int16_t)(((int32_t)stereo_buf[i * 2] + (int32_t)stereo_buf[i * 2 + 1]) >> 1);
        }
        speaker_pcm_submit(mono_buf, (unsigned)samples);
    }

    frame_accum += 1000u;
    frame_due_ms += frame_accum / fps;
    frame_accum %= fps;
    ++frames;
}

void model_s_md_status(char *reply, size_t size)
{
    snprintf(reply, size, "game=running system=%s frames=%lu drawn=%lu dac=%lu input=%04x under=%lu\r\n",
             system_label(), (unsigned long)frames, (unsigned long)draws,
             (unsigned long)speaker_samples(), (unsigned)input_seen,
             (unsigned long)speaker_pcm_underruns());
}

bool model_s_md_state(const char *file, bool save)
{
    if (!running) {
        return false;
    }
    uint8_t *buf = malloc(STATE_SIZE);
    if (!buf) {
        return false;
    }
    FILE *fp = fopen(file, save ? "wb" : "rb");
    if (!fp) {
        free(buf);
        return false;
    }
    bool ok = false;
    if (save) {
        int len = state_save(buf);
        ok = (len > 0) && (fwrite(buf, 1, (size_t)len, fp) == (size_t)len);
    } else {
        size_t n = fread(buf, 1, STATE_SIZE, fp);
        ok = (n > 0) && (state_load(buf) > 0);
    }
    fclose(fp);
    free(buf);
    return ok;
}
