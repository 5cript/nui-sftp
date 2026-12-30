#include <command-store/command_store.hpp>

#include "sqlite/error.hpp"
#include "sqlite/statement.hpp"
#include "sqlite/transaction.hpp"

#include <log/log.hpp>

#include <fmt/format.h>
#include <boost/asio/dispatch.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <nlohmann/json.hpp>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <map>
#include <ranges>
#include <string_view>
#include <type_traits>
#include <utility>

namespace CommandStore
{
    namespace
    {
        std::string generateId()
        {
            return boost::uuids::to_string(boost::uuids::random_generator{}());
        }

        std::string tagsToJson(std::vector<std::string> const& tags)
        {
            return nlohmann::json(tags).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        }

        std::vector<std::string> tagsFromJson(std::string const& text)
        {
            const auto parsed = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
            if (!parsed.is_array())
                return {};
            return parsed | std::views::filter([](nlohmann::json const& tag) {
                return tag.is_string();
            }) | std::views::transform([](nlohmann::json const& tag) {
                return tag.get<std::string>();
            }) | std::ranges::to<std::vector>();
        }

        HistoryEntry readHistoryEntry(Sqlite::Statement const& statement)
        {
            return HistoryEntry{
                .id = statement.columnInt64(0),
                .host = statement.columnText(1),
                .command = statement.columnText(2),
                .firstRun = statement.columnInt64(3),
                .lastRun = statement.columnInt64(4),
                .runs = statement.columnInt64(5),
                .pinned = statement.columnBool(6),
                .favorite = statement.columnBool(7),
            };
        }

        Snippet readSnippet(Sqlite::Statement const& statement)
        {
            return Snippet{
                .id = statement.columnText(0),
                .name = statement.columnText(1),
                .command = statement.columnText(2),
                .folder = statement.columnText(3),
                .tags = tagsFromJson(statement.columnText(4)),
                .favorite = statement.columnBool(5),
                .danger = dangerLevelFromString(statement.columnText(8)),
                .uses = statement.columnInt64(6),
                .lastUsed = statement.columnInt64(7),
            };
        }

        SnippetFolder readFolder(Sqlite::Statement const& statement)
        {
            return SnippetFolder{
                .id = statement.columnText(0),
                .name = statement.columnText(1),
                .icon = statement.columnText(2),
                .position = statement.columnInt64(3),
            };
        }

        /**
         * @brief Steps a prepared query to exhaustion, reading one row per step.
         */
        template <typename ReaderT>
        auto fetchAll(Sqlite::Statement& statement, ReaderT&& reader)
            -> Result<std::vector<std::decay_t<decltype(reader(statement))>>>
        {
            std::vector<std::decay_t<decltype(reader(statement))>> rows{};
            while (true)
            {
                auto hasRow = statement.step();
                if (!hasRow)
                    return Sqlite::failure(std::move(hasRow.error()));
                if (!*hasRow)
                    return rows;
                rows.push_back(reader(statement));
            }
        }

        /**
         * @brief Binds @p values to the parameters of @p statement in order, from 1 on.
         */
        template <typename... ValuesT>
        void bindAll(Sqlite::Statement& statement, ValuesT const&... values)
        {
            int index = 0;
            (statement.bind(++index, values), ...);
        }

        /**
         * @brief Runs @p sql with @p values bound, for a statement whose rows do not matter.
         */
        template <typename... ValuesT>
        Result<void> runStatement(sqlite3* database, std::string_view sql, ValuesT const&... values)
        {
            return Sqlite::Statement::prepare(database, sql) >>=
                gimo::and_then(
                    [&](Sqlite::Statement statement)
                    {
                        bindAll(statement, values...);
                        return statement.step();
                    }
                ) |
                gimo::drop_value();
        }

