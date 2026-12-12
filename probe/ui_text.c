#include "ui_text.h"

#include "display_test.h"
#include "model_s_lcd.h"

#include <stddef.h>

struct Glyph {
    uint32_t id_width;
    uint16_t rows[12];
};

extern const struct Glyph font_glyphs[], font_glyphs_end[];

static const struct Glyph *glyph_for(uint32_t codepoint)
{
    size_t lo = 0, hi = (size_t)(font_glyphs_end - font_glyphs);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t id = font_glyphs[mid].id_width & 0xffffffu;
        if (id == codepoint) {
            return &font_glyphs[mid];
        }
        if (id < codepoint) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

static uint32_t next_codepoint(const char **text)
{
    const unsigned char *s = (const unsigned char *)*text;
    unsigned first = *s++;
    *text = (const char *)s;
    if (first < 0x80) {
        return first;
    }
    unsigned remaining, value, minimum;
    if (first >= 0xc2 && first <= 0xdf) {
        remaining = 1; value = first & 0x1f; minimum = 0x80;
    } else if (first >= 0xe0 && first <= 0xef) {
        remaining = 2; value = first & 0x0f; minimum = 0x800;
    } else if (first >= 0xf0 && first <= 0xf4) {
        remaining = 3; value = first & 7; minimum = 0x10000;
    } else {
        return 0xfffd;
    }
    while (remaining--) {
        if ((*s & 0xc0) != 0x80) {
            return 0xfffd;
        }
        value = (value << 6) | (*s++ & 0x3f);
    }
    *text = (const char *)s;
    return value >= minimum && value <= 0x10ffff && (value < 0xd800 || value > 0xdfff) ? value : 0xfffd;
}

unsigned ui_text_width(const char *text)
{
    unsigned width = 0;
    while (*text) {
        const struct Glyph *glyph = glyph_for(next_codepoint(&text));
        width += glyph ? glyph->id_width >> 24 : 8;
    }
    return width;
}

void ui_text(uint32_t *pixels, unsigned x, unsigned y, unsigned width,
             const char *text, unsigned scale, uint32_t color)
{
    if (x >= LCD_WIDTH || y >= LCD_HEIGHT || !scale) {
        return;
    }
    if (width > LCD_WIDTH - x) {
        width = LCD_WIDTH - x;
    }
    unsigned end = x + width;
    static const uint16_t missing[12] = {
        0, 0x7e00, 0x4200, 0x4200, 0x5a00, 0x5a00, 0x4200, 0x4200, 0x4200, 0x7e00, 0, 0
    };
    while (*text) {
        const struct Glyph *glyph = glyph_for(next_codepoint(&text));
        unsigned advance = glyph ? glyph->id_width >> 24 : 8;
        if (advance * scale > end - x) {
            break;
        }
        const uint16_t *rows = glyph ? glyph->rows : missing;
        for (unsigned row = 0; row < 12; ++row) {
            uint16_t bits = rows[row];
            if (!bits) {
                continue;
            }
            for (unsigned col = 0; col < advance; ++col) {
                if (bits & (0x8000u >> col)) {
                    screen_rect(pixels, x + col * scale, y + row * scale, scale, scale, color);
                }
            }
        }
        x += advance * scale;
    }
}
