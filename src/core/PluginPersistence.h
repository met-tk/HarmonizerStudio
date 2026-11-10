#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <optional>

namespace Harmonizer::PluginPersistence
{
inline bool decodeState(const juce::String& encoded, juce::MemoryBlock& destination)
{
    constexpr size_t maxStateBytes = 128u * 1024u * 1024u;
    const int separator = encoded.indexOfChar('.');
    if (separator <= 0) return false;
    size_t bytes = 0;
    auto character = encoded.getCharPointer();
    for (int i = 0; i < separator; ++i)
    {
        const auto c = character.getAndAdvance();
        if (c < '0' || c > '9') return false;
        bytes = bytes * 10u + (size_t)(c - '0');
        if (bytes > maxStateBytes) return false;
    }
    const size_t characters = (bytes * 8u + 5u) / 6u;
    if ((size_t)(encoded.length() - separator - 1) != characters) return false;
    character = encoded.getCharPointer() + separator + 1;
    for (size_t i = 0; i < characters; ++i)
    {
        const auto c = character.getAndAdvance();
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
              || (c >= '0' && c <= '9') || c == '+' || c == '.')) return false;
    }
    return destination.fromBase64Encoding(encoded);
}

inline std::optional<juce::PluginDescription> readDescription(const juce::String& text)
{
    juce::PluginDescription description;
    if (auto xml = juce::parseXML(text); xml && description.loadFromXml(*xml)
        && description.pluginFormatName == "VST3" && description.isInstrument
        && juce::File::isAbsolutePath(description.fileOrIdentifier)
        && juce::File(description.fileOrIdentifier).hasFileExtension("vst3"))
        return description;
    return std::nullopt;
}

inline bool samePlugin(const juce::PluginDescription& a, const juce::PluginDescription& b)
{
    const int aId = a.uniqueId != 0 ? a.uniqueId : a.deprecatedUid;
    const int bId = b.uniqueId != 0 ? b.uniqueId : b.deprecatedUid;
    return aId != 0 && aId == bId && a.pluginFormatName == b.pluginFormatName
        && a.manufacturerName == b.manufacturerName;
}

inline std::optional<juce::PluginDescription> resolve(
    const juce::Array<juce::PluginDescription>& available, const juce::String& name,
    const juce::String& identifier, const juce::String& savedXml)
{
    const auto saved = readDescription(savedXml);
    for (const auto& candidate : available)
        if (candidate.isInstrument && identifier.isNotEmpty()
            && candidate.createIdentifierString() == identifier
            && juce::File(candidate.fileOrIdentifier).exists())
            return candidate;

    // A project remains loadable when the scan cache is cleared.
    if (saved && juce::File(saved->fileOrIdentifier).exists()) return saved;

    std::optional<juce::PluginDescription> match;
    for (const auto& candidate : available)
        if (candidate.isInstrument
            && (saved ? samePlugin(*saved, candidate)
                      : identifier.isEmpty() && candidate.name.equalsIgnoreCase(name)))
        {
            if (match) return std::nullopt; // Never restore state into an ambiguous namesake.
            match = candidate;
        }
    return match;
}
} // namespace Harmonizer::PluginPersistence
