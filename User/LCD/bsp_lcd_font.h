/*
 * bsp_lcd_font.h —— 5x7 点阵字库（只带本项目用得到的字符）
 *
 * 每个字符 = 7 行，每行 1 字节（低 5 位 = 5 列，bit4 是第 0 列/最左列）。
 * 显示时由 bsp_lcd.c 的 LCD_ShowCharScale 逐行逐列放大绘出。
 * 要加新字符：在 bsp_lcd_font.c 里加一个 7 字节数组，再在查表函数里补一个 case。
 */
#ifndef __BSP_LCD_FONT_H
#define __BSP_LCD_FONT_H

#include "stm32f10x.h"

/* 按 ASCII 查字模，返回 7 字节指针；不支持的字符返回空格字模 */
const uint8_t *LCD_GetFontBits(char ch);

#endif /* __BSP_LCD_FONT_H */
