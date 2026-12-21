/*
 * bsp_lcd.h —— ILI9341 液晶屏底层驱动（野火“指南者” FSMC 16 位并口）
 *
 * 硬件连接（依据指南者原理图）：
 *   FSMC_NE1 = PD7   片选
 *   RS(A16)  = PD11  0=命令 1=数据（必须配复用推挽，漏配会白屏）
 *   NWE/NOE  = PD5/PD4
 *   D0~D15   = PD14/PD15/PD0/PD1、PE7~PE15、PD8/PD9/PD10
 *   LCD_RST  = PE1   低有效
 *   LCD_BL   = PD12  低电平亮（注意：拉高是灭！）
 *
 * 关键坑：FSMC 地址偏移是 1<<17（0x60020000），16 位总线时 A16 对应 HADDR[17]。
 * 当前屏幕方向：逆时针 90°（MADCTL=0x28），逻辑分辨率 320(宽) x 240(高)。
 */
#ifndef __BSP_LCD_H
#define __BSP_LCD_H

#include "stm32f10x.h"

/* ---------- 逻辑分辨率（逆时针 90° 横屏） ---------- */
#define LCD_WIDTH   320
#define LCD_HEIGHT  240

/* ---------- 常用颜色（RGB565） ---------- */
#define LCD_COLOR_BLACK   0x0000
#define LCD_COLOR_WHITE   0xFFFF
#define LCD_COLOR_RED     0xF800
#define LCD_COLOR_GREEN   0x07E0
#define LCD_COLOR_BLUE    0x001F
#define LCD_COLOR_GRAY    0x8410
#define LCD_COLOR_DARK    0x000F
#define LCD_COLOR_YELLOW  0xFFE0
#define LCD_COLOR_CYAN    0x07FF

/* ---------- 对外函数 ---------- */
void LCD_Init(void);
void LCD_Reset(void);

/* 基础画点/填充 */
void LCD_DrawPoint(uint16_t x, uint16_t y, uint16_t color);
void LCD_FillRect(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color);
void LCD_Clear(uint16_t color);

/* 字符显示：scale=放大倍数(1~4)，支持反色 fg/bg 互换 */
void LCD_ShowCharScale(uint16_t x, uint16_t y, char ch,
                       uint8_t scale, uint16_t fg, uint16_t bg);
void LCD_ShowString(uint16_t x, uint16_t y, const char *str,
                    uint8_t scale, uint16_t fg, uint16_t bg);

#endif /* __BSP_LCD_H */
