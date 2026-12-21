#include "ff.h"
#include "model_s_snes.h"
#include "model_s_audio.h"
#include "model_s_buttons.h"
#include "model_s_lcd.h"
#include "rom_files.h"
#include "rg_system.h"
#include "snes9x_port.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool overclock_cycles = false;
bool reduce_sprite_flicker = false;
int one_c = 6, slow_one_c = 8, two_c = 12;
char *rom_filename = NULL;

enum {
    VIDEO_PITCH = SNES_WIDTH,
    VIDEO_LINES = SNES_HEIGHT_EXTENDED + 1,
    VIDEO_SAFETY = 32,
    VIDEO_ALLOC_BYTES = (SNES_WIDTH * 2) * VIDEO_LINES * 2 + VIDEO_SAFETY,
    VIDEO_Z_ALLOC_BYTES = (SNES_WIDTH * 2) * VIDEO_LINES + VIDEO_SAFETY,
    SNES_APU_RATE = 32000,
    APU_STEREO_CAP = 4096,
    SNES_SRAM_MAX = 0x20000
};

static int16_t apu_stereo[APU_STEREO_CAP];
static int16_t mono_out[APU_STEREO_CAP / 4];
static bool have_carry;
static int32_t carry_lr;
static unsigned skipped_frames;
static uint32_t rendered_ticks, skipped_ticks, blit_ticks, replaced;
static uint32_t audible_samples;
static char sram_rom_path[ROM_PATH_SIZE];
static uint32_t sram_saved_crc;
static uint16_t pad, input_seen;
static uint32_t frames, draws;
static uint32_t current_rom_crc;
extern int snes_dsp_mode;

enum { SNES_DSP_PREF_MAX = 256 };
static const char snes_dsp_pref_path[] = "0:/RGSNDSP.BIN";
static const uint32_t snes_dsp_pref_magic = 0x32504453; // SDP2

struct SnesDspPrefEntry {
    uint32_t crc;
    uint8_t mode;
    uint8_t reserved[3];
};

struct SnesDspPrefFile {
    uint32_t magic;
    uint32_t count;
    struct SnesDspPrefEntry entries[SNES_DSP_PREF_MAX];
    uint32_t crc;
};

static bool load_dsp_pref_table(struct SnesDspPrefFile *tbl)
{
    memset(tbl, 0, sizeof(*tbl));
    FATFS volume;
    FIL file;
    bool ok = false;
    if (f_mount(&volume, "0:", 1) == FR_OK && f_open(&file, snes_dsp_pref_path, FA_READ) == FR_OK) {
        UINT n = 0;
        if (f_read(&file, tbl, sizeof(*tbl), &n) == FR_OK && n == sizeof(*tbl) &&
            tbl->magic == snes_dsp_pref_magic && tbl->count <= SNES_DSP_PREF_MAX &&
            tbl->crc == rg_crc32(0, (const uint8_t *)tbl, offsetof(struct SnesDspPrefFile, crc))) {
            ok = true;
        }
        f_close(&file);
    }
    f_mount(NULL, "0:", 0);
    if (!ok) {
        memset(tbl, 0, sizeof(*tbl));
        tbl->magic = snes_dsp_pref_magic;
    }
    return ok;
}

static unsigned load_sound_pref_for_crc(uint32_t rom_crc, unsigned default_mode)
{
    struct SnesDspPrefFile *tbl = malloc(sizeof(*tbl));
    if (!tbl) {
        return default_mode;
    }
    unsigned mode = default_mode;
    if (load_dsp_pref_table(tbl)) {
        for (uint32_t i = 0; i < tbl->count; ++i) {
            if (tbl->entries[i].crc == rom_crc && tbl->entries[i].mode < SNES_SOUND_COUNT) {
                mode = tbl->entries[i].mode;
                break;
            }
        }
    }
    free(tbl);
    return mode;
}

unsigned model_s_snes_sound_mode(void)
{
    return (unsigned)snes_dsp_mode < SNES_SOUND_COUNT ? (unsigned)snes_dsp_mode : SNES_SOUND_FAST_16K;
}

