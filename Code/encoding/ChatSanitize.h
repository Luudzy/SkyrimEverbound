#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace Chat
{
// Removes HTML-like tags from untrusted chat, dialogue and player-name text in one linear pass.
//
// It produces exactly what std::regex_replace(acText, std::regex{"<[^>]+>\\s+(?=<)|<[^>]+>"}, "") produced before
// (AUD-NET-02): a tag is '<', at least one character other than '>', then '>'. When the whitespace run after a tag
// is followed by '<', that run is removed with the tag. The regex backtracked over every '<' without a closing '>',
// which made long inputs quadratic (tens of seconds on the server update thread) or made newer MSVC runtimes throw
// regex_error(error_complexity) inside noexcept handlers.
[[nodiscard]] inline bool IsRegexSpace(const char acChar) noexcept
{
    return acChar == ' ' || acChar == '\t' || acChar == '\n' || acChar == '\v' || acChar == '\f' || acChar == '\r';
}

template <class TString = std::string> [[nodiscard]] TString StripHtmlTags(const std::string_view acText)
{
    TString result;
    result.reserve(acText.size());

    const size_t cSize = acText.size();
    // Position of the first '>' at or after the current search start; the search start only moves forward,
    // so the total scanning work stays linear.
    size_t nextClose = 0;
    size_t i = 0;
    while (i < cSize)
    {
        if (acText[i] == '<' && i + 1 < cSize && acText[i + 1] != '>')
        {
            if (nextClose < i + 2)
            {
                nextClose = acText.find('>', i + 2);
                if (nextClose == std::string_view::npos)
                    nextClose = cSize;
            }

            if (nextClose < cSize)
            {
                size_t end = nextClose + 1;

                size_t whitespaceEnd = end;
                while (whitespaceEnd < cSize && IsRegexSpace(acText[whitespaceEnd]))
                    ++whitespaceEnd;
                if (whitespaceEnd > end && whitespaceEnd < cSize && acText[whitespaceEnd] == '<')
                    end = whitespaceEnd;

                i = end;
                continue;
            }
        }

        result.push_back(acText[i]);
        ++i;
    }

    return result;
}
} // namespace Chat
