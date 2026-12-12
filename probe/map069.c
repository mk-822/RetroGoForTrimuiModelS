#include "nes/nes.h"
#include "map069.h"
#include "emu2149.h"

// Register layout and pulse periods: NESdev Sunsoft FME-7 and Sunsoft 5B audio.
static uint8 command_index;
static uint8 window_bank;
static uint8 irq_control;
static uint16 irq_counter;
static uint32 last_cycle;
static bool irq_pending;
static rom_t *cartridge;
static int sound_register;
static PSG *psg;
enum { MAX_SOUND_EVENTS = 1024 };
static struct {
    uint32 cycle;
    uint8 reg;
    uint8 value;
} sound_events[MAX_SOUND_EVENTS];
static unsigned event_count, event_index, sample_index;
static uint32 frame_start, frame_cycles;
static uint32 audible_samples;
static uint32 channel_samples[3];
static uint32 dropped_events;
static int32 dc;

static void update_irq_counter(void)
{
    uint32 now = nes6502_getcycles();
    uint32 elapsed = now - last_cycle;
    last_cycle = now;
    if (irq_control & 0x80) {
        if (elapsed > irq_counter && (irq_control & 1)) {
            irq_pending = true;
        }
        irq_counter = (uint16)(irq_counter - elapsed);
    }
}

static void hblank(nes_t *machine)
{
    (void)machine;
    update_irq_counter();
    if (irq_pending) {
        irq_pending = false;
        nes6502_irq();
    }
}

static void sync_window(void)
{
    if (!(window_bank & 0x40)) {
        mmc_bankrom(8, 0x6000, window_bank & 0x3f);
    } else if ((window_bank & 0x80) && cartridge->prg_ram_banks) {
        mmc_bankprg(8, 0x6000, 0, PRG_RAM);
    } else {
        for (unsigned page = 0x6000 >> MEM_PAGESHIFT; page < (0x8000 >> MEM_PAGESHIFT); ++page) {
            mem_setpage(page, MEM_PAGE_NOT_MAPPED);
        }
    }
}

static void window_write(uint32 address, uint8 value)
{
    if ((window_bank & 0xc0) == 0xc0 && cartridge->prg_ram_banks) {
        cartridge->prg_ram[address & 0x1fff] = value;
    }
}

static void set_parameter(uint8 value)
{
    static const ppu_mirror_t mirror[] = {
        PPU_MIRROR_VERT, PPU_MIRROR_HORI, PPU_MIRROR_SCR0, PPU_MIRROR_SCR1
    };
    if (command_index < 8) {
        mmc_bankvrom(1, command_index * 0x400u, value);
    } else if (command_index == 8) {
        window_bank = value;
        sync_window();
    } else if (command_index <= 11) {
        mmc_bankrom(8, 0x8000u + (command_index - 9u) * 0x2000u, value & 0x3f);
    } else if (command_index == 12) {
        ppu_setmirroring(mirror[value & 3]);
    } else {
        update_irq_counter();
        switch (command_index) {
        case 13:
            irq_control = value;
            irq_pending = false;
            break;
        case 14:
            irq_counter = (uint16)((irq_counter & 0xff00) | value);
            break;
        case 15:
            irq_counter = (uint16)((irq_counter & 0xff) | ((uint16)value << 8));
            break;
        }
    }
}

static void write_register(uint32 address, uint8 value)
{
    switch (address & 0xe000) {
    case 0x8000:
        command_index = value & 15;
        break;
    case 0xa000:
        set_parameter(value);
        break;
    case 0xc000:
        sound_register = value < 16 ? value : -1;
        break;
    case 0xe000:
        if (sound_register >= 0) {
            if (event_count < MAX_SOUND_EVENTS) {
                sound_events[event_count].cycle = nes6502_getcycles();
                sound_events[event_count].reg = (uint8)sound_register;
                sound_events[event_count].value = value;
                ++event_count;
            } else {
                ++dropped_events;
            }
        }
        break;
    }
}

