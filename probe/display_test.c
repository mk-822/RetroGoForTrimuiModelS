#include "display_test.h"
#include "model_s_lcd.h"

void screen_rect(uint32_t *pixels, unsigned x, unsigned y, unsigned w, unsigned h, uint32_t color)
{
    for (unsigned row = y; row < y + h; ++row) {
        for (unsigned col = x; col < x + w; ++col) {
            pixels[row * LCD_WIDTH + col] = color;
        }
    }
}

void screen_text(uint32_t *pixels, unsigned x, unsigned y, unsigned scale, const char *label)
{
    // Five columns per glyph, with the low bit in each column at the top.
    static const uint8_t font[26][5] = {
        {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x49,0x49,0x49,0x36},
        {0x3e,0x41,0x41,0x41,0x22}, {0x7f,0x41,0x41,0x22,0x1c},
        {0x7f,0x49,0x49,0x49,0x41}, {0x7f,0x09,0x09,0x09,0x01},
        {0x3e,0x41,0x49,0x49,0x7a}, {0x7f,0x08,0x08,0x08,0x7f},
        {0x41,0x41,0x7f,0x41,0x41}, {0x20,0x40,0x41,0x3f,0x01},
        {0x7f,0x08,0x14,0x22,0x41}, {0x7f,0x40,0x40,0x40,0x40},
        {0x7f,0x02,0x0c,0x02,0x7f}, {0x7f,0x04,0x08,0x10,0x7f},
        {0x3e,0x41,0x41,0x41,0x3e}, {0x7f,0x09,0x09,0x09,0x06},
        {0x3e,0x41,0x51,0x21,0x5e}, {0x7f,0x09,0x19,0x29,0x46},
        {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7f,0x01,0x01},
        {0x3f,0x40,0x40,0x40,0x3f}, {0x1f,0x20,0x40,0x20,0x1f},
        {0x7f,0x20,0x18,0x20,0x7f}, {0x63,0x14,0x08,0x14,0x63},
        {0x03,0x04,0x78,0x04,0x03}, {0x61,0x51,0x49,0x45,0x43}
    };
    static const uint8_t numbers[10][5] = {
        {0x3e,0x51,0x49,0x45,0x3e}, {0,0x42,0x7f,0x40,0},
        {0x62,0x51,0x49,0x49,0x46}, {0x22,0x41,0x49,0x49,0x36},
        {0x18,0x14,0x12,0x7f,0x10}, {0x27,0x45,0x45,0x45,0x39},
        {0x3e,0x49,0x49,0x49,0x32}, {1,1,0x71,9,7},
        {0x36,0x49,0x49,0x49,0x36}, {0x26,0x49,0x49,0x49,0x3e},
    };
    static const char punctuation[] = "!-./~_?";
    static const uint8_t marks[][5] = {
        {0,0,0x5f,0,0}, {8,8,8,8,8}, {0,0,0x60,0,0}, {0x20,0x10,8,4,2},
        {8,4,8,0x10,8}, {0x40,0x40,0x40,0x40,0x40}, {2,1,0x51,9,6},
    };
    for (; *label && x + 5 * scale <= LCD_WIDTH; ++label, x += 6 * scale) {
        char c = *label;
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        const uint8_t *glyph;
        if (c >= 'A' && c <= 'Z') {
            glyph = font[c - 'A'];
        } else if (c >= '0' && c <= '9') {
            glyph = numbers[c - '0'];
        } else {
            unsigned i = 0;
            while (punctuation[i] && punctuation[i] != c) {
                ++i;
            }
            if (!punctuation[i]) {
                continue;
            }
            glyph = marks[i];
        }
        for (unsigned col = 0; col < 5; ++col) {
            for (unsigned row = 0; row < 7; ++row) {
                if (glyph[col] & (1u << row)) {
                    screen_rect(pixels, x + col * scale, y + row * scale, scale, scale, 0xf2f5f8);
                }
            }
        }
    }
}

void display_test_draw(struct ModelSButtons keys)
{
    static const struct {
        uint16_t x, y;
        const char *label;
    } tiles[BUTTON_COUNT] = {
        [BUTTON_UP] = {62, 111, "UP"}, [BUTTON_DOWN] = {62, 171, "DOWN"},
        [BUTTON_LEFT] = {14, 141, "LEFT"}, [BUTTON_RIGHT] = {110, 141, "RIGHT"},
        [BUTTON_A] = {262, 141, "A"}, [BUTTON_B] = {214, 171, "B"},
        [BUTTON_X] = {214, 111, "X"}, [BUTTON_Y] = {166, 141, "Y"},
        [BUTTON_START] = {214, 204, "START"}, [BUTTON_SELECT] = {62, 204, "SELECT"},
        [BUTTON_MENU] = {138, 204, "MENU"}, [BUTTON_L] = {14, 81, "L"},
        [BUTTON_R] = {262, 81, "R"}
    };
    uint32_t *pixels = lcd_draw_buffer();
    screen_rect(pixels, 0, 0, LCD_WIDTH, LCD_HEIGHT, 0x101c29);
    screen_text(pixels, 15, 13, 2, "MODEL S");
    screen_text(pixels, 15, 36, 1, "LCD AND BUTTON TEST");
    screen_rect(pixels, 15, 54, 94, 16, 0xff0000);
    screen_rect(pixels, 113, 54, 94, 16, 0x00ff00);
    screen_rect(pixels, 211, 54, 94, 16, 0x0000ff);

    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        uint16_t bit = (uint16_t)(1u << i);
        unsigned x = tiles[i].x;
        unsigned y = tiles[i].y;
        uint32_t fill = (keys.held & bit) ? 0x166a42 : 0x293e51;
        screen_rect(pixels, x, y, 44, 24, fill);
        if (keys.released & bit) {
            screen_rect(pixels, x, y + 22, 44, 2, 0x62d798);
        }
        screen_text(pixels, x + 4, y + 8, 1, tiles[i].label);
    }
    lcd_present();
}
