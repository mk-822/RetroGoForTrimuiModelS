#ifndef MODEL_S_LCD_H
#define MODEL_S_LCD_H

#include <stdbool.h>
#include <stdint.h>

enum { LCD_WIDTH = 320, LCD_HEIGHT = 240 };

uint32_t *lcd_draw_buffer(void);
void lcd_present(void);
void lcd_begin_wake(void);
void lcd_finish_wake(void);
void lcd_poll(void);
void lcd_shutdown(void);
void lcd_set_brightness(unsigned level);
void lcd_set_backlight(bool on);
void lcd_copy_visible(uint32_t *destination);
uint32_t lcd_vblanks(void);
bool lcd_frame_pending(void);
uint32_t lcd_frame_hash(void);
uint32_t lcd_debug_status(void);
void lcd_present_rgb565(const uint16_t *source, unsigned width, unsigned height, unsigned pitch);
void lcd_present_indexed(const uint8_t *source, unsigned width, unsigned height, unsigned pitch,
                         const uint32_t *palette, unsigned overscan);

#endif
