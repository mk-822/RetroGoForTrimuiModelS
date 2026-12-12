#include "model_s_audio.h"
#include "model_s_gpio.h"
#include "tusb.h"
#include "f1c100s-irq.h"

enum {
    CODEC = 0x01c23c00, DAC_CONTROL = 0x00, DAC_FIFO_CONTROL = 0x04,
    DAC_FIFO_STATUS = 0x08, DAC_DATA = 0x0c, DAC_MIXER = 0x20, DAC_COUNT = 0x40,
    ADDA_TUNE = 0x28, BIAS_CAL_CONTROL = 0x2c, BIAS_CAL_VALUE = 0x34,
    AUDIO_PLL = 0x01c20008, AUDIO_GATE = 0x01c20140, AUDIO_BUS = 0x01c20068,
    AUDIO_RESET = 0x01c202d0, NOTE_SAMPLES = 5600,
    GAP_SAMPLES = 8000, CHIME_SAMPLES = 2 * NOTE_SAMPLES + GAP_SAMPLES,
    TIMER = 0x01c20c00, PCM_QUEUE = 2048,
    SPEAKER_AMP = PIN(GPIO_A, 1)
};

static bool active;
static bool pcm_active;
static volatile bool pcm_paused;
static unsigned speaker_volume = 8;
static int16_t queue[PCM_QUEUE];
static volatile uint32_t queue_read, queue_write, underruns;
static uint32_t sent;
static uint32_t played;
static uint32_t started;
static const char *status = "idle";

static bool codec_start(void)
{
    // Codec clock and analog routing for the MODEL S internal speaker.
    MMIO32(AUDIO_PLL) = (1u << 31) | (0x55u << 8) | 0x14u;
    uint32_t start = tusb_time_millis_api();
    while (!(MMIO32(AUDIO_PLL) & (1u << 28))) {
        if (tusb_time_millis_api() - start >= 20) {
            MMIO32(AUDIO_PLL) = 0;
            status = "pll-timeout";
            return false;
        }
    }
    MMIO32(AUDIO_BUS) |= 1;
    MMIO32(AUDIO_GATE) = 1u << 31;
    MMIO32(AUDIO_RESET) &= ~1u;
    MMIO32(AUDIO_RESET) |= 1;
    MMIO32(CODEC + DAC_CONTROL) = 0;
    // F1C200S power-on tuning and bias calibration, manual sections 4.3.8.10–12.
    MMIO32(CODEC + ADDA_TUNE) = 0x44555556u;
    MMIO32(CODEC + BIAS_CAL_VALUE) = 0x10000000u;
    MMIO32(CODEC + BIAS_CAL_CONTROL) = 1u << 2;
    start = tusb_time_millis_api();
    while ((MMIO32(CODEC + BIAS_CAL_CONTROL) & (1u << 2)) &&
           tusb_time_millis_api() - start < 25) {
    }
    // The stock driver leaves HPCOM floating and feeds both output amps directly from the DACs.
    MMIO32(CODEC + DAC_MIXER) = (1u << 15) | 63u;
    MMIO32(CODEC + DAC_FIFO_CONTROL) = (3u << 29) | (1u << 24) | (3u << 21) |
                                      (15u << 8) | (1u << 6) | 1u;
    MMIO32(CODEC + DAC_CONTROL) = 1u << 31;
    MMIO32(CODEC + DAC_MIXER) |= (3u << 30) | (3u << 26) | (1u << 17) | (1u << 9);
    MMIO32(CODEC + DAC_COUNT) = 0;
    // Enable the external mono speaker amplifier (active high on PA1).
    gpio_write(SPEAKER_AMP, true);
    gpio_function(SPEAKER_AMP, PIN_OUTPUT);
    return true;
}

bool speaker_start(void)
{
    if (active || pcm_active) {
        return true;
    }
    if (!codec_start()) {
        return false;
    }
    sent = played = 0;
    started = tusb_time_millis_api();
    status = "playing";
    active = true;
    speaker_poll(started);
    MMIO32(CODEC + DAC_CONTROL) = 1u << 31;
    return true;
}

static int16_t sample_at(uint32_t index)
{
    static const int16_t sine[32] = {
        0, 234, 459, 667, 849, 998, 1109, 1177, 1200, 1177, 1109, 998, 849, 667, 459, 234,
        0, -234, -459, -667, -849, -998, -1109, -1177, -1200, -1177, -1109, -998, -849, -667, -459, -234
    };
    uint32_t step = 1802; // 440 Hz with a 16-bit phase accumulator.
    if (index >= NOTE_SAMPLES) {
        if (index < NOTE_SAMPLES + GAP_SAMPLES) {
            return 0;
        }
        index -= NOTE_SAMPLES + GAP_SAMPLES;
        step = 4506; // 1100 Hz, separated by a half-second silence
    }
    uint32_t fade = index < NOTE_SAMPLES / 2 ? index : NOTE_SAMPLES - 1 - index;
    int sample = sine[(index * step >> 11) & 31u];
    return (int16_t)(fade < 128 ? sample * (int)fade / 32 : sample * 4);
}

