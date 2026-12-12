// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include <cstddef>
#include <cstdint>

namespace fk407
{

inline constexpr std::uint32_t k_sysclk_hz = 168'000'000U;
inline constexpr std::uint32_t k_apb1_hz = 42'000'000U;
inline constexpr std::uint32_t k_apb1_timer_hz = 84'000'000U;
inline constexpr std::uint32_t k_apb2_hz = 84'000'000U;

// Core Cortex-M4 registers
inline constexpr std::uintptr_t k_scb_icsr = 0xE000ED04U;
inline constexpr std::uintptr_t k_scb_aircr = 0xE000ED0CU;
inline constexpr std::uintptr_t k_scb_shpr3 = 0xE000ED20U;
inline constexpr std::uint32_t k_icsr_pendsvset = 1U << 28U;

inline constexpr std::uintptr_t k_systick_csr = 0xE000E010U;
inline constexpr std::uintptr_t k_systick_rvr = 0xE000E014U;
inline constexpr std::uintptr_t k_systick_cvr = 0xE000E018U;

inline constexpr std::uintptr_t k_coredebug_demcr = 0xE000EDFCU;
inline constexpr std::uintptr_t k_dwt_ctrl = 0xE0001000U;
inline constexpr std::uintptr_t k_dwt_cyccnt = 0xE0001004U;

inline constexpr std::uintptr_t k_nvic_iser0 = 0xE000E100U;
inline constexpr std::uintptr_t k_nvic_icer0 = 0xE000E180U;
inline constexpr std::uintptr_t k_nvic_icpr0 = 0xE000E280U;
inline constexpr std::uintptr_t k_nvic_ipr0 = 0xE000E400U;

// Peripheral IRQ numbers (STM32F407 RM0090)
inline constexpr std::uint32_t k_irq_tim2 = 28U;
inline constexpr std::uint32_t k_irq_tim3 = 29U;
inline constexpr std::uint32_t k_irq_tim4 = 30U;
inline constexpr std::uint32_t k_irq_dma2_stream0 = 56U;

inline volatile std::uint32_t& reg32(std::uintptr_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(addr);
}

inline volatile std::uint8_t& reg8(std::uintptr_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint8_t*>(addr);
}

/// Initialize 8 MHz HSE -> 168 MHz SYSCLK PLL, 5 WS Flash, I/D cache. Returns true if PLL locked.
bool clock_init_168mhz() noexcept;

/// Enable Cortex-M4 DWT->CYCCNT cycle counter (168 MHz = 5.952 ns/cycle).
void dwt_init() noexcept;

[[nodiscard]] inline std::uint32_t dwt_cycles() noexcept
{
    return reg32(k_dwt_cyccnt);
}

/// Initialize USART1 (PA9 TX / PA10 RX, AF7, 115200 8N1) on APB2 @ 84 MHz.
void uart1_init(std::uint32_t baud_rate = 115200U) noexcept;
void uart_putc(char c) noexcept;
void uart_puts(const char* s) noexcept;
void uart_printf(const char* fmt, ...) noexcept;

/// NVIC helpers (4-bit priority group 0..15; lower numeric value = higher priority).
void nvic_set_priority(std::uint32_t irq, std::uint8_t prio_0_to_15) noexcept;
void nvic_enable_irq(std::uint32_t irq) noexcept;
void nvic_disable_irq(std::uint32_t irq) noexcept;
void nvic_clear_pending(std::uint32_t irq) noexcept;

/// Configure SysTick to fire at `hz` (uses 168 MHz processor clock).
void systick_init_hz(std::uint32_t hz) noexcept;
void systick_stop() noexcept;

/// Hardware TIM2 (32-bit, APB1 timer clock 84 MHz) periodic interrupt setup.
void tim2_init_us(std::uint32_t period_us, std::uint8_t irq_prio) noexcept;
void tim2_stop() noexcept;
void tim2_clear_uif() noexcept;

/// Hardware TIM3 (16-bit, APB1 timer clock 84 MHz) periodic interrupt setup.
void tim3_init_us(std::uint32_t period_us, std::uint8_t irq_prio) noexcept;
void tim3_stop() noexcept;
void tim3_clear_uif() noexcept;

/// Hardware DMA2 Stream 0 (Memory-to-Memory on AHB 168 MHz) with Transfer Complete IRQ.
void dma2_stream0_init(std::uint8_t irq_prio) noexcept;
void dma2_stream0_start_m2m(const void* src, void* dst, std::uint16_t word32_count) noexcept;
bool dma2_stream0_clear_tc() noexcept;
void dma2_stream0_stop() noexcept;

/// Measure stack high-water mark in bytes using startup 0xA5A5A5A5 stack paint.
[[nodiscard]] std::uint32_t stack_high_water_bytes() noexcept;
[[nodiscard]] std::uint32_t stack_total_bytes() noexcept;

} // namespace fk407
