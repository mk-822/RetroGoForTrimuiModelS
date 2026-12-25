#include "model_s_lcd.h"
#include "model_s_gpio.h"
#include "tusb.h"
#include "ui_settings.h"
#include <string.h>

// GC9308 wiring and timings follow XBoot's mach-trimui board description.
// https://github.com/xboot/xboot/tree/main/src/arch/arm32/mach-trimui
enum {
    CCU = 0x01c20000, DEBE = 0x01e60000, TCON = 0x01c0c000, PWM = 0x01c21000,
    PANEL_CLOCK = PIN(GPIO_D, 9), PANEL_DATA = PIN(GPIO_D, 10),
    PANEL_SELECT = PIN(GPIO_D, 11), BACKLIGHT = PIN(GPIO_E, 6),
    H_SYNC = 18, H_BACK = 2, H_FRONT = 749,
    V_SYNC = 4, V_BACK = 0, V_FRONT = 36,
    FRAME_PIXELS = LCD_WIDTH * LCD_HEIGHT,
    CACHE_LINE_BYTES = 32
};

enum {
    TCON_INTERRUPT = 0x04, TCON0_CONTROL = 0x40, TCON0_DCLK = 0x44,
    TCON0_ACTIVE = 0x48, TCON0_H_TIMING = 0x4c, TCON0_V_TIMING = 0x50,
    TCON0_SYNC = 0x54, TCON0_HV = 0x58, TCON0_CPU = 0x60,
    TCON0_POLARITY = 0x88, TCON0_TRISTATE = 0x8c, TCON1_TRISTATE = 0xf4,
    TCON_DEBUG = 0xfc,
    DEBE_MODE = 0x800, DEBE_SIZE = 0x808, DEBE_LAYER_SIZE = 0x810,
    DEBE_LAYER_STRIDE = 0x840, DEBE_ADDR_LOW = 0x850, DEBE_ADDR_HIGH = 0x860,
    DEBE_LOAD = 0x870, DEBE_LAYER_FORMAT = 0x8a0
};

static const uint32_t display_bus = (1u << 14) | (1u << 12) | (1u << 4);
static const uint32_t display_dram = (1u << 26) | (1u << 24);
enum { FRAME_BUFFERS = 3 };
static uint32_t framebuffer[FRAME_BUFFERS][FRAME_PIXELS] __attribute__((aligned(CACHE_LINE_BYTES)));
static bool buffer_rgb565[FRAME_BUFFERS];
static unsigned drawing = 1;
static unsigned visible = 0;
static bool frame_pending;
static uint32_t vblanks;
static uint32_t wake_started;
static bool lcd_ready;

static void panel_word(bool data, uint8_t value)
{
    uint16_t word = (uint16_t)((data ? 0x100 : 0) | value);
    gpio_write(PANEL_SELECT, false);
    for (unsigned mask = 0x100; mask != 0; mask >>= 1) {
        gpio_write(PANEL_CLOCK, false);
        gpio_write(PANEL_DATA, (word & mask) != 0);
        gpio_write(PANEL_CLOCK, true);
    }
    gpio_write(PANEL_SELECT, true);
}

