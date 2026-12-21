/*
 * bsp_lcd.c —— ILI9341 液晶屏底层驱动（FSMC 16 位并口）
 *
 * 只做底层：FSMC/IO 初始化、ILI9341 初始化序列、画点、填充矩形、字符显示。
 * 界面排版在 bsp_lcd_ui.c，点阵字库在 bsp_lcd_font.c。
 *
 * 关键坑（务必遵守）：
 *   1) FSMC 地址偏移 1<<17 = 0x60020000，16 位总线时 A16 对应 HADDR[17]，写成 1<<16 是错的
 *   2) PD11(RS) 必须配 GPIO_Mode_AF_PP，漏配则白屏
 *   3) 工程必须含 stm32f10x_fsmc.c，否则链接报 L6218E、hex 不更新
 *   4) 背光 PD12 低电平亮（拉高=灭）
 *   5) 当前方向 MADCTL=0x28（逆时针 90°），须与 bsp_touch.h 的 TOUCH_SWAP_XY=1 同步
 */
#include "bsp_lcd.h"
#include "bsp_lcd_font.h"

/* ---------- FSMC Bank1 NE1 地址 ---------- */
/* NE1 基址 0x60000000；RS 接 A16，16 位总线下 A16 对应 HADDR[17] */
#define FSMC_LCD_BASE     ((uint32_t)0x60000000UL)
#define LCD_REG_ADDR      (*(volatile uint16_t *)(FSMC_LCD_BASE))                  /* RS=0 写命令 */
#define LCD_DATA_ADDR     (*(volatile uint16_t *)(FSMC_LCD_BASE + (1UL << 17)))    /* RS=1 写数据 = 0x60020000 */

/* ---------- 控制引脚 ---------- */
#define LCD_RST_PORT  GPIOE
#define LCD_RST_PIN   GPIO_Pin_1
#define LCD_RST_CLK   RCC_APB2Periph_GPIOE
#define LCD_BL_PORT   GPIOD
#define LCD_BL_PIN    GPIO_Pin_12
#define LCD_BL_CLK    RCC_APB2Periph_GPIOD

#define LCD_RST_LOW()  GPIO_ResetBits(LCD_RST_PORT, LCD_RST_PIN)
#define LCD_RST_HIGH() GPIO_SetBits(LCD_RST_PORT, LCD_RST_PIN)
#define LCD_BL_ON()    GPIO_ResetBits(LCD_BL_PORT, LCD_BL_PIN)   /* 低电平亮 */
#define LCD_BL_OFF()   GPIO_SetBits(LCD_BL_PORT, LCD_BL_PIN)

/* 简单延时（调度器启动前用；启动后 LCD 初始化已完成，仅刷新时无需延时） */
static void lcd_delay_ms(uint32_t ms)
{
    uint32_t i;
    while (ms--)
        for (i = 0; i < 8000; i++) { __NOP(); }
}

/* ---------- 写命令/写数据 ---------- */
static void LCD_WriteReg(uint8_t reg)
{
    LCD_REG_ADDR = reg;
}

static void LCD_WriteData(uint16_t data)
{
    LCD_DATA_ADDR = data;
}

static void LCD_WriteRegData(uint8_t reg, uint16_t data)
{
    LCD_REG_ADDR = reg;
    LCD_DATA_ADDR = data;
}

