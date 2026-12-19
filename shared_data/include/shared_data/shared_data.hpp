#pragma once

#include <nui/core.hpp>
#include <nlohmann/json.hpp>
#include <utility/describe.hpp>
#include <utility/visit_overloaded.hpp>
#include <utility/traits_and_concepts/optional.hpp>
#include <utility/traits_and_concepts/variant.hpp>
#include <utility/enum_string_convert.hpp>

#ifdef NUI_FRONTEND
#    include <nui/frontend/val.hpp>
#    include <nui/frontend/utility/val_conversion.hpp>
#endif

#ifdef NUI_BACKEND
#    include <boost/type_index.hpp>
#endif
#include <fmt/format.h>

namespace SharedData
{
    template <typename EnumT, typename EnumDescription = boost::describe::describe_enumerators<EnumT>>
    void to_json(nlohmann::json& j, EnumT const& e)
    {
        j = Utility::enumToString<EnumT>(e);
    }
    template <typename EnumT, typename EnumDescription = boost::describe::describe_enumerators<EnumT>>
    void from_json(nlohmann::json const& j, EnumT& e)
    {
        e = Utility::enumFromString<EnumT>(j.template get<std::string>());
    }

#ifdef NUI_FRONTEND
    template <typename EnumT, typename EnumDescription = boost::describe::describe_enumerators<EnumT>>
    void to_val(Nui::val& v, EnumT const& e)
    {
        v = Nui::val::u8string(Utility::enumToString<EnumT>(e).c_str());
    }
    template <typename EnumT, typename EnumDescription = boost::describe::describe_enumerators<EnumT>>
    void from_val(Nui::val const& v, EnumT& e)
    {
        e = Utility::enumFromString<EnumT>(v.template as<std::string>());
    }
#endif

    namespace Detail
    {
        template <typename ObjT, typename T>
        void from_json_impl(ObjT& obj, nlohmann::json const&, nlohmann::json const& j, T& value);

        template <typename ObjT, typename T>
        requires std::is_enum_v<T>
        void from_json_impl(ObjT& obj, nlohmann::json const&, nlohmann::json const& j, T& value);

        template <typename ObjT, typename T>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, std::optional<T>& value);

        template <typename ObjT, typename... Ts>
        void from_json_impl(
            ObjT& obj,
            nlohmann::json const&,
            nlohmann::json const& j,
            std::variant<std::monostate, Ts...>& value
        );

        template <typename ObjT>
        void from_json_impl(ObjT& obj, nlohmann::json const&, nlohmann::json const& j, std::chrono::seconds& value);

        template <typename ObjT>
        void
        from_json_impl(ObjT& obj, nlohmann::json const&, nlohmann::json const& j, std::chrono::milliseconds& value);

        template <typename ObjT>
        void from_json_impl(ObjT& obj, nlohmann::json const&, nlohmann::json const& j, std::filesystem::perms& value);

