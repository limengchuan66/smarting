#include "stm32f10x.h"

/*
 * 野火“指南者” STM32F103VET6
 * 功能：
 *   1) 不使用任何定时器（含 SysTick），按键用外部中断 EXTI
 *        K1(PA0, EXTI0)    按一下 -> RGB LED 亮/灭切换
 *        K2(PC13, EXTI13)  按一下 -> 蜂鸣器 响/停切换
 *   2) 串口调试（USART1, PA9-TX / PA10-RX, 板载 CH340）：
 *        - 复位后主动向电脑发送一条提示信息
 *        - 电脑发来的每个字节，原样回发给电脑（echo）
 *
 * 波特率 115200, 8 数据位, 1 停止位, 无校验。
 * 按键按下为高电平，上升沿触发；硬件 RC 消抖，软件无延时。
 */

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

#define LED_GPIO_PORT  GPIOB
#define LED_GPIO_PINS  (GPIO_Pin_0 | GPIO_Pin_1 | GPIO_Pin_5)
#define LED_GPIO_CLK   RCC_APB2Periph_GPIOB

#define BEEP_GPIO_PORT GPIOA
#define BEEP_GPIO_PIN  GPIO_Pin_8
#define BEEP_GPIO_CLK  RCC_APB2Periph_GPIOA

#define USART1_GPIO_CLK RCC_APB2Periph_GPIOA
#define USART1_TX_PIN   GPIO_Pin_9
#define USART1_RX_PIN   GPIO_Pin_10
#define USART1_BAUD     115200

#define LED_ON()    GPIO_ResetBits(LED_GPIO_PORT, LED_GPIO_PINS)
#define LED_OFF()   GPIO_SetBits(LED_GPIO_PORT, LED_GPIO_PINS)
#define BEEP_ON()   GPIO_SetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)
#define BEEP_OFF()  GPIO_ResetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)

/* 输出状态：0=关，1=开；在中断中翻转 */
static uint8_t s_led_on  = 0;
static uint8_t s_beep_on = 0;

/* 复位后发送给电脑的提示信息 */
static const char s_reset_msg[] = "\r\n[STM32] Reset OK, ready.\r\n";

static void GPIO_Configuration(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    RCC_APB2PeriphClockCmd(K1_GPIO_CLK | K2_GPIO_CLK | LED_GPIO_CLK | BEEP_GPIO_CLK, ENABLE);

    /* K1、K2：下拉输入，按下为高电平 */
    GPIO_InitStructure.GPIO_Pin = K1_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IPD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(K1_GPIO_PORT, &GPIO_InitStructure);

    GPIO_InitStructure.GPIO_Pin = K2_GPIO_PIN;
    GPIO_Init(K2_GPIO_PORT, &GPIO_InitStructure);

    /* RGB LED：推挽输出，低电平点亮；初始全灭 */
    GPIO_InitStructure.GPIO_Pin = LED_GPIO_PINS;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LED_GPIO_PORT, &GPIO_InitStructure);
    LED_OFF();

    /* 蜂鸣器：推挽输出，高电平响；初始关闭 */
    GPIO_InitStructure.GPIO_Pin = BEEP_GPIO_PIN;
    GPIO_Init(BEEP_GPIO_PORT, &GPIO_InitStructure);
    BEEP_OFF();
}

static void EXTI_Configuration(void)
{
    EXTI_InitTypeDef EXTI_InitStructure;
    NVIC_InitTypeDef NVIC_InitStructure;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);

    GPIO_EXTILineConfig(K1_GPIO_SOURCE, K1_PIN_SOURCE);
    GPIO_EXTILineConfig(K2_GPIO_SOURCE, K2_PIN_SOURCE);

    /* K1 -> EXTI0：上升沿触发 */
    EXTI_InitStructure.EXTI_Line = K1_EXTI_LINE;
    EXTI_InitStructure.EXTI_Mode = EXTI_Mode_Interrupt;
    EXTI_InitStructure.EXTI_Trigger = EXTI_Trigger_Rising;
    EXTI_InitStructure.EXTI_LineCmd = ENABLE;
    EXTI_Init(&EXTI_InitStructure);

    /* K2 -> EXTI13：上升沿触发 */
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

static void USART1_Configuration(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;
    USART_InitTypeDef USART_InitStructure;
    NVIC_InitTypeDef NVIC_InitStructure;

    /* USART1 时钟 + TX/RX 引脚时钟 */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1 | USART1_GPIO_CLK, ENABLE);

    /* PA9: USART1_TX 复用推挽输出 */
    GPIO_InitStructure.GPIO_Pin = USART1_TX_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_AF_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    /* PA10: USART1_RX 浮空输入 */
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

    /* 使能接收中断 */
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

/* K1：PA0 -> EXTI0，翻转 RGB LED */
void EXTI0_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line0) != RESET)
    {
        s_led_on ^= 1;
        if (s_led_on)
        {
            LED_ON();
        }
        else
        {
            LED_OFF();
        }
        EXTI_ClearITPendingBit(EXTI_Line0);
    }
}

/* K2：PC13 -> EXTI13，翻转蜂鸣器 */
void EXTI15_10_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line13) != RESET)
    {
        s_beep_on ^= 1;
        if (s_beep_on)
        {
            BEEP_ON();
        }
        else
        {
            BEEP_OFF();
        }
        EXTI_ClearITPendingBit(EXTI_Line13);
    }
}

/* USART1 接收中断：收到什么就原样发回什么 */
void USART1_IRQHandler(void)
{
    uint8_t ch;

    if (USART_GetITStatus(USART1, USART_IT_RXNE) != RESET)
    {
        ch = (uint8_t)USART_ReceiveData(USART1);
        USART1_SendByte(ch);
        USART_ClearITPendingBit(USART1, USART_IT_RXNE);
    }
}

int main(void)
{
    GPIO_Configuration();
    EXTI_Configuration();
    USART1_Configuration();

    /* 复位后主动向电脑发送提示信息 */
    USART1_SendString(s_reset_msg);

    /* 其余工作交给外部中断，主循环空转 */
    while (1)
    {
    }
}
