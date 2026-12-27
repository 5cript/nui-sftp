#pragma once

#include <frontend/local_session/session_part.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string_view>

namespace SessionPartTests
{
    using namespace SessionParts;

    struct SavedPart
    {
        struct Snapshot
        {};
    };
    struct OtherSavedPart
    {
        struct Snapshot
        {};
    };
    struct DroppedPart
    {
        static constexpr std::string_view droppedBecause{"it has no state"};
    };
    struct UndecidedPart
    {};
    struct ContradictingPart
    {
        struct Snapshot
        {};
        static constexpr std::string_view droppedBecause{"it has no state"};
    };

    static_assert(Decided<SavedPart>);
    static_assert(Decided<DroppedPart>);
    static_assert(!Decided<UndecidedPart>);
    static_assert(!Decided<ContradictingPart>);
    static_assert(Decided<UnwrappedType<std::unique_ptr<SavedPart>&>>);

    TEST(SessionPartTests, ASnapshotCarriesEachSavedPartOnce)
    {
        EXPECT_TRUE(everyPartDecides(List<SavedPart, DroppedPart>{}, List<SavedPart::Snapshot>{}));
        EXPECT_TRUE(everyPartDecides(
            List<SavedPart, OtherSavedPart>{}, List<OtherSavedPart::Snapshot, SavedPart::Snapshot>{}
        ));
    }

    TEST(SessionPartTests, ASavedPartWithoutAFieldIsFound)
    {
        EXPECT_FALSE(everyPartDecides(List<SavedPart, DroppedPart>{}, List<>{}));
        EXPECT_FALSE(everyPartDecides(List<SavedPart, OtherSavedPart>{}, List<SavedPart::Snapshot>{}));
        EXPECT_FALSE(everyPartDecides(
            List<SavedPart, OtherSavedPart>{}, List<SavedPart::Snapshot, SavedPart::Snapshot>{}
        ));
    }

    TEST(SessionPartTests, AFieldOfNoPartIsFound)
    {
        EXPECT_FALSE(everyPartDecides(List<SavedPart>{}, List<SavedPart::Snapshot, int>{}));
    }
}
