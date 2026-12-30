#pragma once

#include <ftp/client/transfer.hpp>
#include <ftp/protocol/features.hpp>
#include <ftp/protocol/listing.hpp>
#include <remote_io/remote_error.hpp>
#include <remote_io/remote_file_system_operations.hpp>
#include <shared_data/directory_entry.hpp>

#include <boost/asio/awaitable.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <variant>

namespace FileTransferProtocol
{
    /**
     * @brief Whether a server takes a command, learned from the first reply that tells.
     */
    enum class Support : std::uint8_t
    {
        Unknown,
        Works,
        Refused,
    };

    /**
     * @brief How a server sets the modification time of a file, which RFC 3659 leaves out.
     */
    enum class ModificationTimeSetter : std::uint8_t
    {
        Unknown,
        /** @brief MFMT of draft-somers-ftp-mfxx, proftpd among others. */
        ModifyFact,
        /** @brief MDTM with a time before the path, vsftpd. */
        ModificationTimeWithTime,
        /** @brief SITE UTIME with a time before the path, proftpd's mod_site_misc. */
        SiteUtime,
        /** @brief The server takes none of them. */
        None,
    };

    /**
     * @brief What a session learned about the commands of its server, shared by its connections on any strand. FEAT
     *        tells too little: vsftpd answers MLSD with 500, proftpd takes MLSD without listing it. Thread-safe.
     */
    class ServerDialect
    {
      public:
        /** @brief MLSD, RFC 3659 7, asked only where LIST has lines the parser cannot read. */
        Support machineListing() const;
        void learnMachineListing(Support support);

        /** @brief LIST -a, which lists hidden entries where the server reads the option and a path "-a" elsewhere. */
        Support listAll() const;
        void learnListAll(Support support);

        /** @brief STAT with a path, which lists it like ls -l on the control connection (RFC 959 4.1.3). */
        Support status() const;
        void learnStatus(Support support);

        /**
         * @brief STAT with a directory lists "." in it, as vsftpd and proftpd do. Only then a single line that names
         *        the last segment of the path is the path, and not the one entry of a directory of that name.
         */
        Support statusListsDots() const;
        void learnStatusListsDots(Support support);

        ModificationTimeSetter modificationTimeSetter() const;
        void learnModificationTimeSetter(ModificationTimeSetter setter);

        /** @brief MLST of a single path, RFC 3659 7, as FEAT lists it. A refusal overrides FEAT. */
        Support machineListSingle() const;
        void learnMachineListSingle(Support support);

        /** @brief SIZE, RFC 3659 4, as FEAT lists it. A refusal overrides FEAT. */
        Support size() const;
        void learnSize(Support support);

        /**
         * @brief LIST shows a link to a directory like a directory, as IIS does in both of its formats: SYST names
         *        Windows_NT (RFC 959 4.1.3).
         */
        Support listsLinksAsDirectories() const;
        void learnListsLinksAsDirectories(Support support);

        /** @brief Takes MLST and SIZE as working where @p features lists them, RFC 3659 asks servers to list both. */
        void learnFrom(Features const& features);

        /** @brief probePath() can answer: MLST or SIZE works as far as the session knows. */
        bool probesEntries() const;

      private:
        std::atomic<Support> machineListing_{Support::Unknown};
        std::atomic<Support> listAll_{Support::Unknown};
        std::atomic<Support> status_{Support::Unknown};
        std::atomic<Support> statusListsDots_{Support::Unknown};
        std::atomic<ModificationTimeSetter> modificationTimeSetter_{ModificationTimeSetter::Unknown};
        std::atomic<Support> machineListSingle_{Support::Unknown};
        std::atomic<Support> size_{Support::Unknown};
        std::atomic<Support> listsLinksAsDirectories_{Support::Unknown};
    };

    /**
     * @brief What a metadata operation runs on: a logged-in control connection, the caller's alone until the operation
     *        ended, and what the session learned. The operations run on the strand of the control connection and leave
     *        its working directory changed, they send absolute paths or change into the directory they list.
     */
    struct MetadataSession
    {
        TransferSession transfer{};
        std::shared_ptr<ServerDialect> dialect = std::make_shared<ServerDialect>();
        TransferOptions options{};
        ListingLimits limits{};
    };

    /**
     * @brief The entries of the directory @p path: CWD into it, so a name is never read as an option or a pattern,
     *        then LIST -a where the server reads the option, else LIST. LIST shows every symlink with its target on
     *        every server, where MLSD leaves dangling links out on proftpd and pyftpdlib and gives links no target;
     *        its times have minute precision. Where LIST had lines the parser cannot read, MLSD adds the entries LIST
     *        lacks. A server that lists a directory it cannot enter as empty cannot fool the CWD.
     *
     * LIST names no time zone. The first listing with files that have a time of day asks MDTM, which tells UTC, for the
     * newest and the oldest of them, and TransferSession::listingTimeOffset keeps the difference: listed times are UTC
     * from then on. A listing without such a file, before any had one, and dates without a time of day stay as the
     * server printed them.
     *
     * @return The listing. The replyError() of the CWD or of the listing, errors as for fetchListing().
     */
    boost::asio::awaitable<std::expected<Listing, RemoteIo::RemoteError>>
    listDirectory(MetadataSession session, std::string path);

