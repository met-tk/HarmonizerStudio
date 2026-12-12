#pragma once

#include "ChordClassifier.h"
#include <algorithm>
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <unordered_set>

namespace Harmonizer
{

inline bool isUsableSingleChord(const IdentifiedChord& chord)
{
    return (chord.status == ChordRecognitionStatus::Recognized
            || chord.status == ChordRecognitionStatus::Ambiguous)
        && chord.confidence >= 0.5 && !chord.isPolychord
        && chord.fullName.isNotEmpty() && chord.containsInterval(0)
        && std::find(chord.omittedIntervals.begin(), chord.omittedIntervals.end(), 0)
            == chord.omittedIntervals.end();
}

/**
 * Materialises the exact note group an operator will leave behind. Operators
 * should identify this group for their preview instead of naming an abstract
 * pitch-class template: the actual bass, retained extensions and octave
 * placement all affect the displayed chord.
 */
inline std::vector<NoteEvent> materialiseChordPlan(
    const std::vector<NoteEvent>& source,
    const std::vector<NoteEvent>& changed,
    const std::vector<NoteEvent>& added = {},
    const std::vector<int64_t>& removedIds = {})
{
    std::vector<NoteEvent> result;
    result.reserve(source.size() + added.size());
    // Tiny chord groups are cheaper to scan. Dense selections would
    // otherwise search the full change list once per source note.
    if (source.size() > 32 && changed.size() + removedIds.size() > 8)
    {
        std::unordered_map<int64_t, const NoteEvent*> replacements;
        replacements.reserve(changed.size());
        for (const auto& note : changed) replacements.emplace(note.id, &note);
        const std::unordered_set<int64_t> removed(removedIds.begin(), removedIds.end());
        for (const auto& note : source)
        {
            if (removed.contains(note.id)) continue;
            const auto it = replacements.find(note.id);
            result.push_back(it == replacements.end() ? note : *it->second);
        }
    }
    else for (const auto& note : source)
    {
        if (std::find(removedIds.begin(), removedIds.end(), note.id) != removedIds.end())
            continue;
        const auto replacement = std::find_if(changed.begin(), changed.end(),
            [&note](const NoteEvent& candidate) { return candidate.id == note.id; });
        result.push_back(replacement == changed.end() ? note : *replacement);
    }
    result.insert(result.end(), added.begin(), added.end());
    return result;
}

inline IdentifiedChord identifyPlannedChord(
    const std::vector<NoteEvent>& source,
    const std::vector<NoteEvent>& changed,
    const std::vector<NoteEvent>& added,
    const std::vector<int64_t>& removedIds,
    int tonicPc,
    const juce::String& scaleName,
    const juce::String& tonicName = {})
{
    return ChordClassifier::identifyChord(
        materialiseChordPlan(source, changed, added, removedIds), tonicPc, scaleName,
        tonicName);
}

} // namespace Harmonizer
