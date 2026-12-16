#include "stm32f10x.h"

/*
 * 野火“指南者” STM32F103VET6
 *
 * 功能：
 *   1) 按键（外部中断 EXTI）
 *        K1(PA0, EXTI0)    按一下 -> RGB LED 亮/灭切换（手动接管 LED）
 *        K2(PC13, EXTI13)  按一下 -> 蜂鸣器 响/停切换
 *   2) 串口调试（USART1, PA9-TX / PA10-RX, 板载 CH340, 115200-8N1）
 *        复位后发送提示信息
 *        电脑发送: '1' 蜂鸣器响, '2' 蜂鸣器不响,
 *                  '3' LED 亮,   '4' LED 灭（均手动接管 LED）
 *   3) SysTick 精准时基控制“红绿灯”闪烁，500ms 切换（PB0 红 / PB1 绿）
 *   4) 新增：湿度传感器（DHT11 单总线，DATA 接 PE6）读取模块，
 *        每 2 秒把温湿度主动发送到电脑串口。
 *
 * 自动/手动互斥：上电默认红绿灯自动闪烁；收到串口 3/4 或按 K1 切手动接管 LED；
 *   按复位键恢复自动模式。
 * DHT11 微秒时序用 Cortex-M3 内核 DWT 周期计数器实现，不占用任何通用定时器。
 */

/* ---------- 引脚定义 ---------- */
#define K1_GPIO_PORT   GPIOA
#define K1_GPIO_PIN    GPIO_Pin_0
#define K1_GPIO_CLK    RCC_APB2Periph_GPIOA
#define K1_GPIO_SOURCE GPIO_PortSourceGPIOA
#define K1_PIN_SOURCE  GPIO_PinSource0
#define K1_EXTI_LINE   EXTI_Line0
#define K1_EXTI_IRQn   EXTI0_IRQn

#define K2_GPIO_PORT   GPIOC
#define K2_GPIO_PIN    GPIO_Pin_13
#define K2_GPIO_CLK    RCC_APB2Periph_GPIOC
#define K2_GPIO_SOURCE GPIO_PortSourceGPIOC
#define K2_PIN_SOURCE  GPIO_PinSource13
#define K2_EXTI_LINE   EXTI_Line13
#define K2_EXTI_IRQn   EXTI15_10_IRQn

/* RGB LED：PB0=红 R, PB1=绿 G, PB5=蓝 B，低电平点亮 */
#define LED_R_PIN      GPIO_Pin_0
#define LED_G_PIN      GPIO_Pin_1
#define LED_B_PIN      GPIO_Pin_5
#define LED_ALL_PINS   (LED_R_PIN | LED_G_PIN | LED_B_PIN)
#define LED_GPIO_PORT  GPIOB
#define LED_GPIO_CLK   RCC_APB2Periph_GPIOB

#define BEEP_GPIO_PORT GPIOA
#define BEEP_GPIO_PIN  GPIO_Pin_8
#define BEEP_GPIO_CLK  RCC_APB2Periph_GPIOA

#define USART1_GPIO_CLK RCC_APB2Periph_GPIOA
#define USART1_TX_PIN   GPIO_Pin_9
#define USART1_RX_PIN   GPIO_Pin_10
#define USART1_BAUD     115200
#define TRAFFIC_PERIOD  500    /* 红绿灯切换周期：500ms */

/* DHT11 温湿度传感器：DATA(OUT) 接 PE6 */
#define DHT_GPIO_PORT  GPIOE
#define DHT_GPIO_PIN   GPIO_Pin_6
#define DHT_GPIO_CLK   RCC_APB2Periph_GPIOE
#define DHT_REPORT_MS  2000    /* 温湿度上报周期：2000ms */

/* ---------- 电平宏 ---------- */
#define LED_R_ON()   GPIO_ResetBits(LED_GPIO_PORT, LED_R_PIN)
#define LED_R_OFF()  GPIO_SetBits(LED_GPIO_PORT, LED_R_PIN)
#define LED_G_ON()   GPIO_ResetBits(LED_GPIO_PORT, LED_G_PIN)
#define LED_G_OFF()  GPIO_SetBits(LED_GPIO_PORT, LED_G_PIN)
#define LED_ALL_ON() GPIO_ResetBits(LED_GPIO_PORT, LED_ALL_PINS)
#define LED_ALL_OFF() GPIO_SetBits(LED_GPIO_PORT, LED_ALL_PINS)
#define BEEP_ON()    GPIO_SetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)
#define BEEP_OFF()   GPIO_ResetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)