/* ---------- FSMC 与 GPIO 初始化 ---------- */
static void LCD_FSMC_Init(void)
{
    GPIO_InitTypeDef g;
    FSMC_NORSRAMInitTypeDef f;
    FSMC_NORSRAMTimingInitTypeDef t;

    /* 打开时钟：GPIOD/GPIOE/AFIO 在 APB2，FSMC 在 AHB（本库版本宏名 RCC_AHBPeriph_FSMC） */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOD | RCC_APB2Periph_GPIOE |
                           RCC_APB2Periph_AFIO, ENABLE);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_FSMC, ENABLE);

    /* 控制线：NE1=PD7、NOE=PD4、NWE=PD5、RS(A16)=PD11 —— 全部复用推挽 */
    g.GPIO_Pin   = GPIO_Pin_4 | GPIO_Pin_5 | GPIO_Pin_7 | GPIO_Pin_11;
    g.GPIO_Mode  = GPIO_Mode_AF_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOD, &g);

    /* 数据线低 8 位：PD14(D0)/PD15(D1)/PD0(D2)/PD1(D3) */
    g.GPIO_Pin = GPIO_Pin_14 | GPIO_Pin_15 | GPIO_Pin_0 | GPIO_Pin_1;
    GPIO_Init(GPIOD, &g);

    /* 数据线高 8 位：PE7~PE15(D4~D12) */
    g.GPIO_Pin = GPIO_Pin_7 | GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10 |
                 GPIO_Pin_11 | GPIO_Pin_12 | GPIO_Pin_13 | GPIO_Pin_14 | GPIO_Pin_15;
    GPIO_Init(GPIOE, &g);

    /* 数据线中 4 位：PD8(D13)/PD9(D14)/PD10(D15) —— 注意 PD8~PD10 在 FSMC NE1 复用 */
    g.GPIO_Pin = GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10;
    GPIO_Init(GPIOD, &g);

    /* 复位脚 PE1、背光 PD12：普通推挽输出 */
    RCC_APB2PeriphClockCmd(LCD_RST_CLK | LCD_BL_CLK, ENABLE);
    g.GPIO_Pin   = LCD_RST_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LCD_RST_PORT, &g);
    g.GPIO_Pin = LCD_BL_PIN;
    GPIO_Init(LCD_BL_PORT, &g);
    LCD_BL_OFF();   /* 先灭背光，初始化完成后再开，避免花屏 */

    /* FSMC 异步 SRAM 时序（Mode A） */
    t.FSMC_AddressSetupTime      = 0x02;
    t.FSMC_AddressHoldTime       = 0x00;
    t.FSMC_DataSetupTime         = 0x05;
    t.FSMC_BusTurnAroundDuration = 0x00;
    t.FSMC_CLKDivision           = 0x00;
    t.FSMC_DataLatency           = 0x00;
    t.FSMC_AccessMode            = FSMC_AccessMode_A;

    f.FSMC_Bank                  = FSMC_Bank1_NORSRAM1;
    f.FSMC_DataAddressMux        = FSMC_DataAddressMux_Disable;
    f.FSMC_MemoryType            = FSMC_MemoryType_SRAM;
    f.FSMC_MemoryDataWidth       = FSMC_MemoryDataWidth_16b;
    f.FSMC_BurstAccessMode       = FSMC_BurstAccessMode_Disable;
    f.FSMC_WaitSignalPolarity    = FSMC_WaitSignalPolarity_Low;
    f.FSMC_WrapMode              = FSMC_WrapMode_Disable;
    f.FSMC_WaitSignalActive      = FSMC_WaitSignalActive_BeforeWaitState;
    f.FSMC_WriteOperation        = FSMC_WriteOperation_Enable;
    f.FSMC_WaitSignal            = FSMC_WaitSignal_Disable;
    f.FSMC_ExtendedMode          = FSMC_ExtendedMode_Disable;
    f.FSMC_WriteBurst            = FSMC_WriteBurst_Disable;
    f.FSMC_ReadWriteTimingStruct = &t;
    f.FSMC_WriteTimingStruct     = &t;

    FSMC_NORSRAMInit(&f);
    FSMC_NORSRAMCmd(FSMC_Bank1_NORSRAM1, ENABLE);
}

/* ---------- 硬件复位 ---------- */
void LCD_Reset(void)
{
    LCD_RST_LOW();
    lcd_delay_ms(50);
    LCD_RST_HIGH();
    lcd_delay_ms(120);
}

