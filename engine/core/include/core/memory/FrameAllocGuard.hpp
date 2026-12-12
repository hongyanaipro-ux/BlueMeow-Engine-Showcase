#pragma once

#include <cstdint>

#if defined(ENABLE_FRAME_ALLOC_GUARD) && (ENABLE_FRAME_ALLOC_GUARD != 0)
#define BLUEMEOW_FRAME_ALLOC_GUARD_ENABLED 1
#else
#define BLUEMEOW_FRAME_ALLOC_GUARD_ENABLED 0
#endif

namespace bluemeow::Core::Memory {

/// @brief RAII guard placed around Engine::TickFrame().
///        When ENABLE_FRAME_ALLOC_GUARD=1, any unexempted global `operator new`
///        inside this scope triggers an immediate assertion failure.
class ScopedFrameAllocGuard {
public:
    ScopedFrameAllocGuard() noexcept;
    ~ScopedFrameAllocGuard() noexcept;

    ScopedFrameAllocGuard(const ScopedFrameAllocGuard&) = delete;
    ScopedFrameAllocGuard& operator=(const ScopedFrameAllocGuard&) = delete;
};

/// @brief RAII exemption scope for external GPU drivers (Vulkan vkQueueSubmit/vkCreate*)
///        and third-party libraries invoked inside TickFrame(), preventing false positives.
class ScopedFrameAllocExempt {
public:
    ScopedFrameAllocExempt() noexcept;
    ~ScopedFrameAllocExempt() noexcept;

    ScopedFrameAllocExempt(const ScopedFrameAllocExempt&) = delete;
    ScopedFrameAllocExempt& operator=(const ScopedFrameAllocExempt&) = delete;
};

/// @brief Diagnostics for verifying zero-allocation frame loops in tests.
struct FrameAllocStats {
    static void ResetFrameCounter() noexcept;
    [[nodiscard]] static uint64_t GetGuardedAllocCount() noexcept;
    [[nodiscard]] static uint64_t GetExemptAllocCount() noexcept;
    [[nodiscard]] static bool IsInFrameGuard() noexcept;
    [[nodiscard]] static bool IsExemptActive() noexcept;
};

} // namespace bluemeow::Core::Memory
