#include "model_s_gba.h"

#include "ff.h"
#include "model_s_audio.h"
#include "model_s_buttons.h"
enum {
    MS_BTN_UP     = BUTTON_UP,
    MS_BTN_DOWN   = BUTTON_DOWN,
    MS_BTN_LEFT   = BUTTON_LEFT,
    MS_BTN_RIGHT  = BUTTON_RIGHT,
    MS_BTN_A      = BUTTON_A,
    MS_BTN_B      = BUTTON_B,
    MS_BTN_X      = BUTTON_X,
    MS_BTN_Y      = BUTTON_Y,
    MS_BTN_L      = BUTTON_L,
    MS_BTN_R      = BUTTON_R,
    MS_BTN_START  = BUTTON_START,
    MS_BTN_SELECT = BUTTON_SELECT
};
#define BUTTON_L      GPSP_BUTTON_L
#define BUTTON_R      GPSP_BUTTON_R
#define BUTTON_DOWN   GPSP_BUTTON_DOWN
#define BUTTON_UP     GPSP_BUTTON_UP
#define BUTTON_LEFT   GPSP_BUTTON_LEFT
#define BUTTON_RIGHT  GPSP_BUTTON_RIGHT
#define BUTTON_START  GPSP_BUTTON_START
#define BUTTON_SELECT GPSP_BUTTON_SELECT
#define BUTTON_B      GPSP_BUTTON_B
#define BUTTON_A      GPSP_BUTTON_A
#define BUTTON_NONE   GPSP_BUTTON_NONE
#include "model_s_lcd.h"
#include "rg_system.h"
#include "rom_files.h"
#include "tusb.h"

#include "common.h"
#include "memmap.h"
#include <streams/file_stream.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    GBA_AUDIO_OUT_RATE = 16000,
    GBA_FPS_TARGET = 60,
    GBA_BACKUP_SIZE = 0x20000
};

/* Globals required by gpSP core (normally defined in libretro/libretro.c) */
u32 skip_next_frame = 0;
int dynarec_enable = 1;
boot_mode selected_boot_mode = boot_game;
int sprite_limit = 1;
u32 idle_loop_target_pc = 0xFFFFFFFFu;
u32 translation_gate_target_pc[MAX_TRANSLATION_GATES];
u32 translation_gate_targets = 0;

extern bool require_m1_hle_bios;
extern RFILE *gamepak_file_large;

u32 netplay_num_clients = 0;
u32 netplay_client_id = 0;

void netpacket_poll_receive(void)
{
}

void netpacket_send(uint16_t client_id, const void *buf, size_t len)
{
    (void)client_id;
    (void)buf;
    (void)len;
}

void set_fastforward_override(bool fastforward)
{
    (void)fastforward;
}

/* ARM926EJ-S cache sync for dynarec emitted code */
void __clear_cache(void *begin, void *end)
{
    uintptr_t addr = (uintptr_t)begin & ~31u;
    uintptr_t stop = (uintptr_t)end;
    while (addr < stop) {
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(addr) : "memory"); /* Clean D-cache MVA */
        __asm__ volatile("mcr p15, 0, %0, c7, c5, 1" :: "r"(addr) : "memory");  /* Invalidate I-cache MVA */
        addr += 32;
    }
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" :: "r"(0) : "memory"); /* Drain Write Buffer */
}

/* Heap-backed JIT block allocator (all 64 MB RAM is RWX on ARM926EJ-S) */
void *map_jit_block(unsigned size)
{
    return malloc(size);
}

void unmap_jit_block(void *bufptr, unsigned size)
{
    (void)size;
    free(bufptr);
}

/* Minimal FatFs-backed libretro filestream implementation for gpSP */
struct RFILE {
    FIL fil;
};

static FATFS gba_fs;
static unsigned gba_open_files = 0;