static void panel_init(void)
{
    static const struct {
        uint8_t command;
        uint8_t length;
        uint8_t data[6];
    } sequence[] = {
        {0xfe, 0, {0}}, {0xef, 0, {0}}, {0x36, 1, {0x40}}, {0x3a, 1, {0x55}},
        {0x84, 1, {0x04}}, {0x86, 1, {0xfb}}, {0x87, 1, {0x79}}, {0x89, 1, {0x0b}},
        {0x8a, 1, {0x20}}, {0x8b, 1, {0x80}}, {0x8d, 1, {0x3b}}, {0x8e, 1, {0xcf}},
        {0xec, 3, {0x33, 0x02, 0x4c}}, {0x98, 1, {0x3e}}, {0x9c, 1, {0x4b}},
        {0x99, 1, {0x3e}}, {0x9d, 1, {0x4b}}, {0x9b, 1, {0x55}}, {0xe8, 2, {0x11, 0x00}},
        {0xff, 1, {0x62}}, {0xc3, 1, {0x20}}, {0xc4, 1, {0x03}}, {0xc9, 1, {0x0a}},
        {0x3a, 1, {0x55}}, {0x84, 1, {0x61}}, {0x8a, 1, {0x40}}, {0xf6, 1, {0xc7}},
        {0xb0, 1, {0x63}}, {0xb5, 3, {0x02, 0x02, 0x14}},
        {0xf0, 6, {0x4a, 0x10, 0x0a, 0x0a, 0x26, 0x39}},
        {0xf2, 6, {0x4a, 0x10, 0x0a, 0x0a, 0x26, 0x39}},
        {0xf1, 6, {0x50, 0x8f, 0xaf, 0x3b, 0x3f, 0x7f}},
        {0xf3, 6, {0x50, 0x8f, 0xaf, 0x3b, 0x3f, 0x7f}},
        {0xba, 1, {0x0a}}, {0x35, 1, {0x00}},
        {0x21, 0, {0}}, {0xfe, 0, {0}}, {0xee, 0, {0}}
    };
    for (unsigned pin = PANEL_CLOCK; pin <= PANEL_SELECT; ++pin) {
        gpio_write(pin, true);
        gpio_function(pin, PIN_OUTPUT);
    }
    for (unsigned i = 0; i < sizeof(sequence) / sizeof(sequence[0]); ++i) {
        panel_word(false, sequence[i].command);
        for (unsigned j = 0; j < sequence[i].length; ++j) {
            panel_word(true, sequence[i].data[j]);
        }
    }
    panel_word(false, 0x11); // Sleep out
    wake_started = tusb_time_millis_api();
}

static void lcd_mux(unsigned first, unsigned last)
{
    for (unsigned pin = first; pin <= last; ++pin) {
        gpio_pull(pin, PULL_NONE);
        gpio_drive_strong(pin);
        gpio_function(pin, PIN_LCD);
    }
}

static void backlight_off(void)
{
    gpio_write(BACKLIGHT, false);
    gpio_function(BACKLIGHT, PIN_OUTPUT);
    MMIO32(PWM) &= ~((1u << 19) | (1u << 21));
}

static void backlight_on(void)
{
    lcd_set_brightness(ui_settings.brightness);
    update_register(PWM, 0x7fu << 15, 0x7fu << 15);
    gpio_function(BACKLIGHT, PIN_PWM);
}

void lcd_set_brightness(unsigned pct)
{
    if (!lcd_ready) return; // Applied by backlight_on after the panel wakes.
    // 24 MHz oscillator / 480 = 50 kHz.
    // 5%..100% in 5% steps (20 entries), starting at 120/480 (25% duty) safely above the
    // MODEL S backlight driver cutoff and rising smoothly with a perceptual curve to 256/480.
    static const uint16_t duty_tbl[20] = {
        120, 124, 129, 134, 139,
        145, 151, 158, 165, 172,
        180, 188, 196, 205, 214,
        223, 232, 240, 248, 256
    };
    if (pct < 5u) pct = 5u;
    if (pct > 100u) pct = 100u;
    unsigned idx = (pct - 5u) / 5u;
    unsigned rem = (pct - 5u) % 5u;
    unsigned duty = (idx >= 19u)
        ? duty_tbl[19]
        : (duty_tbl[idx] + ((duty_tbl[idx + 1u] - duty_tbl[idx]) * rem) / 5u);
    MMIO32(PWM + 0x08) = (479u << 16) | duty;
}

void lcd_set_backlight(bool on)
{
    if (!lcd_ready) return;
    if (on) {
        backlight_on();
    } else {
        backlight_off();
    }
}

static void scanout_buffer(unsigned index, bool rgb565_mode)
{
    uint32_t address = (uint32_t)(uintptr_t)framebuffer[index];
    MMIO32(DEBE + DEBE_LAYER_STRIDE) = rgb565_mode ? (LCD_WIDTH * 16u) : (LCD_WIDTH * 32u);
    MMIO32(DEBE + DEBE_LAYER_FORMAT) = rgb565_mode ? (5u << 8) : (9u << 8);
    MMIO32(DEBE + DEBE_ADDR_LOW) = address << 3;
    MMIO32(DEBE + DEBE_ADDR_HIGH) = address >> 29;
    MMIO32(DEBE + DEBE_LOAD) = 1;
}

void lcd_begin_wake(void)
{
    backlight_off();
    panel_init();
}

