#include <frontend/app_demo/command_library.hpp>
#include <frontend/app_demo/demo_data.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        nlohmann::json succeeded()
        {
            return {{"success", true}};
        }

        nlohmann::json* findById(nlohmann::json& items, nlohmann::json const& id)
        {
            const auto position = std::ranges::find_if(
                items,
                [&id](nlohmann::json const& item)
                {
                    return item.at("id") == id;
                }
            );
            return position == items.end() ? nullptr : &*position;
        }

        void removeIf(nlohmann::json& items, auto const& predicate)
        {
            auto kept = nlohmann::json::array();
            for (auto& item : items)
            {
                if (!predicate(item))
                    kept.push_back(std::move(item));
            }
            items = std::move(kept);
        }

        void removeIds(nlohmann::json& items, nlohmann::json const& ids)
        {
            removeIf(
                items,
                [&ids](nlohmann::json const& item)
                {
                    return std::ranges::find(ids, item.at("id")) != ids.end();
                }
            );
        }
    }

    CommandLibrary::CommandLibrary(std::function<std::int64_t()> clock)
        : clock_{std::move(clock)}
        , history_(commandHistory(clock_()))
        , folders_(snippetFolders())
        , snippets_(snippets())
    {}

    std::optional<nlohmann::json> CommandLibrary::call(std::string_view name, nlohmann::json const& parameters)
    {
        // Takes over an item without an id as a new one and returns it under the key it was sent with.
        const auto upsert = [this, &parameters](nlohmann::json& items, char const* key)
        {
            auto item = parameters.at(key);
            if (item.value("id", "").empty())
                item["id"] = fmt::format("{}-{}", key, nextId_++);
            if (auto* const existing = findById(items, item.at("id")); existing != nullptr)
                existing->update(item);
            else
                items.push_back(item);
            auto reply = succeeded();
            reply[key] = *findById(items, item.at("id"));
            return reply;
        };

        if (name == "listHistory")
            return nlohmann::json{{"success", true}, {"entries", sortedHistory(parameters.value("sort", "recent"))}};
        if (name == "listSnippets")
            return nlohmann::json{{"success", true}, {"snippets", snippets_}};
        if (name == "listFolders")
            return nlohmann::json{{"success", true}, {"folders", folders_}};
        if (name == "recordExecution")
            return record(parameters);
        if (name == "upsertSnippet")
            return upsert(snippets_, "snippet");
        if (name == "upsertFolder")
            return upsert(folders_, "folder");
        if (name == "importSnippets")
            return importSnippets(parameters.at("entries"));

        if (name == "setHistoryFlags")
        {
            if (auto* const entry = findById(history_, parameters.at("id")); entry != nullptr)
                entry->update(parameters);
        }
        else if (name == "deleteHistory")
            removeIds(history_, parameters.at("ids"));
        else if (name == "clearHistory")
            history_ = nlohmann::json::array();
        else if (name == "deleteSnippet")
            removeIds(snippets_, nlohmann::json::array({parameters.at("id")}));
        else if (name == "deleteSnippets")
            removeIds(snippets_, parameters.at("ids"));
        else if (name == "deleteFolder")
        {
            removeIds(folders_, nlohmann::json::array({parameters.at("id")}));
            for (auto& snippet : snippets_)
            {
                if (snippet.at("folder") == parameters.at("id"))
                    snippet["folder"] = "";
            }
        }
        else if (name == "bumpSnippetUse")
        {
            if (auto* const snippet = findById(snippets_, parameters.at("id")); snippet != nullptr)
            {
                (*snippet)["uses"] = snippet->value("uses", 0) + 1;
                (*snippet)["lastUsed"] = clock_();
            }
        }
        else
            return std::nullopt;
        return succeeded();
    }

    nlohmann::json CommandLibrary::record(nlohmann::json const& parameters)
    {
        const auto position = std::ranges::find_if(
            history_,
            [&parameters](nlohmann::json const& entry)
            {
                return entry.at("host") == parameters.at("host") && entry.at("command") == parameters.at("command");
            }
        );
        if (position != history_.end())
        {
            (*position)["lastRun"] = clock_();
            (*position)["runs"] = position->at("runs").get<int>() + 1;
            return {{"success", true}, {"entry", *position}};
        }
        history_.push_back({
            {"id", nextId_++},
            {"host", parameters.at("host")},
            {"command", parameters.at("command")},
            {"firstRun", clock_()},
            {"lastRun", clock_()},
            {"runs", 1},
            {"pinned", false},
            {"favorite", false},
        });
        return {{"success", true}, {"entry", history_.back()}};
    }

    nlohmann::json CommandLibrary::sortedHistory(std::string const& order) const
    {
        auto entries = history_.get<std::vector<nlohmann::json>>();
        if (order == "name")
        {
            std::ranges::stable_sort(
                entries,
                {},
                [](nlohmann::json const& entry)
                {
                    return entry.at("command").get<std::string>();
                }
            );
            return entries;
        }
        const std::string key{order == "recent" ? "lastRun" : "runs"};
        std::ranges::stable_sort(
            entries,
            std::ranges::greater{},
            [&key](nlohmann::json const& entry)
            {
                return entry.at(key).get<std::int64_t>();
            }
        );
        return entries;
    }

    nlohmann::json CommandLibrary::importSnippets(nlohmann::json const& entries)
    {
        std::size_t foldersCreated = 0u;
        std::size_t replaced = 0u;
        for (auto const& entry : entries)
        {
            const auto folderName = entry.value("folder", "");
            auto folderId = entry.value("folderId", "");
            for (auto const& folder : folders_)
            {
                if (folderId.empty() && folder.at("name") == folderName)
                    folderId = folder.at("id");
            }
            if (folderId.empty() && !folderName.empty())
            {
                folderId = fmt::format("folder-{}", nextId_++);
                folders_.push_back(
                    {{"id", folderId}, {"name", folderName}, {"icon", ""}, {"position", folders_.size()}}
                );
                ++foldersCreated;
            }
            nlohmann::json snippet{
                {"name", entry.at("name")},
                {"command", entry.at("command")},
                {"folder", folderId},
                {"tags", entry.value("tags", nlohmann::json::array())},
                {"danger", entry.value("danger", "")},
                {"favorite", entry.value("favorite", false)},
            };
            if (auto* const replacedSnippet = findById(snippets_, entry.value("replaces", ""));
                replacedSnippet != nullptr)
            {
                replacedSnippet->update(snippet);
                ++replaced;
                continue;
            }
            snippet["id"] = fmt::format("snippet-{}", nextId_++);
            snippet["uses"] = 0;
            snippet["lastUsed"] = 0;
            snippets_.push_back(std::move(snippet));
        }
        return {
            {"success", true},
            {"added", entries.size() - replaced},
            {"replaced", replaced},
            {"foldersCreated", foldersCreated},
        };
    }
}
