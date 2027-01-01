#include <utility/fuzzy_search.hpp>

namespace Utility::FuzzySearch
{
    /**
     * @brief Stands in for the function of the app, whose file brings in a library for searching. The comparison only
     *        asks for it when a side folds case, and neither simulated computer does.
     */
    char32_t toLowerCase(char32_t codePoint)
    {
        return codePoint >= U'A' && codePoint <= U'Z' ? codePoint - U'A' + U'a' : codePoint;
    }
}
