
#include <Components.h>
#include <ModDiagnostics.h>
#include <es_loader/ESLoader.h>

uint32_t ModsComponent::AddStandard(const String& acpFilename) noexcept
{
    return ModDiagnostics::RegisterNormalizedPlugin(
        m_standardMods, m_seed, std::string_view(acpFilename.c_str(), acpFilename.size()),
        [](const uint32_t aId) { return Entry{aId, 1}; });
}

uint32_t ModsComponent::AddLite(const String& acpFilename) noexcept
{
    return ModDiagnostics::RegisterNormalizedPlugin(
        m_liteMods, m_seed, std::string_view(acpFilename.c_str(), acpFilename.size()),
        [](const uint32_t aId) { return Entry{aId, 1}; });
}

void ModsComponent::AddServerMod(const ESLoader::PluginData& acData)
{
    // kind of a hack since we want to store both, so we take the two byte value
    m_serverMods.emplace(acData.m_filename, Entry{acData.m_liteId, 1});
}

bool ModsComponent::IsInstalled(const String& acpFilename) const noexcept
{
    const std::string_view cTarget(acpFilename.c_str(), acpFilename.size());
    auto it = std::find_if(m_serverMods.begin(), m_serverMods.end(), [&](const TModList::value_type& aEntry) {
        return ModDiagnostics::AsciiEqualsIgnoreCase(std::string_view(aEntry.first.c_str(), aEntry.first.size()), cTarget);
    });

    return it != m_serverMods.end();
}
