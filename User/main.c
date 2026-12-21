/*
 * 野火“指南者” STM32F103VET6 —— FreeRTOS V10.5.1 多任务版（LCD + 触摸）
 *
 * 7 个子任务：
 *   Task_CTRL(4)  : 命令队列统一执行 LED/蜂鸣器动作（唯一操作硬件的任务）
 *   Task_UART(3)  : 串口收发、命令 1/2/3/4/0/5/6
 *   Task_KEY(3)   : 扫 K1/K2（EXTI 中断发事件，任务转成命令）
 *   Task_LED(2)   : 500ms 自动红绿蓝循环（vTaskDelayUntil 精准）
 *   Task_DHT11(2) : 每 2 秒读温湿度，串口上报 + 存共享变量
 *   Task_STEP(2)  : 计步器——接收计步/清零命令，维护累计步数
 *   Task_LCD(2)   : 调 bsp_lcd_ui 刷新仪表盘 + 触摸按键
 *
 * 统一命令队列 g_cmdQueue：物理按键 / 串口 / 屏幕触摸都走同一条路径，
 * 由 Task_CTRL 独占操作 LED 与蜂鸣器，避免多任务抢硬件。
 *
 * 计步器：K1 键 / STEP+ 触摸键 / 串口 '5' 各记一步，'6' 清零；
 *         步数由 g_stepMutex 保护，供 LCD 任务刷新显示。
 *
 * 共享数据：DHT11 温湿度经 g_dataMutex 保护，供 LCD 任务读取。
 * SysTick / PendSV / SVC 由 FreeRTOS 内核接管；定时一律用 vTaskDelayUntil。
 */

#include "stm32f10x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "bsp_lcd.h"
#include "bsp_lcd_ui.h"
#include "bsp_touch.h"
#include <stdio.h>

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

/* RGB LED：PB0=红 PB1=绿 PB5=蓝，低电平点亮 */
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

/* DHT11：DATA(OUT) 接 PE6 */
#define DHT_GPIO_PORT  GPIOE
#define DHT_GPIO_PIN   GPIO_Pin_6
#define DHT_GPIO_CLK   RCC_APB2Periph_GPIOE

/* ---------- 电平宏 ---------- */
#define LED_R_ON()   GPIO_ResetBits(LED_GPIO_PORT, LED_R_PIN)
#define LED_R_OFF()  GPIO_SetBits(LED_GPIO_PORT, LED_R_PIN)
#define LED_G_ON()   GPIO_ResetBits(LED_GPIO_PORT, LED_G_PIN)
#define LED_G_OFF()  GPIO_SetBits(LED_GPIO_PORT, LED_G_PIN)
#define LED_B_ON()   GPIO_ResetBits(LED_GPIO_PORT, LED_B_PIN)
#define LED_B_OFF()  GPIO_SetBits(LED_GPIO_PORT, LED_B_PIN)
#define LED_ALL_ON() GPIO_ResetBits(LED_GPIO_PORT, LED_ALL_PINS)
#define LED_ALL_OFF() GPIO_SetBits(LED_GPIO_PORT, LED_ALL_PINS)
#define BEEP_ON()    GPIO_SetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)
#define BEEP_OFF()   GPIO_ResetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN)

#define DHT_DATA_OUT_H() GPIO_SetBits(DHT_GPIO_PORT, DHT_GPIO_PIN)
#define DHT_DATA_OUT_L() GPIO_ResetBits(DHT_GPIO_PORT, DHT_GPIO_PIN)
#define DHT_DATA_READ()  GPIO_ReadInputDataBit(DHT_GPIO_PORT, DHT_GPIO_PIN)

/* ---------- DWT 微秒延时（内核周期计数器，不占用通用定时器） ---------- */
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
    while ((DWT_CYCCNT - start) < ticks) { }
}

/* ---------- 统一命令定义 ---------- */
#define CMD_ALL_ON          1   /* 串口 '1'：全亮 */
#define CMD_ALL_OFF         2   /* 串口 '2'：全灭 */
#define CMD_BEEP_ON         3   /* 串口 '3'：蜂鸣器响 */
#define CMD_BEEP_OFF        4   /* 串口 '4'：蜂鸣器停 */
#define CMD_ALL_STOP        0   /* 串口 '0'：全停 */
#define CMD_KEY1_TOGGLE    10   /* K1 / LED 触摸键：翻转 LED */
#define CMD_KEY2_TOGGLE    11   /* K2 / BEEP 触摸键：翻转蜂鸣器 */
#define CMD_TRAFFIC_RESUME 12   /* 恢复自动红绿灯 */
#define CMD_STEP_ADD       13   /* 串口 '5' / STEP+ 触摸键 / K1：步数 +1 */
#define CMD_STEP_RESET     14   /* 串口 '6'：步数清零 */

