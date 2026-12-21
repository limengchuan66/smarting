/*
 * bsp_touch.h —— XPT2046 四线电阻触摸屏驱动（软件模拟 SPI）
 *
 * 硬件连接（依据指南者原理图）：
 *   DCLK   = PE0    时钟（输出）
 *   DIN    = PE2    主机输出->触摸芯片输入（MOSI，输出）
 *   DOUT   = PE4    触摸芯片输出->主机输入（MISO，输入）
 *   CS     = PD13   片选（输出，低有效）
 *   PENIRQ = PE3    触摸中断（输入，按下为低）
 *
 * 方向：屏幕逆时针 90°（MADCTL=0x28），故 TOUCH_SWAP_XY=1 交换 X/Y 使坐标对准。
 *       改屏幕方向必须同步改 MADCTL 与 TOUCH_SWAP_XY。
 */
#ifndef __BSP_TOUCH_H
#define __BSP_TOUCH_H

#include "stm32f10x.h"

/* ---------- 方向：必须与 bsp_lcd.c 的 MADCTL 同步 ---------- */
#define TOUCH_SWAP_XY   1      /* 逆时针 90°：交换 X/Y */

/* ---------- 引脚 ---------- */
#define TP_DCLK_PORT  GPIOE
#define TP_DCLK_PIN   GPIO_Pin_0
#define TP_DIN_PORT   GPIOE
#define TP_DIN_PIN    GPIO_Pin_2
#define TP_DOUT_PORT  GPIOE
#define TP_DOUT_PIN   GPIO_Pin_4
#define TP_CS_PORT    GPIOD
#define TP_CS_PIN     GPIO_Pin_13
#define TP_IRQ_PORT   GPIOE
#define TP_IRQ_PIN    GPIO_Pin_3
#define TP_CLK        RCC_APB2Periph_GPIOE
#define TP_CS_CLK     RCC_APB2Periph_GPIOD

/* ---------- 引脚操作 ---------- */
#define TP_DCLK_SET()  GPIO_SetBits(TP_DCLK_PORT, TP_DCLK_PIN)
#define TP_DCLK_CLR()  GPIO_ResetBits(TP_DCLK_PORT, TP_DCLK_PIN)
#define TP_DIN_SET()   GPIO_SetBits(TP_DIN_PORT, TP_DIN_PIN)
#define TP_DIN_CLR()   GPIO_ResetBits(TP_DIN_PORT, TP_DIN_PIN)
#define TP_DOUT_READ() GPIO_ReadInputDataBit(TP_DOUT_PORT, TP_DOUT_PIN)
#define TP_CS_SET()    GPIO_SetBits(TP_CS_PORT, TP_CS_PIN)
#define TP_CS_CLR()    GPIO_ResetBits(TP_CS_PORT, TP_CS_PIN)
#define TP_PEN_DOWN()  (GPIO_ReadInputDataBit(TP_IRQ_PORT, TP_IRQ_PIN) == Bit_RESET)

/* ---------- 对外函数 ---------- */
void TP_Init(void);
uint8_t TP_ReadXY(uint16_t *x, uint16_t *y);  /* 返回 1=按下并读到坐标，0=未按下 */

#endif /* __BSP_TOUCH_H */
