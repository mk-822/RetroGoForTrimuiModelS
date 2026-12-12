#include "model_s_snes.h"
#include "model_s_audio.h"
#include "model_s_buttons.h"
#include "model_s_lcd.h"
#include "rom_files.h"
#include "rg_system.h"
#include "snes9x_port.h"
#include "tusb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool overclock_cycles = false;
bool reduce_sprite_flicker = false;
int one_c = 6, slow_one_c = 8, two_c = 12;
char *rom_filename = NULL;

enum { VIDEO_PITCH = SNES_WIDTH, VIDEO_LINES = SNES_HEIGHT_EXTENDED + 1, MAX_AUDIO = 320, SNES_SRAM_MAX = 0x20000 };
static uint16_t screens[2][VIDEO_PITCH * VIDEO_LINES] __attribute__((aligned(32)));
static uint8_t depth[2][VIDEO_PITCH * VIDEO_LINES] __attribute__((aligned(32)));
static int16_t pcm[2 * MAX_AUDIO];
static bool sound_initialized;
static unsigned skipped_frames;
static uint32_t frame_due_ms;
static uint32_t frame_accum;
static char sram_rom_path[ROM_PATH_SIZE];
static uint32_t sram_saved_crc;
static uint16_t pad, input_seen;
static uint32_t frames, draws;

void S9xInitDisplay(void)
{
    GFX.Pitch = VIDEO_PITCH * sizeof(uint16_t);
    GFX.ZPitch = VIDEO_PITCH;
    GFX.Screen = (uint8_t *)screens[0];
    GFX.SubScreen = (uint8_t *)screens[1];
    GFX.ZBuffer = depth[0];
    GFX.SubZBuffer = depth[1];
}

void S9xDeinitDisplay(void)
{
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
        .SoundPlaybackRate = SPEAKER_SAMPLE_RATE,
        .APUEnabled = true,
        .NextAPUEnabled = true,
        .InterpolatedSound = true,
    };
    S9xInitDisplay();
    if (!S9xInitMemory() || !S9xInitAPU() ||
        (!sound_initialized && !S9xInitSound())) {
        free(rom);
        model_s_snes_stop();
        snprintf(reply, size, "game=error SNES-init\r\n");
        return false;
    }
    sound_initialized = true;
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
    S9xSetPlaybackRate(SPEAKER_SAMPLE_RATE);
    frames = draws = pad = input_seen = 0;
    skipped_frames = 0;
    frame_due_ms = tusb_time_millis_api();
    frame_accum = 0;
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
    unsigned count = fps == 50u ? 320u : 266u;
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
    pad = 0;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        if (buttons & (1u << i)) {
            pad |= map[i];
        }
    }
    input_seen |= pad;
    bool behind = (lag >= 8) || (queued < count && frames > 4u);
    if ((behind || lcd_frame_pending()) && skipped_frames < 3u) {
        IPPU.RenderThisFrame = false;
        ++skipped_frames;
    } else {
        IPPU.RenderThisFrame = true;
        skipped_frames = 0;
    }
    bool draw = IPPU.RenderThisFrame;
    S9xMainLoop();
    if (draw) {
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
            lcd_present_rgb565(screens[0], width, height, pitch);
            ++draws;
        }
    }
    S9xMixSamples(pcm, (int32_t)(2 * count));
    for (unsigned i = 0; i < count; ++i) {
        pcm[i] = (int16_t)(((int)pcm[2 * i] + pcm[2 * i + 1]) / 2);
    }
    speaker_pcm_submit(pcm, count);
    frame_accum += 1000u;
    frame_due_ms += frame_accum / fps;
    frame_accum %= fps;
    ++frames;
}

void model_s_snes_status(char *reply, size_t size)
{
    snprintf(reply, size, "game=running system=SNES frames=%lu drawn=%lu dac=%lu input=%04x under=%lu\r\n",
             (unsigned long)frames, (unsigned long)draws, (unsigned long)speaker_samples(),
             (unsigned)input_seen, (unsigned long)speaker_pcm_underruns());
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
    sram_rom_path[0] = 0;
}

static const uint32_t snes_state_magic = 0x35303953u; // S905

bool model_s_snes_state(const char *file, bool save)
{
    FILE *fp = fopen(file, save ? "wb" : "rb");
    if (!fp) {
        return false;
    }
    bool ok = true;
    if (save) {
        S9xPackStatus();
        S9xAPUPackStatus();
        S9xUpdateRTC();
        S9xSRTCPreSaveState();
        SA1.Registers.PC = (uint16_t)(SA1.PC - SA1.PCBase);
        S9xSA1PackStatus();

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
        ok = ok && fwrite(&APU, sizeof(APU), 1, fp) == 1;
        ok = ok && fwrite(&IAPU, sizeof(IAPU), 1, fp) == 1;
        ok = ok && fwrite(IAPU.RAM, 0x10000, 1, fp) == 1;
        ok = ok && fwrite(&SoundData, sizeof(SoundData), 1, fp) == 1;
        ok = ok && fwrite(&SA1, sizeof(SA1), 1, fp) == 1;
        ok = ok && fwrite(&s7r, sizeof(s7r), 1, fp) == 1;
        ok = ok && fwrite(&rtc_f9, sizeof(rtc_f9), 1, fp) == 1;
    } else {
        uint32_t magic = 0;
        uint8_t *iapu_ram = IAPU.RAM;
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
            ok = ok && fread(&APU, sizeof(APU), 1, fp) == 1;
            ok = ok && fread(&IAPU, sizeof(IAPU), 1, fp) == 1;
            ok = ok && fread(iapu_ram, 0x10000, 1, fp) == 1;
            ok = ok && fread(&SoundData, sizeof(SoundData), 1, fp) == 1;
            ok = ok && fread(&sa1_state, sizeof(sa1_state), 1, fp) == 1;
            ok = ok && fread(&s7r, sizeof(s7r), 1, fp) == 1;
            ok = ok && fread(&rtc_f9, sizeof(rtc_f9), 1, fp) == 1;
        }
        if (ok) {
            ptrdiff_t iapu_offset = iapu_ram - IAPU.RAM;
            IAPU.PC += iapu_offset;
            IAPU.DirectPage += iapu_offset;
            IAPU.WaitAddress1 = NULL;
            IAPU.WaitAddress2 = NULL;
            IAPU.RAM = iapu_ram;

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
            S9xAPUUnpackStatus();
            S9xFixSoundAfterSnapshotLoad();
            for (unsigned i = 0; i < NUM_CHANNELS; ++i) {
                SoundData.channels[i].block = SoundData.channels[i].decoded;
            }
            ICPU.ShiftedPB = ICPU.Registers.PB << 16;
            ICPU.ShiftedDB = ICPU.Registers.DB << 16;
            S9xSetPCBase(ICPU.ShiftedPB + ICPU.Registers.PC);
            S9xUnpackStatus();
            S9xFixCycles();
            S9xReschedule();
        }
    }
    fclose(fp);
    return ok;
}