/* ---------- 共享状态 ---------- */
typedef struct {
    uint8_t hi, hd, ti, td;    /* 湿度整数/小数、温度整数/小数 */
    uint8_t valid;             /* 1=数据有效 */
} DHT_Data_t;

static DHT_Data_t s_dht = {0, 0, 0, 0, 0};
static volatile uint8_t s_traffic_en = 1;   /* 1=自动红绿灯，0=手动接管 */
static volatile uint8_t s_led_on     = 0;
static volatile uint8_t s_beep_on    = 0;
static volatile uint32_t s_steps     = 0;   /* 累计步数（计步器） */

/* ---------- FreeRTOS 对象 ---------- */
static QueueHandle_t  g_cmdQueue;      /* 统一命令队列（LED/蜂鸣器） */
static QueueHandle_t  g_stepQueue;     /* 计步命令队列（+1 / 清零） */
static QueueHandle_t  qKeyEvt;         /* 按键事件队列（ISR -> Task_KEY） */
static QueueHandle_t  qUartByte;       /* 串口字节队列（ISR -> Task_UART） */
static SemaphoreHandle_t xPrintMutex;  /* 串口发送互斥锁 */
static SemaphoreHandle_t g_dataMutex;  /* DHT 数据互斥锁 */
static SemaphoreHandle_t g_stepMutex;  /* 步数互斥锁（Task_STEP 写 / LCD 读） */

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

/* 读取一次 DHT11（调用方需已进临界区）；0=成功 */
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
    while (DHT_DATA_READ() == Bit_SET)   { Delay_us(1); if (++timeout > 200) return 1; }
    timeout = 0;
    while (DHT_DATA_READ() == Bit_RESET) { Delay_us(1); if (++timeout > 200) return 2; }
    timeout = 0;
    while (DHT_DATA_READ() == Bit_SET)   { Delay_us(1); if (++timeout > 200) return 3; }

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

/* ---------- 外部中断（只发队列） ---------- */
static void EXTI_Configuration(void)
{
    EXTI_InitTypeDef e;
    NVIC_InitTypeDef n;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);

    GPIO_EXTILineConfig(K1_GPIO_SOURCE, K1_PIN_SOURCE);
    GPIO_EXTILineConfig(K2_GPIO_SOURCE, K2_PIN_SOURCE);

    e.EXTI_Mode    = EXTI_Mode_Interrupt;
    e.EXTI_Trigger = EXTI_Trigger_Rising;   /* 按下为高 */
    e.EXTI_LineCmd = ENABLE;
    e.EXTI_Line    = K1_EXTI_LINE;
    EXTI_Init(&e);
    e.EXTI_Line    = K2_EXTI_LINE;
    EXTI_Init(&e);

    /* 优先级 5 >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY */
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

/* ---------- 任务 1：命令执行（唯一操作 LED/蜂鸣器的任务） ---------- */
static void Task_CTRL(void *arg)
{
    uint8_t cmd;
    (void)arg;
    while (1)
    {
        if (xQueueReceive(g_cmdQueue, &cmd, portMAX_DELAY) == pdTRUE)
        {
            switch (cmd)
            {
                case CMD_ALL_ON:
                    s_traffic_en = 0; s_led_on = 1; LED_ALL_ON();
                    break;
                case CMD_ALL_OFF:
                    s_traffic_en = 0; s_led_on = 0; LED_ALL_OFF();
                    break;
                case CMD_BEEP_ON:
                    s_beep_on = 1; BEEP_ON();
                    break;
                case CMD_BEEP_OFF:
                    s_beep_on = 0; BEEP_OFF();
                    break;
                case CMD_ALL_STOP:
                    s_traffic_en = 0; s_led_on = 0; s_beep_on = 0;
                    LED_ALL_OFF(); BEEP_OFF();
                    break;
                case CMD_KEY1_TOGGLE:
                    s_traffic_en = 0;                 /* 手动接管 LED */
                    s_led_on ^= 1;
                    if (s_led_on) LED_ALL_ON(); else LED_ALL_OFF();
                    break;
                case CMD_KEY2_TOGGLE:
                    s_beep_on ^= 1;
                    if (s_beep_on) BEEP_ON(); else BEEP_OFF();
                    break;
                case CMD_TRAFFIC_RESUME:
                    s_traffic_en = 1;
                    break;
                default:
                    break;
            }
        }
    }
}

