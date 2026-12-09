#include "stm32f10x.h"

/*
 * 野火“指南者” STM32F103VET6
 * 需求：不使用任何定时器（包括 SysTick），纯 GPIO 轮询
 *   触发式：按一下 K1 -> RGB LED 亮/灭切换
 *           按一下 K2 -> 蜂鸣器 响/停切换
 *
 * 说明：按键按下为高电平，松开为低电平；按键硬件已做 RC 消抖，软件无需延时。
 *       通过检测“未按下 -> 按下”的上升沿来触发一次状态翻转。
 */

#define K1_GPIO_PORT   GPIOA
#define K1_GPIO_PIN    GPIO_Pin_0
#define K1_GPIO_CLK    RCC_APB2Periph_GPIOA

#define K2_GPIO_PORT   GPIOC
#define K2_GPIO_PIN    GPIO_Pin_13
#define K2_GPIO_CLK    RCC_APB2Periph_GPIOC

#define LED_GPIO_PORT  GPIOB
#define LED_GPIO_PINS  (GPIO_Pin_0 | GPIO_Pin_1 | GPIO_Pin_5)
#define LED_GPIO_CLK   RCC_APB2Periph_GPIOB

#define BEEP_GPIO_PORT GPIOA
#define BEEP_GPIO_PIN  GPIO_Pin_8
#define BEEP_GPIO_CLK  RCC_APB2Periph_GPIOA

#define K1_PRESSED  (GPIO_ReadInputDataBit(K1_GPIO_PORT, K1_GPIO_PIN) == Bit_SET)
#define K2_PRESSED  (GPIO_ReadInputDataBit(K2_GPIO_PORT, K2_GPIO_PIN) == Bit_SET)

#define LED_ON()    GPIO_ResetBits(LED_GPIO_PORT, LED_GPIO_PINS)
#define LED_OFF()   GPIO_SetBits(LED_GPIO_PORT, LED_GPIO_PINS)
#define BEEP_ON()   GPIO_SetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)
#define BEEP_OFF()  GPIO_ResetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)

static void GPIO_Configuration(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    /* 打开 GPIO 时钟 */
    RCC_APB2PeriphClockCmd(K1_GPIO_CLK | K2_GPIO_CLK | LED_GPIO_CLK | BEEP_GPIO_CLK, ENABLE);

    /* K1、K2：下拉输入，按下为高电平 */
    GPIO_InitStructure.GPIO_Pin = K1_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IPD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(K1_GPIO_PORT, &GPIO_InitStructure);

    GPIO_InitStructure.GPIO_Pin = K2_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IPD;
    GPIO_Init(K2_GPIO_PORT, &GPIO_InitStructure);

    /* RGB LED：推挽输出，低电平点亮；初始全灭 */
    GPIO_InitStructure.GPIO_Pin = LED_GPIO_PINS;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LED_GPIO_PORT, &GPIO_InitStructure);
    LED_OFF();

    /* 蜂鸣器：推挽输出，高电平响；初始关闭 */
    GPIO_InitStructure.GPIO_Pin = BEEP_GPIO_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(BEEP_GPIO_PORT, &GPIO_InitStructure);
    BEEP_OFF();
}

int main(void)
{
    uint8_t k1_last = 0, k2_last = 0;   /* 上一次按键状态：0=松开，1=按下 */
    uint8_t led_on  = 0, beep_on = 0;   /* 当前输出状态：0=关，1=开 */
    uint8_t k1_cur, k2_cur;

    GPIO_Configuration();

    while (1)
    {
        k1_cur = K1_PRESSED ? 1 : 0;
        k2_cur = K2_PRESSED ? 1 : 0;

        /* K1：检测上升沿（松开 -> 按下），翻转 LED */
        if ((k1_cur == 1) && (k1_last == 0))
        {
            led_on ^= 1;
            if (led_on)
            {
                LED_ON();
            }
            else
            {
                LED_OFF();
            }
        }
        k1_last = k1_cur;

        /* K2：检测上升沿（松开 -> 按下），翻转蜂鸣器 */
        if ((k2_cur == 1) && (k2_last == 0))
        {
            beep_on ^= 1;
            if (beep_on)
            {
                BEEP_ON();
            }
            else
            {
                BEEP_OFF();
            }
        }
        k2_last = k2_cur;
    }
}
