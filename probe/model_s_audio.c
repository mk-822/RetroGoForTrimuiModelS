#include "model_s_audio.h"
#include "model_s_gpio.h"
#include "model_s_usb_audio.h"
#include "tusb.h"
#include "f1c100s-irq.h"
#include <string.h>

enum {
    CODEC = 0x01c23c00, DAC_CONTROL = 0x00, DAC_FIFO_CONTROL = 0x04,
    DAC_FIFO_STATUS = 0x08, DAC_DATA = 0x0c, DAC_MIXER = 0x20, DAC_COUNT = 0x40,
    ADDA_TUNE = 0x28, BIAS_CAL_CONTROL = 0x2c, BIAS_CAL_VALUE = 0x34,
    AUDIO_PLL = 0x01c20008, AUDIO_GATE = 0x01c20140, AUDIO_BUS = 0x01c20068,
    AUDIO_RESET = 0x01c202d0, NOTE_SAMPLES = 5600,
    GAP_SAMPLES = 8000, CHIME_SAMPLES = 2 * NOTE_SAMPLES + GAP_SAMPLES,
    TIMER = 0x01c20c00, PCM_QUEUE = 2048,
    MUSIC_QUEUE = 4096, // Stereo frames (~85 ms at 48 kHz)
    SPEAKER_AMP = PIN(GPIO_A, 1)
};

static bool active;
static bool pcm_active;
static bool music_active;
static bool music_use_usb;
static volatile bool pcm_paused;
static volatile bool music_paused;
static unsigned speaker_volume = 60;
static volatile unsigned music_usb_vol_pct = 40;
static volatile unsigned music_spk_vol_pct = 75;
static int16_t queue[PCM_QUEUE];
static int16_t music_queue[MUSIC_QUEUE * 2];
static volatile uint32_t queue_read, queue_write, underruns;
static volatile uint32_t music_read, music_write;
static uint32_t viz_energy[18];
static uint8_t viz_bars[18];
static uint8_t viz_peaks[18];
static uint8_t viz_peak_hold[18];
static int16_t viz_fft_in[256];
static unsigned viz_fft_pos;
static uint32_t sent;
static uint32_t played;
static uint32_t started;
static const char *status = "idle";

static bool codec_start_rate(unsigned rate)
{
    // Codec clock and analog routing for the MODEL S internal speaker.
    // 24.576 MHz for 48/16 kHz (N=85, M=20); 22.579 MHz for 44.1 kHz (N=78, M=20).
    uint32_t pll = (rate == 44100u)
        ? ((1u << 31) | (0x4eu << 8) | 0x14u)
        : ((1u << 31) | (0x55u << 8) | 0x14u);
    uint32_t dac_fs = (rate == 16000u) ? 3u : 0u;

    MMIO32(AUDIO_PLL) = pll;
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
    MMIO32(CODEC + DAC_FIFO_CONTROL) = (dac_fs << 29) | (1u << 24) | (3u << 21) |
                                      (15u << 8) | (1u << 6) | 1u;
    MMIO32(CODEC + DAC_CONTROL) = 1u << 31;
    MMIO32(CODEC + DAC_MIXER) |= (3u << 30) | (3u << 26) | (1u << 17) | (1u << 9);
    MMIO32(CODEC + DAC_COUNT) = 0;
    // Enable the external mono speaker amplifier (active high on PA1).
    gpio_write(SPEAKER_AMP, true);
    gpio_function(SPEAKER_AMP, PIN_OUTPUT);
    return true;
}