/* ---------- 任务 2：串口命令 ---------- */
static void Task_UART(void *arg)
{
    uint8_t ch, cmd;
    char line[48];
    (void)arg;
    while (1)
    {
        if (xQueueReceive(qUartByte, &ch, portMAX_DELAY) == pdTRUE)
        {
            switch (ch)
            {
                case '1': cmd = CMD_ALL_ON;   xQueueSend(g_cmdQueue, &cmd, 0); Uart_Print("\r\n[CMD] LED ALL ON\r\n");  break;
                case '2': cmd = CMD_ALL_OFF;  xQueueSend(g_cmdQueue, &cmd, 0); Uart_Print("\r\n[CMD] LED ALL OFF\r\n"); break;
                case '3': cmd = CMD_BEEP_ON;  xQueueSend(g_cmdQueue, &cmd, 0); Uart_Print("\r\n[CMD] Beep ON\r\n");    break;
                case '4': cmd = CMD_BEEP_OFF; xQueueSend(g_cmdQueue, &cmd, 0); Uart_Print("\r\n[CMD] Beep OFF\r\n");   break;
                case '0': cmd = CMD_ALL_STOP; xQueueSend(g_cmdQueue, &cmd, 0); Uart_Print("\r\n[CMD] ALL STOP\r\n");   break;
                case '5': cmd = CMD_STEP_ADD;   xQueueSend(g_stepQueue, &cmd, 0); break;
                case '6': cmd = CMD_STEP_RESET; xQueueSend(g_stepQueue, &cmd, 0); break;
                default:
                    snprintf(line, sizeof(line), "\r\n[ECHO] %c\r\n", ch);
                    Uart_Print(line);
                    break;
            }
        }
    }
}

/* ---------- 任务 3：物理按键（事件 -> 命令） ---------- */
static void Task_KEY(void *arg)
{
    uint8_t evt, cmd;
    (void)arg;
    while (1)
    {
        if (xQueueReceive(qKeyEvt, &evt, portMAX_DELAY) == pdTRUE)
        {
            if (evt == K1_EVT)
            {
                cmd = CMD_KEY1_TOGGLE; xQueueSend(g_cmdQueue, &cmd, 0);   /* 保持原功能：翻转 LED */
                cmd = CMD_STEP_ADD;    xQueueSend(g_stepQueue, &cmd, 0);  /* 同时记一步 */
            }
            else if (evt == K2_EVT) { cmd = CMD_KEY2_TOGGLE; xQueueSend(g_cmdQueue, &cmd, 0); }
        }
    }
}

/* ---------- 任务 4：自动红绿灯（500ms 精准） ---------- */
static void Task_LED(void *arg)
{
    static uint8_t phase = 0;
    TickType_t last = xTaskGetTickCount();
    (void)arg;
    while (1)
    {
        if (s_traffic_en)
        {
            phase = (uint8_t)(phase % 3);
            LED_ALL_OFF();
            if (phase == 0)      LED_R_ON();
            else if (phase == 1) LED_G_ON();
            else                 LED_B_ON();
            phase++;
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(500));
    }
}

/* ---------- 任务 5b：计步器（步数 +1 / 清零） ---------- */
static void Task_STEP(void *arg)
{
    uint8_t cmd;
    char line[48];
    (void)arg;
    while (1)
    {
        if (xQueueReceive(g_stepQueue, &cmd, portMAX_DELAY) == pdTRUE)
        {
            xSemaphoreTake(g_stepMutex, portMAX_DELAY);
            if (cmd == CMD_STEP_ADD)       s_steps++;
            else if (cmd == CMD_STEP_RESET) s_steps = 0;
            xSemaphoreGive(g_stepMutex);

            if (cmd == CMD_STEP_RESET)
                Uart_Print("\r\n[STEP] Reset to 0\r\n");
            else
            {
                snprintf(line, sizeof(line), "[STEP] %lu\r\n", (unsigned long)s_steps);
                Uart_Print(line);
            }
        }
    }
}

/* ---------- 任务 5：DHT11 温湿度（2 秒） ---------- */
static void Task_DHT11(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    uint8_t hi, hd, ti, td, ret;
    char line[72];
    (void)arg;
    while (1)
    {
        /* DHT11 时序严格：临界区短暂关中断（约 20ms） */
        taskENTER_CRITICAL();
        ret = DHT11_Read(&hi, &hd, &ti, &td);
        taskEXIT_CRITICAL();

        xSemaphoreTake(g_dataMutex, portMAX_DELAY);
        if (ret == 0)
        {
            s_dht.hi = hi; s_dht.hd = hd;
            s_dht.ti = ti; s_dht.td = td;
            s_dht.valid = 1;
        }
        else
        {
            s_dht.valid = 0;
        }
        xSemaphoreGive(g_dataMutex);

        if (ret == 0)
            snprintf(line, sizeof(line), "HUM:%u%%RH TEMP:%uC\r\n",
                     (unsigned)hi, (unsigned)ti);
        else
            snprintf(line, sizeof(line), "[DHT] Read fail (code=%u)\r\n", (unsigned)ret);
        Uart_Print(line);

        vTaskDelayUntil(&last, pdMS_TO_TICKS(2000));
    }
}

