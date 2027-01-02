#pragma once

#include <persistence/element_missing_handler.hpp>
#include <persistence/reference.hpp>
#include <utility/describe.hpp>
#include <utility/traits_and_concepts/optional.hpp>
#include <utility/traits_and_concepts/variant.hpp>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace Persistence
{
    namespace Detail
    {
        /**
         * @brief Whether @p T is a std::map with string keys, as json objects of named entries are read.
         */
        template <typename T>
        struct IsStringKeyedMap : std::false_type
        {};

        template <typename ValueT, typename CompareT, typename AllocatorT>
        struct IsStringKeyedMap<std::map<std::string, ValueT, CompareT, AllocatorT>> : std::true_type
        {};

        /**
         * @brief Whether @p T is a std::vector.
         */
        template <typename T>
        struct IsVector : std::false_type
        {};

        template <typename ValueT, typename AllocatorT>
        struct IsVector<std::vector<ValueT, AllocatorT>> : std::true_type
        {};

        /**
         * @brief Whether @p T is a Referenceable, whose json holds the value next to an optional "$ref".
         */
        template <typename T>
        struct IsReferenceable : std::false_type
        {};

        template <typename T>
        struct IsReferenceable<ReferenceAndImpl<T>> : std::true_type
        {};

        template <typename T>
        void collectUnknownEnumValues(
            std::vector<UnknownEnumValue>& found,
            T const& value,
            std::vector<std::string> const& path
        );

        /**
         * @brief Adds the enum values @p value reset, if it records them, and walks into its members, the inherited
         *        ones included, so a struct that records none does not hide those of the structs it holds.
         */
        template <
            typename T,
            class Members =
                boost::describe::describe_members<T, boost::describe::mod_any_access | boost::describe::mod_inherited>>
        void collectUnknownEnumValuesOfMembers(
            std::vector<UnknownEnumValue>& found,
            T const& value,
            std::vector<std::string> const& path
        )
        {
            if constexpr (std::is_base_of_v<DefaultMissingMember, T>)
            {
                for (auto const& unknown : value.unknownEnumValues())
                {
                    auto fullPath = path;
                    fullPath.insert(fullPath.end(), unknown.path.begin(), unknown.path.end());
                    found.push_back(UnknownEnumValue{.path = std::move(fullPath), .value = unknown.value});
                }
            }
            boost::mp11::mp_for_each<Members>(
                [&](auto const& member)
                {
                    auto memberPath = path;
                    memberPath.emplace_back(member.name);
                    collectUnknownEnumValues(found, value.*member.pointer, memberPath);
                }
            );
        }

        template <typename T>
        void collectUnknownEnumValues(
            std::vector<UnknownEnumValue>& found,
            T const& value,
            std::vector<std::string> const& path
        )
        {
            if constexpr (Utility::OptionalType<T>)
            {
                if (value)
                    collectUnknownEnumValues(found, *value, path);
            }
            else if constexpr (IsStringKeyedMap<T>::value)
            {
                for (auto const& [key, element] : value)
                {
                    auto elementPath = path;
                    elementPath.push_back(key);
                    collectUnknownEnumValues(found, element, elementPath);
                }
            }
            else if constexpr (IsVector<T>::value)
            {
                for (std::size_t index = 0; index < value.size(); ++index)
                {
                    auto elementPath = path;
                    elementPath.push_back(std::to_string(index));
                    collectUnknownEnumValues(found, value[index], elementPath);
                }
            }
            else if constexpr (Utility::VariantType<T>)
            {
                std::visit(
                    [&](auto const& alternative)
                    {
                        collectUnknownEnumValues(found, alternative, path);
                    },
                    value
                );
            }
            else if constexpr (IsReferenceable<T>::value)
                collectUnknownEnumValues(found, value.value(), path);
            else if constexpr (boost::describe::has_describe_members<T>::value)
                collectUnknownEnumValuesOfMembers(found, value, path);
        }
    }

    /**
     * @brief The enum members anywhere in @p state that were reset to their defaults while reading, because their
     *        value named no enumerator.
     */
    template <typename T>
    std::vector<UnknownEnumValue> collectUnknownEnumValues(T const& state)
    {
        std::vector<UnknownEnumValue> found{};
        Detail::collectUnknownEnumValues(found, state, {});
        return found;
    }

    /**
     * @brief The json pointer of @p unknown in the config, as nlohmann::json::diff names the paths it changes.
     */
    inline nlohmann::json::json_pointer jsonPointerOf(UnknownEnumValue const& unknown)
    {
        nlohmann::json::json_pointer pointer{};
        for (auto const& key : unknown.path)
            pointer /= key;
        return pointer;
    }
}
