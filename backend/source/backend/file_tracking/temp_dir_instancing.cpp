#include <backend/file_tracking/temp_dir_instancing.hpp>
#include <backend/file_tracking/instance_bookkeeping.hpp>
#include <backend/file_tracking/directory_watcher.hpp>
#include <backend/file_tracking/change_reporter.hpp>
#include <backend/file_tracking/change_filter.hpp>
#include <utility/error_message.hpp>
#include <utility/link_safe_remove.hpp>
#include <paths/native.hpp>
#include <persistence/state/sftp_options.hpp>

#include <fmt/format.h>
#include <nlohmann/json.hpp>
#include <ids/id.hpp>
#include <log/log.hpp>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <chrono>
#include <expected>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace FileTracking
{
    namespace
    {
        /**
         * @brief Removes the new instance directory again unless keep() ran: no cleanup of orphans takes one
         *        without a lock file.
         */
        class RemovesUnlessKept
        {
          public:
            explicit RemovesUnlessKept(std::filesystem::path const& directory)
                : directory_{&directory}
            {}
            ~RemovesUnlessKept()
            {
                if (directory_ == nullptr)
                    return;
                std::error_code ignored{};
                Utility::removeAllNoFollow(*directory_, ignored);
            }
            RemovesUnlessKept(RemovesUnlessKept const&) = delete;
            RemovesUnlessKept& operator=(RemovesUnlessKept const&) = delete;
            RemovesUnlessKept(RemovesUnlessKept&&) = delete;
            RemovesUnlessKept& operator=(RemovesUnlessKept&&) = delete;

            void keep()
            {
                directory_ = nullptr;
            }

          private:
            std::filesystem::path const* directory_;
        };

        /**
         * @brief Creates the instance directory with its bookkeeping directory, so the lock can be created in it.
         *
         * @param dir Path to create, the directory of a new instance id.
         * @return The same path that was passed in.
         * @throws std::runtime_error on filesystem failure. What was made of the instance directory is removed again
         *         then.
         */
        std::filesystem::path prepareInstanceDir(std::filesystem::path const& dir)
        {
            RemovesUnlessKept removing{dir};
            if (const auto created = createBookkeepingDirectory(dir); !created)
                throw std::runtime_error{fmt::format("Failed to create instance directory: {}", created.error())};
            removing.keep();
            return dir;
        }

        /**
         * @brief Locks the new @p instanceDirectory.
         *
         * @throws std::runtime_error When the lock cannot be taken. The directory is removed again then.
         */
        InstanceLock lockOrRemove(std::filesystem::path const& instanceDirectory)
        {
            RemovesUnlessKept removing{instanceDirectory};
            InstanceLock lock{bookkeepingPaths(instanceDirectory).lock};
            removing.keep();
            return lock;
        }

        /**
         * @brief Reads the metadata of @p instanceDirectory, lets @p change update it and writes it back with every
         *        other field kept. Metadata that is missing or no object starts over with the instance id.
         */
        template <typename ChangeT>
        std::expected<void, std::string>
        updateMetadata(std::filesystem::path const& instanceDirectory, std::string const& instanceId, ChangeT&& change)
        {
            return readMetadata(instanceDirectory) >>= gimo::and_then(
                       [&](std::optional<nlohmann::json> meta)
                       {
                           auto updated = std::move(meta).value_or(nlohmann::json::object());
                           if (!updated.is_object())
                               updated = nlohmann::json::object();
                           if (!updated.contains("instanceId"))
                               updated["instanceId"] = instanceId;
                           change(updated);
                           return FileTracking::writeMetadata(instanceDirectory, updated);
                       }
                   );
        }
    } // namespace

    // -------------------------------------------------------------------------
    // Implementation
    // -------------------------------------------------------------------------
    struct TemporaryDirectoryInstance::Implementation
    {
        Config config;
        std::string instanceId;
        std::filesystem::path instanceDir;
        std::optional<InstanceLock> lock;
        boost::asio::strand<boost::asio::any_io_executor> strand;
        std::optional<DirectoryWatcher> watcher;
        bool valid{false};

        /**
         * @brief Construct and initialise all members in dependency order.
         *
         * The directory must exist before the lock file inside it can be created,
         * which is why prepareInstanceDir() is called in the instanceDir initialiser.
         */
        Implementation(Config cfg, boost::asio::strand<boost::asio::any_io_executor> strd, std::string instId)
            : config{std::move(cfg)}
            , instanceId{std::move(instId)}
            , instanceDir{prepareInstanceDir(config.tempRootDir / instanceId)}
            , lock{lockOrRemove(instanceDir)}
            , strand{std::move(strd)}
            , watcher{}
            , valid{false}
        {}
    };

    // -------------------------------------------------------------------------
    // TemporaryDirectoryInstance
    // -------------------------------------------------------------------------
    TemporaryDirectoryInstance::TemporaryDirectoryInstance(
        Config config,
        boost::asio::strand<boost::asio::any_io_executor> strand
    )
        : impl_{std::make_unique<Implementation>(std::move(config), std::move(strand), Ids::generateId().value())}
    {
        writeMetadata();
        impl_->valid = true;
    }

    TemporaryDirectoryInstance::~TemporaryDirectoryInstance()
    {
        if (!impl_)
            return;

        // Stop the change handler before anything else so no more changes are reported.
        impl_->watcher.reset();

        if (impl_->valid)
            writeDeadTimestamp();
    }

    std::string const& TemporaryDirectoryInstance::instanceId() const
    {
        return impl_->instanceId;
    }

    std::filesystem::path TemporaryDirectoryInstance::instanceDir() const
    {
        return impl_->instanceDir;
    }

    std::optional<InstanceWatch> TemporaryDirectoryInstance::addWatch(
        std::filesystem::path const& path,
        bool recursive,
        std::string downloadTempSuffix,
        ChangeSink sink
    )
    {
        namespace fs = std::filesystem;

        auto absPath = path.is_absolute() ? path : (impl_->instanceDir / path);
        absPath = fs::weakly_canonical(absPath);

        auto rel = fs::relative(absPath, impl_->instanceDir);
        if (rel.empty() || *rel.begin() == "..")
        {
            Log::warn(
                "addWatch: '{}' is outside instance dir '{}'",
                Paths::nativeToUtf8(absPath),
                Paths::nativeToUtf8(impl_->instanceDir)
            );
            return std::nullopt;
        }

        if (!fs::exists(absPath))
        {
            Log::warn("addWatch: path '{}' does not exist", Paths::nativeToUtf8(absPath));
            return std::nullopt;
        }

        // The first watch decides the suffix and the sink, later ones share its event stream.
        if (!impl_->watcher)
            impl_->watcher.emplace(
                impl_->strand,
                [reporter = ChangeReporter{impl_->strand, std::move(sink), downloadTempSuffix},
                 watchedInstanceDirectory = fs::weakly_canonical(impl_->instanceDir)](DirectoryChange const& change)
                {
                    if (!isBookkeepingPath(watchedInstanceDirectory, change.path()))
                        reporter.report(change);
                }
            );
        // A download writes its temporary many times over, those events go no further than efsw's thread.
        return impl_->watcher->add(
            absPath,
            recursive,
            [suffix = Persistence::effectiveTempFileSuffix(downloadTempSuffix)](DirectoryEvent const& event)
            {
                return !isTransientChange(event.filename, event.oldFilename, suffix);
            }
        );
    }

    std::expected<void, std::string> TemporaryDirectoryInstance::recordOrigin(Paths::RemotePath const& remotePath)
    {
        if (!isValid())
            return std::unexpected{
                fmt::format("Cannot record the origin of instance '{}': it was cleaned up", impl_->instanceId)
            };
        return updateMetadata(
                   impl_->instanceDir,
                   impl_->instanceId,
                   [&remotePath](nlohmann::json& meta)
                   {
                       meta["remotePath"] = remotePath.value();
                   }
               ) >>=
            gimo::or_map_error(
                [this](std::string const& error)
                {
                    return fmt::format("Cannot record the origin of instance '{}': {}", impl_->instanceId, error);
                }
            );
    }

    void TemporaryDirectoryInstance::cleanupNow()
    {
        if (!impl_)
            return;

        impl_->watcher.reset();
        impl_->lock.reset();

        std::error_code err;
        Utility::removeAllNoFollow(impl_->instanceDir, err);
        if (err)
            Log::warn(
                "cleanupNow: failed to remove '{}': {}",
                Paths::nativeToUtf8(impl_->instanceDir),
                Utility::errorMessage(err)
            );

        impl_->valid = false;
    }

    bool TemporaryDirectoryInstance::isValid() const
    {
        return impl_ && impl_->valid;
    }

    // ---- private helpers ----------------------------------------------------

    void TemporaryDirectoryInstance::writeMetadata()
    {
        const nlohmann::json meta = {
            {"instanceId", impl_->instanceId},
            {"createdAt", std::chrono::system_clock::to_time_t(std::chrono::system_clock::now())},
            {"deadAt", nullptr},
        };
        if (const auto written = FileTracking::writeMetadata(impl_->instanceDir, meta); !written)
            Log::error("writeMetadata: failed for instance '{}': {}", impl_->instanceId, written.error());
    }

    void TemporaryDirectoryInstance::writeDeadTimestamp()
    {
        const auto written = updateMetadata(
            impl_->instanceDir,
            impl_->instanceId,
            [](nlohmann::json& meta)
            {
                meta["deadAt"] = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            }
        );
        if (!written)
            Log::error("writeDeadTimestamp: failed for instance '{}': {}", impl_->instanceId, written.error());
    }
}
