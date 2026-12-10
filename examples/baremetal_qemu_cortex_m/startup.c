/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

#include <stdint.h>

extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;

extern int main(void);
void SysTick_Handler(void) __attribute__((weak, alias("Default_Handler")));
void PendSV_Handler(void) __attribute__((weak, alias("Default_Handler")));

void Default_Handler(void)
{
    while (1)
    {
    }
}

void Reset_Handler(void)
{
    uint32_t* src = &_sidata;
    uint32_t* dst = &_sdata;
    while (dst < &_edata)
    {
        *dst++ = *src++;
    }
    dst = &_sbss;
    while (dst < &_ebss)
    {
        *dst++ = 0U;
    }

    (void)main();
    while (1)
    {
    }
}

__attribute__((section(".isr_vector"), used))
const uint32_t g_vector_table[16] = {
    (uint32_t)&_estack,
    (uint32_t)&Reset_Handler,
    (uint32_t)&Default_Handler, /* NMI */
    (uint32_t)&Default_Handler, /* HardFault */
    (uint32_t)&Default_Handler, /* MemManage */
    (uint32_t)&Default_Handler, /* BusFault */
    (uint32_t)&Default_Handler, /* UsageFault */
    0U,
    0U,
    0U,
    0U,
    (uint32_t)&Default_Handler, /* SVCall */
    (uint32_t)&Default_Handler, /* DebugMonitor */
    0U,
    (uint32_t)&PendSV_Handler,  /* PendSV */
    (uint32_t)&SysTick_Handler  /* SysTick */
};
