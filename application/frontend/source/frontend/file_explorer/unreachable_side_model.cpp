#include <frontend/file_explorer/unreachable_side_model.hpp>
#include <frontend/test_injections.hpp>

void UnreachableSideModel::requestDefaultPlaces(std::function<void(std::vector<PlaceEntry>)> callback)
{
    callback(places_.entries());
}

SideModelSnapshot UnreachableSideModel::snapshot() const
{
    auto snapshot = SideModel::snapshot();
    snapshot.places = places_;
    return snapshot;
}

void UnreachableSideModel::showSnapshot(SideModelSnapshot const& snapshot)
{
    SideModel::showSnapshot(snapshot);
    places_ = snapshot.places.value_or(RemotePlaces{});
    TEST_ONLY(hasListing_ = !snapshot.listedDirectory.empty();)
}
