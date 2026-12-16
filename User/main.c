#include "stm32f10x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include <stdio.h>

/*
 * 野火“指南者” STM32F103VET6 —— FreeRTOS V10.5.1 多任务版
 *
 * 功能分组 -> 子任务：
 *   Task_Key     : K1(PA0)/K2(PC13) 按键事件处理（EXTI 中断发队列，任务内执行）
 *   Task_UART    : USART1 命令解析（'1'蜂鸣器响 '2'停 '3'LED亮 '4'LED灭），其余回显
 *   Task_Traffic : 红绿灯精准闪烁 500ms（PB0 红 / PB1 绿，vTaskDelay 精确延时）
 *   Task_DHT     : DHT11(PE6) 温湿度读取，每 2 秒主动上报电脑
 *
 * SysTick / PendSV / SVC 由 FreeRTOS 内核接管（见 FreeRTOSConfig.h 映射）。
 * 所有定时改用 vTaskDelay / vTaskDelayUntil，不再自己写 SysTick_Handler。
 * 中断中只做 xQueueSendFromISR，不在中断里做控制逻辑。
 */

/* ---------- 引脚定义 ---------- */
#define K1_GPIO_PORT   GPIOA
#define K1_GPIO_PIN    GPIO_Pin_0
#define K1_GPIO_CLK    RCC_APB2Periph_GPIOA
#define K1_GPIO_SOURCE GPIO_PortSourceGPIOA
#define K1_PIN_SOURCE  GPIO_PinSource0
#define K1_EXTI_LINE   EXTI_Line0
#define K1_EXTI_IRQn   EXTI0_IRQn
#define K1_EVT         1

#define K2_GPIO_PORT   GPIOC
#define K2_GPIO_PIN    GPIO_Pin_13
#define K2_GPIO_CLK    RCC_APB2Periph_GPIOC
#define K2_GPIO_SOURCE GPIO_PortSourceGPIOC
#define K2_PIN_SOURCE  GPIO_PinSource13
#define K2_EXTI_LINE   EXTI_Line13
#define K2_EXTI_IRQn   EXTI15_10_IRQn
#define K2_EVT         2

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
#define TRAFFIC_MS      500
#define DHT_REPORT_MS   2000

/* DHT11 温湿度传感器：DATA(OUT) 接 PE6 */
#define DHT_GPIO_PORT  GPIOE
#define DHT_GPIO_PIN   GPIO_Pin_6
#define DHT_GPIO_CLK   RCC_APB2Periph_GPIOE

/* ---------- 电平宏 ---------- */
#define LED_R_ON()   GPIO_ResetBits(LED_GPIO_PORT, LED_R_PIN)
#define LED_R_OFF()  GPIO_SetBits(LED_GPIO_PORT, LED_R_PIN)
#define LED_G_ON()   GPIO_ResetBits(LED_GPIO_PORT, LED_G_PIN)
#define LED_G_OFF()  GPIO_SetBits(LED_GPIO_PORT, LED_G_PIN)
#define LED_ALL_ON() GPIO_ResetBits(LED_GPIO_PORT, LED_ALL_PINS)
#define LED_ALL_OFF() GPIO_SetBits(LED_GPIO_PORT, LED_ALL_PINS)
#define BEEP_ON()    GPIO_SetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)
#define BEEP_OFF()   GPIO_ResetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)

#define DHT_DATA_OUT_H() GPIO_SetBits(DHT_GPIO_PORT, DHT_GPIO_PIN)
#define DHT_DATA_OUT_L() GPIO_ResetBits(DHT_GPIO_PORT, DHT_GPIO_PIN)
#define DHT_DATA_READ()  GPIO_ReadInputDataBit(DHT_GPIO_PORT, DHT_GPIO_PIN)

/* ---------- DWT 微秒延时（Cortex-M3 内核周期计数器，不占用通用定时器） ---------- */
#define DWT_CTRL   (*(volatile uint32_t *)0xE0001000UL)
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004UL)
#define DEMCR      (*(volatile uint32_t *)0xE000EDFCUL)

static void DWT_Delay_Init(void)
{
    DEMCR |= (1UL << 24);
    DWT_CYCCNT = 0;
    DWT_CTRL |= (1UL << 0);
}

static void Delay_us(uint32_t us)
{
    uint32_t ticks = us * (SystemCoreClock / 1000000UL);
    uint32_t start = DWT_CYCCNT;
    while ((DWT_CYCCNT - start) < ticks)
    {
    }
}

