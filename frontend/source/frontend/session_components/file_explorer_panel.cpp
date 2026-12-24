#include <frontend/session_components/file_explorer_panel.hpp>
#include <frontend/test_injections.hpp>

#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/dialog/file_property_dialog.hpp>
#include <frontend/dialog/archive_transfer_dialog.hpp>
#include <frontend/events/frontend_events.hpp>
#include <frontend/file_explorer/file_explorer_texts.hpp>
#include <frontend/file_explorer/local_side_model.hpp>
#include <frontend/file_explorer/remote_side_model.hpp>
#include <persistence/state_holder.hpp>
#include <log/log.hpp>
#include <utility/language.hpp>

#include <nui-file-explorer/file_grid.hpp>

#include <ui5-sap-icons/icons/it-host.hpp>
#include <ui5-sap-icons/icons/laptop.hpp>

#include <fmt/format.h>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/listen.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/rpc_client.hpp>

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

using namespace Nui;
using namespace Nui::Elements;
using namespace Nui::Attributes;

namespace
{
    /**
     * @brief The file grids of the open sessions that have two sides. They all show the sides in the same columns.
     */
    std::vector<NuiFileExplorer::FileGrid*> gridsWithTwoSides{};

    /**
     * @brief Keeps a file grid with two sides in gridsWithTwoSides for as long as the registration lives.
     */
    class TwoSidedGridRegistration
    {
      public:
        explicit TwoSidedGridRegistration(NuiFileExplorer::FileGrid& grid)
            : grid_{grid.rightSide() ? &grid : nullptr}
        {
            if (grid_)
                gridsWithTwoSides.push_back(grid_);
        }
        ~TwoSidedGridRegistration()
        {
            if (grid_)
                std::erase(gridsWithTwoSides, grid_);
        }
        TwoSidedGridRegistration(TwoSidedGridRegistration const&) = delete;
        TwoSidedGridRegistration(TwoSidedGridRegistration&&) = delete;
        TwoSidedGridRegistration& operator=(TwoSidedGridRegistration const&) = delete;
        TwoSidedGridRegistration& operator=(TwoSidedGridRegistration&&) = delete;

      private:
        NuiFileExplorer::FileGrid* grid_;
    };

    std::string stringProperty(Nui::val const& response, char const* name)
    {
        if (!response.hasOwnProperty(name))
            return {};
        return response[name].as<std::string>();
    }

    /**
     * @brief Names the user and hostname of this machine as the origin of the local side.
     *
     * @param side The local side.
     * @param alive Expires with the panel, so late replies are dropped.
     */
    void requestLocalOrigin(NuiFileExplorer::Side* side, std::weak_ptr<bool> alive)
    {
        Nui::RpcClient::callWithBackChannel(
            "RpcSystem::getUsername",
            [side, alive](Nui::val usernameResponse)
            {
                Nui::RpcClient::callWithBackChannel(
                    "RpcSystem::getHostname",
                    [side, alive, username = stringProperty(usernameResponse, "username")](Nui::val hostnameResponse)
                    {
                        if (alive.expired())
                            return;
                        const auto hostname = stringProperty(hostnameResponse, "hostname");
                        side->originHost(username.empty() ? hostname : fmt::format("{}@{}", username, hostname));
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    }
                );
            }
        );
    }

    /**
     * @brief The remote favorites of a remote session, nothing for a local one.
     */
    std::vector<std::string> const* remoteFavoritesOf(Persistence::SessionOptions const& options)
    {
        if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
            return &ssh->remoteFavorites;
        if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
            return &ftp->remoteFavorites;
        return nullptr;
    }

    /**
     * @brief Shares a tile size the user picked on one side with every file grid and saves it.
     */
    std::function<void(NuiFileExplorer::TileSize)>
    tileSizeSaver(FrontendEvents* events, Persistence::StateHolder* stateHolder)
    {
        return [events, stateHolder](NuiFileExplorer::TileSize size)
        {
            events->fileGridTileSize = size;
            stateHolder->loadModifySave(
                [size](Persistence::State& state)
                {
                    state.uiOptions.fileGridTileSize = size;
                },
                [](std::optional<std::string> const& error)
                {
                    if (error)
                        Log::error("Saving the tile size failed: {}", *error);
                }
            );
        };
    }

