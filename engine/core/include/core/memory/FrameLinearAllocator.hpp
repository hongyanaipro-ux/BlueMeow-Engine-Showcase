#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <span>
#include <type_traits>

namespace bluemeow::Core::Memory {

/// @brief 64-byte aligned virtual-memory bump-pointer allocator for per-frame transient data.
///        Reset() runs in O(1) at frame boundaries with zero heap allocations.
class FrameLinearAllocator {
public:
    static constexpr size_t kCacheLineAlignment = 64;

    explicit FrameLinearAllocator(size_t capacity_bytes = 4u * 1024u * 1024u);
    ~FrameLinearAllocator();

    FrameLinearAllocator(const FrameLinearAllocator&) = delete;
    FrameLinearAllocator& operator=(const FrameLinearAllocator&) = delete;
    FrameLinearAllocator(FrameLinearAllocator&& other) noexcept;
    FrameLinearAllocator& operator=(FrameLinearAllocator&& other) noexcept;

    /// @brief Allocates `bytes` aligned to at least `alignment` (minimum 64 bytes, power of two).
    ///        Returns nullptr if out of capacity.
    [[nodiscard]] void* Allocate(size_t bytes, size_t alignment = kCacheLineAlignment) noexcept;

    /// @brief Allocates a contiguous array of `count` elements of T as a std::span<T>.
    template <typename T>
    [[nodiscard]] std::span<T> AllocateSpan(size_t count) noexcept(std::is_nothrow_default_constructible_v<T>) {
        static_assert(std::is_trivially_destructible_v<T>,
                      "Reset() is O(1) and cannot run element destructors; T must be trivially destructible.");
        if (count == 0) {
            return {};
        }
        if (count > std::numeric_limits<size_t>::max() / sizeof(T)) {
            return {};
        }
        constexpr size_t kAlign = alignof(T) > kCacheLineAlignment ? alignof(T) : kCacheLineAlignment;
        const size_t total_bytes = sizeof(T) * count;
        void* ptr = Allocate(total_bytes, kAlign);
        if (!ptr) {
            return {};
        }
        if constexpr (!std::is_trivially_default_constructible_v<T>) {
            T* typed = static_cast<T*>(ptr);
            size_t constructed = 0;
            try {
                for (; constructed < count; ++constructed) {
                    new (typed + constructed) T();
                }
            } catch (...) {
                for (size_t i = 0; i < constructed; ++i) {
                    typed[i].~T();
                }
                throw;
            }
            return std::span<T>(typed, count);
        } else {
            return std::span<T>(static_cast<T*>(ptr), count);
        }
    }

    /// @brief Resets the bump pointer to 0 in O(1).
    void Reset() noexcept;

    [[nodiscard]] size_t UsedBytes() const noexcept { return offset_; }
    [[nodiscard]] size_t CapacityBytes() const noexcept { return capacity_; }
    [[nodiscard]] size_t PeakUsedBytes() const noexcept { return peak_offset_; }
    [[nodiscard]] bool IsValid() const noexcept { return base_ != nullptr; }

private:
    uint8_t* base_{nullptr};
    size_t capacity_{0};
    size_t offset_{0};
    size_t peak_offset_{0};
};

} // namespace bluemeow::Core::Memory
