#pragma once
#include <stdint.h>
void battery_init(void);
void battery_poll(uint32_t now);
unsigned battery_adc(void);
unsigned battery_bars(void);
void battery_draw(uint32_t *pixels, unsigned x, unsigned y);
