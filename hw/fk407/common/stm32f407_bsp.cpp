// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "stm32f407_bsp.hpp"

#include <cstdarg>
#include <cstdio>

extern "C"
{
extern std::uint32_t _estack;
extern std::uint32_t _stack_bottom;
void _init(void) noexcept {}
}

namespace fk407
{

namespace
{

// RCC registers (RM0090 §7.3)
constexpr std::uintptr_t k_rcc_base = 0x40023800U;
constexpr std::uintptr_t k_rcc_cr = k_rcc_base + 0x00U;
constexpr std::uintptr_t k_rcc_pllcfgr = k_rcc_base + 0x04U;
constexpr std::uintptr_t k_rcc_cfgr = k_rcc_base + 0x08U;
constexpr std::uintptr_t k_rcc_ahb1enr = k_rcc_base + 0x30U;
constexpr std::uintptr_t k_rcc_apb1enr = k_rcc_base + 0x40U;
constexpr std::uintptr_t k_rcc_apb2enr = k_rcc_base + 0x44U;

// PWR & FLASH registers
constexpr std::uintptr_t k_pwr_cr = 0x40007000U;
constexpr std::uintptr_t k_flash_acr = 0x40023C00U;

// GPIOA registers
constexpr std::uintptr_t k_gpioa_base = 0x40020000U;
constexpr std::uintptr_t k_gpioa_moder = k_gpioa_base + 0x00U;
constexpr std::uintptr_t k_gpioa_otyper = k_gpioa_base + 0x04U;
constexpr std::uintptr_t k_gpioa_ospeedr = k_gpioa_base + 0x08U;
constexpr std::uintptr_t k_gpioa_pupdr = k_gpioa_base + 0x0CU;
constexpr std::uintptr_t k_gpioa_afrh = k_gpioa_base + 0x24U;

// USART1 registers
constexpr std::uintptr_t k_usart1_base = 0x40011000U;
constexpr std::uintptr_t k_usart1_sr = k_usart1_base + 0x00U;
constexpr std::uintptr_t k_usart1_dr = k_usart1_base + 0x04U;
constexpr std::uintptr_t k_usart1_brr = k_usart1_base + 0x08U;
constexpr std::uintptr_t k_usart1_cr1 = k_usart1_base + 0x0CU;

// TIM2 / TIM3 registers
constexpr std::uintptr_t k_tim2_base = 0x40000000U;
constexpr std::uintptr_t k_tim3_base = 0x40000400U;
constexpr std::uintptr_t k_tim_cr1 = 0x00U;
constexpr std::uintptr_t k_tim_dier = 0x0CU;
constexpr std::uintptr_t k_tim_sr = 0x10U;
constexpr std::uintptr_t k_tim_egr = 0x14U;
constexpr std::uintptr_t k_tim_cnt = 0x24U;
constexpr std::uintptr_t k_tim_psc = 0x28U;
constexpr std::uintptr_t k_tim_arr = 0x2CU;

// DMA2 Stream 0 registers (RM0090 §10.5)
constexpr std::uintptr_t k_dma2_base = 0x40026400U;
constexpr std::uintptr_t k_dma2_lisr = k_dma2_base + 0x00U;
constexpr std::uintptr_t k_dma2_lifcr = k_dma2_base + 0x08U;
constexpr std::uintptr_t k_dma2_s0cr = k_dma2_base + 0x10U;
constexpr std::uintptr_t k_dma2_s0ndtr = k_dma2_base + 0x14U;
constexpr std::uintptr_t k_dma2_s0par = k_dma2_base + 0x18U;
constexpr std::uintptr_t k_dma2_s0m0ar = k_dma2_base + 0x1CU;
constexpr std::uintptr_t k_dma2_s0fcr = k_dma2_base + 0x24U;

} // namespace

bool clock_init_168mhz() noexcept
{
    // Configure NVIC priority grouping = 4 bits preemption, 0 bits subpriority (PRIGROUP = 3).
    reg32(k_scb_aircr) = (0x5FAU << 16U) | (3U << 8U);

    // Enable PWR clock and select Voltage Regulator Scale 1 (required for 168 MHz).
    reg32(k_rcc_apb1enr) |= (1U << 28U);
    reg32(k_pwr_cr) |= (1U << 14U);

    // Enable HSE (8 MHz crystal on FK407) and wait for HSERDY.
    reg32(k_rcc_cr) |= (1U << 16U);
    std::uint32_t guard = 200'000U;
    while (((reg32(k_rcc_cr) & (1U << 17U)) == 0U) && (guard > 0U))
    {
        --guard;
    }
    if (guard == 0U)
    {
        return false;
    }

    // Configure PLL: HSE (8 MHz) / PLLM(8) = 1 MHz * PLLN(336) = 336 MHz / PLLP(2) = 168 MHz,
    // PLLQ(7) = 48 MHz.
    reg32(k_rcc_pllcfgr) = (8U << 0U) | (336U << 6U) | (0U << 16U) | (1U << 22U) | (7U << 24U);

    // Enable PLL and wait for PLLRDY.
    reg32(k_rcc_cr) |= (1U << 24U);
    guard = 200'000U;
    while (((reg32(k_rcc_cr) & (1U << 25U)) == 0U) && (guard > 0U))
    {
        --guard;
    }
    if (guard == 0U)
    {
        return false;
    }

    // Configure Flash: 5 wait states + prefetch + instruction cache + data cache.
    reg32(k_flash_acr) = (5U << 0U) | (1U << 8U) | (1U << 9U) | (1U << 10U);

    // Bus prescalers: HPRE=/1 (168 MHz), PPRE1=/4 (42 MHz, timers 84 MHz), PPRE2=/2 (84 MHz).
    reg32(k_rcc_cfgr) = (0x0U << 4U) | (0x5U << 10U) | (0x4U << 13U);

    // Switch SYSCLK to PLL (SW = 0b10) and wait for SWS == 0b10.
    reg32(k_rcc_cfgr) |= 0x2U;
    guard = 200'000U;
    while (((reg32(k_rcc_cfgr) & (0x3U << 2U)) != (0x2U << 2U)) && (guard > 0U))
    {
        --guard;
    }
    return guard > 0U;
}

void dwt_init() noexcept
{
    reg32(k_coredebug_demcr) |= (1U << 24U); // TRCENA
    reg32(k_dwt_cyccnt) = 0U;
    reg32(k_dwt_ctrl) |= 1U; // CYCCNTENA
}

void uart1_init(std::uint32_t baud_rate) noexcept
{
    // Enable GPIOA (AHB1 bit 0) and USART1 (APB2 bit 4).
    reg32(k_rcc_ahb1enr) |= (1U << 0U);
    reg32(k_rcc_apb2enr) |= (1U << 4U);

    // PA9 (TX) & PA10 (RX): AF mode (0b10), push-pull, very high speed (0b11), pull-up on RX.
    reg32(k_gpioa_moder) &= ~((3U << 18U) | (3U << 20U));
    reg32(k_gpioa_moder) |= ((2U << 18U) | (2U << 20U));
    reg32(k_gpioa_otyper) &= ~((1U << 9U) | (1U << 10U));
    reg32(k_gpioa_ospeedr) |= ((3U << 18U) | (3U << 20U));
    reg32(k_gpioa_pupdr) &= ~((3U << 18U) | (3U << 20U));
    reg32(k_gpioa_pupdr) |= (1U << 20U);

    // AF7 for PA9 (AFRH bits 7:4) and PA10 (AFRH bits 11:8).
    reg32(k_gpioa_afrh) &= ~((0xFU << 4U) | (0xFU << 8U));
    reg32(k_gpioa_afrh) |= ((7U << 4U) | (7U << 8U));

    reg32(k_usart1_cr1) = 0U;
    // Oversampling by 16: BRR = (APB2_HZ + baud/2) / baud.
    reg32(k_usart1_brr) = (k_apb2_hz + (baud_rate / 2U)) / baud_rate;
    reg32(k_usart1_cr1) = (1U << 13U) | (1U << 3U) | (1U << 2U); // UE | TE | RE
}

void uart_putc(char c) noexcept
{
    while ((reg32(k_usart1_sr) & (1U << 7U)) == 0U) // TXE
    {
    }
    reg32(k_usart1_dr) = static_cast<std::uint8_t>(c);
}

void uart_puts(const char* s) noexcept
{
    if (s == nullptr)
    {
        return;
    }
    while (*s != '\0')
    {
        if (*s == '\n')
        {
            uart_putc('\r');
        }
        uart_putc(*s++);
    }
}

void uart_printf(const char* fmt, ...) noexcept
{
    char buf[256]{};
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n > 0)
    {
        uart_puts(buf);
    }
}