void model_s_snes_set_sound_mode(unsigned mode)
{
    if (mode < SNES_SOUND_COUNT) {
        snes_dsp_mode = (int)mode;
    }
}

bool model_s_snes_save_sound_pref(void)
{
    if (!current_rom_crc) {
        return true;
    }
    struct SnesDspPrefFile *tbl = malloc(sizeof(*tbl));
    if (!tbl) {
        return false;
    }
    load_dsp_pref_table(tbl);
    uint32_t idx = tbl->count;
    for (uint32_t i = 0; i < tbl->count; ++i) {
        if (tbl->entries[i].crc == current_rom_crc) {
            idx = i;
            break;
        }
    }
    if (idx == tbl->count) {
        if (tbl->count < SNES_DSP_PREF_MAX) {
            ++tbl->count;
        } else {
            memmove(&tbl->entries[0], &tbl->entries[1], (SNES_DSP_PREF_MAX - 1) * sizeof(tbl->entries[0]));
            idx = SNES_DSP_PREF_MAX - 1;
        }
    }
    tbl->entries[idx].crc = current_rom_crc;
    tbl->entries[idx].mode = (uint8_t)model_s_snes_sound_mode();
    memset(tbl->entries[idx].reserved, 0, sizeof(tbl->entries[idx].reserved));
    tbl->magic = snes_dsp_pref_magic;
    tbl->crc = rg_crc32(0, (const uint8_t *)tbl, offsetof(struct SnesDspPrefFile, crc));

    FATFS volume;
    FIL file;
    bool ok = false;
    if (f_mount(&volume, "0:", 1) == FR_OK &&
        f_open(&file, snes_dsp_pref_path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        UINT n = 0;
        ok = f_write(&file, tbl, sizeof(*tbl), &n) == FR_OK && n == sizeof(*tbl);
        if (f_close(&file) != FR_OK) {
            ok = false;
        }
    }
    f_mount(NULL, "0:", 0);
    free(tbl);
    return ok;
}

static void snes_audio_callback(void)
{
    S9xFinalizeSamples();
    int32_t avail = S9xGetSampleCount();
    if (avail <= 0) {
        return;
    }
    while (avail > 0) {
        uint32_t chunk = (uint32_t)avail > APU_STEREO_CAP ? APU_STEREO_CAP : (uint32_t)avail;
        chunk &= ~1u;
        if (!chunk) {
            break;
        }
        S9xMixSamples(apu_stereo, chunk);
        avail -= (int32_t)chunk;

        unsigned out_n = 0;
        for (uint32_t i = 0; i < chunk; i += 2u) {
            int32_t lr = (int32_t)apu_stereo[i] + (int32_t)apu_stereo[i + 1u];
            if (!have_carry) {
                carry_lr = lr;
                have_carry = true;
            } else {
                int sample = (carry_lr + lr) >> 2;
                mono_out[out_n++] = (int16_t)sample;
                audible_samples += (unsigned)(sample + 10) > 20u;
                have_carry = false;
            }
        }
        if (out_n > 0) {
            speaker_pcm_submit(mono_out, out_n);
        }
    }
}

void S9xInitDisplay(void)
{
    S9xDeinitDisplay();
    GFX.Pitch = VIDEO_PITCH * sizeof(uint16_t);
    GFX.ZPitch = VIDEO_PITCH;
    GFX.Screen_buffer = (uint8_t *)calloc(1, VIDEO_ALLOC_BYTES);
    GFX.SubScreen_buffer = (uint8_t *)calloc(1, VIDEO_ALLOC_BYTES);
    GFX.ZBuffer_buffer = (uint8_t *)calloc(1, VIDEO_Z_ALLOC_BYTES);
    GFX.SubZBuffer_buffer = (uint8_t *)calloc(1, VIDEO_Z_ALLOC_BYTES);
    if (GFX.Screen_buffer && GFX.SubScreen_buffer && GFX.ZBuffer_buffer && GFX.SubZBuffer_buffer) {
        GFX.Screen = GFX.Screen_buffer + VIDEO_SAFETY;
        GFX.SubScreen = GFX.SubScreen_buffer + VIDEO_SAFETY;
        GFX.ZBuffer = GFX.ZBuffer_buffer + VIDEO_SAFETY;
        GFX.SubZBuffer = GFX.SubZBuffer_buffer + VIDEO_SAFETY;
        GFX.Delta = (GFX.SubScreen - GFX.Screen) >> 1;
    }
}

void S9xDeinitDisplay(void)
{
    free(GFX.Screen_buffer);
    free(GFX.SubScreen_buffer);
    free(GFX.ZBuffer_buffer);
    free(GFX.SubZBuffer_buffer);
    GFX.Screen = GFX.Screen_buffer = NULL;
    GFX.SubScreen = GFX.SubScreen_buffer = NULL;
    GFX.ZBuffer = GFX.ZBuffer_buffer = NULL;
    GFX.SubZBuffer = GFX.SubZBuffer_buffer = NULL;
}

uint32_t S9xReadJoypad(int32_t port)
{
    return port == 0 ? pad : 0;
}

bool S9xReadMousePosition(int32_t which, int32_t *x, int32_t *y, uint32_t *buttons)
{
    (void)which; (void)x; (void)y; (void)buttons;
    return false;
}

bool S9xReadSuperScopePosition(int32_t *x, int32_t *y, uint32_t *buttons)
{
    (void)x; (void)y; (void)buttons;
    return false;
}

bool JustifierOffscreen(void)
{
    return true;
}

void JustifierButtons(uint32_t *buttons)
{
    (void)buttons;
}

static bool header_checksum_ok(const uint8_t *hdr)
{
    uint16_t comp = (uint16_t)(hdr[0x1c] | (hdr[0x1d] << 8));
    uint16_t sum = (uint16_t)(hdr[0x1e] | (hdr[0x1f] << 8));
    return (uint16_t)(comp + sum) == 0xffffu && sum != 0;
}

static bool deinterleave_hirom_if_needed(uint8_t *rom, size_t length)
{
    size_t hdr_off = (length & 0x7ffu) == 512u ? 512u : 0u;
    size_t body_len = length - hdr_off;
    if (body_len < 0x10000u || (body_len & 0xffffu) != 0) {
        return false;
    }
    uint8_t *body = rom + hdr_off;
    const uint8_t *lo = body + 0x7fc0u;
    const uint8_t *hi = body + 0xffc0u;
    uint8_t lo_mode = lo[0x15] & ~0x10u;
    uint8_t hi_mode = hi[0x15] & ~0x10u;
    bool lo_is_hirom = (lo_mode == 0x21u || lo_mode == 0x25u) && header_checksum_ok(lo);
    bool hi_is_hirom = (hi_mode == 0x21u || hi_mode == 0x25u) && header_checksum_ok(hi);
    if (!lo_is_hirom || hi_is_hirom) {
        return false;
    }
    uint8_t *tmp = malloc(body_len);
    if (!tmp) {
        return false;
    }
    size_t nblocks = body_len >> 16;
    for (size_t i = 0; i < nblocks; ++i) {
        memcpy(tmp + (2 * i + 1) * 0x8000u, body + i * 0x8000u, 0x8000u);
        memcpy(tmp + (2 * i) * 0x8000u, body + (nblocks + i) * 0x8000u, 0x8000u);
    }
    memcpy(body, tmp, body_len);
    free(tmp);
    return true;
}

bool model_s_snes_start(const char *path, char *reply, size_t size)
{
    size_t length;
    uint8_t *rom = rom_file_load(path, &length, reply, size);
    if (!rom) {
        return false;
    }
    uint32_t crc = rom_file_crc();
    deinterleave_hirom_if_needed(rom, length);

    Settings = (SSettings){
        .CyclesPercentage = 100,
        .H_Max = SNES_CYCLES_PER_SCANLINE,
        .HBlankStart = (256 * SNES_CYCLES_PER_SCANLINE) / SNES_HCOUNTER_MAX,
        .FrameTimePAL = 20000,
        .FrameTimeNTSC = 16667,
        .ControllerOption = SNES_JOYPAD,
        .SoundPlaybackRate = SNES_APU_RATE,
        .SoundInputRate = SNES_APU_RATE,
        .SoundSync = false,
        .APUEnabled = true,
        .NextAPUEnabled = true,
        .InterpolatedSound = true,
        .DisableSoundEcho = false,
    };
    S9xInitDisplay();
    if (!GFX.Screen || !S9xInitMemory() || !S9xInitAPU() || !S9xInitSound(32, 0)) {
        free(rom);
        model_s_snes_stop();
        snprintf(reply, size, "game=error SNES-init\r\n");
        return false;
    }
    S9xSetSamplesAvailableCallback(snes_audio_callback);
    if (!S9xInitGFX() || length < 32768 || length > MAX_ROM_SIZE + 512u) {
        free(rom);
        model_s_snes_stop();
        snprintf(reply, size, "game=error SNES-size\r\n");
        return false;
    }
    struct retro_game_info game = {
        .path = path,
        .data = rom,
        .size = length,
    };
    bool loaded = LoadROM(&game);
    free(rom);
    if (!loaded || !speaker_pcm_start()) {
        model_s_snes_stop();
        snprintf(reply, size, "game=error SNES-load\r\n");
        return false;
    }
    if (Settings.SA1 && Memory.SRAMMask == 0u) {
        /* SA-1 cartridges always provide BW-RAM even when cartridge SRAMSize == 0 */
        Memory.SRAMMask = 0xffffu;
    }
    S9xClearSamples();
    sram_rom_path[0] = 0;
    if (Memory.SRAM && Memory.SRAMSize > 0) {
        size_t sram_bytes = (size_t)Memory.SRAMMask + 1u;
        if (sram_bytes > SNES_SRAM_MAX) {
            sram_bytes = SNES_SRAM_MAX;
        }
        memset(Memory.SRAM, 0, SNES_SRAM_MAX);
        rom_sram_load(path, Memory.SRAM, sram_bytes, NULL);
        sram_saved_crc = rg_crc32(0, Memory.SRAM, sram_bytes);
        snprintf(sram_rom_path, sizeof(sram_rom_path), "%s", path);
    }
    current_rom_crc = crc;
    snes_dsp_mode = (int)load_sound_pref_for_crc(crc, SNES_SOUND_ACC_16K);
    frames = draws = pad = input_seen = 0;
    have_carry = false;
    carry_lr = 0;
    skipped_frames = 0;
    rendered_ticks = skipped_ticks = blit_ticks = replaced = 0;
    audible_samples = 0;
    snprintf(reply, size, "game=ok system=SNES crc=%08lx hz=%d\r\n",
             (unsigned long)crc, (int)Memory.ROMFramesPerSecond);
    return true;
}

void model_s_snes_poll(uint16_t buttons)
{
    static const uint16_t map[BUTTON_COUNT] = {
        [BUTTON_UP] = SNES_UP_MASK, [BUTTON_DOWN] = SNES_DOWN_MASK,
        [BUTTON_LEFT] = SNES_LEFT_MASK, [BUTTON_RIGHT] = SNES_RIGHT_MASK,
        [BUTTON_A] = SNES_A_MASK, [BUTTON_B] = SNES_B_MASK,
        [BUTTON_X] = SNES_X_MASK, [BUTTON_Y] = SNES_Y_MASK,
        [BUTTON_L] = SNES_TL_MASK, [BUTTON_R] = SNES_TR_MASK,
        [BUTTON_START] = SNES_START_MASK, [BUTTON_SELECT] = SNES_SELECT_MASK,
    };
    unsigned fps = Memory.ROMFramesPerSecond == 50 ? 50u : 60u;
    unsigned count = SPEAKER_SAMPLE_RATE / fps;
    unsigned queued = speaker_pcm_queued();
    // The half-frame margin covers short bursts during scene transitions.
    unsigned margin = count / 2u;
    if (queued >= 3u * count + margin) {
        return;
    }
    pad = 0;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        if (buttons & (1u << i)) {
            pad |= map[i];
        }
    }
    input_seen |= pad;
    // The PCM queue already paces emulation. A separate 60 Hz deadline drifts
    // against the APU and can keep skipping even with a full queue.
    // Recheck every frame. Skip once when a frame of headroom is lost,
    // and allow consecutive skips only when two frames are lost.
    bool low = queued < 2u * count + margin;
    unsigned skip_limit = queued < count + margin ? 2u : 1u;
    bool draw = !frames || !low || skipped_frames >= skip_limit;
    skipped_frames = draw ? 0 : skipped_frames + 1;
    IPPU.RenderThisFrame = draw;
    uint32_t start = speaker_samples();
    S9xMainLoop();
    snes_audio_callback();
    uint32_t core_end = speaker_samples();
    if (draw) {
        rendered_ticks += core_end - start;
    } else {
        skipped_ticks += core_end - start;
    }
    if (draw && GFX.Screen) {
        lcd_poll();
        unsigned width = (unsigned)IPPU.RenderedScreenWidth;
        unsigned height = (unsigned)IPPU.RenderedScreenHeight;
        unsigned pitch = GFX.Pitch >> 1;
        if (width > VIDEO_PITCH) {
            width = VIDEO_PITCH;
        }
        if (height > VIDEO_LINES) {
            height = VIDEO_LINES;
        }
        if (width && height && pitch && ((height - 1) * pitch + width <= VIDEO_PITCH * VIDEO_LINES)) {
            if (lcd_frame_pending()) {
                ++replaced;
            }
            lcd_present_rgb565((const uint16_t *)(const void *)GFX.Screen, width, height, pitch);
            blit_ticks += speaker_samples() - core_end;
            ++draws;
        }
    }
    ++frames;
}

