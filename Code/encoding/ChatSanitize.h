#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace Chat
{
// Largest chat or dialogue text the server relays (AUD-NET-02 / EVB-REV-NET0205-01 N1). The text is broadcast to every
// player or party member, so an unbounded line could fill each recipient's transport send buffer and make it drop the
// reliable messages behind it. Skyrim dialogue lines and chat are far shorter; longer requests are dropped.
constexpr size_t kMaxRelayedTextBytes = 4096;

[[nodiscard]] constexpr bool IsRelayableLength(const size_t aBytes) noexcept
{
    return aBytes <= kMaxRelayedTextBytes;
}

// Largest player name the server keeps (EVB-REV-NET0304-01 F1). The client-supplied username is otherwise bounded only
// by the authentication packet size, and it is relayed with every chat line and in NotifyPlayerJoined/NotifyPlayerLeft
// and party lists, which would bypass kMaxRelayedTextBytes. Skyrim character names are far shorter.
constexpr size_t kMaxPlayerNameBytes = 128;

// Length of the longest prefix of acText that is at most aMaxBytes long and does not end inside a UTF-8 sequence.
// Invalid UTF-8 only makes the prefix shorter; the result never exceeds aMaxBytes.
[[nodiscard]] constexpr size_t Utf8PrefixLength(const std::string_view acText, const size_t aMaxBytes) noexcept
{
    if (acText.size() <= aMaxBytes)
        return acText.size();

    size_t length = aMaxBytes;
    // acText[length] is the first byte left out; while it is a continuation byte the cut would split a sequence.
    while (length > 0 && (static_cast<unsigned char>(acText[length]) & 0xC0u) == 0x80u)
        --length;
    return length;
}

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
