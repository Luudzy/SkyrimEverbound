#include <ChatSanitize.h>

#include <random>
#include <regex>
#include <string>

#include <catch2/catch.hpp>

// AUD-NET-02: the server stripped tags from untrusted chat with a backtracking std::regex. The linear replacement must
// produce byte-identical output and must stay linear on adversarial input.

namespace
{
std::string RegexStrip(const std::string& acText)
{
    static const std::regex s_escapeHtml{"<[^>]+>\\s+(?=<)|<[^>]+>"};
    return std::regex_replace(acText, s_escapeHtml, "");
}
} // namespace

TEST_CASE("Chat tag stripping matches the former regex on a corpus", "[chat.sanitize]")
{
    const char* cCorpus[] = {
        "",
        "hello",
        "<b>bold</b>",
        "<b>  <i>x</i>",
        "<b>  x",
        "<b>\t\n<i>y",
        "a < b > c",
        "<>",
        "<<>>",
        "<a><b>",
        "< >",
        "<<a>",
        "x<y",
        "<script>alert(1)</script> after",
        "<img src=x onerror=alert(1)>",
        "tail <",
        "<a>   ",
        "<a> \v\f\r <b>c",
        "<a>> >",
        "Hail, Dragonborn! <3",
        "<color=red>Text</color>  <size=10> small",
    };

    for (const char* cText : cCorpus)
    {
        INFO("input: " << cText);
        REQUIRE(Chat::StripHtmlTags(cText) == RegexStrip(cText));
    }
}

TEST_CASE("Chat tag stripping matches the former regex on random inputs", "[chat.sanitize]")
{
    std::mt19937 rng(0xEB0002u);
    const char cAlphabet[] = {'<', '>', ' ', '\t', '\n', 'a', 'b', '/', '='};
    std::uniform_int_distribution<size_t> pick(0, sizeof(cAlphabet) - 1);
    std::uniform_int_distribution<size_t> length(0, 24);

    for (int iteration = 0; iteration < 20000; ++iteration)
    {
        std::string text(length(rng), ' ');
        for (auto& c : text)
            c = cAlphabet[pick(rng)];

        INFO("input: " << text);
        REQUIRE(Chat::StripHtmlTags(text) == RegexStrip(text));
    }
}

TEST_CASE("Chat tag stripping handles adversarial input linearly", "[chat.sanitize]")
{
    // Inputs that took tens of seconds (or threw error_complexity) with the regex. Correctness of the result is checked;
    // a quadratic implementation would not finish these 512 KiB inputs in any reasonable test time.
    constexpr size_t cSize = 512 * 1024;

    const std::string cOpen(cSize, '<');
    REQUIRE(Chat::StripHtmlTags(cOpen) == cOpen);

    std::string openA;
    openA.reserve(cSize);
    while (openA.size() + 2 <= cSize)
        openA += "<a";
    REQUIRE(Chat::StripHtmlTags(openA) == openA);

    std::string closedWithSpaces;
    while (closedWithSpaces.size() + 5 <= cSize)
        closedWithSpaces += "<a>  ";
    closedWithSpaces += "<";
    REQUIRE(Chat::StripHtmlTags(closedWithSpaces) == "<");
}