RFILE *filestream_open(const char *path, unsigned mode, unsigned hints)
{
    (void)mode;
    (void)hints;
    if (!path || !path[0]) {
        return NULL;
    }
    if (gba_open_files == 0) {
        if (f_mount(&gba_fs, "0:", 1) != FR_OK) {
            f_mount(NULL, "0:", 0);
            return NULL;
        }
    }
    RFILE *rf = (RFILE *)malloc(sizeof(RFILE));
    if (!rf) {
        if (gba_open_files == 0) {
            f_mount(NULL, "0:", 0);
        }
        return NULL;
    }
    if (f_open(&rf->fil, path, FA_READ) != FR_OK) {
        free(rf);
        if (gba_open_files == 0) {
            f_mount(NULL, "0:", 0);
        }
        return NULL;
    }
    ++gba_open_files;
    return rf;
}

int filestream_close(RFILE *stream)
{
    if (!stream) {
        return -1;
    }
    f_close(&stream->fil);
    free(stream);
    if (gba_open_files > 0) {
        --gba_open_files;
        if (gba_open_files == 0) {
            f_mount(NULL, "0:", 0);
        }
    }
    return 0;
}

int64_t filestream_get_size(RFILE *stream)
{
    if (!stream) {
        return -1;
    }
    return (int64_t)f_size(&stream->fil);
}

int64_t filestream_seek(RFILE *stream, int64_t offset, int seek_position)
{
    if (!stream) {
        return -1;
    }
    FSIZE_t target = 0;
    if (seek_position == SEEK_SET) {
        target = (FSIZE_t)offset;
    } else if (seek_position == SEEK_CUR) {
        target = f_tell(&stream->fil) + (FSIZE_t)offset;
    } else if (seek_position == SEEK_END) {
        target = f_size(&stream->fil) + (FSIZE_t)offset;
    }
    return f_lseek(&stream->fil, target) == FR_OK ? 0 : -1;
}

int64_t filestream_read(RFILE *stream, void *s, int64_t len)
{
    if (!stream || !s || len < 0) {
        return -1;
    }
    uint8_t *dst = (uint8_t *)s;
    int64_t total = 0;
    while (total < len) {
        int64_t rem = len - total;
        UINT chunk = rem > 32768 ? 32768u : (UINT)rem;
        UINT got = 0;
        if (f_read(&stream->fil, dst + total, chunk, &got) != FR_OK || got == 0) {
            break;
        }
        total += got;
        tud_task();
        lcd_poll();
    }
    return total;
}

/* Input bridge from TRIMUI MODEL S buttons to gpSP libretro input_state_cb */
static uint16_t current_retropad = 0;
static uint16_t input_seen = 0;

static int16_t gba_input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    (void)index;
    if (port != 0 || device != RETRO_DEVICE_JOYPAD) {
        return 0;
    }
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
        return (int16_t)current_retropad;
    }
    return (current_retropad & (1u << id)) ? 1 : 0;
}

static uint16_t map_buttons_to_retropad(uint16_t buttons)
{
    uint16_t mask = 0;
    if (buttons & (1u << MS_BTN_UP))     mask |= (1u << RETRO_DEVICE_ID_JOYPAD_UP);
    if (buttons & (1u << MS_BTN_DOWN))   mask |= (1u << RETRO_DEVICE_ID_JOYPAD_DOWN);
    if (buttons & (1u << MS_BTN_LEFT))   mask |= (1u << RETRO_DEVICE_ID_JOYPAD_LEFT);
    if (buttons & (1u << MS_BTN_RIGHT))  mask |= (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT);
    if (buttons & (1u << MS_BTN_A))      mask |= (1u << RETRO_DEVICE_ID_JOYPAD_A);
    if (buttons & (1u << MS_BTN_B))      mask |= (1u << RETRO_DEVICE_ID_JOYPAD_B);
    if (buttons & (1u << MS_BTN_X))      mask |= (1u << RETRO_DEVICE_ID_JOYPAD_X);
    if (buttons & (1u << MS_BTN_Y))      mask |= (1u << RETRO_DEVICE_ID_JOYPAD_Y);
    if (buttons & (1u << MS_BTN_L))      mask |= (1u << RETRO_DEVICE_ID_JOYPAD_L);
    if (buttons & (1u << MS_BTN_R))      mask |= (1u << RETRO_DEVICE_ID_JOYPAD_R);
    if (buttons & (1u << MS_BTN_START))  mask |= (1u << RETRO_DEVICE_ID_JOYPAD_START);
    if (buttons & (1u << MS_BTN_SELECT)) mask |= (1u << RETRO_DEVICE_ID_JOYPAD_SELECT);
    return mask;
}