static bool codec_start(void)
{
    return codec_start_rate(16000u);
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

static inline int32_t speaker_gain_q15_for_pct(unsigned pct)
{
    static const uint16_t spk_q15[21] = {
           0,  400,  820, 1300, 1900, 2650, 3550, 4650, 5950, 7500,
        9300,11350,13650,16200,19000,22050,25350,28900,30800,32000,
       32768
    };
    if (pct > 100u) pct = 100u;
    unsigned idx = pct / 5u;
    unsigned rem = pct % 5u;
    if (idx >= 20u) return (int32_t)spk_q15[20];
    return (int32_t)(spk_q15[idx] + ((spk_q15[idx + 1u] - spk_q15[idx]) * rem) / 5u);
}

void speaker_set_volume(unsigned volume)
{
    speaker_volume = volume <= 100u ? volume : 100u;
}

void speaker_pcm_submit(const int16_t *samples, unsigned count)
{
    uint32_t write = queue_write;
    unsigned free_slots = PCM_QUEUE - (write - queue_read);
    if (count > free_slots) {
        count = free_slots;
    }
    int32_t gain = speaker_gain_q15_for_pct(speaker_volume);
    for (unsigned i = 0; i < count; ++i) {
        queue[write++ & (PCM_QUEUE - 1)] = (int16_t)(((int32_t)samples[i] * gain) >> 15);
    }
    __asm__ volatile ("" ::: "memory");
    queue_write = write;
}

uint32_t speaker_pcm_underruns(void)
{
    return underruns;
}

static inline int32_t music_gain_q15(bool usb)
{
    if (!usb) {
        return speaker_gain_q15_for_pct(music_spk_vol_pct);
    }
    // 0%..100% in 5% steps (21 entries).
    // USB DAC 100% = 3584/32768 (~28/256, matching previous 3/8 max) with perceptual taper.
    static const uint16_t usb_q15[21] = {
           0,   45,   80,  125,  180,  250,  335,  435,  555,  695,
         855, 1035, 1235, 1460, 1710, 1985, 2285, 2610, 2960, 3335,
        3584
    };
    unsigned pct = music_usb_vol_pct;
    if (pct > 100u) pct = 100u;
    unsigned idx = pct / 5u;
    unsigned rem = pct % 5u;
    if (idx >= 20u) return (int32_t)usb_q15[20];
    return (int32_t)(usb_q15[idx] + ((usb_q15[idx + 1u] - usb_q15[idx]) * rem) / 5u);
}

void music_audio_set_volume_pct(unsigned usb_pct, unsigned spk_pct)
{
    music_usb_vol_pct = usb_pct <= 100u ? usb_pct : 100u;
    music_spk_vol_pct = spk_pct <= 100u ? spk_pct : 100u;
}

static void music_codec_timer(void)
{
    MMIO32(TIMER + 0x04) = 1u << 1;
    unsigned space = (MMIO32(CODEC + DAC_FIFO_STATUS) >> 8) & 0x7fffu;
    uint32_t end = music_write;
    uint32_t read = music_read;
    int32_t gain = music_gain_q15(false);
    __asm__ volatile ("" ::: "memory");
    for (unsigned i = 0; i < space; ++i) {
        if (music_paused || read == end) {
            MMIO32(CODEC + DAC_DATA) = 0;
        } else {
            uint32_t idx = (read++ & (MUSIC_QUEUE - 1u)) * 2u;
            int32_t mono = ((int32_t)music_queue[idx] + (int32_t)music_queue[idx + 1u]) >> 1;
            int16_t scaled = (int16_t)((mono * gain) >> 15);
            MMIO32(CODEC + DAC_DATA) = (uint16_t)scaled;
        }
    }
    music_read = read;
}

static void music_codec_stop_hw(void)
{
    f1c100s_intc_disable_irq(F1C100S_IRQ_TIMER1);
    MMIO32(TIMER + 0x20) = 0;
    MMIO32(TIMER) &= ~(1u << 1);
    MMIO32(TIMER + 0x04) = 1u << 1;

    gpio_write(SPEAKER_AMP, false);
    gpio_function(SPEAKER_AMP, PIN_OUTPUT);
    MMIO32(CODEC + DAC_CONTROL) = 0;
    MMIO32(CODEC + DAC_MIXER) = 0;
    MMIO32(AUDIO_RESET) &= ~1u;
    MMIO32(AUDIO_GATE) = 0;
    MMIO32(AUDIO_BUS) &= ~1u;
    MMIO32(AUDIO_PLL) = 0;
}

static bool music_codec_start_hw(unsigned sample_rate)
{
    if (!codec_start_rate(sample_rate)) {
        return false;
    }
    MMIO32(CODEC + DAC_CONTROL) = 1u << 31;
    MMIO32(TIMER + 0x20) = 0;
    MMIO32(TIMER + 0x24) = 24000; // 1.0 ms at 24 MHz (~48 samples per tick)
    MMIO32(TIMER + 0x04) = 1u << 1;
    f1c100s_intc_set_isr(F1C100S_IRQ_TIMER1, music_codec_timer);
    f1c100s_intc_enable_irq(F1C100S_IRQ_TIMER1);
    MMIO32(TIMER) |= 1u << 1;
    MMIO32(TIMER + 0x20) = (1u << 2) | (1u << 1) | 1u;
    return true;
}

bool music_audio_start(unsigned sample_rate, bool use_usb)
{
    speaker_stop();
    music_audio_stop();
    music_read = music_write = 0;
    music_paused = false;
    music_use_usb = use_usb;
    memset(viz_energy, 0, sizeof(viz_energy));
    memset(viz_bars, 0, sizeof(viz_bars));
    memset(viz_peaks, 0, sizeof(viz_peaks));
    memset(viz_peak_hold, 0, sizeof(viz_peak_hold));
    viz_fft_pos = 0;

    if (use_usb) {
        gpio_write(SPEAKER_AMP, false);
        gpio_function(SPEAKER_AMP, PIN_OUTPUT);
        usb_audio_set_streaming(true);
    } else {
        usb_audio_set_streaming(false);
        if (!music_codec_start_hw(sample_rate)) {
            return false;
        }
    }
    music_active = true;
    status = use_usb ? "music-usb" : "music-spk";
    return true;
}

void music_audio_stop(void)
{
    if (!music_active) {
        return;
    }
    usb_audio_set_streaming(false);
    music_codec_stop_hw();
    music_active = false;
    music_use_usb = false;
    music_paused = false;
    music_read = music_write = 0;
    status = "stopped";
}

bool music_audio_set_route(unsigned sample_rate, bool use_usb)
{
    if (!music_active) {
        return music_audio_start(sample_rate, use_usb);
    }
    if (use_usb == music_use_usb) {
        return true;
    }
    if (use_usb) {
        music_codec_stop_hw();
        music_use_usb = true;
        usb_audio_set_streaming(!music_paused);
        status = "music-usb";
        return true;
    } else {
        usb_audio_set_streaming(false);
        music_use_usb = false;
        if (!music_codec_start_hw(sample_rate)) {
            return false;
        }
        status = "music-spk";
        return true;
    }
}

void music_audio_set_paused(bool paused)
{
    music_paused = paused;
    if (music_active && music_use_usb) {
        usb_audio_set_streaming(!paused);
    }
}

void music_audio_clear(void)
{
    music_read = music_write;
    memset(viz_energy, 0, sizeof(viz_energy));
    memset(viz_bars, 0, sizeof(viz_bars));
    memset(viz_peaks, 0, sizeof(viz_peaks));
    memset(viz_peak_hold, 0, sizeof(viz_peak_hold));
    viz_fft_pos = 0;
}

unsigned music_audio_free_frames(void)
{
    return (MUSIC_QUEUE - 1u) - (music_write - music_read);
}

unsigned music_audio_queued_frames(void)
{
    return music_write - music_read;
}

// Quarter-wave sine table (65 entries, Q15: round(32767 * sin(k * pi / 128))) for 256-pt FFT & Hann window.
static const int16_t fft_sin_q15[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

static inline int32_t fft_sin256(unsigned idx)
{
    idx &= 255u;
    if (idx <= 64u)  return  fft_sin_q15[idx];
    if (idx <= 128u) return  fft_sin_q15[128u - idx];
    if (idx <= 192u) return -fft_sin_q15[idx - 128u];
    return -fft_sin_q15[256u - idx];
}

static inline int32_t fft_cos256(unsigned idx)
{
    return fft_sin256(idx + 64u);
}

static uint32_t viz_isqrt(uint32_t x)
{
    uint32_t r = 0, bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit != 0) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

static void viz_compute_fft256(const int16_t samples[256])
{
    int32_t re[256];
    int32_t im[256];

    // Bit-reversed load with Hann window: w(n) = (1 - cos(2*pi*n/256)) / 2
    for (unsigned i = 0; i < 256u; ++i) {
        unsigned r = ((i & 0x01u) << 7) | ((i & 0x02u) << 5) |
                     ((i & 0x04u) << 3) | ((i & 0x08u) << 1) |
                     ((i & 0x10u) >> 1) | ((i & 0x20u) >> 3) |
                     ((i & 0x40u) >> 5) | ((i & 0x80u) >> 7);
        int32_t w = (32768 - fft_cos256(i)) >> 1; // 0..32767
        re[r] = ((int32_t)samples[i] * w) >> 15;
        im[r] = 0;
    }

    // 8-stage radix-2 DIT FFT with 1/2 scaling per stage (overflow-proof).
    for (unsigned step = 1u; step < 256u; step <<= 1) {
        unsigned jump = step << 1;
        unsigned angle_step = 128u / step;
        for (unsigned group = 0; group < step; ++group) {
            unsigned ang = group * angle_step;
            int32_t wr = fft_cos256(ang);
            int32_t wi = -fft_sin256(ang);
            for (unsigned pair = group; pair < 256u; pair += jump) {
                unsigned match = pair + step;
                int32_t tr = (re[match] * wr - im[match] * wi) >> 15;
                int32_t ti = (re[match] * wi + im[match] * wr) >> 15;
                int32_t ur = re[pair];
                int32_t ui = im[pair];
                re[pair]  = (ur + tr) >> 1;
                im[pair]  = (ui + ti) >> 1;
                re[match] = (ur - tr) >> 1;
                im[match] = (ui - ti) >> 1;
            }
        }
    }

    // 18 logarithmically spaced frequency bands covering ~188 Hz .. ~14.6 kHz at 48 kHz.
    static const uint8_t band_start[18] = {
         1,  2,  3,  4,  5,  6,  8, 10, 12, 15, 18, 22, 27, 33, 40, 48, 57, 67
    };
    static const uint8_t band_end[18] = {
         1,  2,  3,  4,  5,  7,  9, 11, 14, 17, 21, 26, 32, 39, 47, 56, 66, 78
    };
    // Progressive high-frequency compensation (Q8: ~0.65x at sub-bass up to ~5.5x at 14 kHz).
    static const uint16_t band_gain_q8[18] = {
        165, 185, 205, 230, 255, 290,
        330, 380, 435, 500, 575, 660,
        755, 865, 985, 1120, 1260, 1420
    };

    for (unsigned b = 0; b < 18u; ++b) {
        uint32_t peak_mag = 0;
        for (unsigned k = band_start[b]; k <= band_end[b]; ++k) {
            uint32_t ar = (uint32_t)(re[k] < 0 ? -re[k] : re[k]);
            uint32_t ai = (uint32_t)(im[k] < 0 ? -im[k] : im[k]);
            uint32_t hi = ar >= ai ? ar : ai;
            uint32_t lo = ar >= ai ? ai : ar;
            uint32_t mag = hi + ((lo * 3u) >> 3); // Fast ~sqrt(re^2+im^2)
            if (mag > peak_mag) peak_mag = mag;
        }
        uint32_t scaled = (peak_mag * band_gain_q8[b]) >> 8;
        if (scaled > 20u) scaled -= 20u;
        else scaled = 0;

        if (scaled > viz_energy[b]) {
            viz_energy[b] = scaled;
        } else {
            viz_energy[b] = (viz_energy[b] * 5u + scaled * 3u) >> 3;
        }
    }
}

void music_audio_submit_stereo(const int16_t *stereo, unsigned frames)
{
    uint32_t write = music_write;
    unsigned avail = (MUSIC_QUEUE - 1u) - (write - music_read);
    if (frames > avail) {
        frames = avail;
    }
    for (unsigned i = 0; i < frames; ++i) {
        int16_t l = stereo[i * 2u];
        int16_t r = stereo[i * 2u + 1u];
        uint32_t idx = (write++ & (MUSIC_QUEUE - 1u)) * 2u;
        music_queue[idx] = l;
        music_queue[idx + 1u] = r;

        viz_fft_in[viz_fft_pos++] = (int16_t)(((int32_t)l + (int32_t)r) >> 1);
        if (viz_fft_pos >= 256u) {
            viz_fft_pos = 0;
            viz_compute_fft256(viz_fft_in);
        }
    }
    __asm__ volatile ("" ::: "memory");
    music_write = write;
}

unsigned music_audio_usb_pull(int16_t *stereo_out, unsigned max_frames)
{
    if (!music_active || music_paused) {
        return 0;
    }
    uint32_t end = music_write;
    uint32_t read = music_read;
    int32_t gain = music_gain_q15(true);
    __asm__ volatile ("" ::: "memory");
    unsigned n = 0;
    while (n < max_frames && read != end) {
        uint32_t idx = (read++ & (MUSIC_QUEUE - 1u)) * 2u;
        int32_t l = ((int32_t)music_queue[idx] * gain + 16384) >> 15;
        int32_t r = ((int32_t)music_queue[idx + 1u] * gain + 16384) >> 15;
        stereo_out[n * 2u] = (int16_t)l;
        stereo_out[n * 2u + 1u] = (int16_t)r;
        ++n;
    }
    music_read = read;
    return n;
}

void music_audio_get_levels(uint8_t out_bars[18], uint8_t out_peaks[18])
{
    for (unsigned b = 0; b < 18u; ++b) {
        if (!music_active || music_paused) {
            viz_bars[b] = viz_bars[b] > 2u ? (uint8_t)(viz_bars[b] - 2u) : 0u;
        } else {
            // Square-root perceptual curve maps FFT band magnitude to 0..24 px (8 LED segments).
            uint32_t rt = viz_isqrt(viz_energy[b] * 16u);
            uint32_t h = (rt * 24u) / 145u;
            if (h > 24u) h = 24u;
            if (h >= viz_bars[b]) {
                viz_bars[b] = (uint8_t)h;
            } else {
                viz_bars[b] = viz_bars[b] > 2u ? (uint8_t)(viz_bars[b] - 2u) : 0u;
            }
            viz_energy[b] = (viz_energy[b] * 5u) >> 3;
        }

        // Peak-hold tracker: holds ~600 ms (9 UI frames) then drops smoothly 1 px/frame.
        if (viz_bars[b] >= viz_peaks[b]) {
            viz_peaks[b] = viz_bars[b];
            viz_peak_hold[b] = 9u;
        } else if (viz_peak_hold[b] > 0u) {
            --viz_peak_hold[b];
        } else if (viz_peaks[b] > 0u) {
            --viz_peaks[b];
        }

        out_bars[b] = viz_bars[b];
        if (out_peaks) out_peaks[b] = viz_peaks[b];
    }
}
