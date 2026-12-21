#include "model_s_nes.h"
#include "model_s_audio.h"
#include "model_s_buttons.h"
#include "model_s_lcd.h"
#include "map069.h"
#include "rg_system.h"
#include "rom_files.h"
#include "nofrendo.h"
#include "nes/state.h"

static uint32_t palette[256];
static uint8_t indexed[NES_SCREEN_PITCH * NES_SCREEN_HEIGHT] __attribute__((aligned(4)));
static nes_t *core;
static char sram_rom_path[ROM_PATH_SIZE];
static uint32_t sram_saved_crc;
static uint32_t frames, drawn, rom_crc, last_vblank;
static unsigned input_seen, base_audio_seen;
static bool needs_present;

static unsigned nes_keys(uint16_t buttons)
{
    static const uint8_t pad[BUTTON_COUNT] = {
        [BUTTON_UP] = NES_PAD_UP, [BUTTON_DOWN] = NES_PAD_DOWN,
        [BUTTON_LEFT] = NES_PAD_LEFT, [BUTTON_RIGHT] = NES_PAD_RIGHT,
        [BUTTON_A] = NES_PAD_A, [BUTTON_B] = NES_PAD_B,
        [BUTTON_START] = NES_PAD_START, [BUTTON_SELECT] = NES_PAD_SELECT
    };
    unsigned result = 0;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        if (buttons & (1u << i)) {
            result |= pad[i];
        }
    }
    return result;
}

static void display_frame(void)
{
    lcd_present_indexed(NES_SCREEN_GETPTR(indexed, 0, 0), NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT,
                        NES_SCREEN_PITCH, palette, core->overscan);
}

static bool valid_ines(const uint8_t *file, size_t size)
{
    if (size < 16 || memcmp(file, "NES\x1a", 4) != 0 || !file[4] || (file[7] & 0x0c) == 8) {
        return false;
    }
    size_t trainer = file[6] & 4 ? 512 : 0;
    return size >= 16 + trainer + file[4] * 16384u + file[5] * 8192u;
}

bool model_s_nes_start(const char *path, char *reply, size_t size)
{
    if (!core) {
        speaker_stop();
        size_t length = 0;
        uint8_t *data = rom_file_load(path, &length, reply, size);
        if (!data) {
            return false;
        }
        if (!valid_ines(data, length)) {
            free(data);
            snprintf(reply, size, "game=error iNES\r\n");
            return false;
        }
        rom_crc = rom_file_crc();
        core = nes_init(SYS_DETECT, SPEAKER_SAMPLE_RATE, false, NULL);
        if (!core) {
            free(data);
            snprintf(reply, size, "game=error core-init\r\n");
            return false;
        }
        rom_t *cart = rom_loadmem(data, length);
        if (cart) {
            cart->free_data_ptr = true;
        } else {
            free(data);
        }
        int result = nes_insertcart(cart);
        if (result < 0) {
            core = NULL;
            snprintf(reply, size, "game=error cartridge=%d\r\n", result);
            return false;
        }
        sram_rom_path[0] = 0;
        if (core->cart->battery && core->cart->prg_ram && core->cart->prg_ram_banks > 0) {
            size_t sram_bytes = (size_t)core->cart->prg_ram_banks * 8192u;
            rom_sram_load(path, core->cart->prg_ram, sram_bytes, NULL);
            sram_saved_crc = rg_crc32(0, core->cart->prg_ram, sram_bytes);
            snprintf(sram_rom_path, sizeof(sram_rom_path), "%s", path);
        }
        uint8_t *colors = nofrendo_buildpalette(NES_PALETTE_PVM, 24);
        if (!colors || !speaker_pcm_start()) {
            free(colors);
            model_s_nes_stop();
            snprintf(reply, size, "game=error output-init\r\n");
            return false;
        }
        for (unsigned i = 0; i < 256; ++i) {
            palette[i] = ((uint32_t)colors[3 * i] << 16) | ((uint32_t)colors[3 * i + 1] << 8) | colors[3 * i + 2];
        }
        free(colors);
        ppu_setopt(PPU_LIMIT_SPRITES, 1);
        nes_setvidbuf(indexed);
        frames = drawn = input_seen = base_audio_seen = 0;
        last_vblank = lcd_vblanks();
        needs_present = false;
    }
    snprintf(reply, size, "game=ok mapper=%d crc=%08lx hz=%d\r\n",
             core->cart->mapper_number, (unsigned long)rom_crc, core->refresh_rate);
    return true;
}

bool model_s_nes_running(void)
{
    return core != NULL;
}

void model_s_nes_poll(uint16_t buttons)
{
    if (!core) {
        return;
    }
    uint32_t vblank = lcd_vblanks();
    if (needs_present && vblank != last_vblank) {
        display_frame();
        needs_present = false;
        last_vblank = vblank;
        ++drawn;
    }
    unsigned count = (unsigned)core->apu->samples_per_frame;
    if (speaker_pcm_queued() >= 2 * count) {
        return;
    }
    unsigned pad = nes_keys(buttons);
    input_seen |= pad;
    input_update(0, (int)pad);
    nes_emulate(true);
    const apu_t *apu = core->apu;
    base_audio_seen |= (apu->rectangle[0].output_vol ? 1u : 0u) |
                       (apu->rectangle[1].output_vol ? 2u : 0u) |
                       (apu->triangle.output_vol ? 4u : 0u) |
                       (apu->noise.output_vol ? 8u : 0u) |
                       (apu->dmc.output_vol ? 16u : 0u);
    speaker_pcm_submit(core->apu->buffer, count);
    ++frames;
    needs_present = true;
}

void model_s_nes_status(char *reply, size_t size)
{
    if (!core) {
        snprintf(reply, size, "game=idle\r\n");
        return;
    }
    snprintf(reply, size, "game=running frames=%lu drawn=%lu dac=%lu psg=%lu input=%02x under=%lu\r\n",
             (unsigned long)frames, (unsigned long)drawn, (unsigned long)speaker_samples(),
             (unsigned long)map69_audio_samples(), input_seen, (unsigned long)speaker_pcm_underruns());
}

void model_s_nes_audio_status(char *reply, size_t size)
{
    if (!core) {
        snprintf(reply, size, "game=idle\r\n");
        return;
    }
    snprintf(reply, size, "gameaudio apu=%02x psg_a=%lu psg_b=%lu psg_c=%lu lost=%lu\r\n",
             base_audio_seen, (unsigned long)map69_channel_samples(0),
             (unsigned long)map69_channel_samples(1), (unsigned long)map69_channel_samples(2),
             (unsigned long)map69_audio_dropped_events());
}

void model_s_nes_save_sram(void)
{
    if (!core || !core->cart || !core->cart->battery || !core->cart->prg_ram ||
        core->cart->prg_ram_banks <= 0 || !sram_rom_path[0]) {
        return;
    }
    size_t sram_bytes = (size_t)core->cart->prg_ram_banks * 8192u;
    uint32_t crc = rg_crc32(0, core->cart->prg_ram, sram_bytes);
    if (crc != sram_saved_crc && rom_sram_save(sram_rom_path, core->cart->prg_ram, sram_bytes)) {
        sram_saved_crc = crc;
    }
}

void model_s_nes_stop(void)
{
    if (core) {
        model_s_nes_save_sram();
        speaker_stop();
        nes_shutdown();
        core = NULL;
        sram_rom_path[0] = 0;
    }
}

bool model_s_nes_state(const char *file, bool save)
{
    return (save ? state_save(file) : state_load(file)) == 0;
}