    /**
     * @brief listDirectory() that also tells NoSuchFile where the refusal of the CWD does not say why, as with vsftpd:
     *        the path is looked up then.
     */
    boost::asio::awaitable<std::expected<Listing, RemoteIo::RemoteError>>
    listDirectoryExplained(MetadataSession session, std::string path);

    /**
     * @brief What the absolute @p path is, itself when it is a symlink: the one line STAT lists for a file or a link,
     *        else its entry in the LIST of its parent. STAT lists the content of a directory, and proftpd's STAT
     *        follows links, so it misses dangling ones: only the parent tells that a path does not exist. Where the
     *        parent cannot be entered and its refusal does not say why, as with vsftpd, the parent is looked up the
     *        same way.
     *
     * @return The entry, named like the last segment of @p path. NoSuchFile for a path that does not exist, also below
     *         a missing directory or a file; PermissionDenied below a directory that cannot be listed; the error of a
     *         broken connection.
     */
    boost::asio::awaitable<std::expected<ListingEntry, RemoteIo::RemoteError>>
    lstatPath(MetadataSession session, std::string path);

    /**
     * @brief What the absolute @p path is, the end of the chain when it is a symlink: SIZE and MDTM for a file, then
     *        CWD for a directory, which all follow links. Not MLST: proftpd's follows a link for its type but gives
     *        the size of the link. When none of them answers, lstatPath() decides between a missing path and one that
     *        cannot be entered.
     *
     * @return The entry, named like the last segment of @p path, a directory with no more than its type. NoSuchFile
     *         also for a link whose target cannot be reached; else errors as for lstatPath().
     */
    boost::asio::awaitable<std::expected<ListingEntry, RemoteIo::RemoteError>>
    statPath(MetadataSession session, std::string path);

    /**
     * @brief What a write to the absolute @p path would meet, with commands on the control connection only: MLST where
     *        it works, else SIZE and MDTM for a file, then CWD for a directory. proftpd's and pyftpdlib's MLST, SIZE
     *        and CWD follow links, so a link reads as what it leads to there; pure-ftpd's MLST shows links.
     *
     * @return The entry, named like the last segment of @p path, a file with its size, and its time where MDTM told.
     *         NoSuchFile when nothing answers, also for a dangling link or a path the server cannot reach. Unsupported
     *         where neither MLST nor SIZE works, see ServerDialect::probesEntries(). The replyError() of a command
     *         that failed for now (4yz) without naming a missing path: that tells nothing of the path. PermissionDenied
     *         where SIZE says so and CWD neither enters the path nor calls it missing. Without MLST a directory is
     *         NoSuchFile where @p lookingFor is a file, no CWD asks for it unless SIZE was denied.
     */
    boost::asio::awaitable<std::expected<ListingEntry, RemoteIo::RemoteError>>
    probePath(MetadataSession session, std::string path, RemoteIo::ProbeFor lookingFor = RemoteIo::ProbeFor::AnyEntry);

    /**
     * @brief statPath() for a path that a listing showed as a symlink: when neither SIZE nor CWD answers, the target
     *        cannot be reached, and the lookup of the path itself that statPath() ends with is left out.
     *
     * @return The entry at the end of the chain, named like the last segment of @p path, a directory with no more
     *         than its type. NoSuchFile for a target that does not exist or cannot be reached; the error of a broken
     *         connection.
     */
    boost::asio::awaitable<std::expected<ListingEntry, RemoteIo::RemoteError>>
    statLinkTarget(MetadataSession session, std::string path);

    /**
     * @brief Creates the directory @p path with MKD.
     *
     * @return AlreadyExists when something exists at @p path, which vsftpd's refusal does not tell; NoSuchFile when
     *         its parent does not exist; else the replyError() of the refusal.
     */
    boost::asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    makeDirectory(MetadataSession session, std::string path);

    /**
     * @brief Removes the file or the symlink @p path with DELE.
     *
     * @return NoSuchFile for a path that does not exist, Failure for a directory, else the refusal; where its text
     *         does not tell, lstatPath() does.
     */
    boost::asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    removeFile(MetadataSession session, std::string path);

    /**
     * @brief Removes the empty directory @p path with RMD, sent from its parent: a listing leaves the working
     *        directory in @p path, which a server may refuse to remove.
     *
     * @return NoSuchFile for a path that does not exist, Failure for one that is no directory or not empty, else the
     *         refusal; where its text does not tell, the listings of its parent and of @p path do.
     */
    boost::asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    removeDirectory(MetadataSession session, std::string path);

