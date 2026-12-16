#ifndef __LCD_FONT_H
#define __LCD_FONT_H

#include "main.h"

/* Standard ASCII font matrix (8x16): characters 32..126 */
#define FONT8X16_FIRST_CHAR   32
#define FONT8X16_LAST_CHAR    126
#define FONT8X16_GLYPH_COUNT  (FONT8X16_LAST_CHAR - FONT8X16_FIRST_CHAR + 1)
#define FONT8X16_GLYPH_BYTES  16

extern const uint8_t Font8x16_Full[FONT8X16_GLYPH_COUNT * FONT8X16_GLYPH_BYTES];

#endif /* __LCD_FONT_H */
