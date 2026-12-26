#ifndef CRAYON_CONCEPTS_H
#define CRAYON_CONCEPTS_H

#include <concepts>
#include <ranges>

namespace crayon::detail {
    /// Ensures `R` is a range of arguments.
    template <typename R>
    concept ArgRange =
        std::ranges::random_access_range<R> && std::ranges::sized_range<R>;

    /// Ensures `F` can be called on an element of `R`, assuming `R` is a range.
    template <typename F, typename R>
    concept ElementCallable =
        std::invocable<F &, std::ranges::range_reference_t<R>>;

    /// Ensures `F` can be called on elements of `R`, and that `R` is a range.
    template <typename F, typename R>
    concept ElementwiseFn = ArgRange<R> && ElementCallable<F, R>; 
} // namespace crayon::detail

#endif // CRAYON_CONCEPTS_H