/* DHT11 数据线：开漏输出 / 浮空输入切换 */
#define DHT_DATA_OUT_H() GPIO_SetBits(DHT_GPIO_PORT, DHT_GPIO_PIN)
#define DHT_DATA_OUT_L() GPIO_ResetBits(DHT_GPIO_PORT, DHT_GPIO_PIN)
#define DHT_DATA_READ()  GPIO_ReadInputDataBit(DHT_GPIO_PORT, DHT_GPIO_PIN)

/* ---------- DWT 微秒延时（Cortex-M3 内核周期计数器） ---------- */
#define DWT_CTRL   (*(volatile uint32_t *)0xE0001000UL)
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004UL)
#define DEMCR      (*(volatile uint32_t *)0xE000EDFCUL)

static void DWT_Delay_Init(void)
{
    DEMCR |= (1UL << 24);     /* TRCENA：使能 DWT/ITM */
    DWT_CYCCNT = 0;
    DWT_CTRL |= (1UL << 0);   /* CYCCNTENA：启动周期计数器 */
}

static void Delay_us(uint32_t us)
{
    uint32_t ticks = us * (SystemCoreClock / 1000000UL);
    uint32_t start = DWT_CYCCNT;
    while ((DWT_CYCCNT - start) < ticks)
    {
    }
}

/* ---------- 全局状态（中断中修改，加 volatile） ---------- */
static volatile uint8_t  s_traffic_en = 1;   /* 1=红绿灯自动闪烁，0=手动接管 */
static volatile uint32_t s_ms_ticks  = 0;    /* SysTick 毫秒计数 */
static          uint8_t  s_red_phase = 0;    /* 红绿灯相位 */
static          uint8_t  s_beep_on   = 0;    /* 蜂鸣器状态 */
static volatile uint32_t s_dht_ms    = 0;    /* 温湿度上报计时 */

/* 复位后发送给电脑的提示信息 */
static const char s_reset_msg[] =
    "\r\n[STM32] Reset OK, ready.\r\n"
    "CMD: 1=Beep ON  2=Beep OFF  3=LED ON  4=LED OFF\r\n"
    "Traffic light auto blink 500ms (manual CMD will take over LED)\r\n"
    "DHT11 on PE6: temp/humidity report every 2s\r\n";

/* ---------- GPIO ---------- */
static void GPIO_Configuration(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    RCC_APB2PeriphClockCmd(K1_GPIO_CLK | K2_GPIO_CLK | LED_GPIO_CLK | BEEP_GPIO_CLK | DHT_GPIO_CLK, ENABLE);

    /* K1、K2：下拉输入，按下为高电平 */
    GPIO_InitStructure.GPIO_Pin = K1_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IPD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(K1_GPIO_PORT, &GPIO_InitStructure);

    GPIO_InitStructure.GPIO_Pin = K2_GPIO_PIN;
    GPIO_Init(K2_GPIO_PORT, &GPIO_InitStructure);

    /* RGB LED：推挽输出，低电平点亮；初始全灭 */
    GPIO_InitStructure.GPIO_Pin = LED_ALL_PINS;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LED_GPIO_PORT, &GPIO_InitStructure);
    LED_ALL_OFF();

    /* 蜂鸣器：推挽输出，高电平响；初始关闭 */
    GPIO_InitStructure.GPIO_Pin = BEEP_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(BEEP_GPIO_PORT, &GPIO_InitStructure);
    BEEP_OFF();

    /* DHT11 DATA(PE6)：空闲时开漏输出高电平（由上拉电阻拉高） */
    GPIO_InitStructure.GPIO_Pin = DHT_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_OD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT_GPIO_PORT, &GPIO_InitStructure);
    DHT_DATA_OUT_H();
}

/* ---------- DHT11 单总线 ---------- */
static void DHT_Mode_Output(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;
    GPIO_InitStructure.GPIO_Pin = DHT_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_OD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT_GPIO_PORT, &GPIO_InitStructure);
}

static void DHT_Mode_Input(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;
    GPIO_InitStructure.GPIO_Pin = DHT_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT_GPIO_PORT, &GPIO_InitStructure);
}

