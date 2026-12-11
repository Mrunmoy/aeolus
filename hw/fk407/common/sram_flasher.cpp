// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy Samal
//
// Tiny position-independent Cortex-M4 SRAM Flash programmer for STM32F407.
// Loaded at 0x20000000 by tools/hw/fk407_flash_and_run.py so that Flash erase,
// 32-bit word programming, and IEEE CRC32 verification execute on-chip with
// zero SWD traffic during FLASH_SR.BSY.

#include <cstdint>

namespace
{

constexpr std::uintptr_t kFlashBase = 0x40023C00U;
constexpr std::uintptr_t kFlashKeyr = kFlashBase + 0x04U;
constexpr std::uintptr_t kFlashSr = kFlashBase + 0x0CU;
constexpr std::uintptr_t kFlashCr = kFlashBase + 0x10U;

constexpr std::uint32_t kKey1 = 0x45670123U;
constexpr std::uint32_t kKey2 = 0xCDEF89ABU;

constexpr std::uint32_t kSrErrMask = 0x000000F2U; // OPERR|WRPERR|PGAERR|PGPERR|PGSERR
constexpr std::uint32_t kSrBsy = (1U << 16);
constexpr std::uint32_t kSrClearMask = 0x000000F3U;

constexpr std::uint32_t kCrPg = (1U << 0);
constexpr std::uint32_t kCrSer = (1U << 1);
constexpr std::uint32_t kCrPsizeX32 = (2U << 8);
constexpr std::uint32_t kCrStrt = (1U << 16);
constexpr std::uint32_t kCrLock = (1U << 31);

constexpr std::uint32_t kParamMagic = 0xAE0105F1U;
constexpr std::uint32_t kStatusPass = 0xCAFE0000U;

struct FlashParams
{
    volatile std::uint32_t magic;
    volatile std::uint32_t dst_addr;
    volatile std::uint32_t src_addr;
    volatile std::uint32_t byte_len;
    volatile std::uint32_t first_sector;
    volatile std::uint32_t sector_count;
    volatile std::uint32_t status;
    volatile std::uint32_t verify_mismatches;
    volatile std::uint32_t flash_crc32;
};

[[gnu::always_inline]] inline volatile std::uint32_t& reg32(std::uintptr_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(addr);
}

[[gnu::always_inline]] inline void wait_flash_idle() noexcept
{
    while ((reg32(kFlashSr) & kSrBsy) != 0U)
    {
    }
}

} // namespace

extern "C" [[gnu::section(".text.entry"), gnu::used, gnu::noreturn]] void sram_flasher_entry() noexcept
{
    auto* const p = reinterpret_cast<FlashParams*>(0x20000400U);
    p->status = 0x11110000U;
    p->verify_mismatches = 0U;
    p->flash_crc32 = 0U;

    if (p->magic != kParamMagic)
    {
        p->status = 0xDEAD0001U;
        for (;;)
        {
            __asm__ volatile("bkpt #0");
        }
    }

    if ((reg32(kFlashCr) & kCrLock) != 0U)
    {
        reg32(kFlashKeyr) = kKey1;
        reg32(kFlashKeyr) = kKey2;
    }

    wait_flash_idle();
    reg32(kFlashSr) = kSrClearMask;

    // Erase requested sectors (sector_count may be 0 for subsequent chunks).
    for (std::uint32_t i = 0U; i < p->sector_count; ++i)
    {
        const std::uint32_t sector = p->first_sector + i;
        wait_flash_idle();
        reg32(kFlashSr) = kSrClearMask;
        reg32(kFlashCr) = kCrPsizeX32 | kCrSer | ((sector & 0x0FU) << 3);
        reg32(kFlashCr) |= kCrStrt;
        __asm__ volatile("dsb" ::: "memory");
        wait_flash_idle();

        const std::uint32_t sr = reg32(kFlashSr);
        if ((sr & kSrErrMask) != 0U)
        {
            reg32(kFlashCr) = kCrLock;
            p->status = 0xDEAD1000U | (sr & 0xFFU);
            for (;;)
            {
                __asm__ volatile("bkpt #0");
            }
        }
    }

    // Program 32-bit words.
    reg32(kFlashCr) = kCrPsizeX32 | kCrPg;
    __asm__ volatile("dsb" ::: "memory");

    const std::uint32_t words = (p->byte_len + 3U) / 4U;
    auto* const dst = reinterpret_cast<volatile std::uint32_t*>(p->dst_addr);
    const auto* const src = reinterpret_cast<const volatile std::uint32_t*>(p->src_addr);

    for (std::uint32_t i = 0U; i < words; ++i)
    {
        dst[i] = src[i];
        __asm__ volatile("dsb" ::: "memory");
        wait_flash_idle();
        const std::uint32_t sr = reg32(kFlashSr);
        if ((sr & kSrErrMask) != 0U)
        {
            reg32(kFlashCr) = kCrLock;
            p->status = 0xDEAD2000U | (sr & 0xFFU);
            for (;;)
            {
                __asm__ volatile("bkpt #0");
            }
        }
    }

    reg32(kFlashCr) = kCrLock;
    __asm__ volatile("dsb; isb" ::: "memory");

    // Verify every programmed word and compute IEEE 802.3 CRC32 over exact byte_len.
    std::uint32_t mismatches = 0U;
    for (std::uint32_t i = 0U; i < words; ++i)
    {
        if (dst[i] != src[i])
        {
            ++mismatches;
        }
    }

    const auto* const dst_bytes = reinterpret_cast<const volatile std::uint8_t*>(p->dst_addr);
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::uint32_t i = 0U; i < p->byte_len; ++i)
    {
        crc ^= dst_bytes[i];
        for (int b = 0; b < 8; ++b)
        {
            const std::uint32_t mask = (crc & 1U) ? 0xEDB88320U : 0U;
            crc = (crc >> 1) ^ mask;
        }
    }
    p->flash_crc32 = ~crc;
    p->verify_mismatches = mismatches;
    p->status = (mismatches == 0U) ? kStatusPass : 0xDEAD3000U;

    for (;;)
    {
        __asm__ volatile("bkpt #0");
    }
}