void lcd_finish_wake(void)
{
    if (lcd_ready) return;
    // Keep the full sleep-out interval, overlapping it with SD and ROM I/O.
    uint32_t elapsed = tusb_time_millis_api() - wake_started;
    if (elapsed < 120u) {
        tusb_time_delay_ms_api(120u - elapsed);
    }
    panel_word(false, 0x29); // Display on
    panel_word(false, 0x2c); // Write pixels
    lcd_mux(PIN(GPIO_D, 3), PIN(GPIO_D, 8));
    lcd_mux(PIN(GPIO_D, 18), PIN(GPIO_D, 18));
    lcd_mux(PIN(GPIO_D, 20), PIN(GPIO_D, 21));

    // Video PLL 24 MHz x 63 / 4 = 378 MHz. TCON0 divides it by 19.
    MMIO32(CCU + 0x10) = 0x81003e03;
    tusb_time_delay_ms_api(2);
    MMIO32(CCU + 0x104) = (1u << 31) | 1u;
    MMIO32(CCU + 0x10c) = (1u << 31) | 1u;
    MMIO32(CCU + 0x118) = 1u << 31;
    MMIO32(CCU + 0x64) |= display_bus;
    MMIO32(CCU + 0x2c4) |= display_bus;
    MMIO32(CCU + 0x100) |= display_dram;

    MMIO32(TCON) = 0;
    MMIO32(TCON + TCON_INTERRUPT) = 0;
    MMIO32(TCON + TCON0_TRISTATE) = UINT32_MAX;
    MMIO32(TCON + TCON1_TRISTATE) = UINT32_MAX;
    for (unsigned offset = DEBE_MODE; offset < 0x1000; offset += 4) {
        MMIO32(DEBE + offset) = 0;
    }
    MMIO32(DEBE + DEBE_MODE) = 1;
    uint32_t size = ((LCD_HEIGHT - 1) << 16) | (LCD_WIDTH - 1);
    MMIO32(DEBE + DEBE_SIZE) = size;
    MMIO32(DEBE + DEBE_LAYER_SIZE) = size;
    MMIO32(DEBE + DEBE_LAYER_STRIDE) = LCD_WIDTH * 32;
    MMIO32(DEBE + DEBE_LAYER_FORMAT) = 9u << 8; // XRGB8888
    MMIO32(DEBE + DEBE_MODE) = (1u << 8) | 1u;
    visible = 0;
    buffer_rgb565[0] = false;
    scanout_buffer(0, false);
    MMIO32(DEBE + DEBE_MODE) |= 1u << 1;

    MMIO32(TCON + TCON0_CONTROL) = (1u << 31) | (((V_FRONT + V_BACK + V_SYNC) & 31u) << 4);
    MMIO32(TCON + TCON0_DCLK) = 0xf0000000u | 19u;
    MMIO32(TCON + TCON0_ACTIVE) = ((LCD_WIDTH - 1) << 16) | (LCD_HEIGHT - 1);
    MMIO32(TCON + TCON0_H_TIMING) =
        ((LCD_WIDTH + H_FRONT + H_BACK + H_SYNC - 1) << 16) | (H_BACK + H_SYNC - 1);
    MMIO32(TCON + TCON0_V_TIMING) =
        ((2 * (LCD_HEIGHT + V_FRONT + V_BACK + V_SYNC)) << 16) | (V_BACK + V_SYNC - 1);
    MMIO32(TCON + TCON0_SYNC) = ((H_SYNC - 1) << 16) | (V_SYNC - 1);
    MMIO32(TCON + TCON0_HV) = 1u << 31;
    MMIO32(TCON + TCON0_CPU) = 0;
    for (unsigned i = 0; i < 6; ++i) {
        MMIO32(TCON + 0x14 + 4 * i) = 0x11111111;
    }
    MMIO32(TCON + 0x2c) = 0x01010000;
    MMIO32(TCON + 0x30) = 0x15151111;
    MMIO32(TCON + 0x34) = 0x57575555;
    MMIO32(TCON + 0x38) = 0x7f7f7777;
    MMIO32(TCON + 0x10) = 1u << 31; // RGB666 dithering
    MMIO32(TCON + TCON0_POLARITY) = (1u << 28) | (1u << 25) | (1u << 24);
    MMIO32(TCON + TCON0_TRISTATE) = 0;
    MMIO32(TCON + TCON_INTERRUPT) = 1u << 31;
    MMIO32(TCON) = 1u << 31;
    lcd_ready = true;
    backlight_on();
}

