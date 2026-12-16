#ifndef __ILI9341_H
#define __ILI9341_H

#include "main.h"

/* FSMC bank 1 / NE1, RS on A18 (PD13) */
#define LCD_REG  (*((volatile uint16_t *)(0x60000000)))
#define LCD_DATA (*((volatile uint16_t *)(0x60080000)))

/* Portrait orientation (MADCTL = 0x48) */
#define ILI9341_WIDTH   240
#define ILI9341_HEIGHT  320

#define COLOR_DARKGREY 0x4208
#define COLOR_BLUE     0x001F
#define COLOR_ORANGE   0xFD20
#define COLOR_RED      0xF800
#define COLOR_GREEN    0x07E0
#define COLOR_WHITE    0xFFFF
#define COLOR_BLACK    0x0000

void ILI9341_Init(void);
void ILI9341_FillRectangle(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint16_t color);
void ILI9341_DrawChar(uint16_t x, uint16_t y, char ch, uint16_t color, uint16_t bg_color);
void ILI9341_DrawString(uint16_t x, uint16_t y, const char *str, uint16_t color, uint16_t bg_color);

#endif /* __ILI9341_H */
