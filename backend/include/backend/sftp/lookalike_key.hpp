#pragma once

#include <string>
#include <string_view>

/**
 * @brief The same for names that some file system may take for one: without case, marks, invisible characters, and dots
 *        and spaces at the end. Names with the same key may still be two, only the file system can tell. The short
 * names of Windows, like "LONGFI~1.TXT", are not recognized.
 */
std::string lookalikeKey(std::string_view name);
