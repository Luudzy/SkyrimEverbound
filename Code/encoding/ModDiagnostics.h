#pragma once

#include <Structs/Mods.h>
#include <TiltedCore/Stl.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ModDiagnostics
{

constexpr size_t kMaxLogPreviewEntries = 16;
constexpr size_t kMaxLogPreviewBytes = 512;
// Keeps kModsMismatch responses well under GNS's 512 KiB uncompressed limit even for long filenames.
constexpr size_t kMaxMismatchWireBytes = 256 * 1024;
constexpr size_t kPerEntryWireOverheadBytes = 6;

inline char AsciiToLower(const char aCh) noexcept
{
    if (aCh >= 'A' && aCh <= 'Z')
        return static_cast<char>(aCh - 'A' + 'a');
    return aCh;
}

inline TiltedPhoques::String ToAsciiLower(const std::string_view acInput)
{
    TiltedPhoques::String lowered;
    lowered.reserve(acInput.size());
    for (const char ch : acInput)
        lowered.push_back(AsciiToLower(ch));
    return lowered;
}

inline bool AsciiEqualsIgnoreCase(const std::string_view acLhs, const std::string_view acRhs) noexcept
{
    if (acLhs.size() != acRhs.size())
        return false;

    for (size_t i = 0; i < acLhs.size(); ++i)
    {
        if (AsciiToLower(acLhs[i]) != AsciiToLower(acRhs[i]))
            return false;
    }
    return true;
}

// Normalizes plugin filenames to ASCII lowercase so peers whose Windows/VFS casing differs
// (e.g. "Skyrim.esm" vs "skyrim.esm") always receive the exact same server ModId.
template <typename TMap, typename TEntryFactory>
inline uint32_t RegisterNormalizedPlugin(TMap& aMap, uint32_t& aSeed, const std::string_view acFilename, TEntryFactory&& aMakeEntry) noexcept
{
    TiltedPhoques::String key = ToAsciiLower(acFilename);
    const auto itor = aMap.find(key);
    if (itor != std::end(aMap))
    {
        itor.value().refCount++;
        return itor->second.id;
    }

    const uint32_t cId = aSeed++;
    aMap.emplace(std::move(key), aMakeEntry(cId));
    return cId;
}

struct PolicyMismatchReport
{
    TiltedPhoques::Vector<Mods::Entry> MissingOnClient;
    TiltedPhoques::Vector<Mods::Entry> ExtraOnClient;
    TiltedPhoques::Vector<Mods::Entry> WireEntries;
    size_t TruncatedCount{0};

    [[nodiscard]] bool HasMismatch() const noexcept
    {
        return !MissingOnClient.empty() || !ExtraOnClient.empty();
    }
};

inline PolicyMismatchReport ComputeModPolicyMismatch(const TiltedPhoques::Vector<TiltedPhoques::String>& acServerMods,
                                                     const TiltedPhoques::Vector<Mods::Entry>& acClientMods,
                                                     const size_t aMaxWireEntries = Mods::kMaxEntries,
                                                     const size_t aMaxWireBytes = kMaxMismatchWireBytes)
{
    PolicyMismatchReport report;

    TiltedPhoques::Set<TiltedPhoques::String> serverSet;
    serverSet.reserve(acServerMods.size());
    for (const auto& serverMod : acServerMods)
        serverSet.insert(ToAsciiLower(std::string_view(serverMod.c_str(), serverMod.size())));

    TiltedPhoques::Set<TiltedPhoques::String> clientSet;
    clientSet.reserve(acClientMods.size());
    TiltedPhoques::Set<TiltedPhoques::String> seenExtra;
    for (const Mods::Entry& mod : acClientMods)
    {
        TiltedPhoques::String lowered = ToAsciiLower(std::string_view(mod.Filename.c_str(), mod.Filename.size()));
        clientSet.insert(lowered);
        if (serverSet.find(lowered) == serverSet.end() && seenExtra.insert(std::move(lowered)).second)
        {
            Mods::Entry extraEntry = mod;
            // UI classifies Id == 0 as "install" (missing) and Id != 0 as "remove" (extra).
            // Extra lite plugins at FE 000 have Id == 0 on the wire, so rewrite to non-zero sentinel 1.
            if (extraEntry.Id == 0)
                extraEntry.Id = 1;
            report.ExtraOnClient.push_back(std::move(extraEntry));
        }
    }

    TiltedPhoques::Set<TiltedPhoques::String> seenMissing;
    for (const auto& serverMod : acServerMods)
    {
        TiltedPhoques::String lowered = ToAsciiLower(std::string_view(serverMod.c_str(), serverMod.size()));
        if (clientSet.find(lowered) == clientSet.end() && seenMissing.insert(std::move(lowered)).second)
        {
            Mods::Entry missingEntry{};
            missingEntry.Filename = serverMod;
            missingEntry.Id = 0;
            missingEntry.IsLite = false;
            report.MissingOnClient.push_back(std::move(missingEntry));
        }
    }

    const size_t cTotal = report.MissingOnClient.size() + report.ExtraOnClient.size();
    const size_t cEntryCap = std::min(aMaxWireEntries, Mods::kMaxEntries);
    report.WireEntries.reserve(std::min(cTotal, cEntryCap));

    size_t usedBytes = 0;
    const auto cTryAppend = [&](const Mods::Entry& acEntry) {
        if (report.WireEntries.size() >= cEntryCap)
        {
            ++report.TruncatedCount;
            return;
        }
        const size_t cEstBytes = acEntry.Filename.size() + kPerEntryWireOverheadBytes;
        if (usedBytes + cEstBytes > aMaxWireBytes)
        {
            ++report.TruncatedCount;
            return;
        }
        usedBytes += cEstBytes;
        report.WireEntries.push_back(acEntry);
    };

    for (const auto& mod : report.MissingOnClient)
        cTryAppend(mod);
    for (const auto& mod : report.ExtraOnClient)
        cTryAppend(mod);

    return report;
}

struct PeerModDiff
{
    TiltedPhoques::Vector<TiltedPhoques::String> OnlyOnJoining;
    TiltedPhoques::Vector<TiltedPhoques::String> MissingOnJoining;

    [[nodiscard]] bool HasMismatch() const noexcept
    {
        return !OnlyOnJoining.empty() || !MissingOnJoining.empty();
    }
};

inline PeerModDiff ComputePeerModDiff(const TiltedPhoques::Vector<TiltedPhoques::String>& acBaselineMods,
                                      const TiltedPhoques::Vector<TiltedPhoques::String>& acJoiningMods)
{
    PeerModDiff diff;

    TiltedPhoques::Set<TiltedPhoques::String> baselineSet;
    baselineSet.reserve(acBaselineMods.size());
    for (const auto& mod : acBaselineMods)
        baselineSet.insert(ToAsciiLower(std::string_view(mod.c_str(), mod.size())));

    TiltedPhoques::Set<TiltedPhoques::String> joiningSet;
    joiningSet.reserve(acJoiningMods.size());
    TiltedPhoques::Set<TiltedPhoques::String> seenExtra;
    for (const auto& mod : acJoiningMods)
    {
        TiltedPhoques::String lowered = ToAsciiLower(std::string_view(mod.c_str(), mod.size()));
        joiningSet.insert(lowered);
        if (baselineSet.find(lowered) == baselineSet.end() && seenExtra.insert(std::move(lowered)).second)
            diff.OnlyOnJoining.push_back(mod);
    }

    TiltedPhoques::Set<TiltedPhoques::String> seenMissing;
    for (const auto& mod : acBaselineMods)
    {
        TiltedPhoques::String lowered = ToAsciiLower(std::string_view(mod.c_str(), mod.size()));
        if (joiningSet.find(lowered) == joiningSet.end() && seenMissing.insert(std::move(lowered)).second)
            diff.MissingOnJoining.push_back(mod);
    }

    return diff;
}

inline TiltedPhoques::String SanitizeLogToken(const std::string_view acInput, const size_t aMaxBytes = 128)
{
    TiltedPhoques::String out;
    out.reserve(std::min(acInput.size(), aMaxBytes));
    for (const unsigned char ch : acInput)
    {
        if (ch < 0x20 || ch == 0x7F)
            continue;
        if (out.size() >= aMaxBytes)
        {
            out += "...";
            break;
        }
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

inline TiltedPhoques::String FormatPluginNamesPreview(const TiltedPhoques::Vector<TiltedPhoques::String>& acMods,
                                                      const size_t aMaxItems = kMaxLogPreviewEntries,
                                                      const size_t aMaxBytes = kMaxLogPreviewBytes)
{
    TiltedPhoques::String out;
    size_t shown = 0;
    const size_t cLimit = std::min(acMods.size(), aMaxItems);
    for (size_t i = 0; i < cLimit; ++i)
    {
        const TiltedPhoques::String cToken = SanitizeLogToken(std::string_view(acMods[i].c_str(), acMods[i].size()));
        const size_t cSep = shown > 0 ? 2u : 0u;
        if (shown > 0 && out.size() + cSep + cToken.size() > aMaxBytes)
            break;
        if (cSep > 0)
            out += ", ";
        out += cToken;
        ++shown;
    }
    if (acMods.size() > shown)
    {
        if (!out.empty())
            out += ", ";
        out += "... (+";
        out += std::to_string(acMods.size() - shown).c_str();
        out += " more)";
    }
    return out;
}

inline TiltedPhoques::String FormatModEntriesPreview(const TiltedPhoques::Vector<Mods::Entry>& acMods,
                                                     const size_t aMaxItems = kMaxLogPreviewEntries,
                                                     const size_t aMaxBytes = kMaxLogPreviewBytes)
{
    TiltedPhoques::String out;
    size_t shown = 0;
    const size_t cLimit = std::min(acMods.size(), aMaxItems);
    for (size_t i = 0; i < cLimit; ++i)
    {
        const TiltedPhoques::String cToken = SanitizeLogToken(std::string_view(acMods[i].Filename.c_str(), acMods[i].Filename.size()));
        const size_t cSep = shown > 0 ? 2u : 0u;
        if (shown > 0 && out.size() + cSep + cToken.size() > aMaxBytes)
            break;
        if (cSep > 0)
            out += ", ";
        out += cToken;
        ++shown;
    }
    if (acMods.size() > shown)
    {
        if (!out.empty())
            out += ", ";
        out += "... (+";
        out += std::to_string(acMods.size() - shown).c_str();
        out += " more)";
    }
    return out;
}

inline TiltedPhoques::String EscapeJsonString(const std::string_view acInput)
{
    TiltedPhoques::String escaped;
    escaped.reserve(acInput.size());
    for (const unsigned char ch : acInput)
    {
        if (ch == '"' || ch == '\\')
        {
            escaped.push_back('\\');
            escaped.push_back(static_cast<char>(ch));
        }
        else if (ch >= 0x20)
        {
            escaped.push_back(static_cast<char>(ch));
        }
    }
    return escaped;
}

} // namespace ModDiagnostics