    /**
     * @brief The two sides of the file grid, whose view modes are kept apart.
     */
    enum class GridSide
    {
        Left,
        Right
    };

    /**
     * @brief The view mode of @p side, shared by every file grid.
     */
    Nui::Observed<SharedData::FileGridViewMode>& globalViewMode(FrontendEvents& events, GridSide side)
    {
        if (side == GridSide::Left)
            return events.fileGridLeftSideViewMode;
        return events.fileGridRightSideViewMode;
    }

    /**
     * @brief The saved view mode of @p side.
     */
    std::optional<SharedData::FileGridViewMode>& savedViewMode(Persistence::UiOptions& options, GridSide side)
    {
        if (side == GridSide::Left)
            return options.fileGridLeftSideViewMode;
        return options.fileGridRightSideViewMode;
    }

    /**
     * @brief The view modes the sides start with and where the user's picks in the View menu go.
     */
    struct SideViewModes
    {
        NuiFileExplorer::Flavor left;
        NuiFileExplorer::Flavor right;
        std::function<void(NuiFileExplorer::Flavor)> onLeftChanged;
        std::function<void(NuiFileExplorer::Flavor)> onRightChanged;
    };

    NuiFileExplorer::OriginSettings originSettingsOf(SideOrigin origin)
    {
        const auto isLocal = origin == SideOrigin::Local;
        return {
            .label = sideOriginLabel(origin),
            .icon = isLocal ? Ui5Icons::laptop : Ui5Icons::it_host,
            .menuPosition = isLocal ? 0 : 1,
        };
    }

    NuiFileExplorer::FileGrid buildFileGrid(
        FileExplorerPanel::Params& params,
        Persistence::SessionOptions const& engineOptions,
        SideViewModes const& viewModes
    )
    {
        auto* filePropertyDialog = params.filePropertyDialog;
        auto* confirmDialog = params.confirmDialog;
        auto* inputDialog = params.inputDialog;
        auto* archiveTransferDialog = params.archiveTransferDialog;
        auto const& uiOptions = params.uiOptions;
        auto* stateHolder = params.stateHolder;
        const auto tileSize = params.events->fileGridTileSize.value();

        if (auto const* remoteFavorites = remoteFavoritesOf(engineOptions))
        {
            return {
                {
                    .pathBarOnTop = uiOptions.fileGridPathBarOnTop,
                    .showHiddenFiles = uiOptions.showHiddenFilesLocally,
                    .onShowHiddenFilesChanged =
                        [stateHolder](bool value)
                    {
                        stateHolder->loadModifySave(
                            [value](Persistence::State& state)
                            {
                                state.uiOptions.showHiddenFilesLocally = value;
                            }
                        );
                    },
                    .flavor = viewModes.left,
                    .onFlavorChanged = viewModes.onLeftChanged,
                    .tileSize = tileSize,
                    .onTileSizeChanged = tileSizeSaver(params.events, stateHolder),
                    .pageSize = uiOptions.fileGridPageSize,
                    .texts = fileExplorerTexts(),
                    .origin = originSettingsOf(SideOrigin::Local),
                },
                {
                    .pathBarOnTop = uiOptions.fileGridPathBarOnTop,
                    .showHiddenFiles = uiOptions.showHiddenFilesRemotely,
                    .onShowHiddenFilesChanged =
                        [stateHolder](bool value)
                    {
                        stateHolder->loadModifySave(
                            [value](Persistence::State& state)
                            {
                                state.uiOptions.showHiddenFilesRemotely = value;
                            }
                        );
                    },
                    .flavor = viewModes.right,
                    .onFlavorChanged = viewModes.onRightChanged,
                    .tileSize = tileSize,
                    .onTileSizeChanged = tileSizeSaver(params.events, stateHolder),
                    .pageSize = uiOptions.fileGridPageSize,
                    .texts = fileExplorerTexts(),
                    .origin = originSettingsOf(SideOrigin::Remote),
                },
                std::make_unique<LocalSideModel>(
                    uiOptions, confirmDialog, inputDialog, filePropertyDialog, archiveTransferDialog
                ),
                std::make_unique<RemoteSideModel>(
                    uiOptions,
                    *remoteFavorites,
                    confirmDialog,
                    inputDialog,
                    filePropertyDialog,
                    archiveTransferDialog
                ),
            };
        }

        // Local-only (executing-engine) sessions: left side only, no remote.
        return {
            {
                .pathBarOnTop = uiOptions.fileGridPathBarOnTop,
                .showHiddenFiles = uiOptions.showHiddenFilesLocally,
                .onShowHiddenFilesChanged =
                    [stateHolder](bool value)
                {
                    stateHolder->loadModifySave(
                        [value](Persistence::State& state)
                        {
                            state.uiOptions.showHiddenFilesLocally = value;
                        }
                    );
                },
                .flavor = viewModes.left,
                .onFlavorChanged = viewModes.onLeftChanged,
                .tileSize = tileSize,
                .onTileSizeChanged = tileSizeSaver(params.events, stateHolder),
                .pageSize = uiOptions.fileGridPageSize,
                .texts = fileExplorerTexts(),
                .origin = originSettingsOf(SideOrigin::Local),
            },
            std::make_unique<LocalSideModel>(
                uiOptions, confirmDialog, inputDialog, filePropertyDialog, archiveTransferDialog
            ),
        };
    }
}