        /**
         * @brief Runs @p sql with @p values bound and reads the row it returns; no row is a failure that names
         *        @p what.
         */
        template <typename ReaderT, typename... ValuesT>
        auto writeReturningRow(
            sqlite3* database,
            std::string_view what,
            std::string_view sql,
            ReaderT reader,
            ValuesT const&... values
        ) -> Result<std::invoke_result_t<ReaderT, Sqlite::Statement const&>>
        {
            using RowResult = Result<std::invoke_result_t<ReaderT, Sqlite::Statement const&>>;
            return Sqlite::Statement::prepare(database, sql) >>= gimo::and_then(
                       [&](Sqlite::Statement statement)
                       {
                           bindAll(statement, values...);
                           return statement.step() >>= gimo::and_then(
                                      [&](bool hasRow) -> RowResult
                                      {
                                          if (!hasRow)
                                              return Sqlite::failure(fmt::format("{} returned no row", what));
                                          return reader(statement);
                                      }
                                  );
                       }
                   );
        }

        /**
         * @brief The integer @p sql selects, 0 when it selects no row.
         */
        Result<std::int64_t> selectInteger(sqlite3* database, std::string_view sql)
        {
            return Sqlite::Statement::prepare(database, sql) >>= gimo::and_then(
                       [](Sqlite::Statement query)
                       {
                           return query.step() >>= gimo::and_map(
                                      [&query](bool hasRow)
                                      {
                                          return hasRow ? query.columnInt64(0) : std::int64_t{0};
                                      }
                                  );
                       }
                   );
        }

        /**
         * @brief All rows of @p sql, each read by @p reader.
         */
        template <typename ReaderT>
        auto selectAll(sqlite3* database, std::string_view sql, ReaderT reader)
        {
            return Sqlite::Statement::prepare(database, sql) >>= gimo::and_then(
                       [&reader](Sqlite::Statement list)
                       {
                           return fetchAll(list, reader);
                       }
                   );
        }

        /**
         * @brief Runs @p sql once per id, which is its only parameter.
         */
        template <typename IdT>
        Result<void> runForEachId(sqlite3* database, std::string_view sql, std::vector<IdT> const& ids)
        {
            return Sqlite::Statement::prepare(database, sql) >>= gimo::and_then(
                       [&ids](Sqlite::Statement statement) -> Result<void>
                       {
                           for (auto const& id : ids)
                           {
                               statement.bind(1, id);
                               auto stepped = statement.step();
                               if (!stepped)
                                   return Sqlite::failure(std::move(stepped.error()));
                               statement.reset();
                           }
                           return {};
                       }
                   );
        }

        /**
         * @brief Fails when the last statement changed no row, naming the @p what with @p id it was meant for.
         */
        template <typename IdT>
        Result<void> requireChange(sqlite3* database, std::string_view what, IdT const& id)
        {
            if (sqlite3_changes(database) == 0)
                return Sqlite::failure(fmt::format("no {} with id {}", what, id));
            return {};
        }

        /**
         * @brief Runs @p action in a transaction, which is committed when it succeeds and rolled back otherwise.
         */
        template <typename ActionT>
        auto inTransaction(sqlite3* database, ActionT&& action) -> std::invoke_result_t<ActionT>
        {
            auto transaction = Sqlite::Transaction::begin(database);
            if (!transaction)
                return Sqlite::failure(std::move(transaction.error()));
            auto result = std::forward<ActionT>(action)();
            if (!result)
                return result;
            if (auto committed = transaction->commit(); !committed)
                return Sqlite::failure(std::move(committed.error()));
            return result;
        }

        Result<std::vector<Snippet>> selectSnippets(sqlite3* database)
        {
            return selectAll(
                database,
                "SELECT id, name, command, folder, tags, favorite, uses, last_used, danger FROM snippets "
                "ORDER BY name COLLATE NOCASE ASC, id ASC",
                readSnippet
            );
        }

        Result<std::vector<SnippetFolder>> selectFolders(sqlite3* database)
        {
            return selectAll(
                database,
                "SELECT id, name, icon, position FROM snippet_folders "
                "ORDER BY position ASC, name COLLATE NOCASE ASC, id ASC",
                readFolder
            );
        }

