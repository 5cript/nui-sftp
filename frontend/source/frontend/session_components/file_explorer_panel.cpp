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
#include <frontend/file_explorer/unreachable_side_model.hpp>
#include <frontend/session_snapshot.hpp>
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
#include <type_traits>
#include <utility>
#include <vector>

using namespace Nui;
using namespace Nui::Elements;
using namespace Nui::Attributes;

namespace
{
    /**
     * @brief The order of the Local and the Remote side, which all file grids with both share.
     */
    struct ColumnOrder
    {
        std::vector<NuiFileExplorer::FileGrid*> grids{};
        bool remoteOnLeft{false};

        void apply(bool value)
        {
            remoteOnLeft = value;
            for (auto* const grid : grids)
                grid->swapSides(value);
        }
    };
    ColumnOrder columnOrder{};

    /**
     * @brief Lets a file grid with two sides follow the column order for as long as the registration lives.
     */
    class TwoSidedGridRegistration
    {
      public:
        explicit TwoSidedGridRegistration(NuiFileExplorer::FileGrid& grid)
            : grid_{grid.sides().size() > 1 ? &grid : nullptr}
        {
            if (grid_)
                columnOrder.grids.push_back(grid_);
        }
        ~TwoSidedGridRegistration()
        {
            if (grid_)
                std::erase(columnOrder.grids, grid_);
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
     * @brief Hands the user and hostname of this machine to @p onReply, as "user@host".
     */
    void requestLocalOrigin(std::function<void(std::string)> onReply)
    {
        Nui::RpcClient::callWithBackChannel(
            "RpcSystem::getUsername",
            [onReply = std::move(onReply)](Nui::val usernameResponse)
            {
                Nui::RpcClient::callWithBackChannel(
                    "RpcSystem::getHostname",
                    [onReply, username = stringProperty(usernameResponse, "username")](Nui::val hostnameResponse)
                    {
                        const auto hostname = stringProperty(hostnameResponse, "hostname");
                        onReply(username.empty() ? hostname : fmt::format("{}@{}", username, hostname));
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
     * @brief The sides whose view mode and hidden files are remembered apart from each other.
     */
    enum class SideSlot
    {
        FirstLocal,
        SecondLocal,
        Remote
    };

    SideOrigin originOf(SideSlot slot)
    {
        return slot == SideSlot::Remote ? SideOrigin::Remote : SideOrigin::Local;
    }

    /**
     * @brief The view mode every file grid shows @p slot in. Nothing for a second local side the user picked none for
     *        since the start.
     */
    std::optional<SharedData::FileGridViewMode> globalViewMode(FrontendEvents const& events, SideSlot slot)
    {
        if (slot == SideSlot::SecondLocal)
            return events.fileGridSecondLocalSideViewMode.value();
        if (slot == SideSlot::FirstLocal)
            return events.fileGridLeftSideViewMode.value();
        return events.fileGridRightSideViewMode.value();
    }

    void setGlobalViewMode(FrontendEvents& events, SideSlot slot, SharedData::FileGridViewMode mode)
    {
        if (slot == SideSlot::SecondLocal)
            events.fileGridSecondLocalSideViewMode = mode;
        else if (slot == SideSlot::FirstLocal)
            events.fileGridLeftSideViewMode = mode;
        else
            events.fileGridRightSideViewMode = mode;
    }

    /**
     * @brief The saved view mode of @p slot.
     */
    std::optional<SharedData::FileGridViewMode>& savedViewMode(Persistence::UiOptions& options, SideSlot slot)
    {
        if (slot == SideSlot::SecondLocal)
            return options.fileGridSecondLocalSideViewMode;
        if (slot == SideSlot::FirstLocal)
            return options.fileGridLeftSideViewMode;
        return options.fileGridRightSideViewMode;
    }

    void setShowsHiddenFiles(Persistence::UiOptions& options, SideSlot slot, bool value)
    {
        if (slot == SideSlot::SecondLocal)
            options.showHiddenFilesOnSecondLocalSide = value;
        else if (slot == SideSlot::FirstLocal)
            options.showHiddenFilesLocally = value;
        else
            options.showHiddenFilesRemotely = value;
    }

    /**
     * @brief What a column can show, in the order of the origin menu.
     *
     * @param isConnectionLost No column can start to show the server then, the user could do nothing there and not go
     *        back either.
     */
    std::vector<NuiFileExplorer::SideKindSettings> sideKinds(bool hasRemote, bool isConnectionLost)
    {
        std::vector<NuiFileExplorer::SideKindSettings> kinds{
            {
                .kind = sideKindOf(SideOrigin::Local),
                .label = sideOriginLabel(SideOrigin::Local),
                .icon = Ui5Icons::laptop,
            },
        };
        if (hasRemote)
        {
            kinds.push_back({
                .kind = sideKindOf(SideOrigin::Remote),
                .label = sideOriginLabel(SideOrigin::Remote),
                .icon = Ui5Icons::it_host,
                .onlyOnceReason = language->get("fileExplorer", "origin", "remoteOnlyOnce"),
                .unavailableReason = isConnectionLost
                    ? language->get("fileExplorer", "origin", "notWhileConnectionLost")
                    : std::string{},
            });
        }
        return kinds;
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
    bool isDisconnected;

    /**
     * @brief The user and host of this machine, empty until the backend told them.
     */
    std::string localOrigin{};
    /**
     * @brief Run for each side of the file grid, also when one is made later.
     */
    std::vector<std::function<void(NuiFileExplorer::Side&)>> sideConfigurations{};
    FileExplorerPanel::Server server{};
    std::function<void(std::filesystem::path, std::filesystem::path)> onSynchronize{};

    NuiFileExplorer::FileGrid fileGrid;
    Nui::ListenRemover<Nui::Observed<SharedData::FileGridTileSize>> tileSizeListener;
    Nui::ListenRemover<Nui::Observed<SharedData::FileGridViewMode>> leftViewModeListener;
    Nui::ListenRemover<Nui::Observed<SharedData::FileGridViewMode>> rightViewModeListener;
    Nui::ListenRemover<decltype(FrontendEvents::fileGridSecondLocalSideViewMode)> secondLocalViewModeListener;
    TwoSidedGridRegistration gridRegistration{fileGrid};
    Nui::Observed<std::shared_ptr<Nui::Dom::Element>> fileExplorerElement{};
    LanguageChangeListener languageListener{};
    Nui::ListenRemover<decltype(FrontendEvents::onSettingsChanged)> settingsListener{};
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    bool uploadsNeedUnsafeFastMode{false};
    /**
     * @brief What a restored side shows is no choice of the user and is not saved.
     */
    bool isRestoring{false};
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
        , isDisconnected{params.isDisconnected}
        , fileGrid{makeFileGrid()}
        , tileSizeListener{Nui::smartListen(
              events->fileGridTileSize,
              [this](SharedData::FileGridTileSize size)
              {
                  for (auto* const side : fileGrid.sides())
                      side->tileSize(size);
                  Nui::globalEventContext.executeActiveEventsImmediately();
              }
          )}
        , leftViewModeListener{Nui::smartListen(
              events->fileGridLeftSideViewMode,
              [this](SharedData::FileGridViewMode)
              {
                  showViewMode(SideSlot::FirstLocal);
              }
          )}
        , rightViewModeListener{Nui::smartListen(
              events->fileGridRightSideViewMode,
              [this](SharedData::FileGridViewMode)
              {
                  showViewMode(SideSlot::Remote);
              }
          )}
        , secondLocalViewModeListener{Nui::smartListen(
              events->fileGridSecondLocalSideViewMode,
              [this](std::optional<SharedData::FileGridViewMode> const&)
              {
                  showViewMode(SideSlot::SecondLocal);
              }
          )}
    {}

    /**
     * @brief Both sides for a remote session, a single one for a local session. Either can show a second local side.
     */
    NuiFileExplorer::FileGrid makeFileGrid()
    {
        const auto hasRemote = remoteFavoritesOf(engineOptions) != nullptr;
        return {
            makeSide(SideSlot::FirstLocal, uiOptions.showHiddenFilesLocally),
            hasRemote ? makeSide(SideSlot::Remote, uiOptions.showHiddenFilesRemotely) : nullptr,
            sideKinds(hasRemote, isDisconnected),
            [this](NuiFileExplorer::SideKind const& kind) -> std::shared_ptr<NuiFileExplorer::Side>
            {
                if (kind != sideKindOf(SideOrigin::Local))
                    return nullptr;
                auto side = makeSecondLocalSide();
                for (auto const& configure : sideConfigurations)
                    configure(*side);
                lendServerTo(*side);
                return side;
            },
        };
    }

    /**
     * @brief The side has the settings the user picked for a second local side, those of the first one before.
     */
    std::shared_ptr<NuiFileExplorer::Side> makeSecondLocalSide()
    {
        auto const& first = *firstSideOf(SideOrigin::Local);
        auto const& saved = stateHolder->stateCache().uiOptions;
        return makeSide(
            SideSlot::SecondLocal,
            saved.showHiddenFilesOnSecondLocalSide.value_or(first.showHiddenFiles()),
            saved.fileGridSecondLocalSideViewMode.value_or(first.flavor()),
            &firstLocalModel()
        );
    }

    /**
     * @param viewMode Used when no file grid shows @p slot in another one.
     * @param firstLocalModel The model of the first local side when a second one is made.
     */
    std::shared_ptr<NuiFileExplorer::Side> makeSide(
        SideSlot slot,
        bool showHiddenFiles,
        SharedData::FileGridViewMode viewMode = SharedData::defaultFileGridViewMode,
        LocalSideModel const* firstLocalModel = nullptr
    )
    {
        return std::make_shared<NuiFileExplorer::Side>(
            NuiFileExplorer::SideSettings{
                .pathBarOnTop = uiOptions.fileGridPathBarOnTop,
                .showHiddenFiles = showHiddenFiles,
                .onShowHiddenFilesChanged =
                    [this, slot](bool value)
                {
                    saveHiddenFiles(slot, value);
                },
                .flavor = globalViewMode(*events, slot).value_or(viewMode),
                .onFlavorChanged =
                    [this, slot](NuiFileExplorer::Flavor mode)
                {
                    saveViewMode(slot, mode);
                },
                .tileSize = events->fileGridTileSize.value(),
                .onTileSizeChanged = tileSizeSaver(events, stateHolder),
                .pageSize = uiOptions.fileGridPageSize,
                .texts = fileExplorerTexts(),
            },
            slot == SideSlot::Remote ? makeRemoteModel() : makeLocalModel(firstLocalModel)
        );
    }

    std::unique_ptr<NuiFileExplorer::ISideModel> makeLocalModel(LocalSideModel const* first)
    {
        return std::make_unique<LocalSideModel>(
            uiOptions, confirmDialog, inputDialog, filePropertyDialog, archiveTransferDialog, first
        );
    }

    std::unique_ptr<NuiFileExplorer::ISideModel> makeRemoteModel()
    {
        if (isDisconnected)
            return std::make_unique<UnreachableSideModel>(
                uiOptions, confirmDialog, inputDialog, filePropertyDialog, archiveTransferDialog
            );
        return std::make_unique<RemoteSideModel>(
            uiOptions,
            *remoteFavoritesOf(engineOptions),
            confirmDialog,
            inputDialog,
            filePropertyDialog,
            archiveTransferDialog
        );
    }

    static SideModel& modelOf(NuiFileExplorer::Side& side)
    {
        return static_cast<SideModel&>(side.model());
    }

    /**
     * @brief The model of the first local side, every file explorer has one.
     */
    LocalSideModel& firstLocalModel()
    {
        return static_cast<LocalSideModel&>(modelOf(*firstSideOf(SideOrigin::Local)));
    }

    /**
     * @brief The sides of @p origin among @p sides.
     */
    static std::vector<NuiFileExplorer::Side*> filterSides(std::vector<NuiFileExplorer::Side*> sides, SideOrigin origin)
    {
        std::erase_if(
            sides,
            [kind = sideKindOf(origin)](NuiFileExplorer::Side const* side)
            {
                return side->identity().kind != kind;
            }
        );
        return sides;
    }

    std::vector<NuiFileExplorer::Side*> sidesOf(SideOrigin origin) const
    {
        return filterSides(fileGrid.sides(), origin);
    }

    std::vector<NuiFileExplorer::Side*> shownSidesOf(SideOrigin origin) const
    {
        return filterSides(fileGrid.shownSides(), origin);
    }

    NuiFileExplorer::Side* firstSideOf(SideOrigin origin) const
    {
        const auto sides = sidesOf(origin);
        return sides.empty() ? nullptr : sides.front();
    }

    /**
     * @brief Runs @p configure for each side now and for one that is made later.
     */
    void configureSides(std::function<void(NuiFileExplorer::Side&)> configure)
    {
        for (auto* const side : fileGrid.sides())
            configure(*side);
        sideConfigurations.push_back(std::move(configure));
    }

    void lendServerTo(NuiFileExplorer::Side& side)
    {
        modelOf(side).setOnSynchronize(onSynchronize);
        if (auto* const local = dynamic_cast<LocalSideModel*>(&side.model()))
        {
            local->uploadQueue(server.operations);
            local->setFileTracking(server.fileTracking);
        }
        else if (auto* const remote = dynamic_cast<RemoteSideModel*>(&side.model()))
        {
            remote->remoteOperations(server.operations);
            remote->setFileTracking(server.fileTracking);
            remote->setDocumentTabs(server.documentTabs);
        }
    }

    template <typename ModelT>
    void configureModels(std::function<void(ModelT&)> configure)
    {
        configureSides(
            [configure = std::move(configure)](NuiFileExplorer::Side& side)
            {
                if (auto* const model = dynamic_cast<ModelT*>(&side.model()))
                    configure(*model);
            }
        );
    }

    void saveHiddenFiles(SideSlot slot, bool value)
    {
        if (isRestoring)
            return;
        stateHolder->loadModifySave(
            [slot, value](Persistence::State& state)
            {
                setShowsHiddenFiles(state.uiOptions, slot, value);
            }
        );
    }

    /**
     * @brief The side of @p slot, nullptr when there is none (yet).
     */
    NuiFileExplorer::Side* sideAt(SideSlot slot) const
    {
        const auto sides = sidesOf(originOf(slot));
        const auto index = slot == SideSlot::SecondLocal ? 1u : 0u;
        return index < sides.size() ? sides[index] : nullptr;
    }

    /**
     * @brief Shows the side of @p slot in its view mode, unless it already is.
     */
    void showViewMode(SideSlot slot)
    {
        auto* const side = sideAt(slot);
        const auto mode = globalViewMode(*events, slot);
        if (side && mode && side->flavor() != *mode)
            side->flavor(*mode);
    }

    /**
     * @brief Shares the view mode the user picked for @p slot with every file grid and saves it.
     */
    void saveViewMode(SideSlot slot, SharedData::FileGridViewMode mode)
    {
        setGlobalViewMode(*events, slot, mode);
        stateHolder->loadModifySave(
            [slot, mode](Persistence::State& state)
            {
                savedViewMode(state.uiOptions, slot) = mode;
            },
            [](std::optional<std::string> const& error)
            {
                if (error)
                    Log::error("Saving the view mode failed: {}", *error);
            }
        );
    }

    static FileExplorerSideSnapshot snapshotOf(NuiFileExplorer::Side& side)
    {
        return {
            .model = modelOf(side).snapshot(),
            .view = side.view(),
            .flavor = side.flavor(),
            .showHiddenFiles = side.showHiddenFiles(),
            .sort = side.sort(),
            .placesOpen = side.placesOpen(),
        };
    }

    /**
     * @brief The settings go first, so the listing shows with them.
     */
    static void restoreSide(NuiFileExplorer::Side& side, FileExplorerSideSnapshot const& snapshot)
    {
        side.flavor(snapshot.flavor);
        side.showHiddenFiles(snapshot.showHiddenFiles);
        side.sort(snapshot.sort);
        side.placesOpen(snapshot.placesOpen);

        auto& model = modelOf(side);
        model.showSnapshot(snapshot.model);
        if (side.places())
            side.places()->reloadDefaultPlaces();
        // The side takes the change of its path for the start of a navigation, the items end that.
        Nui::globalEventContext.executeActiveEventsImmediately();
        if (!snapshot.model.listedDirectory.empty())
            side.restoreView(snapshot.view);
        model.openRestored();
    }

#ifdef NUI_SFTP_TEST_INJECTIONS
    /**
     * @brief Whether the remote side shows a listing, never true without a remote side.
     */
    Nui::Observed<bool>& remoteHasListing()
    {
        auto* const remote = firstSideOf(SideOrigin::Remote);
        return remote ? modelOf(*remote).hasListing() : noRemoteListing;
    }
#endif

    /**
     * @brief Shows on the remote side whether its uploads need the unsafe fast mode, in the current language.
     */
    void applyRemoteOriginWarning()
    {
        auto* const remote = firstSideOf(SideOrigin::Remote);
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
    if (remoteFileGridSide())
    {
        // Not from the options of the session: another one may have swapped the sides while this one connected.
        columnOrder.remoteOnLeft = impl_->stateHolder->stateCache().uiOptions.fileGridRemoteOnLeft;
        impl_->fileGrid.swapSides(columnOrder.remoteOnLeft);
        impl_->fileGrid.onSidesSwapped(
            [stateHolder = impl_->stateHolder](bool swapped)
            {
                columnOrder.apply(swapped);
                stateHolder->loadModifySave(
                    [swapped](Persistence::State& state)
                    {
                        state.uiOptions.fileGridRemoteOnLeft = swapped;
                    }
                );
            }
        );
        // The settings page changes the column order too. Other settings leave the columns as the user picked them.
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
                        if (remoteOnLeft != columnOrder.remoteOnLeft)
                            columnOrder.apply(remoteOnLeft);
                    }
                );
            }
        );
    }

    // Persist favorites changes through StateHolder.  Local-side favorites
    // live in uiOptions; remote-side favorites live inside the remote session's
    // engine config, so the remote callback has to look up the session by
    // name at persist time.
    configureLocalSides(
        [stateHolder = impl_->stateHolder](LocalSideModel& side)
        {
            side.setOnFavoritesChanged(
                [stateHolder](std::vector<std::string> favs)
                {
                    stateHolder->loadModifySave(
                        [favs = std::move(favs)](Persistence::State& state)
                        {
                            state.uiOptions.localFavorites = favs;
                        }
                    );
                }
            );
        }
    );
    if (impl_->persistenceSessionName)
    {
        configureRemoteSides(
            [stateHolder = impl_->stateHolder, sessionName = *impl_->persistenceSessionName](RemoteSideModel& side)
            {
                side.setOnFavoritesChanged(
                    [stateHolder, sessionName](std::vector<std::string> favs)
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
        );
    }

    impl_->languageListener = language->listenToLanguageChange(
        [this](std::string const&)
        {
            impl_->fileGrid.texts(fileExplorerTexts());
            impl_->fileGrid.kinds(sideKinds(remoteFileGridSide() != nullptr, impl_->isDisconnected));
            for (auto* const side : impl_->fileGrid.sides())
            {
                // The default place names come from the side models, which translate them when they are requested.
                if (side->places())
                    side->places()->reloadDefaultPlaces();
            }
            impl_->applyRemoteOriginWarning();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );

    impl_->configureSides(
        [impl = impl_.get()](NuiFileExplorer::Side& side)
        {
            auto& model = Implementation::modelOf(side);
            if (impl->isDisconnected)
            {
                model.setDisconnected();
                side.blocked(model.origin() == SideOrigin::Remote);
            }
            model.setItemUpdateFunction(
                [&side](bool sorted, bool reapplySelection)
                {
                    side.updateItems(sorted, reapplySelection);
                }
            );
            model.setPendingDeleteFunction(
                [impl, origin = model.origin()](std::vector<std::filesystem::path> const& fullPaths)
                {
                    for (auto* const sameOrigin : impl->sidesOf(origin))
                        sameOrigin->markPendingDelete(fullPaths);
                }
            );
            model.setOnFilesChanged(
                [impl, &side, origin = model.origin()]()
                {
                    for (auto* const sameOrigin : impl->shownSidesOf(origin))
                    {
                        if (sameOrigin != &side)
                            sameOrigin->model().onOutdated();
                    }
                }
            );
            if (model.origin() == SideOrigin::Local)
                side.originHost(impl->localOrigin);
        }
    );
    configureRemoteSides(
        [this](RemoteSideModel& side)
        {
            side.setLocalModel(&localSideModel());
        }
    );

    requestLocalOrigin(
        [impl = impl_.get(), alive = std::weak_ptr<bool>{impl_->alive}](std::string userAndHost)
        {
            if (alive.expired())
                return;
            impl->localOrigin = std::move(userAndHost);
            for (auto* const side : impl->sidesOf(SideOrigin::Local))
                side->originHost(impl->localOrigin);
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );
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
    if (!remoteFileGridSide())
        return;
    impl_->onSynchronize = std::move(onSync);
    for (auto* const side : impl_->fileGrid.sides())
        impl_->lendServerTo(*side);
}

void FileExplorerPanel::useServer(Server const& server)
{
    impl_->server = server;
    for (auto* const side : impl_->fileGrid.sides())
        impl_->lendServerTo(*side);
}

Nui::ElementRenderer FileExplorerPanel::makeFileExplorerElement()
{
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    // clang-format off
    return div{
        TEST_ID("file-explorer")
        TEST_ATTRIBUTE("remote-listed", impl_->remoteHasListing())
        style = "width: 100%; height: 100%; position: relative; display: block",
    }(
        impl_->fileGrid()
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

void FileExplorerPanel::configureLocalSides(std::function<void(LocalSideModel&)> configure)
{
    impl_->configureModels(std::move(configure));
}

void FileExplorerPanel::configureRemoteSides(std::function<void(RemoteSideModel&)> configure)
{
    impl_->configureModels(std::move(configure));
}

NuiFileExplorer::Side* FileExplorerPanel::revealSide(SideOrigin origin)
{
    return impl_->fileGrid.reveal(sideKindOf(origin));
}

void FileExplorerPanel::refreshShownSides(SideOrigin origin)
{
    for (auto* const side : impl_->shownSidesOf(origin))
        side->model().onOutdated();
}

void FileExplorerPanel::refreshSidesShowing(SideOrigin origin, std::filesystem::path const& directory)
{
    for (auto* const side : impl_->shownSidesOf(origin))
        Implementation::modelOf(*side).refreshIfShowing(directory);
}

void FileExplorerPanel::showFirstLocalDirectory(std::filesystem::path const& directory)
{
    for (auto* const side : impl_->sidesOf(SideOrigin::Local))
    {
        if (side->path().empty())
            side->path(directory);
    }
}

void FileExplorerPanel::closeQuestions()
{
    for (auto* const side : impl_->fileGrid.sides())
        Implementation::modelOf(*side).closeQuestions();
}

void FileExplorerPanel::closeMenus()
{
    impl_->fileGrid.closeMenus();
}

FileExplorerSnapshot FileExplorerPanel::captureSnapshot()
{
    std::vector<FileExplorerSideSnapshot> sides{};
    for (auto* const side : impl_->fileGrid.sides())
        sides.push_back(Implementation::snapshotOf(*side));
    return {
        .layout = impl_->fileGrid.layout(),
        .sides = std::move(sides),
        .copiedItems = impl_->fileGrid.copiedItems(),
        .uploadsNeedUnsafeFastMode = impl_->uploadsNeedUnsafeFastMode,
    };
}

void FileExplorerPanel::restore(FileExplorerSnapshot const& snapshot)
{
    if (!impl_->fileGrid.restore(snapshot.layout))
        return Log::warn("The file explorer has other sides than before, it starts anew.");

    setUploadsNeedUnsafeFastMode(snapshot.uploadsNeedUnsafeFastMode);
    impl_->isRestoring = true;
    const auto sides = impl_->fileGrid.sides();
    for (std::size_t index = 0; index < std::min(sides.size(), snapshot.sides.size()); ++index)
        Implementation::restoreSide(*sides[index], snapshot.sides[index]);
    impl_->isRestoring = false;
    if (snapshot.copiedItems)
        impl_->fileGrid.copiedItems(*snapshot.copiedItems);
}

NuiFileExplorer::FileGrid& FileExplorerPanel::fileGrid()
{
    return impl_->fileGrid;
}

NuiFileExplorer::Side& FileExplorerPanel::localFileGridSide()
{
    return *impl_->firstSideOf(SideOrigin::Local);
}

NuiFileExplorer::Side* FileExplorerPanel::remoteFileGridSide()
{
    return impl_->firstSideOf(SideOrigin::Remote);
}

LocalSideModel& FileExplorerPanel::localSideModel()
{
    return impl_->firstLocalModel();
}

RemoteSideModel* FileExplorerPanel::remoteSideModel()
{
    auto* const side = remoteFileGridSide();
    return side ? dynamic_cast<RemoteSideModel*>(&side->model()) : nullptr;
}

Nui::Observed<std::shared_ptr<Nui::Dom::Element>>& FileExplorerPanel::elementObservable()
{
    return impl_->fileExplorerElement;
}
