/*
 * bsp_lcd_ui.h —— 卡片式仪表盘界面层（温湿度 + 计步器）
 *
 * 布局（逻辑坐标 320x240，逆时针 90° 横屏）：
 *   ┌─────────────────────────────────┐
 *   │ ENV MONITOR            (标题栏) │  y=0..30
 *   ├──────────────┬──────────────────┤
 *   │ HUM          │ TEMP             │  卡片区 y=34..104
 *   │   45.0 %RH   │   26.0 C         │
 *   ├─────────────────────────────────┤
 *   │ STEPS   00012                   │  步数卡片 y=110..156
 *   ├──────────┬──────────┬───────────┤
 *   │ [ LED ]  │ [ BEEP ] │ [ STEP+ ] │  触摸按键 y=162..208
 *   ├─────────────────────────────────┤
 *   │ TP: 160,120                    │  状态栏 y=214..239
 *   └─────────────────────────────────┘
 *
 * 设计原则：静态框架只画一次，数字/坐标只做局部刷新（清背景色块再写字符）。
 */
#ifndef __BSP_LCD_UI_H
#define __BSP_LCD_UI_H

#include "stm32f10x.h"

/* ---------- 触摸虚拟按键区域（坐标集中在此，供触摸判断复用） ---------- */
#define UI_KEY_LED_X0   8
#define UI_KEY_LED_Y0   162
#define UI_KEY_LED_X1   104
#define UI_KEY_LED_Y1   208

#define UI_KEY_BEEP_X0  112
#define UI_KEY_BEEP_Y0  162
#define UI_KEY_BEEP_X1  208
#define UI_KEY_BEEP_Y1  208

#define UI_KEY_STEP_X0  216
#define UI_KEY_STEP_Y0  162
#define UI_KEY_STEP_X1  312
#define UI_KEY_STEP_Y1  208

/* 返回按键命中：0=无 1=LED键 2=BEEP键 3=STEP+键 */
uint8_t UI_HitTest(uint16_t x, uint16_t y);

/* ---------- 界面函数 ---------- */
void UI_Init(void);                                  /* 画静态框架（只调用一次） */
void UI_UpdateHumi(uint8_t hi, uint8_t hd);           /* 刷新湿度数字，如 45.0 */
void UI_UpdateTemp(uint8_t ti, uint8_t td);           /* 刷新温度数字，如 26.0 */
void UI_UpdateSteps(uint32_t steps);                  /* 刷新步数（最多 6 位） */
void UI_UpdateTouch(uint16_t x, uint16_t y);          /* 刷新底部 TP:x,y */
void UI_DrawKey(uint8_t key, uint8_t pressed);        /* 画/反色高亮触摸按键 */
void UI_UpdateStatus(const char *msg);                /* 底部状态栏显示短提示 */

#endif /* __BSP_LCD_UI_H */
