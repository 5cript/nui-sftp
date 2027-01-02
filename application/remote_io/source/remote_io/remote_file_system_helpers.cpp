#include <remote_io/remote_file_system_helpers.hpp>
#include <log/log.hpp>
#include <paths/relative_path.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <cassert>
#include <memory>
#include <random>
#include <span>
#include <utility>
#include <vector>

namespace RemoteIo
{
    namespace
    {
        /**
         * @brief The most a whole-file read asks for at once, so it never takes one of the pool's largest buffers,
         *        which big transfers lease.
         */
        constexpr std::size_t wholeFilePieceSize = 64u * 1024u;

        /**
         * @brief @p knownType, or the type an Lstat of @p path finds.
         */
        std::expected<SharedData::FileType, RemoteError> typeOf(
            IRemoteFileSystem& fileSystem,
            Paths::RemotePath const& path,
            std::optional<SharedData::FileType> knownType
        )
        {
            if (knownType.has_value())
                return *knownType;
            return fileSystem.inStrand(Lstat{.path = path}) >>=
                gimo::and_map(
                    [](FileInformation const& information)
                    {
                        return information.type;
                    }
                );
        }

        /**
         * @brief Renames to a destination that was free, reporting a rename the file system refused because the
         *        destination exists by now as AlreadyExists.
         */
        std::expected<void, RemoteError> renameToFreeName(
            IRemoteFileSystem& fileSystem,
            Paths::RemotePath const& source,
            Paths::RemotePath const& destination
        )
        {
            const auto renamed = fileSystem.inStrand(Rename{.source = source, .destination = destination});
            if (!renamed.has_value() && probeEntryInStrand(fileSystem, destination).has_value())
                return std::unexpected(alreadyExistsError(destination.value()));
            return renamed;
        }

        /**
         * @brief A name for @p destination while it is replaced that nothing had before.
         */
        std::expected<Paths::RemotePath, RemoteError>
        asideNameOf(Paths::RemotePath const& destination, std::string_view asideSuffix)
        {
            std::random_device device{};
            return destination.withFilenameSuffix(fmt::format(".{:08x}{}", device(), asideSuffix)) >>=
                gimo::or_map_error(
                    [&](Paths::PathError const&)
                    {
                        return RemoteError{
                            .kind = RemoteErrorKind::Failure,
                            .message = fmt::format("Invalid suffix '{}' for '{}'", asideSuffix, destination.value()),
                            .wrapperError = WrapperErrors::InvalidPath,
                        };
                    }
                );
        }

        /**
         * @brief Gives @p aside its name @p destination back after renaming @p source to it failed. Only when the
         *        server says that @p source did not move and nothing is at @p destination: the rename may have worked
         *        despite its error, and this one may replace what it put there.
         * @return Whether it did.
         */
        bool putBack(
            IRemoteFileSystem& fileSystem,
            Paths::RemotePath const& aside,
            Paths::RemotePath const& source,
            Paths::RemotePath const& destination
        )
        {
            if (!probeEntryInStrand(fileSystem, source).has_value())
                return false;
            if (const auto there = probeEntryInStrand(fileSystem, destination); there || !isMissing(there.error()))
                return false;
            const auto restored = fileSystem.inStrand(Rename{.source = aside, .destination = destination});
            if (!restored)
            {
                Log::error(
                    "RemoteIo: Could not restore '{}' from '{}': {}",
                    destination.value(),
                    aside.value(),
                    restored.error().toString()
                );
            }
            return restored.has_value();
        }
    }

    std::expected<FileInformation, RemoteError>
    probeEntryInStrand(IRemoteFileSystem& fileSystem, Paths::RemotePath const& path, ProbeFor lookingFor)
    {
        assert(fileSystem.strand()->withinProcessingThread());
        if (fileSystem.capabilities().probeEntries)
            return fileSystem.inStrand(ProbeEntry{.path = path, .lookingFor = lookingFor});
        return fileSystem.inStrand(Lstat{.path = path});
    }

    std::expected<void, RemoteError> renameNoReplaceInStrand(
        IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination,
        std::optional<SharedData::FileType> sourceType
    )
    {
        assert(fileSystem.strand()->withinProcessingThread());
        const auto type = typeOf(fileSystem, source, sourceType);
        if (!type.has_value())
            return std::unexpected(type.error());

        if (*type == SharedData::FileType::Regular && fileSystem.capabilities().hardLinks)
        {
            auto linked = fileSystem.inStrand(LinkIntoPlace{.source = source, .destination = destination});
            if (linked.has_value() || linked.error().kind != RemoteErrorKind::Unsupported)
                return linked;
            Log::debug("RemoteIo: Cannot link '{}': {}, renaming instead.", source.value(), linked.error().toString());
            return renameToFreeName(fileSystem, source, destination);
        }

        if (fileSystem.capabilities().renameSemantics == RenameSemantics::Refuses)
            return renameToFreeName(fileSystem, source, destination);

        // Leaves a window between the check and the rename. A file renamed onto a directory fails by itself, and the
        // failure is told apart from others by a lookup of any entry.
        const auto existing = probeEntryInStrand(
            fileSystem, destination, *type == SharedData::FileType::Regular ? ProbeFor::File : ProbeFor::AnyEntry
        );
        if (existing.has_value())
            return std::unexpected(alreadyExistsError(destination.value()));
        if (!isMissing(existing.error()))
            return std::unexpected(existing.error());
        return renameToFreeName(fileSystem, source, destination);
    }

