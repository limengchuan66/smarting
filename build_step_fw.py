# -*- coding: utf-8 -*-
"""命令行构建指南者 FreeRTOS 计步器固件：armcc 逐文件编译 + armasm + armlink + fromelf。"""
import os, subprocess, sys

ROOT = r"D:\Demo_Code"
BIN  = r"D:\Keil_v5\ARM\ARMCC\bin"
armcc   = os.path.join(BIN, "armcc.exe")
armasm  = os.path.join(BIN, "armasm.exe")
armlink = os.path.join(BIN, "armlink.exe")
fromelf = os.path.join(BIN, "fromelf.exe")

INC = [
    r"Libraries\CMSIS", r"User", r"User\LCD", r"User\Touch",
    r"Libraries\FWlib\inc", r"FreeRTOS\include", r"FreeRTOS\portable\RVDS\ARM_CM3",
]
INCS = [arg for p in INC for arg in ("-I", os.path.join(ROOT, p))]
DEFS = ["-DSTM32F10X_HD", "-DUSE_STDPERIPH_DRIVER", "-DAPP_USE_FREERTOS"]
CFLAGS = ["--cpu", "Cortex-M3", "-O0", "-g", "--c90", "--littleend"] + DEFS + INCS

# 需要编译的 C 源文件（FWlib 只取本项目用到的 + fsmc）
C_SRCS = [
    r"Libraries\CMSIS\system_stm32f10x.c",
    r"Libraries\FWlib\src\misc.c",
    r"Libraries\FWlib\src\stm32f10x_gpio.c",
    r"Libraries\FWlib\src\stm32f10x_rcc.c",
    r"Libraries\FWlib\src\stm32f10x_usart.c",
    r"Libraries\FWlib\src\stm32f10x_exti.c",
    r"Libraries\FWlib\src\stm32f10x_fsmc.c",
    r"FreeRTOS\list.c",
    r"FreeRTOS\queue.c",
    r"FreeRTOS\tasks.c",
    r"FreeRTOS\timers.c",
    r"FreeRTOS\portable\MemMang\heap_4.c",
    r"FreeRTOS\portable\RVDS\ARM_CM3\port.c",
    r"User\LCD\bsp_lcd.c",
    r"User\LCD\bsp_lcd_font.c",
    r"User\LCD\bsp_lcd_ui.c",
    r"User\Touch\bsp_touch.c",
    r"User\main.c",
    r"User\stm32f10x_it.c",
]

OBJDIR = os.path.join(ROOT, "build_step_obj")
os.makedirs(OBJDIR, exist_ok=True)

def run(cmd, cwd=ROOT):
    r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = r.stdout.decode("gbk", "replace")
    if r.returncode != 0:
        print("FAIL(%d): %s" % (r.returncode, " ".join(cmd)))
        print(out[-4000:])
        sys.exit(1)
    return out

objs = []
# 汇编：启动文件 + portasm.s
asm_srcs = [
    r"Libraries\CMSIS\startup\startup_stm32f10x_hd.s",
    r"FreeRTOS\portable\RVDS\ARM_CM3\portasm.s",
]
for s in asm_srcs:
    obj = os.path.join(OBJDIR, os.path.basename(s).rsplit(".", 1)[0] + ".o")
    out = run([armasm, "--cpu", "Cortex-M3", "--littleend", "-I"+ROOT, os.path.join(ROOT, s), "-o", obj])
    print("ASM OK:", os.path.basename(s))
    objs.append(obj)

# 编译 C
for s in C_SRCS:
    obj = os.path.join(OBJDIR, os.path.basename(s).rsplit(".", 1)[0] + ".o")
    out = run([armcc] + CFLAGS + ["-c", os.path.join(ROOT, s), "-o", obj])
    print("CC  OK:", os.path.basename(s))
    objs.append(obj)

axf = os.path.join(ROOT, "Output", "Hex_ZH_step.axf")
sct = os.path.join(ROOT, "Output", "Hex_ZH.sct")
link = [armlink, "--scatter", sct, "--entry", "Reset_Handler"] + objs + ["-o", axf]
out = run(link)
print("LINK OK")
print(out[-1500:])

hexout = os.path.join(ROOT, "Firmware", "Hex_ZH_step.hex")
run([fromelf, "--i32", "--output", hexout, axf])
print("HEX OK:", hexout, os.path.getsize(hexout), "bytes")

# 校验关键符号
sym = run([fromelf, "-s", axf])
for name in ["SVC_Handler", "PendSV_Handler", "SysTick_Handler", "Task_STEP", "UI_UpdateSteps", "xTaskCreate"]:
    hit = [l for l in sym.splitlines() if name in l]
    print("SYM", name, "=>", hit[0].strip()[:100] if hit else "NOT FOUND")