void nvic_set_priority(std::uint32_t irq, std::uint8_t prio_0_to_15) noexcept
{
    reg8(k_nvic_ipr0 + irq) = static_cast<std::uint8_t>((prio_0_to_15 & 0x0FU) << 4U);
}

void nvic_enable_irq(std::uint32_t irq) noexcept
{
    reg32(k_nvic_iser0 + ((irq / 32U) * 4U)) = (1U << (irq % 32U));
}

void nvic_disable_irq(std::uint32_t irq) noexcept
{
    reg32(k_nvic_icer0 + ((irq / 32U) * 4U)) = (1U << (irq % 32U));
}

void nvic_clear_pending(std::uint32_t irq) noexcept
{
    reg32(k_nvic_icpr0 + ((irq / 32U) * 4U)) = (1U << (irq % 32U));
}

void systick_init_hz(std::uint32_t hz) noexcept
{
    reg32(k_systick_csr) = 0U;
    reg32(k_systick_rvr) = (k_sysclk_hz / hz) - 1U;
    reg32(k_systick_cvr) = 0U;
    // Set PendSV to lowest priority (15) and SysTick to priority 6.
    reg32(k_scb_shpr3) = (0x60U << 24U) | (0xF0U << 16U);
    reg32(k_systick_csr) = 0x07U; // ENABLE | TICKINT | CLKSOURCE
}