void lcd_shutdown(void)
{
    backlight_off();
    MMIO32(TCON + TCON_INTERRUPT) = 0;
    MMIO32(TCON + TCON0_TRISTATE) = UINT32_MAX;
    MMIO32(TCON) = 0;
    MMIO32(TCON + TCON0_CONTROL) = 0;
    MMIO32(DEBE + DEBE_MODE) = 0;
    tusb_time_delay_ms_api(2);

    // Stop LCD DMA before XFEL reinitializes the shared DRAM controller.
    MMIO32(CCU + 0x2c4) &= ~display_bus;
    MMIO32(CCU + 0x100) &= ~display_dram;
    MMIO32(CCU + 0x64) &= ~display_bus;
    MMIO32(CCU + 0x104) = 0;
    MMIO32(CCU + 0x10c) = 0;
    MMIO32(CCU + 0x118) = 0;
}

static uint32_t rgb565_to_xrgb8888(uint16_t color)
{
    return ((color & 0xf800u) << 8) | ((color & 0x07e0u) << 5) | ((color & 0x001fu) << 3);
}

static uint16_t xrgb8888_to_rgb565(uint32_t color)
{
    return (uint16_t)(((color >> 8) & 0xf800u) | ((color >> 5) & 0x07e0u) | ((color >> 3) & 0x001fu));
}

// RGB565 inputs stay within 16 bits. Keep intermediate averages in full
// registers to avoid narrowing shifts between successive blends on ARMv5.
static inline unsigned avg565(unsigned a, unsigned b)
{
    return (a & b) + (((a ^ b) & 0xf7deu) >> 1);
}

static inline uint16_t blend565_q4(uint16_t a, uint16_t b, unsigned q)
{
    unsigned m = avg565(a, b);
    if (q == 2u) {
        return m;
    }
    return q == 1u ? avg565(a, m) : avg565(m, b);
}

static inline unsigned sample_256_to_300(const uint16_t *row, unsigned x)
{
    unsigned phase = (x * 64u * 4u + 37u) / 75u;
    unsigned col = phase >> 2;
    unsigned weight = phase & 3u;
    return weight ? blend565_q4(row[col], row[col + 1], weight) : row[col];
}

// SNES Aspect: 64 source pixels repeat every 75 outputs. Process two
// periods at a time so every store is a word-aligned pair on the ARM9.
// Unrolling lets GCC fold the column indices and quarter-pixel weights.
static void scale_row_256_to_300_filter_rgb565(uint16_t *restrict dest, const uint16_t *restrict row)
{
    typedef uint32_t pair_t __attribute__((may_alias));
    // Both the aligned row cache and the LCD's 10-pixel left margin meet this.
    pair_t *out = __builtin_assume_aligned(dest, 4);
    for (unsigned block = 0; block < 2; ++block) {
#pragma GCC unroll 74
        for (unsigned i = 0; i < 74; ++i) {
            out[i] = sample_256_to_300(row, 2u * i) | (sample_256_to_300(row, 2u * i + 1u) << 16);
        }
        // Clamp the last sample at the right edge of the entire row.
        unsigned last = block ? row[127] : sample_256_to_300(row, 149);
        out[74] = sample_256_to_300(row, 148) | (last << 16);
        row += 128;
        out += 75;
    }
}

static void scale_row_256_to_320_filter_rgb565(uint16_t *dest, const uint16_t *row)
{
    for (unsigned i = 0; i < 63u; ++i) {
        uint16_t p0 = row[0];
        uint16_t p1 = row[1];
        uint16_t p2 = row[2];
        uint16_t p3 = row[3];
        uint16_t p4 = row[4];
        dest[0] = p0;
        dest[1] = avg565(avg565(p0, p1), p1);
        dest[2] = avg565(p1, p2);
        dest[3] = avg565(p2, p3);
        dest[4] = avg565(p3, avg565(p3, p4));
        row += 4;
        dest += 5;
    }
    uint16_t p0 = row[0], p1 = row[1], p2 = row[2], p3 = row[3];
    dest[0] = p0;
    dest[1] = avg565(avg565(p0, p1), p1);
    dest[2] = avg565(p1, p2);
    dest[3] = avg565(p2, p3);
    dest[4] = p3;
}