struct FileExplorerPanel::Implementation
{
    Persistence::StateHolder* stateHolder;
    FrontendEvents* events;
    ConfirmDialog* confirmDialog;
    InputDialog* inputDialog;
    FilePropertyDialog* filePropertyDialog;
    ArchiveTransferDialog* archiveTransferDialog;
    std::optional<std::string> persistenceSessionName;
    Persistence::UiOptions uiOptions;
    Persistence::SessionOptions engineOptions;
    Nui::Observed<bool>* isInLostConnectionState;

    NuiFileExplorer::FileGrid fileGrid;
    Nui::ListenRemover<Nui::Observed<SharedData::FileGridTileSize>> tileSizeListener;
    Nui::ListenRemover<Nui::Observed<SharedData::FileGridViewMode>> leftViewModeListener;
    Nui::ListenRemover<Nui::Observed<SharedData::FileGridViewMode>> rightViewModeListener;
    TwoSidedGridRegistration gridRegistration{fileGrid};
    Nui::Observed<std::shared_ptr<Nui::Dom::Element>> fileExplorerElement{};
    LanguageChangeListener languageListener{};
    Nui::ListenRemover<decltype(FrontendEvents::onSettingsChanged)> settingsListener{};
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    bool uploadsNeedUnsafeFastMode{false};
    TEST_ONLY(Nui::Observed<bool> noRemoteListing{false};)

    explicit Implementation(Params&& params)
        : stateHolder{params.stateHolder}
        , events{params.events}
        , confirmDialog{params.confirmDialog}
        , inputDialog{params.inputDialog}
        , filePropertyDialog{params.filePropertyDialog}
        , archiveTransferDialog{params.archiveTransferDialog}
        , persistenceSessionName{std::move(params.persistenceSessionName)}
        , uiOptions{params.uiOptions}
        , engineOptions{std::move(params.engineOptions)}
        , isInLostConnectionState{params.isInLostConnectionState}
        , fileGrid{buildFileGrid(params, engineOptions, sideViewModes())}
        , tileSizeListener{Nui::smartListen(
              events->fileGridTileSize,
              [this](SharedData::FileGridTileSize size)
              {
                  fileGrid.leftSide().tileSize(size);
                  if (auto* remote = fileGrid.rightSide())
                      remote->tileSize(size);
                  Nui::globalEventContext.executeActiveEventsImmediately();
              }
          )}
        , leftViewModeListener{Nui::smartListen(
              events->fileGridLeftSideViewMode,
              [this](SharedData::FileGridViewMode)
              {
                  showViewMode(GridSide::Left);
              }
          )}
        , rightViewModeListener{Nui::smartListen(
              events->fileGridRightSideViewMode,
              [this](SharedData::FileGridViewMode)
              {
                  showViewMode(GridSide::Right);
              }
          )}
    {}

