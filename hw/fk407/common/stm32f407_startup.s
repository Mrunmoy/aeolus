/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */
/* STM32F407ZGT6 Cortex-M4 startup with complete NVIC vector table and stack watermark painting. */

.syntax unified
.cpu cortex-m4
.fpu fpv4-sp-d16
.thumb

.global g_pfnVectors
.global Default_Handler
.global Reset_Handler

.section .isr_vector, "a", %progbits
.type g_pfnVectors, %object
g_pfnVectors:
    .word _estack
    .word Reset_Handler
    .word NMI_Handler
    .word HardFault_Handler
    .word MemManage_Handler
    .word BusFault_Handler
    .word UsageFault_Handler
    .word 0
    .word 0
    .word 0
    .word 0
    .word SVC_Handler
    .word DebugMon_Handler
    .word 0
    .word PendSV_Handler
    .word SysTick_Handler

    /* STM32F407 External Interrupts (IRQ 0..81) */
    .word Default_Handler        /* 0: WWDG */
    .word Default_Handler        /* 1: PVD */
    .word Default_Handler        /* 2: TAMP_STAMP */
    .word Default_Handler        /* 3: RTC_WKUP */
    .word Default_Handler        /* 4: FLASH */
    .word Default_Handler        /* 5: RCC */
    .word Default_Handler        /* 6: EXTI0 */
    .word Default_Handler        /* 7: EXTI1 */
    .word Default_Handler        /* 8: EXTI2 */
    .word Default_Handler        /* 9: EXTI3 */
    .word Default_Handler        /* 10: EXTI4 */
    .word Default_Handler        /* 11: DMA1_Stream0 */
    .word Default_Handler        /* 12: DMA1_Stream1 */
    .word Default_Handler        /* 13: DMA1_Stream2 */
    .word Default_Handler        /* 14: DMA1_Stream3 */
    .word Default_Handler        /* 15: DMA1_Stream4 */
    .word Default_Handler        /* 16: DMA1_Stream5 */
    .word Default_Handler        /* 17: DMA1_Stream6 */
    .word Default_Handler        /* 18: ADC */
    .word Default_Handler        /* 19: CAN1_TX */
    .word Default_Handler        /* 20: CAN1_RX0 */
    .word Default_Handler        /* 21: CAN1_RX1 */
    .word Default_Handler        /* 22: CAN1_SCE */
    .word Default_Handler        /* 23: EXTI9_5 */
    .word Default_Handler        /* 24: TIM1_BRK_TIM9 */
    .word Default_Handler        /* 25: TIM1_UP_TIM10 */
    .word Default_Handler        /* 26: TIM1_TRG_COM_TIM11 */
    .word Default_Handler        /* 27: TIM1_CC */
    .word TIM2_IRQHandler        /* 28: TIM2 */
    .word TIM3_IRQHandler        /* 29: TIM3 */
    .word TIM4_IRQHandler        /* 30: TIM4 */
    .word Default_Handler        /* 31: I2C1_EV */
    .word Default_Handler        /* 32: I2C1_ER */
    .word Default_Handler        /* 33: I2C2_EV */
    .word Default_Handler        /* 34: I2C2_ER */
    .word Default_Handler        /* 35: SPI1 */
    .word Default_Handler        /* 36: SPI2 */
    .word USART1_IRQHandler      /* 37: USART1 */
    .word Default_Handler        /* 38: USART2 */
    .word Default_Handler        /* 39: USART3 */
    .word Default_Handler        /* 40: EXTI15_10 */
    .word Default_Handler        /* 41: RTC_Alarm */
    .word Default_Handler        /* 42: OTG_FS_WKUP */
    .word Default_Handler        /* 43: TIM8_BRK_TIM12 */
    .word Default_Handler        /* 44: TIM8_UP_TIM13 */
    .word Default_Handler        /* 45: TIM8_TRG_COM_TIM14 */
    .word Default_Handler        /* 46: TIM8_CC */
    .word Default_Handler        /* 47: DMA1_Stream7 */
    .word Default_Handler        /* 48: FSMC */
    .word Default_Handler        /* 49: SDIO */
    .word Default_Handler        /* 50: TIM5 */
    .word Default_Handler        /* 51: SPI3 */
    .word Default_Handler        /* 52: UART4 */
    .word Default_Handler        /* 53: UART5 */
    .word Default_Handler        /* 54: TIM6_DAC */
    .word Default_Handler        /* 55: TIM7 */
    .word DMA2_Stream0_IRQHandler /* 56: DMA2_Stream0 */
    .word Default_Handler        /* 57: DMA2_Stream1 */
    .word Default_Handler        /* 58: DMA2_Stream2 */
    .word Default_Handler        /* 59: DMA2_Stream3 */
    .word Default_Handler        /* 60: DMA2_Stream4 */
    .word Default_Handler        /* 61: ETH */
    .word Default_Handler        /* 62: ETH_WKUP */
    .word Default_Handler        /* 63: CAN2_TX */
    .word Default_Handler        /* 64: CAN2_RX0 */
    .word Default_Handler        /* 65: CAN2_RX1 */
    .word Default_Handler        /* 66: CAN2_SCE */
    .word Default_Handler        /* 67: OTG_FS */
    .word Default_Handler        /* 68: DMA2_Stream5 */
    .word Default_Handler        /* 69: DMA2_Stream6 */
    .word Default_Handler        /* 70: DMA2_Stream7 */
    .word Default_Handler        /* 71: USART6 */
    .word Default_Handler        /* 72: I2C3_EV */
    .word Default_Handler        /* 73: I2C3_ER */
    .word Default_Handler        /* 74: OTG_HS_EP1_OUT */
    .word Default_Handler        /* 75: OTG_HS_EP1_IN */
    .word Default_Handler        /* 76: OTG_HS_WKUP */
    .word Default_Handler        /* 77: OTG_HS */
    .word Default_Handler        /* 78: DCMI */
    .word Default_Handler        /* 79: CRYP */
    .word Default_Handler        /* 80: HASH_RNG */
    .word Default_Handler        /* 81: FPU */

