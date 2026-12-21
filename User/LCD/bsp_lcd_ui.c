/*
 * bsp_lcd_ui.c —— 卡片式仪表盘界面层
 *
 * 静态框架（标题栏/卡片边框/标签/按键底框）只在 UI_Init 画一次；
 * 温湿度数字、触摸坐标只局部刷新对应色块，避免整屏重绘闪烁。
 * 所有坐标来自 bsp_lcd_ui.h 顶部宏与下方布局宏。
 */
#include "bsp_lcd_ui.h"
#include "bsp_lcd.h"
#include <stdio.h>
#include <string.h>

/* ---------- 布局宏（集中管理） ---------- */
#define TITLE_Y        2
#define CARD_Y0        36
#define CARD_Y1        135
#define CARD_HUM_X0    8
#define CARD_HUM_X1    156
#define CARD_TMP_X0    164
#define CARD_TMP_X1    312

#define VAL_HUM_X      20
#define VAL_HUM_Y      82
#define VAL_TMP_X      176
#define VAL_TMP_Y      82

#define STATUS_Y       214

/* 主题色 */
#define CLR_BG        LCD_COLOR_BLACK
#define CLR_TITLE_BG  LCD_COLOR_BLUE
#define CLR_TITLE_FG  LCD_COLOR_WHITE
#define CLR_CARD_BG   LCD_COLOR_DARK
#define CLR_CARD_EDGE LCD_COLOR_CYAN
#define CLR_LABEL     LCD_COLOR_GRAY
#define CLR_HUM       LCD_COLOR_CYAN
#define CLR_TMP       LCD_COLOR_YELLOW
#define CLR_KEY_BG    LCD_COLOR_GRAY
#define CLR_KEY_FG    LCD_COLOR_BLACK
#define CLR_KEY_ON    LCD_COLOR_GREEN

/* ---------- 内部工具 ---------- */

/* 画一个带边框的卡片 */
static void ui_card(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t edge)
{
    LCD_FillRect(x0, y0, x1, y1, CLR_CARD_BG);
    LCD_FillRect(x0, y0, x1, y0 + 1, edge);      /* 上边 */
    LCD_FillRect(x0, y1 - 1, x1, y1, edge);      /* 下边 */
    LCD_FillRect(x0, y0, x0 + 1, y1, edge);      /* 左边 */
    LCD_FillRect(x1 - 1, y0, x1, y1, edge);      /* 右边 */
}

/* 显示 "dd.d" 形式数值（占 4 个字符 + 小数点），scale=3 */
static void ui_value(uint16_t x, uint16_t y, uint8_t intv, uint8_t decv, uint16_t fg)
{
    char s[8];
    s[0] = '0' + (char)(intv / 10);
    s[1] = '0' + (char)(intv % 10);
    s[2] = '.';
    s[3] = '0' + (char)(decv / 10);
    s[4] = '\0';
    LCD_ShowString(x, y, s, 3, fg, CLR_CARD_BG);
}

/* ---------- 对外接口 ---------- */

uint8_t UI_HitTest(uint16_t x, uint16_t y)
{
    if (x >= UI_KEY_LED_X0 && x <= UI_KEY_LED_X1 &&
        y >= UI_KEY_LED_Y0 && y <= UI_KEY_LED_Y1) return 1;
    if (x >= UI_KEY_BEEP_X0 && x <= UI_KEY_BEEP_X1 &&
        y >= UI_KEY_BEEP_Y0 && y <= UI_KEY_BEEP_Y1) return 2;
    return 0;
}