/* ---------- 任务 6：LCD 仪表盘 + 触摸 ---------- */
static void Task_LCD(void *arg)
{
    uint16_t tx, ty;
    uint8_t key;
    TickType_t last = xTaskGetTickCount();
    uint8_t last_key = 0;
    (void)arg;

    UI_Init();                 /* 静态框架只画一次 */

    while (1)
    {
        /* 1) 局部刷新温湿度数字（每 500ms） */
        xSemaphoreTake(g_dataMutex, portMAX_DELAY);
        if (s_dht.valid)
        {
            UI_UpdateHumi(s_dht.hi, s_dht.hd);
            UI_UpdateTemp(s_dht.ti, s_dht.td);
        }
        xSemaphoreGive(g_dataMutex);

        /* 1b) 局部刷新步数 */
        xSemaphoreTake(g_stepMutex, portMAX_DELAY);
        UI_UpdateSteps(s_steps);
        xSemaphoreGive(g_stepMutex);

        /* 2) 触摸检测：按下瞬间发命令并高亮，松开恢复 */
        if (TP_ReadXY(&tx, &ty))
        {
            UI_UpdateTouch(tx, ty);
            key = UI_HitTest(tx, ty);
            if (key != 0 && key != last_key)
            {
                /* 触摸键与物理键走同一条命令路径 */
                uint8_t cmd;
                if (key == 1)      { cmd = CMD_KEY1_TOGGLE; xQueueSend(g_cmdQueue, &cmd, 0); }
                else if (key == 2) { cmd = CMD_KEY2_TOGGLE; xQueueSend(g_cmdQueue, &cmd, 0); }
                else               { cmd = CMD_STEP_ADD;    xQueueSend(g_stepQueue, &cmd, 0); }
                UI_DrawKey(key, 1);            /* 反色高亮 */
                last_key = key;
            }
        }
        else
        {
            if (last_key != 0)
            {
                UI_DrawKey(last_key, 0);       /* 松开恢复 */
                last_key = 0;
            }
        }

        vTaskDelayUntil(&last, pdMS_TO_TICKS(100));   /* 100ms 触摸扫描周期 */
    }
}

/* 复位提示信息 */
static const char s_reset_msg[] =
    "\r\n[STM32] FreeRTOS 7 tasks ready.\r\n"
    "Tasks: CTRL/UART/KEY/LED(500ms)/DHT11(2s)/STEP/LCD\r\n"
    "CMD: 1=LED ON  2=LED OFF  3=Beep ON  4=Beep OFF  0=ALL STOP\r\n"
    "CMD: 5=STEP+1  6=STEP RESET\r\n"
    "K1=LED toggle+step  K2=Beep toggle  Touch: LED/BEEP/STEP+\r\n";

int main(void)
{
    GPIO_Configuration();
    DWT_Delay_Init();
    EXTI_Configuration();
    USART1_Configuration();
    LCD_Init();               /* FSMC + ILI9341 初始化（调度器启动前） */
    TP_Init();                /* XPT2046 软件 SPI 初始化 */

    Uart_Print(s_reset_msg);  /* 调度器未启动，互斥锁为空，直接发送 */

    /* 创建队列与互斥锁 */
    g_cmdQueue   = xQueueCreate(16, sizeof(uint8_t));
    g_stepQueue  = xQueueCreate(16, sizeof(uint8_t));
    qKeyEvt      = xQueueCreate(8,  sizeof(uint8_t));
    qUartByte    = xQueueCreate(32, sizeof(uint8_t));
    xPrintMutex  = xSemaphoreCreateMutex();
    g_dataMutex  = xSemaphoreCreateMutex();
    g_stepMutex  = xSemaphoreCreateMutex();

    /* 创建 7 个子任务（优先级：CTRL 4 > UART/KEY 3 > LED/DHT11/STEP/LCD 2） */
    xTaskCreate(Task_CTRL,  "CTRL",  128, NULL, 4, NULL);
    xTaskCreate(Task_UART,  "UART",  256, NULL, 3, NULL);
    xTaskCreate(Task_KEY,   "KEY",   128, NULL, 3, NULL);
    xTaskCreate(Task_LED,   "LED",   128, NULL, 2, NULL);
    xTaskCreate(Task_DHT11, "DHT11", 256, NULL, 2, NULL);
    xTaskCreate(Task_STEP,  "STEP",  128, NULL, 2, NULL);
    xTaskCreate(Task_LCD,   "LCD",   512, NULL, 2, NULL);

    vTaskStartScheduler();    /* 启动调度器，不会返回 */

    while (1) { }
}
