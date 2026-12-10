// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace aeolus
{

/// Bounded, zero-allocation inline callable storage for embedded and hosted use.
/// Rejects callables exceeding `Capacity` bytes or `Alignment` at compile time.
template <std::size_t Capacity = 32U, std::size_t Alignment = alignof(std::max_align_t)>
class inline_callable
{
public:
    constexpr inline_callable() noexcept = default;

    ~inline_callable() noexcept
    {
        reset();
    }

    inline_callable(const inline_callable&) = delete;
    inline_callable& operator=(const inline_callable&) = delete;

    inline_callable(inline_callable&& other) noexcept
    {
        move_from(std::move(other));
    }

    inline_callable& operator=(inline_callable&& other) noexcept
    {
        if (this != &other)
        {
            reset();
            move_from(std::move(other));
        }
        return *this;
    }

    template <typename Callable,
              typename Decayed = std::decay_t<Callable>,
              typename = std::enable_if_t<!std::is_same_v<Decayed, inline_callable>>>
    explicit inline_callable(Callable&& fn) noexcept
    {
        emplace(std::forward<Callable>(fn));
    }

    template <typename Callable,
              typename Decayed = std::decay_t<Callable>,
              typename = std::enable_if_t<!std::is_same_v<Decayed, inline_callable>>>
    void emplace(Callable&& fn) noexcept
    {
        static_assert(sizeof(Decayed) <= Capacity, "Callable exceeds inline_callable capacity");
        static_assert(alignof(Decayed) <= Alignment, "Callable exceeds inline_callable alignment");
        static_assert(std::is_nothrow_move_constructible_v<Decayed>,
                      "Callable must be nothrow move-constructible");

        reset();
        ::new (static_cast<void*>(m_storage)) Decayed(std::forward<Callable>(fn));
        m_invoke = &invoke_impl<Decayed>;
        m_move = &move_impl<Decayed>;
        m_destroy = &destroy_impl<Decayed>;
    }

    void reset() noexcept
    {
        if (m_destroy != nullptr)
        {
            m_destroy(m_storage);
            m_invoke = nullptr;
            m_move = nullptr;
            m_destroy = nullptr;
        }
    }

    [[nodiscard]] bool valid() const noexcept
    {
        return m_invoke != nullptr;
    }

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return valid();
    }

    void operator()() const noexcept
    {
        if (m_invoke != nullptr)
        {
            m_invoke(m_storage);
        }
    }

private:
    using invoke_fn = void (*)(void*) noexcept;
    using move_fn = void (*)(void* dst, void* src) noexcept;
    using destroy_fn = void (*)(void*) noexcept;

    template <typename T>
    static void invoke_impl(void* storage) noexcept
    {
        (*std::launder(static_cast<T*>(storage)))();
    }

    template <typename T>
    static void move_impl(void* dst, void* src) noexcept
    {
        T* src_obj = std::launder(static_cast<T*>(src));
        ::new (dst) T(std::move(*src_obj));
        src_obj->~T();
    }

    template <typename T>
    static void destroy_impl(void* storage) noexcept
    {
        std::launder(static_cast<T*>(storage))->~T();
    }

    void move_from(inline_callable&& other) noexcept
    {
        if (other.m_move != nullptr)
        {
            other.m_move(m_storage, other.m_storage);
            m_invoke = other.m_invoke;
            m_move = other.m_move;
            m_destroy = other.m_destroy;
            other.m_invoke = nullptr;
            other.m_move = nullptr;
            other.m_destroy = nullptr;
        }
    }

    alignas(Alignment) mutable unsigned char m_storage[Capacity]{};
    invoke_fn m_invoke = nullptr;
    move_fn m_move = nullptr;
    destroy_fn m_destroy = nullptr;
};

} // namespace aeolus
