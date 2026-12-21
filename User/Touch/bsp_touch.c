/*
 * bsp_touch.c —— XPT2046 四线电阻触摸屏驱动（软件模拟 SPI）
 *
 * 通信：先拉低 CS，通过 DIN 送 8 位控制字，再读 12 位转换结果；
 *       每次读 X / Y 各做一次，取多次中值滤波更稳。
 *
 * 控制字位定义：
 *   bit7  = 1          起始位
 *   bit6..4 = 通道选择  0b101=Y坐标, 0b001=X坐标
 *   bit3  = 1          12 位精度
 *   bit2  = 0          差分参考
 *   bit1..0 = 00       电源常开
 *
 * 坐标映射：原始 ADC 0~4095 映射到屏幕 0~LCD_WIDTH/HEIGHT；
 *   TOUCH_SWAP_XY=1 时交换 X/Y 以匹配逆时针 90° 显示方向。
 */
#include "bsp_touch.h"
#include "bsp_lcd.h"

/* ---------- 原始 ADC 校准范围（用实测值替换可获得更准的坐标） ---------- */
#define TP_X_RAW_MIN   380
#define TP_X_RAW_MAX   3900
#define TP_Y_RAW_MIN   260
#define TP_Y_RAW_MAX   3850

/* 少量延时（软件 SPI 用，调度器启动后触摸在任务中调用，延时极短无影响） */
static void tp_delay(void)
{
    volatile uint8_t i;
    for (i = 0; i < 6; i++) { __NOP(); }
}

/* ---------- SPI 底层：写一个字节 ---------- */
static void TP_SPI_WriteByte(uint8_t data)
{
    uint8_t i;
    for (i = 0; i < 8; i++)
    {
        TP_DCLK_CLR();
        if (data & 0x80) TP_DIN_SET(); else TP_DIN_CLR();
        data <<= 1;
        tp_delay();
        TP_DCLK_SET();
        tp_delay();
    }
}

/* ---------- SPI 底层：读 12 位 ---------- */
static uint16_t TP_SPI_Read12(void)
{
    uint16_t val = 0;
    uint8_t i;
    for (i = 0; i < 12; i++)
    {
        TP_DCLK_CLR();
        tp_delay();
        TP_DCLK_SET();
        val <<= 1;
        if (TP_DOUT_READ()) val |= 0x0001;
        tp_delay();
    }
    return val;
}

/* 读某个通道的原始 ADC 值（cmd: 0xD0=Y, 0x90=X） */
static uint16_t TP_ReadChannel(uint8_t cmd)
{
    uint16_t val;
    TP_CS_CLR();
    TP_SPI_WriteByte(cmd);
    tp_delay();
    val = TP_SPI_Read12();
    TP_CS_SET();
    return (uint16_t)(val >> 0);   /* 12 位有效 */
}

/* 中值滤波：读 3 次取中间值 */
static uint16_t TP_ReadMedian(uint8_t cmd)
{
    uint16_t a, b, c, t;
    a = TP_ReadChannel(cmd);
    b = TP_ReadChannel(cmd);
    c = TP_ReadChannel(cmd);
    /* 三数取中 */
    if (a > b) { t = a; a = b; b = t; }
    if (b > c) { t = b; b = c; c = t; }
    if (a > b) { t = a; a = b; b = t; }
    return b;
}

/* 原始 ADC -> 屏幕坐标（带边界保护） */
static uint16_t TP_Map(uint16_t raw, uint16_t raw_min, uint16_t raw_max, uint16_t screen_max)
{
    int32_t v;
    if (raw <= raw_min) return 0;
    if (raw >= raw_max) return screen_max;
    v = ((int32_t)(raw - raw_min) * (int32_t)screen_max) / (int32_t)(raw_max - raw_min);
    if (v < 0) v = 0;
    if (v > screen_max) v = screen_max;
    return (uint16_t)v;
}

void TP_Init(void)
{
    GPIO_InitTypeDef g;

    RCC_APB2PeriphClockCmd(TP_CLK | TP_CS_CLK, ENABLE);

    /* DCLK(PE0) / DIN(PE2) / CS(PD13)：推挽输出 */
    g.GPIO_Mode  = GPIO_Mode_Out_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    g.GPIO_Pin   = TP_DCLK_PIN | TP_DIN_PIN;
    GPIO_Init(TP_DCLK_PORT, &g);
    g.GPIO_Pin = TP_CS_PIN;
    GPIO_Init(TP_CS_PORT, &g);

    /* DOUT(PE4) / PENIRQ(PE3)：浮空输入 */
    g.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    g.GPIO_Pin  = TP_DOUT_PIN | TP_IRQ_PIN;
    GPIO_Init(TP_DOUT_PORT, &g);

    TP_DCLK_CLR();
    TP_CS_SET();      /* 未选中 */
}

uint8_t TP_ReadXY(uint16_t *x, uint16_t *y)
{
    uint16_t raw_x, raw_y;

    if (!TP_PEN_DOWN()) return 0;    /* 未按下 */

    /* XPT2046：0x90 读 X，0xD0 读 Y */
    raw_x = TP_ReadMedian(0x90);
    raw_y = TP_ReadMedian(0xD0);

#if TOUCH_SWAP_XY
    /* 逆时针 90°：交换 X/Y，并按交换后的轴映射 */
    *x = TP_Map(raw_y, TP_Y_RAW_MIN, TP_Y_RAW_MAX, LCD_WIDTH - 1);
    *y = TP_Map(raw_x, TP_X_RAW_MIN, TP_X_RAW_MAX, LCD_HEIGHT - 1);
#else
    *x = TP_Map(raw_x, TP_X_RAW_MIN, TP_X_RAW_MAX, LCD_WIDTH - 1);
    *y = TP_Map(raw_y, TP_Y_RAW_MIN, TP_Y_RAW_MAX, LCD_HEIGHT - 1);
#endif
    return 1;
}