/* ---------- ILI9341 初始化序列 ---------- */
static void LCD_ILI9341_Init(void)
{
    LCD_WriteReg(0xCF); LCD_WriteData(0x00); LCD_WriteData(0xC1); LCD_WriteData(0x30);
    LCD_WriteReg(0xED); LCD_WriteData(0x64); LCD_WriteData(0x03); LCD_WriteData(0x12); LCD_WriteData(0x81);
    LCD_WriteReg(0xE8); LCD_WriteData(0x85); LCD_WriteData(0x00); LCD_WriteData(0x78);
    LCD_WriteReg(0xCB); LCD_WriteData(0x39); LCD_WriteData(0x2C); LCD_WriteData(0x00); LCD_WriteData(0x34); LCD_WriteData(0x02);
    LCD_WriteReg(0xF7); LCD_WriteData(0x20);
    LCD_WriteReg(0xEA); LCD_WriteData(0x00); LCD_WriteData(0x00);

    LCD_WriteRegData(0xC0, 0x23);   /* 电源控制 1 */
    LCD_WriteRegData(0xC1, 0x10);   /* 电源控制 2 */
    LCD_WriteRegData(0xC5, 0x3E); LCD_WriteData(0x28);   /* VCOM 控制 */
    LCD_WriteRegData(0xC7, 0x86);   /* VCOM 偏移 */

    /* 方向：0x28 = 逆时针 90°（须与 bsp_touch.h 的 TOUCH_SWAP_XY=1 同步） */
    LCD_WriteRegData(0x36, 0x28);
    LCD_WriteRegData(0x3A, 0x55);   /* 16 位 RGB565 */

    LCD_WriteRegData(0xB1, 0x00); LCD_WriteData(0x18);
    LCD_WriteRegData(0xB6, 0x08); LCD_WriteData(0x82); LCD_WriteData(0x27);
    LCD_WriteRegData(0xF2, 0x00);   /* 关闭 3GAMMA */
    LCD_WriteRegData(0x26, 0x01);   /* gamma 曲线 */

    /* 正 gamma */
    LCD_WriteReg(0xE0);
    LCD_WriteData(0x0F); LCD_WriteData(0x31); LCD_WriteData(0x2B); LCD_WriteData(0x0C);
    LCD_WriteData(0x10); LCD_WriteData(0x09); LCD_WriteData(0x54); LCD_WriteData(0xA1);
    LCD_WriteData(0x32); LCD_WriteData(0x0C); LCD_WriteData(0x10); LCD_WriteData(0x11);
    LCD_WriteData(0x0F); LCD_WriteData(0x00); LCD_WriteData(0x00);
    /* 负 gamma */
    LCD_WriteReg(0xE1);
    LCD_WriteData(0x00); LCD_WriteData(0x0E); LCD_WriteData(0x14); LCD_WriteData(0x03);
    LCD_WriteData(0x0F); LCD_WriteData(0x06); LCD_WriteData(0x2B); LCD_WriteData(0x5E);
    LCD_WriteData(0x4F); LCD_WriteData(0x03); LCD_WriteData(0x0F); LCD_WriteData(0x0E);
    LCD_WriteData(0x10); LCD_WriteData(0x0F); LCD_WriteData(0x00);

    LCD_WriteRegData(0x11, 0x00);   /* 退出睡眠 */
    lcd_delay_ms(120);
    LCD_WriteRegData(0x29, 0x00);   /* 开显示 */
    lcd_delay_ms(20);
}

/* ---------- 设置地址窗口 ----------
 * 逆时针 90°（MADCTL=0x28）下，逻辑 (x,y) 与物理 GRAM 的映射：
 *   逻辑坐标：x 水平 0~319，y 垂直 0~239
 *   ILI9341 物理列(CASET,0~239) = y；物理行(RASET,0~319) = 319 - x
 * 这样 UI 层可直接用横屏左上角为原点的坐标系。
 */