/* ---------- 任务间共享状态 ---------- */
static volatile uint8_t s_traffic_en = 1;   /* 1=红绿灯自动闪烁，0=手动接管 */
static volatile uint8_t s_red_phase  = 1;   /* 1=红灯亮，0=绿灯亮 */
static volatile uint8_t s_beep_on    = 0;
static volatile uint8_t s_led_on     = 0;

/* FreeRTOS 对象 */
static QueueHandle_t  qKeyEvt;      /* 按键事件队列 */
static QueueHandle_t  qUartByte;    /* 串口接收字节队列 */
static SemaphoreHandle_t xPrintMutex; /* 串口发送互斥锁，防止多任务输出交错 */

/* ---------- GPIO ---------- */
static void GPIO_Configuration(void)
{
    GPIO_InitTypeDef g;

    RCC_APB2PeriphClockCmd(K1_GPIO_CLK | K2_GPIO_CLK | LED_GPIO_CLK |
                           BEEP_GPIO_CLK | DHT_GPIO_CLK, ENABLE);

    g.GPIO_Mode  = GPIO_Mode_IPD;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    g.GPIO_Pin   = K1_GPIO_PIN;
    GPIO_Init(K1_GPIO_PORT, &g);
    g.GPIO_Pin   = K2_GPIO_PIN;
    GPIO_Init(K2_GPIO_PORT, &g);

    g.GPIO_Mode  = GPIO_Mode_Out_PP;
    g.GPIO_Pin   = LED_ALL_PINS;
    GPIO_Init(LED_GPIO_PORT, &g);
    LED_ALL_OFF();

    g.GPIO_Pin = BEEP_GPIO_PIN;
    GPIO_Init(BEEP_GPIO_PORT, &g);
    BEEP_OFF();

    /* DHT DATA(PE6)：空闲开漏输出高（外部上拉） */
    g.GPIO_Pin   = DHT_GPIO_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_OD;
    GPIO_Init(DHT_GPIO_PORT, &g);
    DHT_DATA_OUT_H();
}

/* ---------- DHT11 单总线 ---------- */
static void DHT_Mode_Output(void)
{
    GPIO_InitTypeDef g;
    g.GPIO_Pin   = DHT_GPIO_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_OD;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT_GPIO_PORT, &g);
}

static void DHT_Mode_Input(void)
{
    GPIO_InitTypeDef g;
    g.GPIO_Pin   = DHT_GPIO_PIN;
    g.GPIO_Mode  = GPIO_Mode_IN_FLOATING;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT_GPIO_PORT, &g);
}

/* 读取一次 DHT11（调用方需已 taskENTER_CRITICAL）；0=成功 */
static uint8_t DHT11_Read(uint8_t *hi, uint8_t *hd, uint8_t *ti, uint8_t *td)
{
    uint8_t buf[5] = {0}, i, j;
    uint32_t timeout;

    DHT_Mode_Output();
    DHT_DATA_OUT_L();
    Delay_us(18000);
    DHT_DATA_OUT_H();
    Delay_us(30);

    DHT_Mode_Input();
    timeout = 0;
    while (DHT_DATA_READ() == Bit_SET) { Delay_us(1); if (++timeout > 200) return 1; }
    timeout = 0;
    while (DHT_DATA_READ() == Bit_RESET) { Delay_us(1); if (++timeout > 200) return 2; }
    timeout = 0;
    while (DHT_DATA_READ() == Bit_SET) { Delay_us(1); if (++timeout > 200) return 3; }

    for (i = 0; i < 5; i++)
    {
        for (j = 0; j < 8; j++)
        {
            timeout = 0;
            while (DHT_DATA_READ() == Bit_RESET) { Delay_us(1); if (++timeout > 200) return 4; }
            Delay_us(40);
            buf[i] <<= 1;
            if (DHT_DATA_READ() == Bit_SET) buf[i] |= 1;
            timeout = 0;
            while (DHT_DATA_READ() == Bit_SET) { Delay_us(1); if (++timeout > 200) return 5; }
        }
    }

    if ((uint8_t)(buf[0] + buf[1] + buf[2] + buf[3]) != buf[4]) return 6;

    *hi = buf[0]; *hd = buf[1]; *ti = buf[2]; *td = buf[3];
    return 0;
}

