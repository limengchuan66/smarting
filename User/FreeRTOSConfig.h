/*
 * FreeRTOSConfig.h
 * 野火“指南者” STM32F103VET6 (Cortex-M3, 72MHz)
 * FreeRTOS V10.5.1 / Keil ARMCC (RVDS ARM_CM3 port)
 */

#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* 让内核使用与工程相同的 SystemCoreClock */
extern uint32_t SystemCoreClock;

#define configUSE_PREEMPTION                    1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 1
#define configUSE_TICKLESS_IDLE                 0
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configCPU_CLOCK_HZ                      (SystemCoreClock)
#define configTICK_RATE_HZ                      ((TickType_t)1000)
#define configMAX_PRIORITIES                    (5)
#define configMINIMAL_STACK_SIZE                ((unsigned short)128)
#define configTOTAL_HEAP_SIZE                   ((size_t)(12 * 1024))
#define configMAX_TASK_NAME_LEN                 (16)
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_TASK_NOTIFICATIONS            1
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_ALTERNATIVE_API               0
#define configQUEUE_REGISTRY_SIZE               8
#define configCHECK_FOR_STACK_OVERFLOW          0
#define configUSE_MALLOC_FAILED_HOOK            0
#define configUSE_APPLICATION_TASK_TAG          0
#define configUSE_QUEUE_SETS                    0
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configSUPPORT_STATIC_ALLOCATION         0
#define configUSE_TRACE_FACILITY                0
#define configUSE_STATS_FORMATTING_FUNCTIONS    0

/* 软件定时器（本工程未使用，关闭以省 RAM） */
#define configUSE_TIMERS                        0

/* ---------- 中断优先级配置 ---------- */
/* STM32F10x 使用 4 位优先级（16 级），数值越小优先级越高 */
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY         15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY    5

/* 由 port.c 根据上面两者换算（勿修改） */
#define configKERNEL_INTERRUPT_PRIORITY \
    (configLIBRARY_LOWEST_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))
#define configMAX_SYSCALL_INTERRUPT_PRIORITY \
    (configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))

/* Cortex-M3 有 4 位优先级 */
#define configPRIO_BITS 4

/* ---------- 内核函数映射：接管启动文件中的弱定义 ---------- */
/* portasm.s 直接用 SVC_Handler / PendSV_Handler 名字导出汇编实现，
   故此处不再重命名 SVC/PendSV；SysTick 在 port.c(C 文件)中由宏映射接管 */
#define xPortSysTickHandler SysTick_Handler

/* ---------- 需包含在 INCLUDE_ 中的 API ---------- */
#define INCLUDE_vTaskSuspend             1
#define INCLUDE_vTaskDelayUntil          1
#define INCLUDE_vTaskDelay               1
#define INCLUDE_xTaskGetSchedulerState   1
#define INCLUDE_xTaskGetCurrentTaskHandle 1
#define INCLUDE_xQueueGenericSend        1

#endif /* FREERTOS_CONFIG_H */