    SideViewModes sideViewModes()
    {
        return {
            .left = globalViewMode(*events, GridSide::Left).value(),
            .right = globalViewMode(*events, GridSide::Right).value(),
            .onLeftChanged =
                [this](NuiFileExplorer::Flavor mode)
            {
                saveViewMode(GridSide::Left, mode);
            },
            .onRightChanged =
                [this](NuiFileExplorer::Flavor mode)
            {
                saveViewMode(GridSide::Right, mode);
            },
        };
    }

    NuiFileExplorer::Side* fileGridSide(GridSide side)
    {
        if (side == GridSide::Left)
            return &fileGrid.leftSide();
        return fileGrid.rightSide();
    }

    /**
     * @brief Shows @p side in its view mode, unless it already is.
     */
    void showViewMode(GridSide side)
    {
        auto* const gridSide = fileGridSide(side);
        if (!gridSide)
            return;
        const auto mode = globalViewMode(*events, side).value();
        if (gridSide->flavor() != mode)
            gridSide->flavor(mode);
    }

    /**
     * @brief Shares the view mode the user picked on @p side with every file grid and saves it.
     */
    void saveViewMode(GridSide side, SharedData::FileGridViewMode mode)
    {
        globalViewMode(*events, side) = mode;
        stateHolder->loadModifySave(
            [side, mode](Persistence::State& state)
            {
                savedViewMode(state.uiOptions, side) = mode;
            },
            [](std::optional<std::string> const& error)
            {
                if (error)
                    Log::error("Saving the view mode failed: {}", *error);
            }
        );
    }

#ifdef NUI_SFTP_TEST_INJECTIONS
    /**
     * @brief Whether the remote side shows a listing, never true without a remote side.
     */
    Nui::Observed<bool>& remoteHasListing()
    {
        auto* const remote = static_cast<RemoteSideModel*>(fileGrid.rightModel());
        return remote ? remote->hasListing() : noRemoteListing;
    }
#endif

    /**
     * @brief Shows on the remote side whether its uploads need the unsafe fast mode, in the current language.
     */
    void applyRemoteOriginWarning()
    {
        auto* const remote = fileGrid.rightSide();
        if (!remote)
            return;
        if (!uploadsNeedUnsafeFastMode)
            return remote->originWarning(std::nullopt);
        remote->originWarning(
            NuiFileExplorer::OriginWarning{
                .label = language->get("uploadDestinationCheck", "indicatorLabel"),
                .description = language->get("uploadDestinationCheck", "indicatorDescription"),
            }
        );
    }
};

FileExplorerPanel::FileExplorerPanel(Params params)
    : impl_{std::make_unique<Implementation>(std::move(params))}
{}
FileExplorerPanel::~FileExplorerPanel() = default;
FileExplorerPanel::FileExplorerPanel(FileExplorerPanel&&) = default;
FileExplorerPanel& FileExplorerPanel::operator=(FileExplorerPanel&&) = default;