/* ---------- 外部中断（只发队列，不做控制逻辑） ---------- */
static void EXTI_Configuration(void)
{
    EXTI_InitTypeDef e;
    NVIC_InitTypeDef n;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);

    GPIO_EXTILineConfig(K1_GPIO_SOURCE, K1_PIN_SOURCE);
    GPIO_EXTILineConfig(K2_GPIO_SOURCE, K2_PIN_SOURCE);

    e.EXTI_Mode    = EXTI_Mode_Interrupt;
    e.EXTI_Trigger = EXTI_Trigger_Rising;   /* 按下为高电平 */
    e.EXTI_LineCmd = ENABLE;
    e.EXTI_Line    = K1_EXTI_LINE;
    EXTI_Init(&e);
    e.EXTI_Line    = K2_EXTI_LINE;
    EXTI_Init(&e);

    /* 优先级 5 >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY，
       才能在 ISR 中安全调用 xQueueSendFromISR */
    n.NVIC_IRQChannelPreemptionPriority = 5;
    n.NVIC_IRQChannelSubPriority        = 0;
    n.NVIC_IRQChannelCmd                = ENABLE;
    n.NVIC_IRQChannel = K1_EXTI_IRQn;
    NVIC_Init(&n);
    n.NVIC_IRQChannel = K2_EXTI_IRQn;
    NVIC_Init(&n);
}

/* ---------- USART1 ---------- */
static void USART1_Configuration(void)
{
    GPIO_InitTypeDef g;
    USART_InitTypeDef u;
    NVIC_InitTypeDef n;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1 | USART1_GPIO_CLK, ENABLE);

    g.GPIO_Pin   = USART1_TX_PIN;
    g.GPIO_Mode  = GPIO_Mode_AF_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &g);

    g.GPIO_Pin  = USART1_RX_PIN;
    g.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &g);

    u.USART_BaudRate            = USART1_BAUD;
    u.USART_WordLength          = USART_WordLength_8b;
    u.USART_StopBits            = USART_StopBits_1;
    u.USART_Parity              = USART_Parity_No;
    u.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    u.USART_Mode                = USART_Mode_Tx | USART_Mode_Rx;
    USART_Init(USART1, &u);

    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);

    n.NVIC_IRQChannel                   = USART1_IRQn;
    n.NVIC_IRQChannelPreemptionPriority = 5;
    n.NVIC_IRQChannelSubPriority        = 0;
    n.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&n);

    USART_Cmd(USART1, ENABLE);
}

static void USART1_SendByte(uint8_t ch)
{
    while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET) { }
    USART_SendData(USART1, ch);
}

/* 带互斥锁的字符串发送（调度器启动后 xPrintMutex 有效） */
static void Uart_Print(const char *s)
{
    if (xPrintMutex != NULL) xSemaphoreTake(xPrintMutex, portMAX_DELAY);
    while (*s != '\0') USART1_SendByte((uint8_t)*s++);
    if (xPrintMutex != NULL) xSemaphoreGive(xPrintMutex);
}

/* ---------- 中断服务函数 ---------- */
void EXTI0_IRQHandler(void)          /* K1 */
{
    if (EXTI_GetITStatus(EXTI_Line0) != RESET)
    {
        uint8_t evt = K1_EVT;
        BaseType_t hpw = pdFALSE;
        xQueueSendFromISR(qKeyEvt, &evt, &hpw);
        portYIELD_FROM_ISR(hpw);
        EXTI_ClearITPendingBit(EXTI_Line0);
    }
}

void EXTI15_10_IRQHandler(void)      /* K2 */
{
    if (EXTI_GetITStatus(EXTI_Line13) != RESET)
    {
        uint8_t evt = K2_EVT;
        BaseType_t hpw = pdFALSE;
        xQueueSendFromISR(qKeyEvt, &evt, &hpw);
        portYIELD_FROM_ISR(hpw);
        EXTI_ClearITPendingBit(EXTI_Line13);
    }
}

void USART1_IRQHandler(void)
{
    if (USART_GetITStatus(USART1, USART_IT_RXNE) != RESET)
    {
        uint8_t ch = (uint8_t)USART_ReceiveData(USART1);
        BaseType_t hpw = pdFALSE;
        xQueueSendFromISR(qUartByte, &ch, &hpw);
        portYIELD_FROM_ISR(hpw);
    }
}