        /**
         * @brief Split-encoding aware overloads for 64-bit integers. They
         *        accept either the `{_u64_hi, _u64_lo}` object produced by
         *        the frontend convertToVal / the matching to_json_impl below,
         *        or a plain JSON number for legacy payloads.  This keeps the
         *        RPC wire format JSON.stringify-safe — JS has no BigInt
         *        support in JSON.stringify.
         */
        template <typename ObjT>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, std::uint64_t& value);

        template <typename ObjT>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, std::int64_t& value);

        template <typename ObjT, typename T>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, T& value)
        {
            j.get_to(value);
        }

        template <typename ObjT, typename T>
        requires std::is_enum_v<T>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, T& value)
        {
            value = Utility::enumFromString<T>(j.get<std::string>());
        }

        template <typename ObjT>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, std::chrono::seconds& value)
        {
            value = std::chrono::seconds{j.get<long long>()};
        }

        template <typename ObjT>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, std::chrono::milliseconds& value)
        {
            value = std::chrono::milliseconds{j.get<long long>()};
        }

        template <typename ObjT>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, std::filesystem::perms& value)
        {
            value = static_cast<std::filesystem::perms>(j.get<int>());
        }

        template <typename ObjT>
        void from_json_impl(ObjT&, nlohmann::json const&, nlohmann::json const& j, std::uint64_t& value)
        {
            constexpr unsigned u32BitCount = 32;
            if (j.is_object() && j.contains("_u64_hi") && j.contains("_u64_lo"))
            {
                const auto hi = static_cast<std::uint64_t>(j.at("_u64_hi").get<std::uint32_t>());
                const auto lo = static_cast<std::uint64_t>(j.at("_u64_lo").get<std::uint32_t>());
                value = (hi << u32BitCount) | lo;
                return;
            }
            j.get_to(value);
        }

        template <typename ObjT>
        void from_json_impl(ObjT& obj, nlohmann::json const& outerJ, nlohmann::json const& j, std::int64_t& value)
        {
            std::uint64_t reinterpreted = 0;
            from_json_impl(obj, outerJ, j, reinterpreted);
            value = static_cast<std::int64_t>(reinterpreted);
        }

        template <typename ObjT, typename T>
        void from_json_impl(ObjT& obj, nlohmann::json const& outerJ, nlohmann::json const& j, std::optional<T>& value)
        {
            if (!j.is_null())
            {
                T val;
                from_json_impl(obj, outerJ, j, val);
                value = std::move(val);
            }
            else
                value = std::nullopt;
        }

        template <typename ObjT, typename... Ts>
        void from_json_impl(
            ObjT& obj,
            nlohmann::json const& jParent,
            nlohmann::json const& j,
            std::variant<std::monostate, Ts...>& value
        )
        {
            // initalizes the variant based on the type info in ObjT
            obj.variantDecide(jParent);
            Utility::visitOverloaded(
                value,
                [&](std::monostate&)
                {
                    throw std::runtime_error("Cannot deserialize variant from monostate");
                },
                [&](auto& currentValue)
                {
                    using CurrentType = std::decay_t<decltype(currentValue)>;
                    currentValue = j.get<CurrentType>();
                }
            );
        }

        template <typename T>
        requires(!std::is_enum_v<T>)
        void to_json_impl(nlohmann::json& j, T const& obj);
        template <typename T>
        requires std::is_enum_v<T>
        void to_json_impl(nlohmann::json& j, T obj);
        template <typename T>
        void to_json_impl(nlohmann::json& j, std::optional<T> const& obj);
        template <typename... Ts>
        void to_json_impl(nlohmann::json& j, std::variant<std::monostate, Ts...> const& obj);
        void to_json_impl(nlohmann::json& j, std::chrono::seconds value);
        void to_json_impl(nlohmann::json& j, std::chrono::milliseconds value);
        void to_json_impl(nlohmann::json& j, std::filesystem::perms value);
        // Split-encoding for 64-bit ints — see the from_json_impl counterparts
        // for the motivation (JS JSON.stringify can't handle BigInt).
        void to_json_impl(nlohmann::json& j, std::uint64_t value);
        void to_json_impl(nlohmann::json& j, std::int64_t value);

        template <typename T>
        requires(!std::is_enum_v<T>)
        void to_json_impl(nlohmann::json& j, T const& obj)
        {
            j = obj;
        }
        template <typename T>
        requires std::is_enum_v<T>
        void to_json_impl(nlohmann::json& j, T obj)
        {
            j = Utility::enumToString<T>(obj);
        }
        inline void to_json_impl(nlohmann::json& j, std::chrono::seconds value)
        {
            j = value.count();
        }
        inline void to_json_impl(nlohmann::json& j, std::chrono::milliseconds value)
        {
            j = value.count();
        }
        inline void to_json_impl(nlohmann::json& j, std::filesystem::perms value)
        {
            j = static_cast<int>(value);
        }
        inline void to_json_impl(nlohmann::json& j, std::uint64_t value)
        {
            constexpr unsigned u32BitCount = 32;
            constexpr std::uint64_t u32Mask = 0xFFFFFFFFu;
            j = nlohmann::json::object();
            j["_u64_hi"] = static_cast<std::uint32_t>((value >> u32BitCount) & u32Mask);
            j["_u64_lo"] = static_cast<std::uint32_t>(value & u32Mask);
        }
        inline void to_json_impl(nlohmann::json& j, std::int64_t value)
        {
            to_json_impl(j, static_cast<std::uint64_t>(value));
        }
        template <typename T>
        void to_json_impl(nlohmann::json& j, std::optional<T> const& obj)
        {
            if (obj)
                Detail::to_json_impl(j, *obj);
        }
        template <typename... Ts>
        void to_json_impl(nlohmann::json& j, std::variant<std::monostate, Ts...> const& obj)
        {
            Utility::visitOverloaded(
                obj,
                [&](std::monostate)
                {
                    j = nullptr;
                },
                [&](auto const& currentValue)
                {
                    Detail::to_json_impl(j, currentValue);
                }
            );
        }
    }

    template <typename T, typename ElementT>
    void invokeElementOptionalHandler(T&, nlohmann::json&, ElementT const&, char const*)
    {
        // default is do nothing: dont serialize
    }

    template <
        typename T,
        typename ElementT,
        typename Enable = std::void_t<decltype(std::declval<T>().handleOptionalMember(
            std::declval<T&>(),
            std::declval<nlohmann::json&>(),
            std::declval<ElementT const&>(),
            std::declval<char const*>()
        ))>>
    void
    invokeElementOptionalHandler(T& obj, nlohmann::json& objectJson, ElementT const& pointerToMember, char const* name)
    {
        obj.handleOptionalMember(obj, objectJson, pointerToMember, name);
    }

    template <
        typename T,
        class Bases = boost::describe::describe_bases<T, boost::describe::mod_any_access>,
        class Members = boost::describe::describe_members<T, boost::describe::mod_any_access>,
        class Enable = std::enable_if_t<!std::is_union_v<T>>>
    void to_json(nlohmann::json& j, T const& obj)
    {
        if (j.is_null())
            j = nlohmann::json::object();

        boost::mp11::mp_for_each<Bases>(
            [&](auto&& base)
            {
                using type = typename std::decay_t<decltype(base)>::type;
                to_json(j, static_cast<type const&>(obj));
            }
        );
        boost::mp11::mp_for_each<Members>(
            [&](auto&& memAccessor)
            {
                using memberType = std::decay_t<decltype(obj.*memAccessor.pointer)>;
                if constexpr (Utility::OptionalType<memberType>)
                {
                    if (obj.*memAccessor.pointer)
                        Detail::to_json_impl(j[memAccessor.name], obj.*memAccessor.pointer);
                    else
                        invokeElementOptionalHandler(obj, j, obj.*memAccessor.pointer, memAccessor.name);
                }
                else
                    Detail::to_json_impl(j[memAccessor.name], obj.*memAccessor.pointer);
            }
        );
    }

    template <typename T, typename ElementT, typename = void>
    struct CanCallHandleMissingElementOnObject : std::false_type
    {};

    template <typename T, typename ElementT>
    struct CanCallHandleMissingElementOnObject<
        T,
        ElementT,
        std::void_t<decltype(std::declval<T>()
                .handleMissingElement(std::declval<T&>(), std::declval<ElementT&>(), std::declval<char const*>()))>>
        : std::true_type
    {};

    template <typename T, typename ElementT>
    concept HasHandleMissingElementOnObject = CanCallHandleMissingElementOnObject<T, ElementT>::value;

    template <typename T, typename ElementT>
    void invokeElementMissingHandler(T&, ElementT&, char const* memberName)
    {
#ifdef NUI_BACKEND
        throw std::runtime_error(
            fmt::format(
                "Missing required field '{}' in JSON object on type '{}'.",
                memberName,
                boost::typeindex::type_id<T>().pretty_name()
            )
        );
#else
        throw std::runtime_error(fmt::format("Missing required field '{}' in JSON object.", memberName));
#endif
    }

    template <typename T, typename ElementT>
    requires(HasHandleMissingElementOnObject<T, ElementT>)
    void invokeElementMissingHandler(T& obj, ElementT& member, char const* memberName)
    {
        obj.handleMissingElement(obj, member, memberName);
    }

    /**
     * @brief Whether @p T takes an enum member whose value names no enumerator, instead of the read failing.
     */
    template <typename T, typename ElementT>
    concept HasHandleUnknownEnumValue =
        requires(T& obj, ElementT const& element, char const* name, nlohmann::json const& value) {
            obj.handleUnknownEnumValue(obj, element, name, value);
        };

    namespace Detail
    {
        template <typename T>
        constexpr bool isDescribedEnumOrOptional =
            boost::describe::has_describe_enumerators<Utility::StripOptional_t<T>>::value;

        /**
         * @brief Whether @p value is no name of an enumerator of the enum @p MemberT holds. Null is an empty optional.
         */
        template <typename MemberT>
        bool namesNoEnumerator(nlohmann::json const& value)
        {
            if (Utility::OptionalType<MemberT> && value.is_null())
                return false;
            return !value.is_string() ||
                !Utility::tryEnumFromString<Utility::StripOptional_t<MemberT>>(value.get_ref<std::string const&>())
                     .has_value();
        }

        /**
         * @brief Reads the member @p member of @p obj from @p objectJson, which contains it. An enum value naming
         *        no enumerator goes to the handleUnknownEnumValue of @p obj if it has one, else the read throws.
         */
        template <typename T, typename MemberDescriptor>
        void readMember(T& obj, nlohmann::json const& objectJson, MemberDescriptor const& member)
        {
            using MemberType = std::decay_t<decltype(obj.*member.pointer)>;
            auto const& value = objectJson.at(member.name);
            if constexpr (
                isDescribedEnumOrOptional<MemberType> && HasHandleUnknownEnumValue<T, decltype(member.pointer)>
            )
            {
                if (namesNoEnumerator<MemberType>(value))
                {
                    obj.handleUnknownEnumValue(obj, member.pointer, member.name, value);
                    return;
                }
            }
            from_json_impl(obj, objectJson, value, obj.*member.pointer);
        }
    }

    template <
        typename T,
        class Bases = boost::describe::describe_bases<T, boost::describe::mod_any_access>,
        class Members = boost::describe::describe_members<T, boost::describe::mod_any_access>,
        class Enable = std::enable_if_t<!std::is_union_v<T>>>
    void from_json(nlohmann::json const& j, T& obj)
    {
        boost::mp11::mp_for_each<Bases>(
            [&](auto&& base)
            {
                using type = typename std::decay_t<decltype(base)>::type;
                from_json(j, static_cast<type&>(obj));
            }
        );
        boost::mp11::mp_for_each<Members>(
            [&](auto&& memAccessor)
            {
                using memberType = std::decay_t<decltype(obj.*memAccessor.pointer)>;
                if constexpr (Utility::OptionalType<memberType>)
                {
                    if (j.contains(memAccessor.name))
                        Detail::readMember(obj, j, memAccessor);
                }
                else
                {
                    if (j.contains(memAccessor.name))
                        Detail::readMember(obj, j, memAccessor);
                    else
                        invokeElementMissingHandler(obj, memAccessor.pointer, memAccessor.name);
                }
            }
        );
    }
}