/* Runtime state */
static char sram_rom_path[ROM_PATH_SIZE];
static uint32_t sram_saved_crc;
static uint32_t frames, draws, frame_due_ms, frame_accum;
static uint32_t audio_in_accum, audio_out_accum;
static unsigned skipped_frames;
static bool gba_running;

/* 32768 Hz stereo -> 16000 Hz mono scratch buffers */
static s16 stereo_buf[640 * 2];
static int16_t mono_buf[320];

static bool load_optional_bios(void)
{
    static const char *const bios_paths[] = {
        "0:/bios/gba_bios.bin",
        "0:/Roms/gba/gba_bios.bin",
        "0:/gba_bios.bin",
    };
    for (unsigned i = 0; i < sizeof(bios_paths) / sizeof(bios_paths[0]); ++i) {
        if (load_bios((char *)bios_paths[i]) == 0 && bios_rom[0] == 0x18) {
            return true;
        }
    }
    memcpy(bios_rom, open_gba_bios_rom, sizeof(bios_rom));
    return false;
}

static uint32_t compute_gba_rom_crc(void)
{
    uint32_t crc = 0;
    uint32_t pages = (gamepak_size + 0x7FFFu) >> 15;
    if (pages > 32u) {
        pages = 32u;
    }
    for (uint32_t i = 0; i < pages; ++i) {
        u8 *page = memory_map_read[(0x08000000u >> 15) + i];
        if (page) {
            crc = rg_crc32(crc, page, 32u * 1024u);
        }
    }
    return crc;
}