static void sound_reset(void)
{
    const nes_t *machine = nes_getptr();
    if (!psg) {
        psg = PSG_new(machine->cpu_clock, machine->apu->sample_rate);
    }
    if (psg) {
        PSG_setClock(psg, machine->cpu_clock);
        PSG_setRate(psg, machine->apu->sample_rate);
        // The 5B divides the NES CPU clock by two before the YM2149 tone logic.
        PSG_setClockDivider(psg, 1);
        PSG_setQuality(psg, 1);
        PSG_reset(psg);
    }
    sound_register = -1;
    frame_start = nes6502_getcycles();
    event_count = event_index = sample_index = 0;
    dc = 0;
    audible_samples = dropped_events = 0;
    memset(channel_samples, 0, sizeof(channel_samples));
}

static int sound_process(void)
{
    if (!psg) {
        return 0;
    }
    unsigned frame_samples = (unsigned)nes_getptr()->apu->samples_per_frame;
    if (!sample_index) {
        frame_cycles = nes6502_getcycles() - frame_start;
    }
    unsigned elapsed = (++sample_index * frame_cycles) / frame_samples;
    // Apply writes during the audio frame, preserving notes that end within it.
    while (event_index < event_count && sound_events[event_index].cycle - frame_start <= elapsed) {
        PSG_writeReg(psg, sound_events[event_index].reg, sound_events[event_index].value);
        ++event_index;
    }
    int mixed = PSG_calc(psg);
    for (unsigned i = 0; i < 3; ++i) {
        if (psg->ch_out[i]) {
            ++channel_samples[i];
        }
    }
    if (mixed != 0) {
        ++audible_samples;
    }
    if (sample_index == frame_samples) {
        frame_start += frame_cycles;
        sample_index = event_count = event_index = 0;
    }
    // Remove the PSG's DC component and match its useful range to Nofrendo's APU.
    dc += (mixed * 256 - dc) >> 7;
    return 2 * (mixed - (dc >> 8));
}

uint32_t map69_audio_samples(void)
{
    return audible_samples;
}

uint32_t map69_channel_samples(unsigned channel)
{
    return channel_samples[channel];
}

uint32_t map69_audio_dropped_events(void)
{
    return dropped_events;
}

static void init(rom_t *cart)
{
    static const apuext_t extension = {.reset = sound_reset, .process = sound_process};
    cartridge = cart;
    command_index = window_bank = irq_control = 0;
    irq_counter = 0;
    irq_pending = false;
    last_cycle = nes6502_getcycles();
    sync_window();
    mmc_bankrom(8, 0xe000, MMC_LASTBANK);
    sound_reset();
    apu_setext(&extension);
}

struct MapperState {
    PSG chip;
    int32 dc_level;
    uint16 counter;
    uint8 command, window, irq, pending;
    int8 sound_index;
    bool has_psg;
};
_Static_assert(sizeof(struct MapperState) <= 512, "Mapper state exceeds SNSS payload");

static void save_state(uint8 *data)
{
    update_irq_counter();
    struct MapperState snapshot = {
        .dc_level = dc, .counter = irq_counter, .command = command_index,
        .window = window_bank, .irq = irq_control, .pending = irq_pending,
        .sound_index = sound_register, .has_psg = psg != NULL,
    };
    if (psg) {
        snapshot.chip = *psg;
        snapshot.chip.voltbl = NULL;
    }
    memcpy(data, &snapshot, sizeof(snapshot));
}

static void load_state(uint8 *data)
{
    struct MapperState snapshot;
    memcpy(&snapshot, data, sizeof(snapshot));
    dc = snapshot.dc_level;
    irq_counter = snapshot.counter;
    command_index = snapshot.command;
    window_bank = snapshot.window;
    irq_control = snapshot.irq;
    irq_pending = snapshot.pending;
    sound_register = snapshot.sound_index;
    frame_start = last_cycle = nes6502_getcycles();
    event_count = event_index = sample_index = 0;
    if (psg && snapshot.has_psg) {
        snapshot.chip.voltbl = psg->voltbl;
        *psg = snapshot.chip;
    }
    sync_window();
}

mapintf_t map69_intf = {
    .number = 69,
    .name = "Sunsoft FME-7 / 5B",
    .init = init,
    .get_state = save_state,
    .set_state = load_state,
    .hblank = hblank,
    .mem_write = {
        {0x6000, 0x7fff, window_write},
        {0x8000, 0xffff, write_register},
    },
};
