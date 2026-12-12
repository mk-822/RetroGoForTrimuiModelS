#ifndef MODEL_S_UI_TEXT_H
#define MODEL_S_UI_TEXT_H

#include <stdint.h>

unsigned ui_text_width(const char *text);
void ui_text(uint32_t *pixels, unsigned x, unsigned y, unsigned width,
             const char *text, unsigned scale, uint32_t color);

#endif