void systick_stop() noexcept
{
    reg32(k_systick_csr) = 0U;
}

void tim2_init_us(std::uint32_t period_us, std::uint8_t irq_prio) noexcept
{
    reg32(k_rcc_apb1enr) |= (1U << 0U); // TIM2EN
    reg32(k_tim2_base + k_tim_cr1) = 0U;
    // 84 MHz / 84 = 1 MHz (1 us tick).
    reg32(k_tim2_base + k_tim_psc) = 84U - 1U;
    reg32(k_tim2_base + k_tim_arr) = (period_us > 0U ? period_us : 1U) - 1U;
    reg32(k_tim2_base + k_tim_cnt) = 0U;
    reg32(k_tim2_base + k_tim_egr) = 1U; // UG to load PSC/ARR
    reg32(k_tim2_base + k_tim_sr) = 0U;
    reg32(k_tim2_base + k_tim_dier) = 1U; // UIE
    nvic_clear_pending(k_irq_tim2);
    nvic_set_priority(k_irq_tim2, irq_prio);
    nvic_enable_irq(k_irq_tim2);
    reg32(k_tim2_base + k_tim_cr1) = 1U; // CEN
}

void tim2_stop() noexcept
{
    reg32(k_tim2_base + k_tim_cr1) = 0U;
    reg32(k_tim2_base + k_tim_dier) = 0U;
    nvic_disable_irq(k_irq_tim2);
    nvic_clear_pending(k_irq_tim2);
}

void tim2_clear_uif() noexcept
{
    reg32(k_tim2_base + k_tim_sr) = 0U;
}