    /**
     * @brief Removes what is at @p path without recursing: removeFile(), then removeDirectory() where the lookup
     *        behind the refused DELE found a directory, also where the refusal says that it was denied. A refusal that
     *        the lookup could not explain stays the refusal, no RMD follows it.
     *
     * @return Errors as for removeFile() for what is no directory, as for removeDirectory() for a directory.
     */
    boost::asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    removeEntry(MetadataSession session, std::string path);

    /**
     * @brief Keeps the delete of a tree from following a link that the server listed as a directory. Where the server
     *        lists links so, asked once per session with SYST, sends RMD for the listed directory @p path: it removes a
     *        link and leaves the target, removes an empty directory, and is refused for one with content. A refusal
     *        that does not tell is compared with that of SIZE, which such a server denies for every directory.
     *        Nothing but the SYST is sent to other servers.
     *
     * @return Removed also for a path that does not exist. PermissionDenied for a path that cannot be removed, it may
     *         be a link and must not be entered; the error of a SYST that failed for now or of a broken connection.
     */
    boost::asio::awaitable<std::expected<RemoteIo::BeforeDescent, RemoteIo::RemoteError>>
    removeBeforeDescent(MetadataSession session, std::string path);

    /**
     * @brief Renames @p from to @p to: RNFR, then RNTO on the same connection (RFC 959 4.1.3). vsftpd and proftpd
     *        replace a file at @p to, other servers may refuse to.
     *
     * @return NoSuchFile when @p from does not exist or the parent of @p to does not; AlreadyExists when the server
     *         refused to replace what exists at @p to; else the refusal.
     */
    boost::asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    renamePath(MetadataSession session, std::string from, std::string to);

    /**
     * @brief The size of the file @p path with SIZE (RFC 3659 4), in TYPE I, which the login set.
     *
     * @return NoSuchFile for a path that does not exist, Failure for a directory, else the refusal.
     */
    boost::asio::awaitable<std::expected<std::uint64_t, RemoteIo::RemoteError>>
    sizeOf(MetadataSession session, std::string path);

    /**
     * @brief Sets when @p path was last modified, with whichever of MFMT, MDTM with a time and SITE UTIME the server
     *        takes, learned once. A positive reply other than 202 is success, its text is not read.
     *
     * @return Unsupported when the server takes none of them or @p time has no time-val, before year 1000 or after
     *         9999; NoSuchFile for a path that does not exist; else the refusal.
     */
    boost::asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    setModificationTime(MetadataSession session, std::string path, std::chrono::sys_seconds time);

    /**
     * @brief Sets the permission bits of @p path with SITE CHMOD.
     *
     * @return Unsupported when the server has no such command; NoSuchFile for a path that does not exist; else the
     *         refusal.
     */
    boost::asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    setPermissions(MetadataSession session, std::string path, std::filesystem::perms permissions);

    /**
     * @brief The directory @p path as the server resolves it, links and dots resolved: CWD into it, then PWD.
     *
     * @return The path of the 257 reply. NoSuchFile for a path that does not exist, Failure for one that is no
     *         directory, else the refusal.
     */
    boost::asio::awaitable<std::expected<std::string, RemoteIo::RemoteError>>
    canonicalDirectory(MetadataSession session, std::string path);

    /** @brief The path of a directory as the server resolves it, or the entry at a path that is no directory. */
    using DirectoryOrEntry = std::variant<std::string, ListingEntry>;

    /**
     * @brief canonicalDirectory() for a caller that goes on with what is no directory: the lookup that explains the
     *        refusal of the CWD found the entry, which spares a second one.
     *
     * @return The path of the 257 reply, or the entry at @p path when it is no directory, itself when it is a symlink
     *         that leads to none. NoSuchFile for a path that does not exist, PermissionDenied for a directory that
     *         cannot be entered, else the refusal.
     */
    boost::asio::awaitable<std::expected<DirectoryOrEntry, RemoteIo::RemoteError>>
    canonicalDirectoryOrEntry(MetadataSession session, std::string path);

    /**
     * @brief Creates the empty file @p path unless something exists there: lstatPath(), then a STOR of no bytes. FTP
     *        has no exclusive create, a file that appears in between is truncated.
     *
     * @return Nothing also when @p path existed. NoSuchFile when its parent does not exist, else errors as for
     *         Upload::start() and Upload::finish().
     */
    boost::asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    createEmptyFile(MetadataSession session, std::string path);

    /**
     * @brief @p entry as the rest of the application reads entries. A name that is no UTF-8 is shown with U+FFFD and
     *        marked, owner, group and link target are made UTF-8. A time from LIST is taken as UTC, which listDirectory()
     *        made it; its precision is that of the listing.
     */
    SharedData::DirectoryEntry toDirectoryEntry(ListingEntry const& entry);
}