/* 读取一次 DHT11；返回 0 成功，非 0 失败；数据放 hum/temp（整数.小数） */
static uint8_t DHT11_Read(uint8_t *hum_int, uint8_t *hum_dec,
                          uint8_t *temp_int, uint8_t *temp_dec)
{
    uint8_t buf[5] = {0};
    uint8_t i, j;
    uint32_t timeout;

    /* 主机拉低 >=18ms，再拉高 20~40us 作为起始信号 */
    DHT_Mode_Output();
    DHT_DATA_OUT_L();
    Delay_us(18000);
    DHT_DATA_OUT_H();
    Delay_us(30);

    /* 切换输入，等待传感器响应：先低 80us，再高 80us */
    DHT_Mode_Input();
    timeout = 0;
    while (DHT_DATA_READ() == Bit_SET)     /* 等低电平 */
    {
        Delay_us(1);
        if (++timeout > 200) return 1;
    }
    timeout = 0;
    while (DHT_DATA_READ() == Bit_RESET)   /* 等低电平结束 */
    {
        Delay_us(1);
        if (++timeout > 200) return 2;
    }
    timeout = 0;
    while (DHT_DATA_READ() == Bit_SET)     /* 等高电平结束 */
    {
        Delay_us(1);
        if (++timeout > 200) return 3;
    }

    /* 读取 5 字节（湿度整数/小数、温度整数/小数、校验和） */
    for (i = 0; i < 5; i++)
    {
        for (j = 0; j < 8; j++)
        {
            timeout = 0;
            while (DHT_DATA_READ() == Bit_RESET)   /* 每 bit 起始低电平 50us */
            {
                Delay_us(1);
                if (++timeout > 200) return 4;
            }
            Delay_us(40);                           /* 40us 后采样：26-28us=0, 70us=1 */
            buf[i] <<= 1;
            if (DHT_DATA_READ() == Bit_SET) buf[i] |= 1;
            timeout = 0;
            while (DHT_DATA_READ() == Bit_SET)      /* 等待该 bit 高电平结束 */
            {
                Delay_us(1);
                if (++timeout > 200) return 5;
            }
        }
    }

    /* 校验和 */
    if ((uint8_t)(buf[0] + buf[1] + buf[2] + buf[3]) != buf[4])
    {
        return 6;
    }

    *hum_int  = buf[0];
    *hum_dec  = buf[1];
    *temp_int = buf[2];
    *temp_dec = buf[3];
    return 0;
}

/* ---------- 外部中断 ---------- */
static void EXTI_Configuration(void)
{
    EXTI_InitTypeDef EXTI_InitStructure;
    NVIC_InitTypeDef NVIC_InitStructure;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);

    GPIO_EXTILineConfig(K1_GPIO_SOURCE, K1_PIN_SOURCE);
    GPIO_EXTILineConfig(K2_GPIO_SOURCE, K2_PIN_SOURCE);

    EXTI_InitStructure.EXTI_Line = K1_EXTI_LINE;
    EXTI_InitStructure.EXTI_Mode = EXTI_Mode_Interrupt;
    EXTI_InitStructure.EXTI_Trigger = EXTI_Trigger_Rising;
    EXTI_InitStructure.EXTI_LineCmd = ENABLE;
    EXTI_Init(&EXTI_InitStructure);

    EXTI_InitStructure.EXTI_Line = K2_EXTI_LINE;
    EXTI_Init(&EXTI_InitStructure);

    NVIC_InitStructure.NVIC_IRQChannel = K1_EXTI_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = 0x00;
    NVIC_InitStructure.NVIC_IRQChannelSubPriority = 0x00;
    NVIC_InitStructure.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&NVIC_InitStructure);

    NVIC_InitStructure.NVIC_IRQChannel = K2_EXTI_IRQn;
    NVIC_Init(&NVIC_InitStructure);
}

/* ---------- SysTick：1ms 时基 ---------- */
static void SysTick_Configuration(void)
{
    SysTick_Config(SystemCoreClock / 1000);   /* 72MHz/1000 => 1ms */
}

/* ---------- USART1 ---------- */
static void USART1_Configuration(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;
    USART_InitTypeDef USART_InitStructure;
    NVIC_InitTypeDef NVIC_InitStructure;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1 | USART1_GPIO_CLK, ENABLE);

    GPIO_InitStructure.GPIO_Pin = USART1_TX_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_AF_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    GPIO_InitStructure.GPIO_Pin = USART1_RX_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    USART_InitStructure.USART_BaudRate = USART1_BAUD;
    USART_InitStructure.USART_WordLength = USART_WordLength_8b;
    USART_InitStructure.USART_StopBits = USART_StopBits_1;
    USART_InitStructure.USART_Parity = USART_Parity_No;
    USART_InitStructure.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    USART_InitStructure.USART_Mode = USART_Mode_Tx | USART_Mode_Rx;
    USART_Init(USART1, &USART_InitStructure);

    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);

    NVIC_InitStructure.NVIC_IRQChannel = USART1_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = 0x01;
    NVIC_InitStructure.NVIC_IRQChannelSubPriority = 0x00;
    NVIC_InitStructure.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&NVIC_InitStructure);

    USART_Cmd(USART1, ENABLE);
}

