#pragma once
void lcd_init(void);
void lcd_draw(int x1, int y1, int x2, int y2, void *src);
void lcd_set_brightness(uint8_t level);