bool model_s_gba_start(const char *path, char *reply, size_t size)
{
    model_s_gba_stop();

    gba_screen_pixels = (u16 *)calloc(1, GBA_SCREEN_BUFFER_SIZE);
    if (!gba_screen_pixels) {
        snprintf(reply, size, "game=error gba-fb\r\n");
        return false;
    }

#ifdef HAVE_DYNAREC
    rom_translation_cache = (u8 *)map_jit_block(ROM_TRANSLATION_CACHE_SIZE);
    ram_translation_cache = (u8 *)map_jit_block(RAM_TRANSLATION_CACHE_SIZE);
    if (rom_translation_cache && ram_translation_cache) {
        rom_translation_ptr = rom_translation_cache;
        ram_translation_ptr = ram_translation_cache;
        dynarec_enable = 1;
    } else {
        if (rom_translation_cache) {
            unmap_jit_block(rom_translation_cache, ROM_TRANSLATION_CACHE_SIZE);
            rom_translation_cache = NULL;
        }
        if (ram_translation_cache) {
            unmap_jit_block(ram_translation_cache, RAM_TRANSLATION_CACHE_SIZE);
            ram_translation_cache = NULL;
        }
        dynarec_enable = 0;
    }
#else
    dynarec_enable = 0;
#endif

    sound_freq_bits = 15; /* 32768 Hz */
    sound_frequency = 1u << sound_freq_bits;

    init_gamepak_buffer();
    if (!gamepak_buffer_count) {
        model_s_gba_stop();
        snprintf(reply, size, "game=error gba-mem\r\n");
        return false;
    }

    init_main();
    init_sound();

    bool used_external_bios = load_optional_bios();
    memset(gamepak_backup, 0xFF, sizeof(gamepak_backup));

    struct retro_game_info info;
    memset(&info, 0, sizeof(info));
    info.path = path;

    if (load_gamepak(&info, path, FEAT_AUTODETECT, FEAT_DISABLE, SERIAL_MODE_DISABLED) != 0) {
        model_s_gba_stop();
        snprintf(reply, size, "game=error gba-load\r\n");
        return false;
    }

    /* Close ROM file handle immediately when the entire ROM fits in RAM so FatFs stays unmounted */
    if (!gamepak_must_swap() && gamepak_file_large) {
        filestream_close(gamepak_file_large);
        gamepak_file_large = NULL;
    }

    if (used_external_bios && (gamepak_header_nonstandard || require_m1_hle_bios)) {
        memcpy(bios_rom, open_gba_bios_rom, sizeof(bios_rom));
    }

#ifdef HAVE_DYNAREC
    if (gamepak_mini_materialized && dynarec_enable) {
        dynarec_enable = 0;
        flush_dynarec_caches();
    }
#endif

    uint32_t crc = compute_gba_rom_crc();
    rom_file_set_crc(crc);

    strncpy(sram_rom_path, path, sizeof(sram_rom_path) - 1);
    sram_rom_path[sizeof(sram_rom_path) - 1] = 0;
    size_t sram_loaded = 0;
    if (rom_sram_load(sram_rom_path, gamepak_backup, GBA_BACKUP_SIZE, &sram_loaded)) {
        (void)sram_loaded;
    }
    sram_saved_crc = rg_crc32(0, gamepak_backup, GBA_BACKUP_SIZE);

    reset_gba();

    libretro_supports_bitmasks = true;
    libretro_supports_ff_override = false;
    retro_set_input_state(gba_input_state);

    current_retropad = 0;
    input_seen = 0;
    frames = 0;
    draws = 0;
    skipped_frames = 0;
    frame_due_ms = tusb_time_millis_api();
    frame_accum = 0;
    audio_in_accum = 0;
    audio_out_accum = 0;
    gba_running = true;

    speaker_pcm_start();
    snprintf(reply, size, "game=ok system=GBA crc=%08lx hz=%u drc=%d\r\n",
             (unsigned long)crc, (unsigned)GBA_FPS_TARGET, dynarec_enable);
    return true;
}

void model_s_gba_poll(uint16_t buttons)
{
    if (!gba_running) {
        return;
    }
    uint32_t now = tusb_time_millis_api();
    uint32_t queued = speaker_pcm_queued();
    audio_out_accum += GBA_AUDIO_OUT_RATE;
    unsigned out_count = audio_out_accum / GBA_FPS_TARGET;
    audio_out_accum %= GBA_FPS_TARGET;

    int32_t lag = (int32_t)(now - frame_due_ms);
    if (lag < 0 && queued >= out_count) {
        return;
    }
    if (lag > 100) {
        frame_due_ms = now;
        frame_accum = 0;
        lag = 0;
    }

    current_retropad = map_buttons_to_retropad(buttons);
    input_seen |= current_retropad;
    update_input();

    bool behind = (lag >= 24) || (queued < (out_count / 2u) && frames > 8u);
    if (behind && skipped_frames < 3u) {
        skip_next_frame = 1;
        ++skipped_frames;
    } else {
        skip_next_frame = 0;
        skipped_frames = 0;
    }

#ifdef HAVE_DYNAREC
    if (dynarec_enable) {
        execute_arm_translate(execute_cycles);
    } else
#endif
    {
        clear_gamepak_stickybits();
        execute_arm(execute_cycles);
    }

    if (!skip_next_frame) {
        lcd_poll();
        lcd_present_rgb565(gba_screen_pixels, GBA_SCREEN_WIDTH, GBA_SCREEN_HEIGHT, GBA_SCREEN_PITCH);
        ++draws;
    }

    /* Render GBA audio at 32768 Hz stereo and downsample to 16000 Hz mono */
    render_gbc_sound();
    audio_in_accum += sound_frequency;
    unsigned in_frames = audio_in_accum / GBA_FPS_TARGET;
    audio_in_accum %= GBA_FPS_TARGET;
    if (in_frames > 640u) {
        in_frames = 640u;
    }
    u32 got = sound_read_samples(stereo_buf, in_frames);
    if (got < in_frames) {
        memset(stereo_buf + got * 2u, 0, (in_frames - got) * 2u * sizeof(s16));
    }
    if (out_count > sizeof(mono_buf) / sizeof(mono_buf[0])) {
        out_count = sizeof(mono_buf) / sizeof(mono_buf[0]);
    }
    for (unsigned i = 0; i < out_count; ++i) {
        unsigned src = (i * in_frames) / out_count;
        int l = stereo_buf[src * 2u];
        int r = stereo_buf[src * 2u + 1u];
        mono_buf[i] = (int16_t)((l + r) >> 1);
    }
    speaker_pcm_submit(mono_buf, out_count);

    frame_accum += 1000u;
    frame_due_ms += frame_accum / GBA_FPS_TARGET;
    frame_accum %= GBA_FPS_TARGET;
    ++frames;
}

