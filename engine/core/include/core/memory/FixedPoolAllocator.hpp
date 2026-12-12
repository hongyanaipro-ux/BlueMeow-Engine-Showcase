#pragma once

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

namespace bluemeow::Core::Memory {

struct PoolHandle {
    uint32_t index{UINT32_MAX};
    uint32_t generation{0};

    [[nodiscard]] constexpr bool IsValid() const noexcept { return index != UINT32_MAX; }
    constexpr bool operator==(const PoolHandle&) const noexcept = default;
};

/// @brief Fixed-capacity, cache-line-aligned pool allocator with generational handles
///        for persistent entities, handles, and UI nodes. Zero heap allocations after construction.
template <typename T, size_t Capacity>
class FixedPoolAllocator {
    static_assert(Capacity > 0 && Capacity < UINT32_MAX, "FixedPoolAllocator capacity must be in (0, UINT32_MAX)");

public:
    FixedPoolAllocator() noexcept {
        for (uint32_t i = 0; i < static_cast<uint32_t>(Capacity); ++i) {
            slots_[i].next_free = (i + 1u < static_cast<uint32_t>(Capacity)) ? (i + 1u) : UINT32_MAX;
            slots_[i].generation = 1u;
            slots_[i].alive = false;
        }
        free_head_ = 0u;
    }

    ~FixedPoolAllocator() {
        Clear();
    }

    FixedPoolAllocator(const FixedPoolAllocator&) = delete;
    FixedPoolAllocator& operator=(const FixedPoolAllocator&) = delete;

    template <typename... Args>
    [[nodiscard]] PoolHandle Allocate(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
        if (free_head_ == UINT32_MAX) {
            return {};
        }
        const uint32_t idx = free_head_;
        Slot& slot = slots_[idx];
        free_head_ = slot.next_free;
        slot.alive = true;
        ++active_count_;
        new (static_cast<void*>(slot.storage)) T(std::forward<Args>(args)...);
        return PoolHandle{idx, slot.generation};
    }

    void Free(PoolHandle handle) noexcept {
        if (!IsAlive(handle)) {
            return;
        }
        Slot& slot = slots_[handle.index];
        std::launder(reinterpret_cast<T*>(slot.storage))->~T();
        slot.alive = false;
        ++slot.generation;
        if (slot.generation == 0u) {
            slot.generation = 1u;
        }
        slot.next_free = free_head_;
        free_head_ = handle.index;
        --active_count_;
    }

    [[nodiscard]] bool IsAlive(PoolHandle handle) const noexcept {
        if (handle.index >= Capacity) {
            return false;
        }
        const Slot& slot = slots_[handle.index];
        return slot.alive && slot.generation == handle.generation;
    }

    [[nodiscard]] T* Get(PoolHandle handle) noexcept {
        if (!IsAlive(handle)) {
            return nullptr;
        }
        return std::launder(reinterpret_cast<T*>(slots_[handle.index].storage));
    }

    [[nodiscard]] const T* Get(PoolHandle handle) const noexcept {
        if (!IsAlive(handle)) {
            return nullptr;
        }
        return std::launder(reinterpret_cast<const T*>(slots_[handle.index].storage));
    }

    void Clear() noexcept {
        for (uint32_t i = 0; i < static_cast<uint32_t>(Capacity); ++i) {
            if (slots_[i].alive) {
                std::launder(reinterpret_cast<T*>(slots_[i].storage))->~T();
                slots_[i].alive = false;
                ++slots_[i].generation;
                if (slots_[i].generation == 0u) {
                    slots_[i].generation = 1u;
                }
            }
            slots_[i].next_free = (i + 1u < static_cast<uint32_t>(Capacity)) ? (i + 1u) : UINT32_MAX;
        }
        free_head_ = 0u;
        active_count_ = 0;
    }

    [[nodiscard]] size_t ActiveCount() const noexcept { return active_count_; }
    [[nodiscard]] static constexpr size_t MaxCapacity() noexcept { return Capacity; }

private:
    struct alignas(64) Slot {
        alignas(T) std::byte storage[sizeof(T)]{};
        uint32_t next_free{UINT32_MAX};
        uint32_t generation{1};
        bool alive{false};
    };

    std::array<Slot, Capacity> slots_{};
    uint32_t free_head_{0};
    size_t active_count_{0};
};

} // namespace bluemeow::Core::Memory