        /**
         * @brief Inserts or updates by id, which must be set. Updates never touch uses/lastUsed.
         */
        Result<Snippet> writeSnippet(sqlite3* database, Snippet const& snippet)
        {
            return writeReturningRow(
                database,
                "snippet upsert",
                "INSERT INTO snippets(id, name, command, folder, tags, favorite, uses, last_used, danger) "
                "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9) "
                "ON CONFLICT(id) DO UPDATE SET "
                "name = excluded.name, command = excluded.command, folder = excluded.folder, "
                "tags = excluded.tags, favorite = excluded.favorite, danger = excluded.danger "
                "RETURNING id, name, command, folder, tags, favorite, uses, last_used, danger",
                readSnippet,
                snippet.id,
                snippet.name,
                snippet.command,
                snippet.folder,
                tagsToJson(snippet.tags),
                static_cast<std::int64_t>(snippet.favorite ? 1 : 0),
                snippet.uses,
                snippet.lastUsed,
                std::string{toString(snippet.danger)}
            );
        }

        /**
         * @brief Inserts or updates by id, which must be set.
         */
        Result<SnippetFolder> writeFolder(sqlite3* database, SnippetFolder const& folder)
        {
            return writeReturningRow(
                database,
                "folder upsert",
                "INSERT INTO snippet_folders(id, name, icon, position) VALUES(?1, ?2, ?3, ?4) "
                "ON CONFLICT(id) DO UPDATE SET "
                "name = excluded.name, icon = excluded.icon, position = excluded.position "
                "RETURNING id, name, icon, position",
                readFolder,
                folder.id,
                folder.name,
                folder.icon,
                folder.position
            );
        }

        /**
         * @brief Adds a run of @p command on @p host at @p nowEpoch, the first or another one.
         */
        Result<HistoryEntry>
        writeExecution(sqlite3* database, std::string const& host, std::string const& command, std::int64_t nowEpoch)
        {
            return writeReturningRow(
                database,
                "history upsert",
                "INSERT INTO history(host, command, first_run, last_run, runs, pinned, favorite) "
                "VALUES(?1, ?2, ?3, ?3, 1, 0, 0) "
                "ON CONFLICT(host, command) DO UPDATE SET "
                "runs = runs + 1, last_run = excluded.last_run "
                "RETURNING id, host, command, first_run, last_run, runs, pinned, favorite",
                readHistoryEntry,
                host,
                command,
                nowEpoch
            );
        }

        constexpr char const* schemaVersion1 = R"sql(
            CREATE TABLE IF NOT EXISTS history (
                id INTEGER PRIMARY KEY,
                host TEXT NOT NULL,
                command TEXT NOT NULL,
                first_run INTEGER NOT NULL,
                last_run INTEGER NOT NULL,
                runs INTEGER NOT NULL DEFAULT 1,
                pinned INTEGER NOT NULL DEFAULT 0,
                favorite INTEGER NOT NULL DEFAULT 0,
                UNIQUE(host, command)
            );
            CREATE INDEX IF NOT EXISTS history_last_run ON history(last_run);
            CREATE TABLE IF NOT EXISTS snippet_folders (
                id TEXT PRIMARY KEY,
                name TEXT NOT NULL,
                icon TEXT NOT NULL DEFAULT '',
                position INTEGER NOT NULL DEFAULT 0
            );
            CREATE TABLE IF NOT EXISTS snippets (
                id TEXT PRIMARY KEY,
                name TEXT NOT NULL,
                command TEXT NOT NULL,
                folder TEXT NOT NULL DEFAULT '',
                tags TEXT NOT NULL DEFAULT '[]',
                favorite INTEGER NOT NULL DEFAULT 0,
                uses INTEGER NOT NULL DEFAULT 0,
                last_used INTEGER NOT NULL DEFAULT 0
            );
            PRAGMA user_version = 1;
        )sql";