void model_s_snes_perf(char *reply, size_t size)
{
    // Cumulative DAC sample periods, so host polling never resets the counters.
    snprintf(reply, size, "core=%lu skip=%lu blit=%lu replaced=%lu q=%u signal=%lu\r\n",
             (unsigned long)rendered_ticks, (unsigned long)skipped_ticks,
             (unsigned long)blit_ticks, (unsigned long)replaced, speaker_pcm_queued(),
             (unsigned long)audible_samples);
}

void model_s_snes_status(char *reply, size_t size)
{
    static const char *const dsp_names[] = {"fast16k", "acc16k", "acc32k"};
    snprintf(reply, size, "game=running system=SNES frames=%lu drawn=%lu dac=%lu input=%04x under=%lu dsp=%s\r\n",
             (unsigned long)frames, (unsigned long)draws, (unsigned long)speaker_samples(),
             (unsigned)input_seen, (unsigned long)speaker_pcm_underruns(),
             dsp_names[model_s_snes_sound_mode()]);
}

void model_s_snes_save_sram(void)
{
    if (!Memory.SRAM || !Memory.SRAMSize || !sram_rom_path[0]) {
        return;
    }
    size_t sram_bytes = (size_t)Memory.SRAMMask + 1u;
    if (sram_bytes > SNES_SRAM_MAX) {
        sram_bytes = SNES_SRAM_MAX;
    }
    uint32_t crc = rg_crc32(0, Memory.SRAM, sram_bytes);
    if (crc != sram_saved_crc && rom_sram_save(sram_rom_path, Memory.SRAM, sram_bytes)) {
        sram_saved_crc = crc;
    }
}

