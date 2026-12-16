; FreeRTOS V10.5.1 Cortex-M3 (RVDS/Keil ARMCC) port assembly
; 从 port.c 提取的 4 个整函数 __asm（当前 armcc 版本无法编译整函数 __asm 语法）
; 使用 Keil armasm 汇编语法

        PRESERVE8
        THUMB

        AREA    |.text|, CODE, READONLY, ALIGN=2

        EXTERN pxCurrentTCB
        EXTERN vTaskSwitchContext
        EXTERN uxCriticalNesting

        ; 用启动文件弱符号名导出，直接覆盖默认的死循环实现
        EXPORT SVC_Handler
        EXPORT PendSV_Handler
        EXPORT prvStartFirstTask
        EXPORT vPortGetIPSR

;-----------------------------------------------------------
; void SVC_Handler(void) [vPortSVCHandler]  -- 启动第一个任务
;-----------------------------------------------------------
SVC_Handler
        ldr     r3, =pxCurrentTCB
        ldr     r1, [r3]
        ldr     r0, [r1]                  ; 任务栈顶
        ldmia   r0!, {r4-r11}             ; 弹出 r4-r11 与临界嵌套计数
        msr     psp, r0
        isb
        mov     r0, #0
        msr     basepri, r0
        orr     r14, #0x0d                ; 返回线程模式使用 PSP
        bx      r14

;-----------------------------------------------------------
; void prvStartFirstTask(void)
;-----------------------------------------------------------
prvStartFirstTask
        ldr     r0, =0xE000ED08           ; VTOR
        ldr     r0, [r0]
        ldr     r0, [r0]                  ; 初始 MSP = 向量表首项
        msr     msp, r0
        cpsie   i
        cpsie   f
        dsb
        isb
        svc     0
        nop
        nop

;-----------------------------------------------------------
; void PendSV_Handler(void) [xPortPendSVHandler]  -- 上下文切换
;-----------------------------------------------------------
PendSV_Handler
        mrs     r0, psp
        isb
        ldr     r3, =pxCurrentTCB
        ldr     r2, [r3]

        stmdb   r0!, {r4-r11}             ; 保存 r4-r11
        str     r0, [r2]                  ; 保存新栈顶到 TCB 首成员

        stmdb   sp!, {r3, r14}
        mov     r0, #0x50                ; configMAX_SYSCALL_INTERRUPT_PRIORITY = 5 << (8-4)
        msr     basepri, r0
        dsb
        isb
        bl      vTaskSwitchContext
        mov     r0, #0
        msr     basepri, r0
        ldmia   sp!, {r3, r14}

        ldr     r1, [r3]
        ldr     r0, [r1]                  ; 新任务栈顶
        ldmia   r0!, {r4-r11}
        msr     psp, r0
        isb
        bx      r14
        nop

;-----------------------------------------------------------
; uint32_t vPortGetIPSR(void)
;-----------------------------------------------------------
vPortGetIPSR
        mrs     r0, ipsr
        bx      r14

        END