static void scale_row_256_to_320_filter_indexed(uint16_t *dest, const uint8_t *row, const uint16_t *pal)
{
    for (unsigned i = 0; i < 63u; ++i) {
        uint16_t p0 = pal[row[0]];
        uint16_t p1 = pal[row[1]];
        uint16_t p2 = pal[row[2]];
        uint16_t p3 = pal[row[3]];
        uint16_t p4 = pal[row[4]];
        dest[0] = p0;
        dest[1] = avg565(avg565(p0, p1), p1);
        dest[2] = avg565(p1, p2);
        dest[3] = avg565(p2, p3);
        dest[4] = avg565(p3, avg565(p3, p4));
        row += 4;
        dest += 5;
    }
    uint16_t p0 = pal[row[0]], p1 = pal[row[1]], p2 = pal[row[2]], p3 = pal[row[3]];
    dest[0] = p0;
    dest[1] = avg565(avg565(p0, p1), p1);
    dest[2] = avg565(p1, p2);
    dest[3] = avg565(p2, p3);
    dest[4] = p3;
}

uint32_t *lcd_draw_buffer(void)
{
    return framebuffer[drawing];
}

void lcd_copy_visible(uint32_t *destination)
{
    if (buffer_rgb565[visible]) {
        const uint16_t *src = (const uint16_t *)framebuffer[visible];
        for (unsigned i = 0; i < FRAME_PIXELS; ++i) {
            destination[i] = rgb565_to_xrgb8888(src[i]);
        }
    } else {
        memcpy(destination, framebuffer[visible], sizeof(framebuffer[visible]));
    }
}

static void present_buffer(bool rgb565_mode)
{
    uintptr_t start = (uintptr_t)framebuffer[drawing];
    uintptr_t end = start + (rgb565_mode ? FRAME_PIXELS * sizeof(uint16_t)
                                         : FRAME_PIXELS * sizeof(uint32_t));
    for (uintptr_t line = start; line < end; line += CACHE_LINE_BYTES) {
        // ARM926EJ-S clean D-cache line by MVA for DEBE DMA.
        __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" :: "r"(line) : "memory");
    }
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" :: "r"(0) : "memory");
    buffer_rgb565[drawing] = rgb565_mode;
    frame_pending = true;
}

void lcd_present(void)
{
    present_buffer(false);
}

void lcd_poll(void)
{
    if (!lcd_ready) return;
    uint32_t status = MMIO32(TCON + TCON_INTERRUPT);
    if (status & (1u << 15)) {
        MMIO32(TCON + TCON_INTERRUPT) = status & ~(1u << 15);
        ++vblanks;
        if (frame_pending) {
            scanout_buffer(drawing, buffer_rgb565[drawing]);
            visible = drawing;
            // Keep the previous scanout buffer intact until another flip.
            drawing = (drawing + 1) % FRAME_BUFFERS;
            frame_pending = false;
        }
    }
}

uint32_t lcd_vblanks(void)
{
    return vblanks;
}

bool lcd_frame_pending(void)
{
    return frame_pending;
}

uint32_t lcd_frame_hash(void)
{
    uint32_t hash = 2166136261u;
    if (buffer_rgb565[visible]) {
        const uint16_t *pixels = (const uint16_t *)framebuffer[visible];
        for (unsigned i = 0; i < FRAME_PIXELS; ++i) {
            hash = (hash ^ rgb565_to_xrgb8888(pixels[i])) * 16777619u;
        }
    } else {
        const uint32_t *pixels = framebuffer[visible];
        for (unsigned i = 0; i < FRAME_PIXELS; ++i) {
            hash = (hash ^ pixels[i]) * 16777619u;
        }
    }
    return hash;
}

uint32_t lcd_debug_status(void)
{
    return MMIO32(TCON + TCON_DEBUG);
}

static unsigned minimum(unsigned a, unsigned b)
{
    return a < b ? a : b;
}