void FileExplorerPanel::setup()
{
    if (impl_->fileGrid.rightSide())
    {
        impl_->fileGrid.swapSides(impl_->uiOptions.fileGridRemoteOnLeft);
        impl_->fileGrid.onSidesSwapped(
            [stateHolder = impl_->stateHolder, swappedGrid = &impl_->fileGrid](bool swapped)
            {
                for (auto* grid : gridsWithTwoSides)
                {
                    if (grid != swappedGrid)
                        grid->swapSides(swapped);
                }
                stateHolder->loadModifySave(
                    [swapped](Persistence::State& state)
                    {
                        state.uiOptions.fileGridRemoteOnLeft = swapped;
                    }
                );
            }
        );
        // The settings page changes the column order too.
        impl_->settingsListener = Nui::smartListen(
            impl_->events->onSettingsChanged,
            [impl = impl_.get(), aliveWeak = std::weak_ptr<bool>{impl_->alive}](auto const&)
            {
                Nui::globalEventContext.delayToAfterProcessing(
                    [impl, aliveWeak]()
                    {
                        if (!aliveWeak.lock())
                            return;
                        const bool remoteOnLeft = impl->stateHolder->stateCache().uiOptions.fileGridRemoteOnLeft;
                        if (remoteOnLeft != impl->fileGrid.sidesSwapped())
                            impl->fileGrid.swapSides(remoteOnLeft);
                    }
                );
            }
        );
    }

    // Persist favorites changes through StateHolder.  Local-side favorites
    // live in uiOptions; remote-side favorites live inside the remote session's
    // engine config, so the remote callback has to look up the session by
    // name at persist time.
    static_cast<LocalSideModel*>(&impl_->fileGrid.leftModel())
        ->setOnFavoritesChanged(
            [stateHolder = impl_->stateHolder](std::vector<std::string> favs)
            {
                stateHolder->loadModifySave(
                    [favs = std::move(favs)](Persistence::State& state)
                    {
                        state.uiOptions.localFavorites = favs;
                    }
                );
            }
        );
    if (auto* remote = static_cast<RemoteSideModel*>(impl_->fileGrid.rightModel());
        remote && impl_->persistenceSessionName)
    {
        remote->setOnFavoritesChanged(
            [stateHolder = impl_->stateHolder,
                sessionName = *impl_->persistenceSessionName](std::vector<std::string> favs)
            {
                stateHolder->loadModifySave(
                    [favs = std::move(favs), sessionName](Persistence::State& state)
                    {
                        const auto iter = state.sessions.find(sessionName);
                        if (iter == state.sessions.end())
                            return;
                        if (auto* ssh = std::get_if<Persistence::SshSessionOptions>(&iter->second.engine))
                            ssh->remoteFavorites = favs;
                        else if (auto* ftp = std::get_if<Persistence::FtpSessionOptions>(&iter->second.engine))
                            ftp->remoteFavorites = favs;
                    }
                );
            }
        );
    }

    impl_->languageListener = language->listenToLanguageChange(
        [this](std::string const&)
        {
            impl_->fileGrid.texts(fileExplorerTexts());
            localFileGridSide().originLabel(sideOriginLabel(SideOrigin::Local));
            if (auto* remote = remoteFileGridSide(); remote)
                remote->originLabel(sideOriginLabel(SideOrigin::Remote));
            // The default place names come from the side models, which translate them when they are requested.
            for (auto* side : {&impl_->fileGrid.leftSide(), impl_->fileGrid.rightSide()})
            {
                if (side && side->places())
                    side->places()->reloadDefaultPlaces();
            }
            impl_->applyRemoteOriginWarning();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );

    if (auto* remote = remoteSideModel(); remote)
    {
        remote->setItemUpdateFunction(
            [this](bool sorted, bool reapplySelection)
            {
                if (auto* side = remoteFileGridSide(); side)
                    side->updateItems(sorted, reapplySelection);
            }
        );
    }
    localSideModel().setItemUpdateFunction(
        [this](bool sorted, bool reapplySelection)
        {
            localFileGridSide().updateItems(sorted, reapplySelection);
        }
    );
    if (auto* remote = remoteSideModel(); remote)
    {
        remote->setPendingDeleteFunction(
            [this](std::vector<std::filesystem::path> const& fullPaths)
            {
                if (auto* side = remoteFileGridSide(); side)
                    side->markPendingDelete(fullPaths);
            }
        );
    }
    localSideModel().setPendingDeleteFunction(
        [this](std::vector<std::filesystem::path> const& fullPaths)
        {
            localFileGridSide().markPendingDelete(fullPaths);
        }
    );
    if (auto* remote = remoteSideModel(); remote)
    {
        remote->setLocalModel(&localSideModel());
        localSideModel().setRemoteModel(remote);
    }
    else
    {
        localSideModel().setRemoteModel(nullptr);
    }

    requestLocalOrigin(&localFileGridSide(), impl_->alive);
}

void FileExplorerPanel::setRemoteOrigin(std::string userAndHost)
{
    if (auto* remote = remoteFileGridSide(); remote)
        remote->originHost(std::move(userAndHost));
}

void FileExplorerPanel::setUploadsNeedUnsafeFastMode(bool value)
{
    impl_->uploadsNeedUnsafeFastMode = value;
    impl_->applyRemoteOriginWarning();
}

void FileExplorerPanel::setOnSynchronize(std::function<void(std::filesystem::path, std::filesystem::path)> onSync)
{
    auto* const remote = remoteSideModel();
    if (!remote)
        return;
    localSideModel().setOnSynchronize(onSync);
    remote->setOnSynchronize(std::move(onSync));
}

Nui::ElementRenderer FileExplorerPanel::makeFileExplorerElement()
{
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    // clang-format off
    // Per-panel view blocker SFTP-bound widgets dim themselves during a
    // reconnect cycle so the user can't act on stale remote state.
    // Terminal panels are deliberately not blocked (local shells keep
    // working; primary SSH terminals are locked at the engine level).
    return div{
        TEST_ID("file-explorer")
        TEST_ATTRIBUTE("remote-listed", impl_->remoteHasListing())
        style = "width: 100%; height: 100%; position: relative; display: block",
    }(
        impl_->fileGrid(),
        div{
            style = observe(*impl_->isInLostConnectionState).generate([this](){
                return fmt::format("display: {};", impl_->isInLostConnectionState->value() ? "block" : "none");
            }),
            class_ = "session-panel-blocker",
        }()
    );
    // clang-format on
}

void FileExplorerPanel::onDrop(
    NuiFileExplorer::SideId const& targetSide,
    std::vector<SharedData::DroppedItem> entries,
    std::optional<std::string> const& subdir,
    NuiFileExplorer::DropAction suggested
)
{
    auto* const side = impl_->fileGrid.findSide(targetSide);
    if (!side)
        return Log::error("Files were dropped on an unknown side '{}'.", targetSide.value());

    std::vector<NuiFileExplorer::Item> items;
    items.reserve(entries.size());
    std::transform(
        std::make_move_iterator(begin(entries)),
        std::make_move_iterator(end(entries)),
        std::back_inserter(items),
        [](SharedData::DroppedItem const& dropped)
        {
            return NuiFileExplorer::Item::dropped(dropped.entry, dropped.path.toUtf8());
        }
    );

    side->model().onDropExternal(items, subdir, suggested, false);
}

NuiFileExplorer::FileGrid& FileExplorerPanel::fileGrid()
{
    return impl_->fileGrid;
}

NuiFileExplorer::Side& FileExplorerPanel::localFileGridSide()
{
    return impl_->fileGrid.leftSide();
}

NuiFileExplorer::Side* FileExplorerPanel::remoteFileGridSide()
{
    return impl_->fileGrid.rightSide();
}

LocalSideModel& FileExplorerPanel::localSideModel()
{
    return static_cast<LocalSideModel&>(localFileGridSide().model());
}

RemoteSideModel* FileExplorerPanel::remoteSideModel()
{
    if (!remoteFileGridSide())
        return nullptr;
    return static_cast<RemoteSideModel*>(&remoteFileGridSide()->model());
}

Nui::Observed<std::shared_ptr<Nui::Dom::Element>>& FileExplorerPanel::elementObservable()
{
    return impl_->fileExplorerElement;
}