void UI_Init(void)
{
    /* 标题栏 */
    LCD_FillRect(0, 0, LCD_WIDTH - 1, 30, CLR_TITLE_BG);
    LCD_ShowString(8, TITLE_Y + 6, "ENV MONITOR", 3, CLR_TITLE_FG, CLR_TITLE_BG);

    /* 两个卡片 */
    ui_card(CARD_HUM_X0, CARD_Y0, CARD_HUM_X1, CARD_Y1, CLR_CARD_EDGE);
    ui_card(CARD_TMP_X0, CARD_Y0, CARD_TMP_X1, CARD_Y1, CLR_CARD_EDGE);

    LCD_ShowString(CARD_HUM_X0 + 8, CARD_Y0 + 10, "HUM", 2, CLR_LABEL, CLR_CARD_BG);
    LCD_ShowString(CARD_TMP_X0 + 8, CARD_Y0 + 10, "TEMP", 2, CLR_LABEL, CLR_CARD_BG);

    /* 单位（数值右侧固定位置） */
    LCD_ShowString(VAL_HUM_X + 96, VAL_HUM_Y + 4, "%RH", 2, CLR_HUM, CLR_CARD_BG);
    LCD_ShowString(VAL_TMP_X + 96, VAL_TMP_Y + 4, "C", 2, CLR_TMP, CLR_CARD_BG);

    /* 触摸按键底框（未按下） */
    UI_DrawKey(1, 0);
    UI_DrawKey(2, 0);

    /* 底部状态栏 */
    LCD_FillRect(0, STATUS_Y, LCD_WIDTH - 1, LCD_HEIGHT - 1, CLR_TITLE_BG);
    LCD_ShowString(8, STATUS_Y + 6, "TP:---,---", 2, CLR_TITLE_FG, CLR_TITLE_BG);
}

void UI_UpdateHumi(uint8_t hi, uint8_t hd)
{
    /* 先清数值区（含余数位）再写，避免残影 */
    LCD_FillRect(VAL_HUM_X, VAL_HUM_Y, VAL_HUM_X + 92, VAL_HUM_Y + 22, CLR_CARD_BG);
    ui_value(VAL_HUM_X, VAL_HUM_Y, hi, hd, CLR_HUM);
}

void UI_UpdateTemp(uint8_t ti, uint8_t td)
{
    LCD_FillRect(VAL_TMP_X, VAL_TMP_Y, VAL_TMP_X + 92, VAL_TMP_Y + 22, CLR_CARD_BG);
    ui_value(VAL_TMP_X, VAL_TMP_Y, ti, td, CLR_TMP);
}

void UI_UpdateTouch(uint16_t x, uint16_t y)
{
    char s[20];
    LCD_FillRect(0, STATUS_Y, LCD_WIDTH - 1, LCD_HEIGHT - 1, CLR_TITLE_BG);
    snprintf(s, sizeof(s), "TP:%d,%d", (int)x, (int)y);
    LCD_ShowString(8, STATUS_Y + 6, s, 2, CLR_TITLE_FG, CLR_TITLE_BG);
}

void UI_DrawKey(uint8_t key, uint8_t pressed)
{
    uint16_t x0, y0, x1, y1, bg, fg;
    const char *label;

    if (key == 1) { x0 = UI_KEY_LED_X0;  y0 = UI_KEY_LED_Y0;  x1 = UI_KEY_LED_X1;  y1 = UI_KEY_LED_Y1;  label = "LED"; }
    else if (key == 2) { x0 = UI_KEY_BEEP_X0; y0 = UI_KEY_BEEP_Y0; x1 = UI_KEY_BEEP_X1; y1 = UI_KEY_BEEP_Y1; label = "BEEP"; }
    else return;

    if (pressed) { bg = CLR_KEY_ON; fg = LCD_COLOR_BLACK; }
    else         { bg = CLR_KEY_BG; fg = CLR_KEY_FG; }

    LCD_FillRect(x0, y0, x1, y1, bg);
    LCD_FillRect(x0, y0, x1, y0 + 1, LCD_COLOR_WHITE);
    LCD_FillRect(x0, y1 - 1, x1, y1, LCD_COLOR_WHITE);
    /* 标签居中：字符宽 5*2=10 + 间距 2*2=4，即每字符 12px */
    LCD_ShowString((uint16_t)(x0 + (x1 - x0 - (uint16_t)(strlen(label) * 12)) / 2),
                   (uint16_t)(y0 + 20), label, 2, fg, bg);
}

void UI_UpdateStatus(const char *msg)
{
    LCD_FillRect(0, STATUS_Y, LCD_WIDTH - 1, LCD_HEIGHT - 1, CLR_TITLE_BG);
    LCD_ShowString(8, STATUS_Y + 6, msg, 2, LCD_COLOR_WHITE, CLR_TITLE_BG);
}