static void render_scaled_row(uint16_t *dest, const void *source, unsigned src_y, unsigned pitch,
                              unsigned src_left, unsigned src_width, unsigned w,
                              bool h_filter, bool fast_256_320,
                              const uint16_t *mapped_x, const uint8_t *weights,
                              const uint16_t *pal565)
{
    if (pal565) {
        const uint8_t *row = (const uint8_t *)source + src_y * pitch;
        if (!h_filter) {
            if (w == src_width) {
                const uint8_t *src = row + src_left;
                for (unsigned x = 0; x < w; ++x) {
                    dest[x] = pal565[src[x]];
                }
            } else {
                for (unsigned x = 0; x < w; ++x) {
                    dest[x] = pal565[row[mapped_x[x]]];
                }
            }
        } else if (fast_256_320) {
            scale_row_256_to_320_filter_indexed(dest, row, pal565);
        } else {
            for (unsigned x = 0; x < w; ++x) {
                unsigned col = mapped_x[x];
                unsigned wt = weights[x];
                uint16_t a = pal565[row[col]];
                dest[x] = wt ? blend565_q4(a, pal565[row[col + 1]], wt) : a;
            }
        }
    } else {
        const uint16_t *row = (const uint16_t *)source + src_y * pitch;
        if (!h_filter) {
            if (w == src_width) {
                memcpy(dest, row + src_left, w * sizeof(*dest));
            } else {
                for (unsigned x = 0; x < w; ++x) {
                    dest[x] = row[mapped_x[x]];
                }
            }
        } else if (fast_256_320) {
            scale_row_256_to_320_filter_rgb565(dest, row);
        } else if (src_width == 256u && w == 300u) {
            scale_row_256_to_300_filter_rgb565(dest, row + src_left);
        } else {
            for (unsigned x = 0; x < w; ++x) {
                unsigned col = mapped_x[x];
                unsigned wt = weights[x];
                uint16_t a = row[col];
                dest[x] = wt ? blend565_q4(a, row[col + 1], wt) : a;
            }
        }
    }
}