void model_s_gba_status(char *reply, size_t size)
{
    snprintf(reply, size, "game=running system=GBA frames=%lu drawn=%lu dac=%lu input=%04x under=%lu drc=%d\r\n",
             (unsigned long)frames, (unsigned long)draws, (unsigned long)speaker_samples(),
             (unsigned)input_seen, (unsigned long)speaker_pcm_underruns(), dynarec_enable);
}

void model_s_gba_save_sram(void)
{
    if (!gba_running || !sram_rom_path[0]) {
        return;
    }
    uint32_t crc = rg_crc32(0, gamepak_backup, GBA_BACKUP_SIZE);
    if (crc != sram_saved_crc && rom_sram_save(sram_rom_path, gamepak_backup, GBA_BACKUP_SIZE)) {
        sram_saved_crc = crc;
    }
}

void model_s_gba_stop(void)
{
    if (gba_running) {
        model_s_gba_save_sram();
        gba_running = false;
    }
    speaker_stop();
    memory_term();
#ifdef HAVE_DYNAREC
    if (rom_translation_cache) {
        unmap_jit_block(rom_translation_cache, ROM_TRANSLATION_CACHE_SIZE);
        rom_translation_cache = NULL;
        rom_translation_ptr = NULL;
    }
    if (ram_translation_cache) {
        unmap_jit_block(ram_translation_cache, RAM_TRANSLATION_CACHE_SIZE);
        ram_translation_cache = NULL;
        ram_translation_ptr = NULL;
    }
#endif
    if (gba_screen_pixels) {
        free(gba_screen_pixels);
        gba_screen_pixels = NULL;
    }
    sram_rom_path[0] = 0;
}

bool model_s_gba_state(const char *file, bool save)
{
    if (!gba_running) {
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc(GBA_STATE_MEM_SIZE);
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
        memset(buf, 0, GBA_STATE_MEM_SIZE);
        gba_save_state(buf);
        ok = fwrite(buf, GBA_STATE_MEM_SIZE, 1, fp) == 1;
    } else {
        if (fread(buf, GBA_STATE_MEM_SIZE, 1, fp) == 1) {
            ok = gba_load_state(buf);
            if (ok) {
                sound_frequency_changed();
                sound_flush_ring();
#ifdef HAVE_DYNAREC
                if (dynarec_enable) {
                    flush_dynarec_caches();
                }
#endif
            }
        }
    }
    fclose(fp);
    free(buf);
    return ok;
}