.section .text.Reset_Handler
.type Reset_Handler, %function
Reset_Handler:
    /* Enable FPU (CP10 and CP11 full access) before any C/C++ code runs. */
    ldr r0, =0xE000ED88
    ldr r1, [r0]
    orr r1, r1, #(0xF << 20)
    str r1, [r0]
    dsb
    isb

    /* Paint stack region (_stack_bottom .. sp - 16) with 0xA5A5A5A5 for high-water measurement. */
    ldr r0, =_stack_bottom
    mov r1, sp
    sub r1, r1, #16
    ldr r2, =0xA5A5A5A5
1:
    cmp r0, r1
    bhs 2f
    str r2, [r0], #4
    b 1b
2:

    /* Copy .data from FLASH to SRAM. */
    ldr r0, =_sdata
    ldr r1, =_edata
    ldr r2, =_sidata
3:
    cmp r0, r1
    bhs 4f
    ldr r3, [r2], #4
    str r3, [r0], #4
    b 3b
4:

    /* Zero .bss. */
    ldr r0, =_sbss
    ldr r1, =_ebss
    movs r2, #0
5:
    cmp r0, r1
    bhs 6f
    str r2, [r0], #4
    b 5b
6:

    bl __libc_init_array
    bl main

7:
    wfi
    b 7b
.size Reset_Handler, .-Reset_Handler

.section .text.Default_Handler, "ax", %progbits
Default_Handler:
    b Default_Handler
.size Default_Handler, .-Default_Handler

.macro WEAK_IRQ name
    .weak \name
    .thumb_set \name, Default_Handler
.endm

WEAK_IRQ NMI_Handler
WEAK_IRQ HardFault_Handler
WEAK_IRQ MemManage_Handler
WEAK_IRQ BusFault_Handler
WEAK_IRQ UsageFault_Handler
WEAK_IRQ SVC_Handler
WEAK_IRQ DebugMon_Handler
WEAK_IRQ PendSV_Handler
WEAK_IRQ SysTick_Handler
WEAK_IRQ TIM2_IRQHandler
WEAK_IRQ TIM3_IRQHandler
WEAK_IRQ TIM4_IRQHandler
WEAK_IRQ USART1_IRQHandler
WEAK_IRQ DMA2_Stream0_IRQHandler