static void LCD_SetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint16_t col0, col1, row0, row1, tmp;

    col0 = y0;  col1 = y1;                 /* 列 = 逻辑 y */
    row0 = (LCD_WIDTH - 1) - x1;           /* 行 = 319 - 逻辑 x（注意 x0/x1 反置） */
    row1 = (LCD_WIDTH - 1) - x0;

    /* 保险：保证小地址在前 */
    if (col0 > col1) { tmp = col0; col0 = col1; col1 = tmp; }
    if (row0 > row1) { tmp = row0; row0 = row1; row1 = tmp; }

    LCD_WriteReg(0x2A);                    /* 列地址 CASET */
    LCD_WriteData(col0 >> 8); LCD_WriteData(col0 & 0xFF);
    LCD_WriteData(col1 >> 8); LCD_WriteData(col1 & 0xFF);

    LCD_WriteReg(0x2B);                    /* 行地址 RASET */
    LCD_WriteData(row0 >> 8); LCD_WriteData(row0 & 0xFF);
    LCD_WriteData(row1 >> 8); LCD_WriteData(row1 & 0xFF);

    LCD_WriteReg(0x2C);                    /* 写 GRAM */
}

/* ---------- 对外接口 ---------- */
void LCD_Init(void)
{
    LCD_FSMC_Init();
    LCD_Reset();
    LCD_ILI9341_Init();
    LCD_Clear(LCD_COLOR_BLACK);
    LCD_BL_ON();        /* 低电平亮 */
}

void LCD_DrawPoint(uint16_t x, uint16_t y, uint16_t color)
{
    if (x >= LCD_WIDTH || y >= LCD_HEIGHT) return;
    LCD_SetWindow(x, y, x, y);
    LCD_DATA_ADDR = color;
}

void LCD_FillRect(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color)
{
    uint32_t n, i;
    if (x0 > x1) { uint16_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { uint16_t t = y0; y0 = y1; y1 = t; }
    if (x1 >= LCD_WIDTH)  x1 = LCD_WIDTH - 1;
    if (y1 >= LCD_HEIGHT) y1 = LCD_HEIGHT - 1;

    LCD_SetWindow(x0, y0, x1, y1);
    n = ((uint32_t)(x1 - x0 + 1)) * ((uint32_t)(y1 - y0 + 1));
    for (i = 0; i < n; i++)
        LCD_DATA_ADDR = color;
}

void LCD_Clear(uint16_t color)
{
    LCD_FillRect(0, 0, LCD_WIDTH - 1, LCD_HEIGHT - 1, color);
}

/* 显示一个 5x7 点阵字符，scale 放大倍数，fg 前景 bg 背景 */
void LCD_ShowCharScale(uint16_t x, uint16_t y, char ch,
                       uint8_t scale, uint16_t fg, uint16_t bg)
{
    const uint8_t *bits;
    uint8_t row, col, bit;
    uint8_t w, h;

    bits = LCD_GetFontBits(ch);
    if (bits == 0) return;                 /* 字库没有该字符，忽略 */
    if (scale == 0) scale = 1;
    w = (uint8_t)(5 * scale);
    h = (uint8_t)(7 * scale);

    for (row = 0; row < 7; row++)
    {
        for (col = 0; col < 5; col++)
        {
            bit = (bits[row] >> (4 - col)) & 0x01;
            LCD_FillRect((uint16_t)(x + col * scale), (uint16_t)(y + row * scale),
                         (uint16_t)(x + col * scale + scale - 1),
                         (uint16_t)(y + row * scale + scale - 1),
                         bit ? fg : bg);
        }
    }
    /* 返回宽高供调用方排版（通过全局，简单处理） */
    (void)w; (void)h;
}

void LCD_ShowString(uint16_t x, uint16_t y, const char *str,
                    uint8_t scale, uint16_t fg, uint16_t bg)
{
    uint16_t cx = x;
    while (*str != '\0')
    {
        if (*str == '\n') { break; }
        LCD_ShowCharScale(cx, y, *str, scale, fg, bg);
        cx = (uint16_t)(cx + 6 * scale);   /* 5 列 + 1 列间距 */
        str++;
    }
}
