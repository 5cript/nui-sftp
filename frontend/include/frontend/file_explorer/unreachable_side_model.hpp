#pragma once

#include <frontend/file_explorer/side_model.hpp>

#include <functional>
#include <vector>

/**
 * @brief The side of a server whose connection is lost. It shows what the RemoteSideModel before it showed and can do
 *        nothing with it.
 */
class UnreachableSideModel
    : public SideModel
    , public NuiFileExplorer::IPlacesProvider
{
  public:
    using SideModel::SideModel;

    SideOrigin origin() const override
    {
        return SideOrigin::Remote;
    }

    NuiFileExplorer::IPlacesProvider* placesProvider() override
    {
        return this;
    }
    void requestDefaultPlaces(std::function<void(std::vector<PlaceEntry>)> callback) override;

    SideModelSnapshot snapshot() const override;
    void showSnapshot(SideModelSnapshot const& snapshot) override;
    void openRestored() override
    {}

    void onActivateItem(NuiFileExplorer::Item const&) override
    {}
    void onNewItem(NuiFileExplorer::Item::Type) override
    {}
    void onDelete(std::vector<NuiFileExplorer::Item> const&) override
    {}
    void onRename(NuiFileExplorer::Item const&) override
    {}
    void onProperties(NuiFileExplorer::Item const&) override
    {}
    void onTransfer(
        NuiFileExplorer::ISideModel&,
        std::vector<NuiFileExplorer::Item> const&,
        std::optional<std::string> const&
    ) override
    {
        showTransferRefused();
    }
    void onDropExternal(
        std::vector<NuiFileExplorer::Item> const&,
        std::optional<std::string> const&,
        NuiFileExplorer::DropAction,
        bool
    ) override
    {
        showTransferRefused();
    }
    void onError(NuiFileExplorer::Error const&) override
    {}
    void generatePathBoxSuggestions(
        std::filesystem::path const&,
        int,
        std::function<void(std::vector<std::filesystem::path> const&)> onResultsAvailable
    ) override
    {
        onResultsAvailable({});
    }
    std::vector<NuiFileExplorer::ContextMenuItem> contextMenuItems(
        std::vector<NuiFileExplorer::Item> const&,
        std::optional<NuiFileExplorer::OtherSide> const&
    ) override
    {
        return {};
    }

  private:
    void listDirectory(std::filesystem::path const&, WhenGone) override
    {}
    std::expected<std::string, Paths::PathError> itemPathText(NuiFileExplorer::Item const& item) const override
    {
        return item.fullPath.generic_string();
    }
    std::optional<std::filesystem::path> parentOf(std::filesystem::path const&) const override
    {
        return std::nullopt;
    }

  private:
    RemotePlaces places_{};
};
