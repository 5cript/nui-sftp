#pragma once

#include <utility/describe.hpp>

#include <nlohmann/json.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace Persistence
{
    /**
     * @brief A member of an enum type whose value in the config names no enumerator of this version.
     */
    struct UnknownEnumValue
    {
        /**
         * @brief The json keys from the config root, or from the object holding the member while it is recorded.
         */
        std::vector<std::string> path{};

        /**
         * @brief The value as the config wrote it, as json text.
         */
        std::string value{};
    };

    /**
     * @brief Gives the members a config misses their defaults and reports them, except the members the derived type
     *        lists in a static `silentlyDefaulted`: those a version added with a complete default, which every config
     *        of an earlier version misses.
     */
    struct DefaultMissingMember
    {
        template <typename DerivedType, typename ElementT>
        void handleMissingElement(DerivedType& derived, ElementT& element, char const* name)
        {
            derived.*element = DerivedType{}.*element;
            if constexpr (requires { DerivedType::silentlyDefaulted; })
            {
                if (std::ranges::find(DerivedType::silentlyDefaulted, std::string_view{name}) !=
                    std::ranges::end(DerivedType::silentlyDefaulted))
                    return;
            }
            defaultedMissingMembers_.emplace_back(name);
        }

        /**
         * @brief Gives an enum member whose value names no enumerator its default and records it, so one setting of
         *        a newer version or a typo does not fail the whole config.
         */
        template <typename DerivedType, typename ElementT>
        void handleUnknownEnumValue(
            DerivedType& derived,
            ElementT const& element,
            char const* name,
            nlohmann::json const& value
        )
        {
            derived.*element = DerivedType{}.*element;
            unknownEnumValues_.push_back(UnknownEnumValue{.path = {name}, .value = value.dump()});
        }

        /**
         * @brief The enum members of this object that handleUnknownEnumValue reset, without those of nested objects.
         */
        std::vector<UnknownEnumValue> const& unknownEnumValues() const
        {
            return unknownEnumValues_;
        }

        template <typename DerivedT, typename ElementT>
        void handleOptionalMember(DerivedT&, nlohmann::json&, ElementT const&, char const*)
        {
            // Do nothing by default:
            // json[name] = self.*element;
        }

        std::vector<std::string> const& defaultedMissingMembers() const
        {
            return defaultedMissingMembers_;
        }

        template <typename DerivedType>
        std::vector<std::string> collectMissingMembers(DerivedType& derived) const
        {
            std::vector<std::string> missingMembers;
            collectMissingMembers(missingMembers, derived, "");
            return missingMembers;
        }

        template <
            typename DerivedType,
            class Bases = boost::describe::describe_bases<DerivedType, boost::describe::mod_any_access>,
            class Members = boost::describe::describe_members<DerivedType, boost::describe::mod_any_access>>
        void collectMissingMembers(
            std::vector<std::string>& missingMembers,
            DerivedType& derived,
            std::string const& nameAccum
        ) const
        {
            boost::mp11::mp_for_each<Bases>(
                [&](auto&& base)
                {
                    using type = typename std::decay_t<decltype(base)>::type;
                    collectMissingMembers(nameAccum, missingMembers, static_cast<type&>(derived));
                }
            );

            auto formatter = [&]() -> std::function<std::string(std::string const&)>
            {
                if (nameAccum.empty())
                    return [&](std::string const& memberName)
                    {
                        return memberName;
                    };
                else
                    return [&](std::string const& memberName)
                    {
                        return fmt::format("{}.{}", nameAccum, memberName);
                    };
            }();

            auto missing = defaultedMissingMembers();
            std::transform(missing.begin(), missing.end(), std::back_inserter(missingMembers), formatter);

            boost::mp11::mp_for_each<Members>(
                [&](auto&& memAccessor)
                {
                    using memberType = std::decay_t<decltype(derived.*memAccessor.pointer)>;
                    if constexpr (std::is_base_of_v<DefaultMissingMember, memberType>)
                    {
                        (derived.*memAccessor.pointer)
                            .collectMissingMembers(
                                missingMembers,
                                derived.*memAccessor.pointer,
                                nameAccum.empty() ? memAccessor.name : fmt::format("{}.{}", nameAccum, memAccessor.name)
                            );
                    }
                }
            );
        }

      private:
        std::vector<std::string> defaultedMissingMembers_;
        std::vector<UnknownEnumValue> unknownEnumValues_;
    };
}