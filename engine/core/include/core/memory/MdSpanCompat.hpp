#pragma once

#include <cstddef>
#include <version>

#if defined(__cpp_lib_mdspan) && (__cpp_lib_mdspan >= 202207L)
#include <mdspan>
namespace bluemeow::Core::Memory {
using std::dextents;
using std::extents;
using std::layout_right;
using std::mdspan;
} // namespace bluemeow::Core::Memory
#else
// Lightweight C++23/Android NDK fallback when <mdspan> is not yet shipped by stdlib
namespace bluemeow::Core::Memory {

template <typename IndexType, size_t... Extents>
struct extents {};

template <typename IndexType, size_t Rank>
struct dextents {
    static_assert(Rank == 2, "Fallback dextents supports Rank == 2");
    size_t e0{0};
    size_t e1{0};
    constexpr dextents() noexcept = default;
    constexpr dextents(size_t d0, size_t d1) noexcept : e0(d0), e1(d1) {}
    [[nodiscard]] constexpr size_t extent(size_t r) const noexcept { return r == 0 ? e0 : e1; }
};

struct layout_right {};

template <typename ElementType, typename Extents, typename LayoutPolicy = layout_right>
class mdspan {
public:
    using element_type = ElementType;
    using extents_type = Extents;

    constexpr mdspan() noexcept = default;
    constexpr mdspan(ElementType* ptr, size_t d0, size_t d1) noexcept
        : ptr_(ptr), extents_(d0, d1) {}

    [[nodiscard]] constexpr ElementType& operator()(size_t i0, size_t i1) const noexcept {
        return ptr_[i0 * extents_.extent(1) + i1];
    }

    [[nodiscard]] constexpr ElementType& operator[](size_t i0, size_t i1) const noexcept {
        return ptr_[i0 * extents_.extent(1) + i1];
    }

    [[nodiscard]] constexpr size_t extent(size_t r) const noexcept { return extents_.extent(r); }
    [[nodiscard]] constexpr size_t size() const noexcept { return extents_.extent(0) * extents_.extent(1); }
    [[nodiscard]] constexpr ElementType* data_handle() const noexcept { return ptr_; }

private:
    ElementType* ptr_{nullptr};
    Extents extents_{};
};

} // namespace bluemeow::Core::Memory
#endif