void model_s_snes_stop(void)
{
    model_s_snes_save_sram();
    speaker_stop();
    S9xDeinitGFX();
    S9xDeinitAPU();
    S9xDeinitMemory();
    S9xDeinitDisplay();
    sram_rom_path[0] = 0;
}

static const uint32_t snes_state_magic = 0x36303953u; // S906 (Blargg APU)

bool model_s_snes_state(const char *file, bool save)
{
    uint8_t *apu_buf = (uint8_t *)malloc(SPC_SAVE_STATE_BLOCK_SIZE);
    if (!apu_buf) {
        return false;
    }
    FILE *fp = fopen(file, save ? "wb" : "rb");
    if (!fp) {
        free(apu_buf);
        return false;
    }
    bool ok = true;
    if (save) {
        S9xPackStatus();
        S9xUpdateRTC();
        S9xSRTCPreSaveState();
        SA1.Registers.PC = (uint16_t)(SA1.PC - SA1.PCBase);
        S9xSA1PackStatus();
        S9xAPUSaveState(apu_buf);

        uint32_t magic = snes_state_magic;
        ok = ok && fwrite(&magic, sizeof(magic), 1, fp) == 1;
        ok = ok && fwrite(&CPU, sizeof(CPU), 1, fp) == 1;
        ok = ok && fwrite(&ICPU, sizeof(ICPU), 1, fp) == 1;
        ok = ok && fwrite(&PPU, sizeof(PPU), 1, fp) == 1;
        ok = ok && fwrite(&DMA, sizeof(DMA), 1, fp) == 1;
        ok = ok && fwrite(Memory.VRAM, 0x10000, 1, fp) == 1;
        ok = ok && fwrite(Memory.RAM, 0x20000, 1, fp) == 1;
        ok = ok && fwrite(Memory.SRAM, 0x20000, 1, fp) == 1;
        ok = ok && fwrite(Memory.FillRAM, 0x8000, 1, fp) == 1;
        ok = ok && fwrite(apu_buf, SPC_SAVE_STATE_BLOCK_SIZE, 1, fp) == 1;
        ok = ok && fwrite(&SA1, sizeof(SA1), 1, fp) == 1;
        ok = ok && fwrite(&s7r, sizeof(s7r), 1, fp) == 1;
        ok = ok && fwrite(&rtc_f9, sizeof(rtc_f9), 1, fp) == 1;
    } else {
        uint32_t magic = 0;
        uint32_t sa1_old_flags = SA1.Flags;
        SSA1 sa1_state;

        ok = ok && fread(&magic, sizeof(magic), 1, fp) == 1 && magic == snes_state_magic;
        if (ok) {
            S9xReset();
            ok = ok && fread(&CPU, sizeof(CPU), 1, fp) == 1;
            ok = ok && fread(&ICPU, sizeof(ICPU), 1, fp) == 1;
            ok = ok && fread(&PPU, sizeof(PPU), 1, fp) == 1;
            ok = ok && fread(&DMA, sizeof(DMA), 1, fp) == 1;
            ok = ok && fread(Memory.VRAM, 0x10000, 1, fp) == 1;
            ok = ok && fread(Memory.RAM, 0x20000, 1, fp) == 1;
            ok = ok && fread(Memory.SRAM, 0x20000, 1, fp) == 1;
            ok = ok && fread(Memory.FillRAM, 0x8000, 1, fp) == 1;
            ok = ok && fread(apu_buf, SPC_SAVE_STATE_BLOCK_SIZE, 1, fp) == 1;
            ok = ok && fread(&sa1_state, sizeof(sa1_state), 1, fp) == 1;
            ok = ok && fread(&s7r, sizeof(s7r), 1, fp) == 1;
            ok = ok && fread(&rtc_f9, sizeof(rtc_f9), 1, fp) == 1;
        }
        if (ok) {
            S9xAPULoadState(apu_buf);
            S9xClearSamples();
            have_carry = false;

            SA1.Flags               = sa1_state.Flags;
            SA1.NMIActive           = sa1_state.NMIActive;
            SA1.IRQActive           = sa1_state.IRQActive;
            SA1.WaitingForInterrupt = sa1_state.WaitingForInterrupt;
            SA1.op1                 = sa1_state.op1;
            SA1.op2                 = sa1_state.op2;
            SA1.arithmetic_op       = sa1_state.arithmetic_op;
            SA1.sum                 = sa1_state.sum;
            SA1.overflow            = sa1_state.overflow;
            memcpy(&SA1.Registers, &sa1_state.Registers, sizeof(SA1.Registers));

            S9xFixSA1AfterSnapshotLoad();
            SA1.Flags |= sa1_old_flags & TRACE_FLAG;

            FixROMSpeed();
            IPPU.ColorsChanged = true;
            IPPU.OBJChanged = true;
            CPU.InDMA = false;
            CPU.WaitAddress = NULL;
            CPU.PCAtOpcodeStart = NULL;
            S9xFixColourBrightness();
            ICPU.ShiftedPB = ICPU.Registers.PB << 16;
            ICPU.ShiftedDB = ICPU.Registers.DB << 16;
            S9xSetPCBase(ICPU.ShiftedPB + ICPU.Registers.PC);
            S9xUnpackStatus();
            S9xFixCycles();
            S9xReschedule();
        }
    }
    fclose(fp);
    free(apu_buf);
    return ok;
}
