#include "core/memory/FrameLinearAllocator.hpp"

#include <algorithm>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace bluemeow::Core::Memory {

namespace {

[[nodiscard]] size_t AlignUp(size_t value, size_t alignment) noexcept {
    return (value + alignment - 1) & ~(alignment - 1);
}

[[nodiscard]] size_t GetOsPageSize() noexcept {
#ifdef _WIN32
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    return si.dwPageSize > 0 ? static_cast<size_t>(si.dwPageSize) : 4096u;
#else
    const long ps = sysconf(_SC_PAGESIZE);
    return ps > 0 ? static_cast<size_t>(ps) : 4096u;
#endif
}

[[nodiscard]] uint8_t* AllocVirtualPages(size_t bytes) noexcept {
    if (bytes == 0) {
        return nullptr;
    }
#ifdef _WIN32
    void* mem = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    return static_cast<uint8_t*>(mem);
#else
    void* mem = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        return nullptr;
    }
    return static_cast<uint8_t*>(mem);
#endif
}

void FreeVirtualPages(uint8_t* ptr, size_t bytes) noexcept {
    if (!ptr) {
        return;
    }
#ifdef _WIN32
    (void)bytes;
    VirtualFree(ptr, 0, MEM_RELEASE);
#else
    munmap(ptr, bytes);
#endif
}

} // namespace

FrameLinearAllocator::FrameLinearAllocator(size_t capacity_bytes) {
    const size_t page_size = GetOsPageSize();
    const size_t aligned_cap = AlignUp(std::max<size_t>(capacity_bytes, kCacheLineAlignment), page_size);
    base_ = AllocVirtualPages(aligned_cap);
    if (base_) {
        capacity_ = aligned_cap;
    }
}

FrameLinearAllocator::~FrameLinearAllocator() {
    FreeVirtualPages(base_, capacity_);
    base_ = nullptr;
    capacity_ = 0;
    offset_ = 0;
    peak_offset_ = 0;
}

FrameLinearAllocator::FrameLinearAllocator(FrameLinearAllocator&& other) noexcept
    : base_(other.base_),
      capacity_(other.capacity_),
      offset_(other.offset_),
      peak_offset_(other.peak_offset_) {
    other.base_ = nullptr;
    other.capacity_ = 0;
    other.offset_ = 0;
    other.peak_offset_ = 0;
}

FrameLinearAllocator& FrameLinearAllocator::operator=(FrameLinearAllocator&& other) noexcept {
    if (this != &other) {
        FreeVirtualPages(base_, capacity_);
        base_ = other.base_;
        capacity_ = other.capacity_;
        offset_ = other.offset_;
        peak_offset_ = other.peak_offset_;
        other.base_ = nullptr;
        other.capacity_ = 0;
        other.offset_ = 0;
        other.peak_offset_ = 0;
    }
    return *this;
}

void* FrameLinearAllocator::Allocate(size_t bytes, size_t alignment) noexcept {
    if (!base_ || bytes == 0) {
        return nullptr;
    }
    const size_t eff_align = std::max(alignment, kCacheLineAlignment);
    const uintptr_t current_addr = reinterpret_cast<uintptr_t>(base_) + offset_;
    const uintptr_t aligned_addr = (current_addr + eff_align - 1) & ~(eff_align - 1);
    const size_t aligned_offset = static_cast<size_t>(aligned_addr - reinterpret_cast<uintptr_t>(base_));
    if (aligned_offset > capacity_ || bytes > capacity_ - aligned_offset) {
        return nullptr;
    }
    const size_t new_offset = aligned_offset + bytes;
    offset_ = new_offset;
    if (offset_ > peak_offset_) {
        peak_offset_ = offset_;
    }
    return reinterpret_cast<void*>(aligned_addr);
}

void FrameLinearAllocator::Reset() noexcept {
#ifndef NDEBUG
    if (base_ && offset_ > 0) {
        std::memset(base_, 0xCD, offset_);
    }
#endif
    offset_ = 0;
}

} // namespace bluemeow::Core::Memory