        constexpr char const* schemaVersion2 = R"sql(
            ALTER TABLE snippets ADD COLUMN danger TEXT NOT NULL DEFAULT '';
            PRAGMA user_version = 2;
        )sql";

        /**
         * @brief The migration steps, each taking the schema from its index to the next version.
         */
        constexpr char const* migrations[] = {schemaVersion1, schemaVersion2};

        Result<void> runMigrationsFrom(sqlite3* database, std::int64_t version)
        {
            for (auto step = static_cast<std::size_t>(version); step < std::size(migrations); ++step)
            {
                if (auto migrated = Sqlite::execute(database, migrations[step]); !migrated)
                    return migrated;
            }
            return {};
        }

        Result<void> migrate(sqlite3* database)
        {
            return selectInteger(database, "PRAGMA user_version") >>=
                gimo::and_then(
                    [database](std::int64_t version) -> Result<void>
                    {
                        if (version >= static_cast<std::int64_t>(std::size(migrations)))
                            return {};
                        return inTransaction(
                            database,
                            [database, version]()
                            {
                                return runMigrationsFrom(database, version);
                            }
                        );
                    }
                );
        }

        /**
         * @brief Fails if the connection cannot write.
         *
         * sqlite falls back to a read-only connection without a word when the database file, or the
         * -shm file it created with the database's permissions, is not writable. Every write would
         * then fail long after startup, so this is checked once up front.
         */
        Result<void> ensureWritable(sqlite3* database)
        {
            const auto readOnly = [database]() {
                return Sqlite::failure(Error{
                    fmt::format("The command store database is read-only. {}", Sqlite::readOnlyHint(database)),
                    SQLITE_READONLY,
                });
            };
            if (sqlite3_db_readonly(database, "main") == 1)
                return readOnly();
            auto begun = Sqlite::execute(database, "BEGIN IMMEDIATE");
            if (begun)
                return Sqlite::execute(database, "ROLLBACK");
            if (Sqlite::isReadOnly(begun.error().sqliteCode))
                return readOnly();
            // Anything else, like another instance holding the write lock, is no reason to give up.
            return {};
        }

        /**
         * @brief Hands the result to the callback; failures without a callback are logged so they
         *        do not vanish.
         */
        template <typename ValueT>
        void complete(std::function<void(Result<ValueT>)> const& onComplete, Result<ValueT> result)
        {
            if (onComplete)
                return onComplete(std::move(result));
            if (!result)
                Log::error("CommandStore operation failed: {}", result.error().message);
        }
    }

    struct Store::Implementation
    {
        std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> strand;
        std::size_t historyCap;
        Sqlite::DatabaseHandle database;

        /**
         * @brief Takes ownership of an already opened and migrated connection; see Store::open.
         */
        Implementation(boost::asio::any_io_executor executor, std::size_t historyCap, Sqlite::DatabaseHandle database)
            : strand{std::make_shared<boost::asio::strand<boost::asio::any_io_executor>>(std::move(executor))}
            , historyCap{historyCap}
            , database{std::move(database)}
        {}

        Result<void> trimHistory()
        {
            return selectInteger(database.get(), "SELECT COUNT(*) FROM history") >>=
                gimo::and_then(
                    [this](std::int64_t total) -> Result<void>
                    {
                        const auto excess = total - static_cast<std::int64_t>(historyCap);
                        if (excess <= 0)
                            return {};
                        return runStatement(
                            database.get(),
                            "DELETE FROM history WHERE id IN "
                            "(SELECT id FROM history WHERE pinned = 0 ORDER BY last_run ASC, id ASC LIMIT ?1)",
                            excess
                        );
                    }
                );
        }

        /**
         * @brief Adds a run to the history and trims it; runs inside the caller's transaction.
         */
        Result<HistoryEntry> recordExecution(std::string const& host, std::string const& command, std::int64_t nowEpoch)
        {
            return writeExecution(database.get(), host, command, nowEpoch) >>= gimo::and_then(
                       [this](HistoryEntry entry)
                       {
                           return trimHistory() >>= gimo::and_map(
                                      [&entry]()
                                      {
                                          return std::move(entry);
                                      }
                                  );
                       }
                   );
        }

        /**
         * @brief Deletes the folder and moves its snippets out of it; runs inside the caller's transaction.
         */
        Result<void> deleteFolder(std::string const& id)
        {
            return runStatement(database.get(), "UPDATE snippets SET folder = '' WHERE folder = ?1", id) >>=
                gimo::and_then(
                    [this, &id]()
                    {
                        return runStatement(database.get(), "DELETE FROM snippet_folders WHERE id = ?1", id);
                    }
                );
        }

        /**
         * @brief Stores decided import entries; runs inside the caller's transaction.
         */
        Result<ImportSummary> importSnippets(std::vector<ImportEntry> const& entries)
        {
            auto folders = selectFolders(database.get());
            if (!folders)
                return Sqlite::failure(std::move(folders.error()));

            std::map<std::string, std::string> folderIds{};
            auto nextPosition = std::int64_t{0};
            for (auto const& folder : *folders)
            {
                folderIds.try_emplace(folder.name, folder.id);
                nextPosition = std::max(nextPosition, folder.position + 1);
            }

            ImportSummary summary{};
            const auto folderOf = [&](ImportEntry const& entry) -> Result<std::string> {
                if (!entry.folderId.empty())
                {
                    if (std::ranges::none_of(*folders, [&entry](SnippetFolder const& folder) {
                            return folder.id == entry.folderId;
                        }))
                        return Sqlite::failure(fmt::format("import target folder {} does not exist", entry.folderId));
                    return entry.folderId;
                }
                if (entry.snippet.folder.empty())
                    return std::string{};
                if (const auto known = folderIds.find(entry.snippet.folder); known != folderIds.end())
                    return known->second;
                return writeFolder(
                           database.get(),
                           SnippetFolder{.id = generateId(), .name = entry.snippet.folder, .position = nextPosition++}
                       ) >>=
                    gimo::and_map(
                        [&](SnippetFolder const& created)
                        {
                            folderIds.emplace(created.name, created.id);
                            ++summary.foldersCreated;
                            return created.id;
                        }
                    );
            };

            for (auto const& entry : entries)
            {
                auto written = folderOf(entry) >>= gimo::and_then(
                    [&](std::string const& folderId)
                    {
                        return writeSnippet(
                            database.get(),
                            Snippet{
                                .id = entry.replaces.empty() ? generateId() : entry.replaces,
                                .name = entry.snippet.name,
                                .command = entry.snippet.command,
                                .folder = folderId,
                                .tags = entry.snippet.tags,
                                .favorite = entry.snippet.favorite,
                                .danger = entry.snippet.danger,
                            }
                        );
                    }
                );
                if (!written)
                    return Sqlite::failure(std::move(written.error()));
                ++(entry.replaces.empty() ? summary.added : summary.replaced);
            }
            return summary;
        }
    };

    Result<Store> Store::open(
        boost::asio::any_io_executor executor,
        std::filesystem::path const& databaseFile,
        std::size_t historyCap
    )
    {
        // sqlite expects UTF-8, path::string() is the ANSI code page on Windows.
        const auto utf8DatabaseFile = databaseFile.u8string();
        const std::string databasePath(utf8DatabaseFile.begin(), utf8DatabaseFile.end());
        sqlite3* rawDatabase = nullptr;
        const int opened = sqlite3_open_v2(
            databasePath.c_str(), &rawDatabase, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr
        );
        Sqlite::DatabaseHandle database{rawDatabase};
        if (opened != SQLITE_OK)
        {
            return Sqlite::failure(Error{
                fmt::format(
                    "Could not open command store database '{}': {}",
                    databasePath,
                    database ? sqlite3_errmsg(database.get()) : "out of memory"
                ),
                database ? sqlite3_extended_errcode(database.get()) : SQLITE_NOMEM,
            });
        }

        sqlite3_busy_timeout(database.get(), 5'000);
        return Sqlite::execute(database.get(), "PRAGMA journal_mode = WAL") >>=
            gimo::and_then(
                [&database]()
                {
                    return Sqlite::execute(database.get(), "PRAGMA synchronous = NORMAL");
                }
            ) |
            gimo::and_then(
                [&database]()
                {
                    return migrate(database.get());
                }
            ) |
            gimo::and_then(
                [&database]()
                {
                    return ensureWritable(database.get());
                }
            ) |
            gimo::and_map(
                [&]()
                {
                    return Store{std::make_shared<Implementation>(std::move(executor), historyCap, std::move(database))};
                }
            );
    }

    Store::Store(std::shared_ptr<Implementation> implementation)
        : impl_{std::move(implementation)}
    {}

    Store::~Store() = default;

    std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> Store::strand() const
    {
        return impl_->strand;
    }

    void Store::recordExecution(
        std::string host,
        std::string command,
        std::int64_t nowEpoch,
        std::function<void(Result<HistoryEntry>)> onComplete
    )
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_,
                host = std::move(host),
                command = std::move(command),
                nowEpoch,
                onComplete = std::move(onComplete)]()
            {
                complete<HistoryEntry>(
                    onComplete,
                    inTransaction(
                        impl->database.get(),
                        [&]()
                        {
                            return impl->recordExecution(host, command, nowEpoch);
                        }
                    )
                );
            }
        );
    }

    void Store::listHistory(HistoryQuery query, std::function<void(Result<std::vector<HistoryEntry>>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, query = std::move(query), onComplete = std::move(onComplete)]()
            {
                constexpr auto orderClause = [](SortOrder sort) -> std::string_view
                {
                    switch (sort)
                    {
                        case SortOrder::Recent:
                            return " ORDER BY last_run DESC, id DESC";
                        case SortOrder::MostRun:
                            return " ORDER BY runs DESC, last_run DESC, id DESC";
                        case SortOrder::Name:
                            return " ORDER BY command COLLATE NOCASE ASC, id ASC";
                    }
                    return " ORDER BY last_run DESC, id DESC";
                };
                const auto sql = fmt::format(
                    "SELECT id, host, command, first_run, last_run, runs, pinned, favorite FROM history{}{}{}",
                    query.hostFilter ? " WHERE host = ?" : "",
                    orderClause(query.sort),
                    query.limit ? " LIMIT ?" : ""
                );

                complete<std::vector<HistoryEntry>>(
                    onComplete,
                    Sqlite::Statement::prepare(impl->database.get(), sql) >>= gimo::and_then(
                        [&](Sqlite::Statement list)
                        {
                            int bindIndex = 1;
                            if (query.hostFilter)
                                list.bind(bindIndex++, *query.hostFilter);
                            if (query.limit)
                                list.bind(bindIndex++, *query.limit);
                            return fetchAll(list, readHistoryEntry);
                        }
                    )
                );
            }
        );
    }

    void Store::setHistoryFlags(
        std::int64_t id,
        std::optional<bool> pinned,
        std::optional<bool> favorite,
        std::function<void(Result<void>)> onComplete
    )
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, id, pinned, favorite, onComplete = std::move(onComplete)]()
            {
                complete<void>(
                    onComplete,
                    runStatement(
                        impl->database.get(),
                        "UPDATE history SET pinned = COALESCE(?1, pinned), favorite = COALESCE(?2, favorite) "
                        "WHERE id = ?3",
                        pinned,
                        favorite,
                        id
                    ) >>=
                    gimo::and_then(
                        [&]()
                        {
                            return requireChange(impl->database.get(), "history entry", id);
                        }
                    )
                );
            }
        );
    }

    void Store::deleteHistory(std::vector<std::int64_t> ids, std::function<void(Result<void>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, ids = std::move(ids), onComplete = std::move(onComplete)]()
            {
                complete<void>(
                    onComplete,
                    inTransaction(
                        impl->database.get(),
                        [&]()
                        {
                            return runForEachId(impl->database.get(), "DELETE FROM history WHERE id = ?1", ids);
                        }
                    )
                );
            }
        );
    }

    void Store::clearHistory(std::function<void(Result<void>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, onComplete = std::move(onComplete)]()
            {
                complete<void>(onComplete, Sqlite::execute(impl->database.get(), "DELETE FROM history"));
            }
        );
    }

    void Store::listSnippets(std::function<void(Result<std::vector<Snippet>>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, onComplete = std::move(onComplete)]()
            {
                complete<std::vector<Snippet>>(onComplete, selectSnippets(impl->database.get()));
            }
        );
    }

    void Store::upsertSnippet(Snippet snippet, std::function<void(Result<Snippet>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, snippet = std::move(snippet), onComplete = std::move(onComplete)]() mutable
            {
                if (snippet.id.empty())
                    snippet.id = generateId();

                complete<Snippet>(onComplete, writeSnippet(impl->database.get(), snippet));
            }
        );
    }

    void Store::deleteSnippet(std::string id, std::function<void(Result<void>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, id = std::move(id), onComplete = std::move(onComplete)]()
            {
                complete<void>(
                    onComplete, runStatement(impl->database.get(), "DELETE FROM snippets WHERE id = ?1", id)
                );
            }
        );
    }

    void Store::deleteSnippets(std::vector<std::string> ids, std::function<void(Result<void>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, ids = std::move(ids), onComplete = std::move(onComplete)]()
            {
                complete<void>(
                    onComplete,
                    inTransaction(
                        impl->database.get(),
                        [&]()
                        {
                            return runForEachId(impl->database.get(), "DELETE FROM snippets WHERE id = ?1", ids);
                        }
                    )
                );
            }
        );
    }

    void Store::bumpSnippetUse(std::string id, std::int64_t nowEpoch, std::function<void(Result<void>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, id = std::move(id), nowEpoch, onComplete = std::move(onComplete)]()
            {
                complete<void>(
                    onComplete,
                    runStatement(
                        impl->database.get(),
                        "UPDATE snippets SET uses = uses + 1, last_used = ?1 WHERE id = ?2",
                        nowEpoch,
                        id
                    ) >>=
                    gimo::and_then(
                        [&]()
                        {
                            return requireChange(impl->database.get(), "snippet", id);
                        }
                    )
                );
            }
        );
    }

    void Store::listFolders(std::function<void(Result<std::vector<SnippetFolder>>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, onComplete = std::move(onComplete)]()
            {
                complete<std::vector<SnippetFolder>>(onComplete, selectFolders(impl->database.get()));
            }
        );
    }

    void Store::upsertFolder(SnippetFolder folder, std::function<void(Result<SnippetFolder>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, folder = std::move(folder), onComplete = std::move(onComplete)]() mutable
            {
                if (folder.id.empty())
                    folder.id = generateId();

                complete<SnippetFolder>(onComplete, writeFolder(impl->database.get(), folder));
            }
        );
    }

    void Store::importSnippets(std::vector<ImportEntry> entries, std::function<void(Result<ImportSummary>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, entries = std::move(entries), onComplete = std::move(onComplete)]()
            {
                complete<ImportSummary>(
                    onComplete,
                    inTransaction(
                        impl->database.get(),
                        [&]()
                        {
                            return impl->importSnippets(entries);
                        }
                    )
                );
            }
        );
    }

    void Store::deleteFolder(std::string id, std::function<void(Result<void>)> onComplete)
    {
        boost::asio::dispatch(
            *impl_->strand,
            [impl = impl_, id = std::move(id), onComplete = std::move(onComplete)]()
            {
                complete<void>(
                    onComplete,
                    inTransaction(
                        impl->database.get(),
                        [&]()
                        {
                            return impl->deleteFolder(id);
                        }
                    )
                );
            }
        );
    }
}