static void present_game(const void *source, unsigned width, unsigned height, unsigned pitch,
                         const uint32_t *palette, unsigned overscan)
{
    unsigned mode = ui_settings_scaling();
    if (mode == SCALE_AUTO) {
        mode = palette ? SCALE_NATIVE : SCALE_FIT;
    }
    unsigned w = LCD_WIDTH, h = LCD_HEIGHT;
    unsigned integer = minimum(LCD_WIDTH / width, LCD_HEIGHT / height);
    unsigned crop = 0;
    if (overscan && mode == SCALE_FIT) {
        // Nofrendo supplies the per-edge NTSC overscan in scanlines.
        crop = overscan;
    } else if (overscan && mode == SCALE_ASPECT) {
        // NTSC NES pixels are 8:7. Round to an even width for symmetric borders.
        w = minimum(LCD_WIDTH, ((width * 8u + 7u) / 14u) * 2u);
    } else if (mode == SCALE_NATIVE) {
        w = minimum(width, LCD_WIDTH);
        h = minimum(height, LCD_HEIGHT);
    } else if (mode == SCALE_ASPECT) {
        h = minimum(height, LCD_HEIGHT);
        w = minimum(LCD_WIDTH, ((h * 4u + 2u) / 3u + 1u) & ~1u);
    } else if (mode == SCALE_INTEGER && integer) {
        w = width * integer;
        h = height * integer;
    } else if (mode != SCALE_FULL) {
        w = minimum(LCD_WIDTH, width * LCD_HEIGHT / height);
        h = minimum(LCD_HEIGHT, height * LCD_WIDTH / width);
    }
    unsigned src_width = mode == SCALE_NATIVE ? w : width;
    unsigned src_height = mode == SCALE_NATIVE ? h : height - 2u * crop;
    unsigned src_left = (width - src_width) / 2;
    unsigned src_top = (height - src_height) / 2;
    unsigned left = (LCD_WIDTH - w) / 2;
    unsigned top = (LCD_HEIGHT - h) / 2;
    uint16_t mapped_x[LCD_WIDTH];
    uint8_t weights[LCD_WIDTH];
    unsigned filter_mode = ui_settings_filter();
    bool h_filter = (filter_mode != FILTER_NEAREST) && w != src_width && mode != SCALE_INTEGER;
    bool v_filter = (filter_mode == FILTER_BILINEAR) && h != src_height && mode != SCALE_INTEGER;
    bool fast_256_320 = h_filter && src_width == 256u && w == 320u && src_left == 0u;
    bool fast_256_300 = !palette && h_filter && src_width == 256u && w == 300u;
    if (!fast_256_320 && !fast_256_300 && w != src_width) {
        for (unsigned x = 0; x < w; ++x) {
            unsigned step = x * src_width * 16 / w;
            mapped_x[x] = (uint16_t)(src_left + (step >> 4));
            unsigned wt = (step >> 4) + 1 < src_width ? (step & 15u) : 0u;
            weights[x] = (uint8_t)((wt + 2u) >> 2);
            if (weights[x] >= 4u) {
                mapped_x[x] = (uint16_t)(mapped_x[x] + 1u);
                weights[x] = 0u;
            }
        }
    }
    uint16_t pal565[256];
    const uint16_t *pal_ptr = NULL;
    if (palette) {
        for (unsigned i = 0; i < 256; ++i) {
            pal565[i] = xrgb8888_to_rgb565(palette[i]);
        }
        pal_ptr = pal565;
    }
    uint16_t *pixels = (uint16_t *)framebuffer[drawing];
    if (top) {
        memset(pixels, 0, top * LCD_WIDTH * sizeof(*pixels));
    }
    unsigned right = LCD_WIDTH - left - w;
    if (v_filter) {
        static uint16_t row_cache[2][LCD_WIDTH] __attribute__((aligned(4)));
        unsigned cache_y[2] = {UINT32_MAX, UINT32_MAX};
        for (unsigned y = 0; y < h; ++y) {
            unsigned step_y = y * src_height * 16u / h;
            unsigned sy0 = src_top + (step_y >> 4);
            unsigned wy = (sy0 + 1u < src_top + src_height) ? (((step_y & 15u) + 2u) >> 2) : 0u;
            if (wy >= 4u) {
                ++sy0;
                wy = 0u;
            }
            uint16_t *dest = pixels + (y + top) * LCD_WIDTH + left;
            if (left) {
                memset(dest - left, 0, left * sizeof(*dest));
            }
            unsigned s0 = sy0 & 1u;
            if (cache_y[s0] != sy0) {
                render_scaled_row(row_cache[s0], source, sy0, pitch, src_left, src_width, w,
                                  h_filter, fast_256_320, mapped_x, weights, pal_ptr);
                cache_y[s0] = sy0;
            }
            if (!wy) {
                memcpy(dest, row_cache[s0], w * sizeof(*dest));
            } else {
                unsigned sy1 = sy0 + 1u;
                unsigned s1 = sy1 & 1u;
                if (cache_y[s1] != sy1) {
                    render_scaled_row(row_cache[s1], source, sy1, pitch, src_left, src_width, w,
                                      h_filter, fast_256_320, mapped_x, weights, pal_ptr);
                    cache_y[s1] = sy1;
                }
                const uint16_t *r0 = row_cache[s0];
                const uint16_t *r1 = row_cache[s1];
                for (unsigned x = 0; x < w; ++x) {
                    dest[x] = blend565_q4(r0[x], r1[x], wy);
                }
            }
            if (right) {
                memset(dest + w, 0, right * sizeof(*dest));
            }
        }
    } else {
        unsigned prev_src_y = UINT32_MAX;
        for (unsigned y = 0; y < h; ++y) {
            unsigned src_y = src_top + y * src_height / h;
            uint16_t *dest = pixels + (y + top) * LCD_WIDTH + left;
            if (left) {
                memset(dest - left, 0, left * sizeof(*dest));
            }
            if (src_y == prev_src_y) {
                memcpy(dest, dest - LCD_WIDTH, w * sizeof(*dest));
            } else {
                render_scaled_row(dest, source, src_y, pitch, src_left, src_width, w,
                                  h_filter, fast_256_320, mapped_x, weights, pal_ptr);
            }
            if (right) {
                memset(dest + w, 0, right * sizeof(*dest));
            }
            prev_src_y = src_y;
        }
    }
    unsigned bottom = top + h;
    if (bottom < LCD_HEIGHT) {
        memset(pixels + bottom * LCD_WIDTH, 0, (LCD_HEIGHT - bottom) * LCD_WIDTH * sizeof(*pixels));
    }
    present_buffer(true);
}

void lcd_present_rgb565(const uint16_t *source, unsigned width, unsigned height, unsigned pitch)
{
    present_game(source, width, height, pitch, NULL, 0);
}

void lcd_present_indexed(const uint8_t *source, unsigned width, unsigned height, unsigned pitch,
                         const uint32_t *palette, unsigned overscan)
{
    present_game(source, width, height, pitch, palette, overscan);
}
