#include "core/memory/FrameAllocGuard.hpp"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace bluemeow::Core::Memory {

namespace {

thread_local uint32_t tls_frame_guard_depth = 0;
thread_local uint32_t tls_exempt_depth = 0;
std::atomic<uint64_t> g_guarded_alloc_count{0};
std::atomic<uint64_t> g_exempt_alloc_count{0};

} // namespace

ScopedFrameAllocGuard::ScopedFrameAllocGuard() noexcept {
    ++tls_frame_guard_depth;
}

ScopedFrameAllocGuard::~ScopedFrameAllocGuard() noexcept {
    if (tls_frame_guard_depth > 0) {
        --tls_frame_guard_depth;
    }
}

ScopedFrameAllocExempt::ScopedFrameAllocExempt() noexcept {
    ++tls_exempt_depth;
}

ScopedFrameAllocExempt::~ScopedFrameAllocExempt() noexcept {
    if (tls_exempt_depth > 0) {
        --tls_exempt_depth;
    }
}

void FrameAllocStats::ResetFrameCounter() noexcept {
    g_guarded_alloc_count.store(0, std::memory_order_relaxed);
    g_exempt_alloc_count.store(0, std::memory_order_relaxed);
}

uint64_t FrameAllocStats::GetGuardedAllocCount() noexcept {
    return g_guarded_alloc_count.load(std::memory_order_relaxed);
}

uint64_t FrameAllocStats::GetExemptAllocCount() noexcept {
    return g_exempt_alloc_count.load(std::memory_order_relaxed);
}

bool FrameAllocStats::IsInFrameGuard() noexcept {
    return tls_frame_guard_depth > 0;
}

bool FrameAllocStats::IsExemptActive() noexcept {
    return tls_exempt_depth > 0;
}

} // namespace bluemeow::Core::Memory

#if BLUEMEOW_FRAME_ALLOC_GUARD_ENABLED

namespace {

void CheckFrameAllocViolation(std::size_t bytes) noexcept {
    if (bluemeow::Core::Memory::FrameAllocStats::IsInFrameGuard()) {
        if (bluemeow::Core::Memory::FrameAllocStats::IsExemptActive()) {
            bluemeow::Core::Memory::g_exempt_alloc_count.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        bluemeow::Core::Memory::g_guarded_alloc_count.fetch_add(1, std::memory_order_relaxed);
        std::fprintf(stderr,
                     "[FATAL][FrameAllocGuard] Heap allocation (%zu bytes) invoked inside Engine::TickFrame()!\n",
                     bytes);
#ifdef NDEBUG
        std::abort();
#else
        assert(false && "Dynamic heap allocation is strictly prohibited inside Engine::TickFrame()");
#endif
    }
}

void* RawAlignedAlloc(std::size_t size, std::size_t align) noexcept {
    if (size == 0) {
        size = 1;
    }
#ifdef _WIN32
    return _aligned_malloc(size, align < sizeof(void*) ? sizeof(void*) : align);
#else
    void* ptr = nullptr;
    const std::size_t eff_align = align < sizeof(void*) ? sizeof(void*) : align;
    if (posix_memalign(&ptr, eff_align, size) != 0) {
        return nullptr;
    }
    return ptr;
#endif
}

void RawAlignedFree(void* ptr) noexcept {
    if (!ptr) {
        return;
    }
#ifdef _WIN32
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

} // namespace

void* operator new(std::size_t size) {
    CheckFrameAllocViolation(size);
    if (void* p = std::malloc(size ? size : 1)) {
        return p;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) {
    return ::operator new(size);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    CheckFrameAllocViolation(size);
    return std::malloc(size ? size : 1);
}

void* operator new[](std::size_t size, const std::nothrow_t& nt) noexcept {
    return ::operator new(size, nt);
}

void* operator new(std::size_t size, std::align_val_t align) {
    CheckFrameAllocViolation(size);
    if (void* p = RawAlignedAlloc(size, static_cast<std::size_t>(align))) {
        return p;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t size, std::align_val_t align) {
    return ::operator new(size, align);
}

void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    CheckFrameAllocViolation(size);
    return RawAlignedAlloc(size, static_cast<std::size_t>(align));
}

void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t& nt) noexcept {
    return ::operator new(size, align, nt);
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t) noexcept {
    RawAlignedFree(ptr);
}

void operator delete[](void* ptr, std::align_val_t) noexcept {
    RawAlignedFree(ptr);
}

void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept {
    RawAlignedFree(ptr);
}

void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept {
    RawAlignedFree(ptr);
}

void operator delete(void* ptr, const std::nothrow_t&) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr, const std::nothrow_t&) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
    RawAlignedFree(ptr);
}

void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
    RawAlignedFree(ptr);
}

#endif // BLUEMEOW_FRAME_ALLOC_GUARD_ENABLED