void speaker_poll(uint32_t now)
{
    if (!active) {
        return;
    }
    while (sent < CHIME_SAMPLES && (MMIO32(CODEC + DAC_FIFO_STATUS) & (1u << 23))) {
        MMIO32(CODEC + DAC_DATA) = (uint16_t)sample_at(sent++);
    }
    played = MMIO32(CODEC + DAC_COUNT);
    if (sent == CHIME_SAMPLES && played >= CHIME_SAMPLES) {
        speaker_stop();
        status = "done";
    } else if (now - started > 2500) {
        speaker_stop();
        status = "fifo-timeout";
    }
}

void speaker_stop(void)
{
    if (pcm_active) {
        f1c100s_intc_disable_irq(F1C100S_IRQ_TIMER1);
        MMIO32(TIMER + 0x20) = 0;
        MMIO32(TIMER) &= ~(1u << 1);
        MMIO32(TIMER + 0x04) = 1u << 1;
    }
    if (active || pcm_active) {
        gpio_write(SPEAKER_AMP, false);
        gpio_function(SPEAKER_AMP, PIN_OUTPUT);
        MMIO32(CODEC + DAC_CONTROL) = 0;
        MMIO32(CODEC + DAC_MIXER) = 0;
        MMIO32(AUDIO_RESET) &= ~1u;
        MMIO32(AUDIO_GATE) = 0;
        MMIO32(AUDIO_BUS) &= ~1u;
        MMIO32(AUDIO_PLL) = 0;
        active = false;
        pcm_active = false;
        status = "stopped";
    }
}

const char *speaker_status(void)
{
    return status;
}

uint32_t speaker_samples(void)
{
    return pcm_active ? MMIO32(CODEC + DAC_COUNT) : played;
}

static void pcm_timer(void)
{
    MMIO32(TIMER + 0x04) = 1u << 1;
    unsigned space = (MMIO32(CODEC + DAC_FIFO_STATUS) >> 8) & 0x7fff;
    uint32_t end = queue_write;
    uint32_t read = queue_read;
    __asm__ volatile ("" ::: "memory");
    for (unsigned i = 0; i < space; ++i) {
        if (pcm_paused) {
            MMIO32(CODEC + DAC_DATA) = 0;
            read = end;
        } else if (read == end) {
            MMIO32(CODEC + DAC_DATA) = 0;
            ++underruns;
        } else {
            MMIO32(CODEC + DAC_DATA) = (uint16_t)queue[read++ & (PCM_QUEUE - 1)];
        }
    }
    queue_read = read;
}

bool speaker_pcm_start(void)
{
    speaker_stop();
    if (!codec_start()) {
        return false;
    }
    queue_read = queue_write = underruns = 0;
    pcm_paused = false;
    pcm_active = true;
    status = "pcm";
    MMIO32(CODEC + DAC_CONTROL) = 1u << 31;

    // Timer1 services the FIFO even while Nofrendo renders a frame.
    MMIO32(TIMER + 0x20) = 0;
    MMIO32(TIMER + 0x24) = 30000; // 1.25 ms at 24 MHz
    MMIO32(TIMER + 0x04) = 1u << 1;
    f1c100s_intc_set_isr(F1C100S_IRQ_TIMER1, pcm_timer);
    f1c100s_intc_enable_irq(F1C100S_IRQ_TIMER1);
    MMIO32(TIMER) |= 1u << 1;
    MMIO32(TIMER + 0x20) = (1u << 2) | (1u << 1) | 1u;
    return true;
}

unsigned speaker_pcm_queued(void)
{
    return queue_write - queue_read;
}

void speaker_pcm_pause(bool paused)
{
    pcm_paused = paused;
}

void speaker_set_volume(unsigned volume)
{
    speaker_volume = volume <= 8 ? volume : 8;
}

void speaker_pcm_submit(const int16_t *samples, unsigned count)
{
    uint32_t write = queue_write;
    unsigned free_slots = PCM_QUEUE - (write - queue_read);
    if (count > free_slots) {
        count = free_slots;
    }
    for (unsigned i = 0; i < count; ++i) {
        queue[write++ & (PCM_QUEUE - 1)] = (int16_t)(((int32_t)samples[i] * (int32_t)speaker_volume) >> 3);
    }
    __asm__ volatile ("" ::: "memory");
    queue_write = write;
}

uint32_t speaker_pcm_underruns(void)
{
    return underruns;
}