/* ---------- 子任务 1：按键 ---------- */
static void Task_Key(void *arg)
{
    uint8_t evt;
    (void)arg;
    while (1)
    {
        if (xQueueReceive(qKeyEvt, &evt, portMAX_DELAY) == pdTRUE)
        {
            if (evt == K1_EVT)
            {
                s_traffic_en = 0;              /* 手动接管 LED */
                s_led_on ^= 1;
                if (s_led_on) LED_ALL_ON();
                else          LED_ALL_OFF();
            }
            else if (evt == K2_EVT)
            {
                s_beep_on ^= 1;
                if (s_beep_on) BEEP_ON();
                else           BEEP_OFF();
            }
        }
    }
}

/* ---------- 子任务 2：串口命令 ---------- */
static void Task_UART(void *arg)
{
    uint8_t ch;
    char line[48];
    (void)arg;
    while (1)
    {
        if (xQueueReceive(qUartByte, &ch, portMAX_DELAY) == pdTRUE)
        {
            switch (ch)
            {
                case '1':
                    BEEP_ON();  s_beep_on = 1; Uart_Print("\r\n[CMD] Beep ON\r\n");
                    break;
                case '2':
                    BEEP_OFF(); s_beep_on = 0; Uart_Print("\r\n[CMD] Beep OFF\r\n");
                    break;
                case '3':
                    s_traffic_en = 0; LED_ALL_ON();  Uart_Print("\r\n[CMD] LED ON\r\n");
                    break;
                case '4':
                    s_traffic_en = 0; LED_ALL_OFF(); Uart_Print("\r\n[CMD] LED OFF\r\n");
                    break;
                default:
                    snprintf(line, sizeof(line), "\r\n[ECHO] %c\r\n", ch);
                    Uart_Print(line);
                    break;
            }
        }
    }
}

/* ---------- 子任务 3：红绿灯（500ms 精准闪烁） ---------- */
static void Task_Traffic(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;
    while (1)
    {
        if (s_traffic_en)
        {
            s_red_phase ^= 1;
            if (s_red_phase) { LED_R_ON();  LED_G_OFF(); }
            else             { LED_R_OFF(); LED_G_ON();  }
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TRAFFIC_MS));
    }
}

/* ---------- 子任务 4：DHT11 温湿度（2 秒上报） ---------- */
static void Task_DHT(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    uint8_t hi, hd, ti, td, ret;
    char line[72];
    (void)arg;
    while (1)
    {
        /* DHT11 时序严格：进入临界区短暂关中断（约 20ms），
           会屏蔽少量 SysTick，但对 500ms/2s 周期影响极小 */
        taskENTER_CRITICAL();
        ret = DHT11_Read(&hi, &hd, &ti, &td);
        taskEXIT_CRITICAL();

        if (ret == 0)
            snprintf(line, sizeof(line),
                     "[DHT] Humidity=%u.%u%%RH  Temp=%u.%uC\r\n",
                     (unsigned)hi, (unsigned)hd, (unsigned)ti, (unsigned)td);
        else
            snprintf(line, sizeof(line), "[DHT] Read fail (code=%u)\r\n", (unsigned)ret);
        Uart_Print(line);

        vTaskDelayUntil(&last, pdMS_TO_TICKS(DHT_REPORT_MS));
    }
}

/* 复位提示信息 */
static const char s_reset_msg[] =
    "\r\n[STM32] FreeRTOS ready.\r\n"
    "Tasks: Key / UART / Traffic(500ms) / DHT11(PE6,2s)\r\n"
    "CMD: 1=Beep ON  2=Beep OFF  3=LED ON  4=LED OFF\r\n"
    "K1=LED toggle  K2=Beep toggle\r\n";

int main(void)
{
    GPIO_Configuration();
    DWT_Delay_Init();
    EXTI_Configuration();
    USART1_Configuration();

    LED_R_ON();          /* 红绿灯起始相位：红灯亮 */
    LED_G_OFF();

    Uart_Print(s_reset_msg);   /* 调度器未启动，互斥锁为空，直接发送 */

    /* 创建队列与互斥锁 */
    qKeyEvt     = xQueueCreate(8,  sizeof(uint8_t));
    qUartByte   = xQueueCreate(32, sizeof(uint8_t));
    xPrintMutex = xSemaphoreCreateMutex();

    /* 创建 4 个子任务 */
    xTaskCreate(Task_Key,     "Key",     128, NULL, 3, NULL);
    xTaskCreate(Task_UART,    "UART",    256, NULL, 3, NULL);
    xTaskCreate(Task_Traffic, "Traffic", 128, NULL, 2, NULL);
    xTaskCreate(Task_DHT,     "DHT",     256, NULL, 2, NULL);

    vTaskStartScheduler();   /* 启动调度器，不会返回 */

    while (1) { }
}
