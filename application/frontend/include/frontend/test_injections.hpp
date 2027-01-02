#pragma once

// What the system tests need inside the frontend: attributes they find elements and read state by, independent of
// classes and styles. All of it exists only in a build with NUI_SFTP_TEST_INJECTIONS, in every other build the macros
// expand to nothing.
//
// The attribute macros bring their own comma, so none follows them and they work at any place of an attribute list:
//     div{TEST_ID("settings") TEST_ATTRIBUTE("open", isOpen) class_ = "settings-page"}

#ifdef NUI_SFTP_TEST_INJECTIONS
#    include <nui/frontend/attributes.hpp>

/**
 * @brief The attribute data-test-<name>.
 *
 * @param name A string literal.
 * @param ... The value, anything a Nui attribute takes: a text, an Observed, a generator.
 */
#    define TEST_ATTRIBUTE(name, ...) Nui::Attributes::AttributeFactory{"data-test-" name} = __VA_ARGS__,

/**
 * @brief Code that only a test build has, for state that exists for a test attribute alone.
 *
 * @param ... Declarations or statements.
 */
#    define TEST_ONLY(...) __VA_ARGS__
#else
#    define TEST_ATTRIBUTE(name, ...)
#    define TEST_ONLY(...)
#endif

/**
 * @brief The attribute data-test-id, which names an element for the tests.
 *
 * @param value The name, unique among what is on the page at the same time or within its parent with a test id.
 */
#define TEST_ID(value) TEST_ATTRIBUTE("id", value)