static void USART1_SendByte(uint8_t ch)
{
    while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET)
    {
    }
    USART_SendData(USART1, ch);
}

static void USART1_SendString(const char *str)
{
    while (*str != '\0')
    {
        USART1_SendByte((uint8_t)*str++);
    }
}

static void USART1_SendNum(uint8_t n)
{
    if (n >= 100) USART1_SendByte('0' + n / 100);
    if (n >= 10)  USART1_SendByte('0' + (n / 10) % 10);
    USART1_SendByte('0' + n % 10);
}

/* ---------- 中断服务函数 ---------- */

/* SysTick：1ms 累加，满 500ms 翻转红绿灯，同时累计温湿度上报计时 */
void SysTick_Handler(void)
{
    s_ms_ticks++;
    s_dht_ms++;

    if (s_traffic_en)
    {
        if (s_ms_ticks >= TRAFFIC_PERIOD)
        {
            s_ms_ticks = 0;
            s_red_phase ^= 1;
            if (s_red_phase)
            {
                LED_R_ON();
                LED_G_OFF();
            }
            else
            {
                LED_R_OFF();
                LED_G_ON();
            }
        }
    }
}

/* K1：PA0 -> EXTI0，手动接管 LED 亮/灭切换 */
void EXTI0_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line0) != RESET)
    {
        static uint8_t led_on = 0;
        s_traffic_en = 0;
        led_on ^= 1;
        if (led_on) LED_ALL_ON();
        else        LED_ALL_OFF();
        EXTI_ClearITPendingBit(EXTI_Line0);
    }
}

/* K2：PC13 -> EXTI13，翻转蜂鸣器 */
void EXTI15_10_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line13) != RESET)
    {
        s_beep_on ^= 1;
        if (s_beep_on) BEEP_ON();
        else           BEEP_OFF();
        EXTI_ClearITPendingBit(EXTI_Line13);
    }
}

/* USART1 接收：'1'响 '2'不响 '3'LED亮 '4'LED灭，其余原样回显 */
void USART1_IRQHandler(void)
{
    uint8_t ch;

    if (USART_GetITStatus(USART1, USART_IT_RXNE) != RESET)
    {
        ch = (uint8_t)USART_ReceiveData(USART1);

        switch (ch)
        {
            case '1':
                BEEP_ON();  s_beep_on = 1; USART1_SendString("\r\n[CMD] Beep ON\r\n");
                break;
            case '2':
                BEEP_OFF(); s_beep_on = 0; USART1_SendString("\r\n[CMD] Beep OFF\r\n");
                break;
            case '3':
                s_traffic_en = 0; LED_ALL_ON();  USART1_SendString("\r\n[CMD] LED ON\r\n");
                break;
            case '4':
                s_traffic_en = 0; LED_ALL_OFF(); USART1_SendString("\r\n[CMD] LED OFF\r\n");
                break;
            default:
                USART1_SendByte(ch);
                break;
        }
        USART_ClearITPendingBit(USART1, USART_IT_RXNE);
    }
}

/* ---------- main ---------- */
int main(void)
{
    uint8_t hum_int, hum_dec, temp_int, temp_dec;
    uint8_t ret;

    GPIO_Configuration();
    DWT_Delay_Init();
    EXTI_Configuration();
    USART1_Configuration();

    /* 红绿灯起始相位：红灯亮 */
    LED_R_ON();
    LED_G_OFF();
    SysTick_Configuration();

    USART1_SendString(s_reset_msg);

    while (1)
    {
        if (s_dht_ms >= DHT_REPORT_MS)
        {
            s_dht_ms = 0;

            /* DHT11 时序严格，读取期间关中断避免被打断 */
            __disable_irq();
            ret = DHT11_Read(&hum_int, &hum_dec, &temp_int, &temp_dec);
            __enable_irq();

            if (ret == 0)
            {
                USART1_SendString("[DHT] Humidity=");
                USART1_SendNum(hum_int);
                USART1_SendByte('.');
                USART1_SendNum(hum_dec);
                USART1_SendString("%RH  Temp=");
                USART1_SendNum(temp_int);
                USART1_SendByte('.');
                USART1_SendNum(temp_dec);
                USART1_SendString("C\r\n");
            }
            else
            {
                USART1_SendString("[DHT] Read fail (code=");
                USART1_SendNum(ret);
                USART1_SendString(")\r\n");
            }
        }
    }
}
