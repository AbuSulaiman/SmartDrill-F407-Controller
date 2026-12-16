#include "ili9341.h"
#include "lcd_font.h"

#define CHAR_CELL_W   9u    /* 8 glyph columns + 1 blank column */
#define CHAR_CELL_H   16u

static void ILI9341_Write_Cmd(uint16_t cmd) {
    LCD_REG = cmd;
}

static void ILI9341_Write_Data(uint16_t data) {
    LCD_DATA = data;
}

static void ILI9341_Set_Address_Window(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2) {
    ILI9341_Write_Cmd(0x2A);
    ILI9341_Write_Data(x1 >> 8);
    ILI9341_Write_Data(x1 & 0xFF);
    ILI9341_Write_Data(x2 >> 8);
    ILI9341_Write_Data(x2 & 0xFF);

    ILI9341_Write_Cmd(0x2B);
    ILI9341_Write_Data(y1 >> 8);
    ILI9341_Write_Data(y1 & 0xFF);
    ILI9341_Write_Data(y2 >> 8);
    ILI9341_Write_Data(y2 & 0xFF);

    ILI9341_Write_Cmd(0x2C);
}

void ILI9341_Init(void) {
    /* V33: hardware reset is shared with board NRST, not PE1. */
    HAL_Delay(120);
    ILI9341_Write_Cmd(0x01);
    HAL_Delay(120);

    ILI9341_Write_Cmd(0x28);

    ILI9341_Write_Cmd(0xC0);
    ILI9341_Write_Data(0x23);

    ILI9341_Write_Cmd(0xC1);
    ILI9341_Write_Data(0x10);

    ILI9341_Write_Cmd(0xC5);
    ILI9341_Write_Data(0x3E);
    ILI9341_Write_Data(0x28);

    ILI9341_Write_Cmd(0x36);
    ILI9341_Write_Data(0x48);

    ILI9341_Write_Cmd(0x3A);
    ILI9341_Write_Data(0x55);

    ILI9341_Write_Cmd(0x20);

    ILI9341_Write_Cmd(0x13);

    ILI9341_Write_Cmd(0x11);
    HAL_Delay(120);

    ILI9341_Write_Cmd(0x29);
    HAL_Delay(20);
}

void ILI9341_FillRectangle(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint16_t color) {
    if ((x >= ILI9341_WIDTH) || (y >= ILI9341_HEIGHT)) return;
    if ((width == 0u) || (height == 0u)) return;
    if (((uint32_t)x + width) > ILI9341_WIDTH)   width  = (uint16_t)(ILI9341_WIDTH - x);
    if (((uint32_t)y + height) > ILI9341_HEIGHT) height = (uint16_t)(ILI9341_HEIGHT - y);

    ILI9341_Set_Address_Window(x, y, (uint16_t)(x + width - 1u), (uint16_t)(y + height - 1u));

    uint32_t total_pixels = (uint32_t)width * height;
    for (uint32_t i = 0; i < total_pixels; i++) {
        ILI9341_Write_Data(color);
    }
}

/* One address window per character (9x16 cell) instead of one per pixel:
 * about 10x fewer bus cycles, so the main loop (and the STOP button poll)
 * is not held up by display updates. */
void ILI9341_DrawChar(uint16_t x, uint16_t y, char ch, uint16_t color, uint16_t bg_color) {
    if ((ch < FONT8X16_FIRST_CHAR) || (ch > FONT8X16_LAST_CHAR)) ch = ' ';
    if ((x >= ILI9341_WIDTH) || ((uint32_t)y + CHAR_CELL_H > ILI9341_HEIGHT)) return;

    uint16_t cell_w = CHAR_CELL_W;
    if (((uint32_t)x + cell_w) > ILI9341_WIDTH) cell_w = (uint16_t)(ILI9341_WIDTH - x);

    const uint8_t *glyph = &Font8x16_Full[(uint32_t)(ch - FONT8X16_FIRST_CHAR) * FONT8X16_GLYPH_BYTES];

    ILI9341_Set_Address_Window(x, y, (uint16_t)(x + cell_w - 1u), (uint16_t)(y + CHAR_CELL_H - 1u));

    for (uint8_t row = 0; row < CHAR_CELL_H; row++) {
        uint8_t b = glyph[row];
        for (uint8_t col = 0; col < cell_w; col++) {
            uint8_t on = (col < 8u) ? (uint8_t)(b & (0x80u >> col)) : 0u;
            ILI9341_Write_Data(on ? color : bg_color);
        }
    }
}

void ILI9341_DrawString(uint16_t x, uint16_t y, const char *str, uint16_t color, uint16_t bg_color) {
    while (*str) {
        ILI9341_DrawChar(x, y, *str, color, bg_color);
        x = (uint16_t)(x + CHAR_CELL_W);
        str++;
    }
}
