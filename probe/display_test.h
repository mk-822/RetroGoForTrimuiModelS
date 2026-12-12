#ifndef DISPLAY_TEST_H
#define DISPLAY_TEST_H

#include "model_s_buttons.h"

void display_test_draw(struct ModelSButtons keys);
void screen_rect(uint32_t *pixels, unsigned x, unsigned y, unsigned w, unsigned h, uint32_t color);
void screen_text(uint32_t *pixels, unsigned x, unsigned y, unsigned scale, const char *label);

#endif
