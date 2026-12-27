#pragma once

#include <concepts>
#include <cstddef>
#include <memory>
#include <string_view>
#include <type_traits>

/**
 * @brief A session is replaced by another one when its connection is lost or comes back. Each member of
 *        LocalSession::Implementation::Parts decides what becomes of its state then: it names a Snapshot, which
 *        SessionSnapshot has to carry, or it says why the state goes with droppedBecause. A part without a decision does
 *        not compile, see everyPartDecides(). New state within a part that has a Snapshot is not noticed.
 */
namespace SessionParts
{
    template <typename T>
    struct Unwrapped
    {
        using Type = T;
    };

    template <typename T>
    struct Unwrapped<std::unique_ptr<T>>
    {
        using Type = T;
    };

    template <typename T>
    using UnwrappedType = typename Unwrapped<std::remove_cvref_t<T>>::Type;

    template <typename PartT>
    concept Saved = requires { typename PartT::Snapshot; };

    template <typename PartT>
    concept Dropped = requires {
        { PartT::droppedBecause } -> std::convertible_to<std::string_view>;
    };

    template <typename PartT>
    concept Decided = Saved<PartT> != Dropped<PartT>;

    template <typename... T>
    struct List
    {};

    /**
     * @brief How often @p FieldTs holds the snapshot of @p PartT, 0 for a part that is dropped.
     */
    template <typename PartT, typename... FieldTs>
    consteval std::size_t timesCarried()
    {
        if constexpr (Saved<PartT>)
            return (std::size_t{0} + ... + (std::same_as<typename PartT::Snapshot, FieldTs> ? 1u : 0u));
        else
            return 0u;
    }

    /**
     * @brief Whether each part decides, and the snapshot has one field for each part that is saved and no other.
     */
    template <typename... PartTs, typename... FieldTs>
    consteval bool everyPartDecides(List<PartTs...>, List<FieldTs...>)
    {
        static_assert((Decided<PartTs> && ...), "A part of the session needs a Snapshot or droppedBecause.");
        constexpr auto savedParts = (std::size_t{0} + ... + (Saved<PartTs> ? 1u : 0u));
        return savedParts == sizeof...(FieldTs) &&
            ((!Saved<PartTs> || timesCarried<PartTs, FieldTs...>() == 1u) && ...);
    }
}
