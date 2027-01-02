#ifndef CRAYON_CONCEPTS_H
#define CRAYON_CONCEPTS_H

#include <concepts>
#include <ranges>
#include <type_traits>

namespace crayon::detail {
    /// Ensures `R` is a range of arguments.
    template <typename R>
    concept ArgRange = std::ranges::random_access_range<R> && std::ranges::sized_range<R>;

    /// Ensures `F` can be called on an element of `R`, assuming `R` is a range.
    template <typename F, typename R>
    concept ElementCallable = std::invocable<F &, std::ranges::range_reference_t<R>>;

    /// Ensures `F` can be called on elements of `R`, and that `R` is a range.
    template <typename F, typename R>
    concept ElementwiseFn = ArgRange<R> && ElementCallable<F, R>;

    /// Gives the return type of `F` over an element of `R`.
    template <typename F, typename R>
    using ElementRetType = std::invoke_result_t<F &, std::ranges::range_reference_t<R>>;

    /// Ensures that `RT` can be stored in buffers.
    template <typename RT>
    concept StorableRetType = (!std::is_void_v<RT>) && std::move_constructible<std::remove_cvref_t<RT>> &&
                              std::constructible_from<std::remove_cvref_t<RT>, RT>;

    /// Ensures `F` is a valid transform function for a range of args `R`.
    template <typename F, typename R>
    concept TransformFn = ElementwiseFn<F, R> && StorableRetType<ElementRetType<F, R>>;
} // namespace crayon::detail

#endif // CRAYON_CONCEPTS_H