    std::expected<void, RemoteError> renameReplaceInStrand(
        IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination,
        std::string_view asideSuffix
    )
    {
        assert(fileSystem.strand()->withinProcessingThread());
        if (fileSystem.capabilities().renameSemantics == RenameSemantics::Replaces)
            return fileSystem.inStrand(Rename{.source = source, .destination = destination});

        // A rename that may refuse an existing destination moves it aside instead of deleting it first.
        const auto aside = asideNameOf(destination, asideSuffix);
        if (!aside)
            return std::unexpected(aside.error());

        const auto destinationInformation = probeEntryInStrand(fileSystem, destination);
        if (!destinationInformation.has_value())
            return fileSystem.inStrand(Rename{.source = source, .destination = destination});
        if (destinationInformation->isDirectory())
        {
            return std::unexpected(
                RemoteError{
                    .kind = RemoteErrorKind::Failure,
                    .message = fmt::format("'{}' is a directory", destination.value()),
                }
            );
        }
        const auto namingAside = [&](RemoteError error) -> std::unexpected<RemoteError>
        {
            error.message = fmt::format(
                "{}. The previous '{}' is kept as '{}'", error.message, destination.value(), aside->value()
            );
            return std::unexpected(std::move(error));
        };
        if (auto movedAside = fileSystem.inStrand(Rename{.source = destination, .destination = *aside}); !movedAside)
        {
            // It may have moved despite the error.
            if (probeEntryInStrand(fileSystem, *aside).has_value())
                return namingAside(std::move(movedAside.error()));
            return movedAside;
        }

        if (auto renamed = fileSystem.inStrand(Rename{.source = source, .destination = destination}); !renamed)
        {
            if (putBack(fileSystem, *aside, source, destination))
                return renamed;
            return namingAside(std::move(renamed.error()));
        }
        if (auto removed = fileSystem.inStrand(RemoveFile{.path = *aside}); !removed.has_value())
            Log::warn("RemoteIo: Could not remove '{}': {}", aside->value(), removed.error().toString());
        return {};
    }

    std::expected<void, RemoteError> moveIntoPlaceInStrand(
        IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination,
        bool replace,
        std::string_view asideSuffix,
        std::optional<SharedData::FileType> sourceType
    )
    {
        if (replace)
            return renameReplaceInStrand(fileSystem, source, destination, asideSuffix);
        return renameNoReplaceInStrand(fileSystem, source, destination, sourceType);
    }

    std::expected<std::string, RemoteError>
    readSmallFileInStrand(IRemoteFileSystem& fileSystem, Paths::RemotePath const& path, std::size_t maximumSize)
    {
        const auto opened = fileSystem.inStrand(OpenFile{.path = path, .mode = OpenMode::Read});
        if (!opened.has_value())
            return std::unexpected(opened.error());
        const auto stream = opened->lock();
        if (!stream)
            return std::unexpected(RemoteError{.message = "The file closed before it was read"});
        const auto closeStream = [](IRemoteFileStream* openStream)
        {
            openStream->closeInStrand();
        };
        const std::unique_ptr<IRemoteFileStream, decltype(closeStream)> closer{stream.get(), closeStream};

        const auto lengthLimit = stream->readLengthLimit();
        if (lengthLimit == 0)
        {
            return std::unexpected(
                RemoteError{
                    .kind = RemoteErrorKind::Failure,
                    .message = fmt::format("The stream of '{}' reads no bytes", path.value()),
                }
            );
        }

        // A full pool neither fails the read nor makes it wait, it reads through a buffer of its own then.
        const auto pieceSize = std::min({maximumSize, wholeFilePieceSize, lengthLimit});
        auto lease = fileSystem.bufferProvider().leaseForTransfer(pieceSize, lengthLimit);
        std::vector<char> ownBuffer{};
        if (!lease)
            ownBuffer.resize(pieceSize);
        const auto buffer = lease ? std::span<char>{lease.data(), lease.size()} : std::span<char>{ownBuffer};

        std::string content;
        while (content.size() < maximumSize)
        {
            const auto bytesRead =
                stream->readSomeInStrand(buffer.data(), std::min(buffer.size(), maximumSize - content.size()));
            if (!bytesRead.has_value())
                return std::unexpected(bytesRead.error());
            if (*bytesRead == 0)
                return stream->finishInStrand() >>=
                    gimo::and_map(
                        [&content]()
                        {
                            return std::move(content);
                        }
                    );
            content.append(buffer.data(), *bytesRead);
        }
        return content;
    }

    std::expected<std::vector<Utility::UserDirectory>, RemoteError>
    userDirectoriesInStrand(IRemoteFileSystem& fileSystem, Paths::RemotePath const& home)
    {
        constexpr std::size_t maximumFileSize = 64u * 1024u;
        if (!fileSystem.capabilities().userDirectories)
            return std::vector<Utility::UserDirectory>{};
        // The file below an unset home would be read relative to the server's start directory.
        if (home.empty())
        {
            return std::unexpected(
                RemoteError{
                    .kind = RemoteErrorKind::Failure,
                    .message = "The home directory is not set",
                    .wrapperError = WrapperErrors::InvalidPath,
                }
            );
        }
        const auto file = home / *Paths::RelativePath::make(".config/user-dirs.dirs");
        return fileSystem.inStrand(ReadFile{.path = file, .maximumSize = maximumFileSize}) >>=
            gimo::and_map(
                [&home](std::string const& content)
                {
                    return Utility::parseUserDirectories(content, home.value());
                }
            ) |
            gimo::or_else_error(
                [](RemoteError const& error) -> std::expected<std::vector<Utility::UserDirectory>, RemoteError>
                {
                    if (isMissing(error))
                        return std::vector<Utility::UserDirectory>{};
                    return std::unexpected(error);
                }
            );
    }
}