void tim3_init_us(std::uint32_t period_us, std::uint8_t irq_prio) noexcept
{
    reg32(k_rcc_apb1enr) |= (1U << 1U); // TIM3EN
    reg32(k_tim3_base + k_tim_cr1) = 0U;
    // 84 MHz / 84 = 1 MHz (1 us tick; max 65535 us).
    reg32(k_tim3_base + k_tim_psc) = 84U - 1U;
    const std::uint32_t arr = (period_us > 65535U) ? 65535U : (period_us > 0U ? period_us : 1U);
    reg32(k_tim3_base + k_tim_arr) = arr - 1U;
    reg32(k_tim3_base + k_tim_cnt) = 0U;
    reg32(k_tim3_base + k_tim_egr) = 1U;
    reg32(k_tim3_base + k_tim_sr) = 0U;
    reg32(k_tim3_base + k_tim_dier) = 1U;
    nvic_clear_pending(k_irq_tim3);
    nvic_set_priority(k_irq_tim3, irq_prio);
    nvic_enable_irq(k_irq_tim3);
    reg32(k_tim3_base + k_tim_cr1) = 1U;
}

void tim3_stop() noexcept
{
    reg32(k_tim3_base + k_tim_cr1) = 0U;
    reg32(k_tim3_base + k_tim_dier) = 0U;
    nvic_disable_irq(k_irq_tim3);
    nvic_clear_pending(k_irq_tim3);
}

void tim3_clear_uif() noexcept
{
    reg32(k_tim3_base + k_tim_sr) = 0U;
}

void dma2_stream0_init(std::uint8_t irq_prio) noexcept
{
    reg32(k_rcc_ahb1enr) |= (1U << 22U); // DMA2EN
    reg32(k_dma2_s0cr) = 0U;
    while ((reg32(k_dma2_s0cr) & 1U) != 0U)
    {
    }
    reg32(k_dma2_lifcr) = 0x3DU; // Clear all stream 0 flags
    nvic_clear_pending(k_irq_dma2_stream0);
    nvic_set_priority(k_irq_dma2_stream0, irq_prio);
    nvic_enable_irq(k_irq_dma2_stream0);
}

void dma2_stream0_start_m2m(const void* src, void* dst, std::uint16_t word32_count) noexcept
{
    reg32(k_dma2_s0cr) = 0U;
    while ((reg32(k_dma2_s0cr) & 1U) != 0U)
    {
    }
    reg32(k_dma2_lifcr) = 0x3DU;
    reg32(k_dma2_s0par) = reinterpret_cast<std::uintptr_t>(src);
    reg32(k_dma2_s0m0ar) = reinterpret_cast<std::uintptr_t>(dst);
    reg32(k_dma2_s0ndtr) = word32_count;
    // FIFO mode enabled for M2M (DMDIS = 1, FTH = 1/2).
    reg32(k_dma2_s0fcr) = (1U << 2U) | (1U << 0U);
    // DIR=10 (M2M), PINC=1, MINC=1, PSIZE=10 (32-bit), MSIZE=10 (32-bit), TCIE=1, EN=1.
    reg32(k_dma2_s0cr) = (2U << 6U) | (1U << 9U) | (1U << 10U) | (2U << 11U) | (2U << 13U) |
                         (1U << 4U) | (1U << 0U);
}

bool dma2_stream0_clear_tc() noexcept
{
    const std::uint32_t lisr = reg32(k_dma2_lisr);
    const bool tc = (lisr & (1U << 5U)) != 0U;
    reg32(k_dma2_lifcr) = 0x3DU;
    return tc;
}

void dma2_stream0_stop() noexcept
{
    reg32(k_dma2_s0cr) = 0U;
    while ((reg32(k_dma2_s0cr) & 1U) != 0U)
    {
    }
    reg32(k_dma2_lifcr) = 0x3DU;
    nvic_disable_irq(k_irq_dma2_stream0);
    nvic_clear_pending(k_irq_dma2_stream0);
}

std::uint32_t stack_high_water_bytes() noexcept
{
    const auto* bottom = &_stack_bottom;
    const auto* top = &_estack;
    const auto* p = bottom;
    while ((p < top) && (*p == 0xA5A5A5A5U))
    {
        ++p;
    }
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(top) -
                                      reinterpret_cast<std::uintptr_t>(p));
}

std::uint32_t stack_total_bytes() noexcept
{
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&_estack) -
                                      reinterpret_cast<std::uintptr_t>(&_stack_bottom));
}

} // namespace fk407
