#include "NoteEditOperations.h"
#include "HarmonyGrouping.h"
#include "UndoActions.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

namespace Harmonizer
{
namespace
{

bool canEditActiveClip(TrackModel& tracks, const Track*& outTrack, const MidiClip*& outClip)
{
    outTrack = tracks.getActiveInstrumentTrack();
    outClip = tracks.getActiveClip();
    return outTrack != nullptr && outTrack->getType() == TrackType::Instrument
        && !outTrack->isLocked() && outClip != nullptr;
}

bool commitEditedNotes(MidiModel& model, TrackModel& tracks, juce::UndoManager& undo,
                       const std::vector<NoteEvent>& before,
                       const std::vector<NoteEvent>& after,
                       const juce::String& actionName)
{
    return UndoActionHelper::performAtomic(&undo,
        new ModifyClipNotesUndoAction(model, tracks, tracks.getActiveTrackId(),
                                      tracks.getActiveClipId(), before, after), actionName);
}

std::vector<int> collectScalePitches(const KeyLayout& layout)
{
    std::vector<int> pitches;
    pitches.reserve(80);
    for (int p = 0; p < 128; ++p)
        if (layout.isInScale(p))
            pitches.push_back(p);
    return pitches;
}

} // namespace

bool NoteEditOperations::transposeSelectedOctave(MidiModel& model, TrackModel& tracks,
                                                   juce::UndoManager& undo, int direction)
{
    if (direction != 1 && direction != -1)
        return false;
    const Track* track = nullptr;
    const MidiClip* clip = nullptr;
    if (!canEditActiveClip(tracks, track, clip))
        return false;

    const auto before = model.getNotes();
    auto after = before;
    bool selected = false;
    const int offset = direction * 12;
    for (auto& note : after)
    {
        if (!note.isSelected) continue;
        selected = true;
        if (note.pitch + offset < 0 || note.pitch + offset > 127)
            return false;
        note.pitch += offset;
    }
    if (!selected) return false;

    const auto actionName = direction > 0 ? "Transpose Selected Notes Up an Octave"
                                          : "Transpose Selected Notes Down an Octave";
    return commitEditedNotes(model, tracks, undo, before, after, actionName);
}

bool NoteEditOperations::transposeSelectedSemitone(MidiModel& model, TrackModel& tracks,
                                                     juce::UndoManager& undo, int semitones)
{
    if (semitones == 0)
        return false;
    const Track* track = nullptr;
    const MidiClip* clip = nullptr;
    if (!canEditActiveClip(tracks, track, clip))
        return false;

    const auto before = model.getNotes();
    auto after = before;
    bool selected = false;
    for (auto& note : after)
    {
        if (!note.isSelected) continue;
        selected = true;
        if (note.pitch + semitones < 0 || note.pitch + semitones > 127)
            return false;
        note.pitch += semitones;
    }
    if (!selected) return false;

    const auto actionName = semitones > 0 ? "Transpose Selected Notes Up"
                                          : "Transpose Selected Notes Down";
    return commitEditedNotes(model, tracks, undo, before, after, actionName);
}

bool NoteEditOperations::transposeSelectedInScale(MidiModel& model, TrackModel& tracks,
                                                    juce::UndoManager& undo, int scaleSteps)
{
    if (scaleSteps == 0)
        return false;
    const Track* track = nullptr;
    const MidiClip* clip = nullptr;
    if (!canEditActiveClip(tracks, track, clip))
        return false;

    const auto before = model.getNotes();
    auto after = before;
    bool selected = false;
    bool changed = false;

    for (auto& note : after)
    {
        if (!note.isSelected) continue;
        selected = true;
        const auto layout = model.getEffectiveLayoutAtBeat(note.startBeat, &tracks);
        const auto scalePitches = collectScalePitches(layout);
        if (scalePitches.empty())
            return false;

        int targetIndex = -1;
        if (scaleSteps > 0)
        {
            auto it = std::lower_bound(scalePitches.begin(), scalePitches.end(), note.pitch);
            if (it == scalePitches.end())
                return false;
            const int baseIdx = (int)std::distance(scalePitches.begin(), it);
            targetIndex = (*it == note.pitch)
                ? baseIdx + scaleSteps
                : baseIdx + (scaleSteps - 1);
        }
        else
        {
            const int downSteps = -scaleSteps;
            auto it = std::upper_bound(scalePitches.begin(), scalePitches.end(), note.pitch);
            if (it == scalePitches.begin())
                return false;
            --it;
            const int baseIdx = (int)std::distance(scalePitches.begin(), it);
            targetIndex = (*it == note.pitch)
                ? baseIdx - downSteps
                : baseIdx - (downSteps - 1);
        }

        if (targetIndex < 0 || targetIndex >= (int)scalePitches.size())
            return false;
        if (note.pitch != scalePitches[(size_t)targetIndex])
        {
            note.pitch = scalePitches[(size_t)targetIndex];
            changed = true;
        }
    }

    if (!selected || !changed)
        return false;

    const auto actionName = scaleSteps > 0 ? "Scale Transpose Up"
                                           : "Scale Transpose Down";
    return commitEditedNotes(model, tracks, undo, before, after, actionName);
}

bool NoteEditOperations::quantizeSelectedNotes(MidiModel& model, TrackModel& tracks,
                                                 juce::UndoManager& undo)
{
    const Track* track = nullptr;
    const MidiClip* clip = nullptr;
    if (!canEditActiveClip(tracks, track, clip))
        return false;

    const double clipStart = clip->startBeat;
    const double clipEnd = clip->startBeat + clip->lengthBeats;
    const auto before = model.getNotes();
    auto after = before;
    bool changed = false;

    for (auto& note : after)
    {
        if (!note.isSelected) continue;
        const double maxStart = std::max(clipStart, clipEnd - 0.03125);
        const double quantized = std::clamp(model.quantizeBeat(note.startBeat, &tracks), clipStart, maxStart);
        const double clampedLen = std::min(note.lengthBeats, std::max(0.03125, clipEnd - quantized));
        if (std::abs(quantized - note.startBeat) > 1e-6
            || std::abs(clampedLen - note.lengthBeats) > 1e-6)
        {
            note.startBeat = quantized;
            note.lengthBeats = clampedLen;
            changed = true;
        }
    }

    if (!changed)
        return false;
    return commitEditedNotes(model, tracks, undo, before, after, "Quantize Selected Notes");
}

bool NoteEditOperations::legatoSelectedNotes(MidiModel& model, TrackModel& tracks,
                                               juce::UndoManager& undo)
{
    const Track* track = nullptr;
    const MidiClip* clip = nullptr;
    if (!canEditActiveClip(tracks, track, clip))
        return false;

    const double clipEnd = clip->startBeat + clip->lengthBeats;
    const auto before = model.getNotes();
    auto after = before;

    std::vector<size_t> selectedIndices;
    for (size_t i = 0; i < after.size(); ++i)
        if (after[i].isSelected)
            selectedIndices.push_back(i);
    if (selectedIndices.empty())
        return false;

    std::sort(selectedIndices.begin(), selectedIndices.end(), [&after](size_t a, size_t b) {
        if (after[a].startBeat != after[b].startBeat)
            return after[a].startBeat < after[b].startBeat;
        if (after[a].pitch != after[b].pitch)
            return after[a].pitch < after[b].pitch;
        return after[a].id < after[b].id;
    });

    constexpr double onsetTolerance = 0.05;
    std::vector<std::vector<size_t>> groups;
    for (size_t idx : selectedIndices)
    {
        if (groups.empty()
            || after[idx].startBeat - after[groups.back().front()].startBeat > onsetTolerance)
            groups.emplace_back();
        groups.back().push_back(idx);
    }

    bool changed = false;
    if (groups.size() == 1)
    {
        double maxEnd = 0.0;
        for (size_t idx : groups.front())
            maxEnd = std::max(maxEnd, after[idx].startBeat + after[idx].lengthBeats);
        maxEnd = std::min(clipEnd, maxEnd);
        for (size_t idx : groups.front())
        {
            const double newLen = std::min(std::max(0.0625, maxEnd - after[idx].startBeat),
                                           std::max(0.0625, clipEnd - after[idx].startBeat));
            if (std::abs(newLen - after[idx].lengthBeats) > 1e-6)
            {
                after[idx].lengthBeats = newLen;
                changed = true;
            }
        }
    }
    else
    {
        for (size_t g = 0; g + 1 < groups.size(); ++g)
        {
            const double nextStart = std::min(clipEnd, after[groups[g + 1].front()].startBeat);
            for (size_t idx : groups[g])
            {
                const double targetLen = std::max(0.0625, nextStart - after[idx].startBeat);
                const double clampedLen = std::min(targetLen,
                    std::max(0.0625, clipEnd - after[idx].startBeat));
                if (std::abs(clampedLen - after[idx].lengthBeats) > 1e-6)
                {
                    after[idx].lengthBeats = clampedLen;
                    changed = true;
                }
            }
        }
    }

    if (!changed)
        return false;
    return commitEditedNotes(model, tracks, undo, before, after, "Legato Selected Notes");
}

bool NoteEditOperations::strumSelectedChord(MidiModel& model, TrackModel& tracks,
                                              juce::UndoManager& undo,
                                              double stepBeats, bool upwards)
{
    if (stepBeats <= 0.0)
        return false;
    const Track* track = nullptr;
    const MidiClip* clip = nullptr;
    if (!canEditActiveClip(tracks, track, clip))
        return false;

    const double clipEnd = clip->startBeat + clip->lengthBeats;
    const auto before = model.getNotes();
    auto after = before;
    std::vector<NoteEvent> selected;
    for (const auto& n : after)
        if (n.isSelected) selected.push_back(n);
    if (selected.size() < 2)
        return false;

    std::map<int64_t, size_t> indexById;
    for (size_t i = 0; i < after.size(); ++i)
        indexById[after[i].id] = i;

    bool changed = false;
    for (auto group : groupSelectedHarmonyNotes(selected, tracks))
    {
        std::set<int> distinctPcs;
        for (const auto& n : group) distinctPcs.insert(n.pitch);
        if (distinctPcs.size() < 2)
            continue;

        double baseStart = group.front().startBeat;
        for (const auto& n : group)
            baseStart = std::min(baseStart, n.startBeat);

        std::sort(group.begin(), group.end(), [upwards](const NoteEvent& a, const NoteEvent& b) {
            if (a.pitch != b.pitch)
                return upwards ? (a.pitch < b.pitch) : (a.pitch > b.pitch);
            return a.id < b.id;
        });

        for (size_t rank = 0; rank < group.size(); ++rank)
        {
            const auto& src = group[rank];
            auto it = indexById.find(src.id);
            if (it == indexById.end()) continue;
            auto& dst = after[it->second];

            const double origEnd = std::min(clipEnd, src.startBeat + src.lengthBeats);
            const double maxStart = std::max(baseStart, origEnd - 0.0625);
            const double newStart = std::min(maxStart, baseStart + (double)rank * stepBeats);
            const double newLen = std::max(0.0625, origEnd - newStart);
            if (std::abs(newStart - dst.startBeat) > 1e-6
                || std::abs(newLen - dst.lengthBeats) > 1e-6)
            {
                dst.startBeat = newStart;
                dst.lengthBeats = newLen;
                changed = true;
            }
        }
    }

    if (!changed)
        return false;
    return commitEditedNotes(model, tracks, undo, before, after, "Strum Selected Chord");
}

bool NoteEditOperations::arpeggiateSelectedChord(MidiModel& model, TrackModel& tracks,
                                                   juce::UndoManager& undo, bool upwards)
{
    const Track* track = nullptr;
    const MidiClip* clip = nullptr;
    if (!canEditActiveClip(tracks, track, clip))
        return false;

    const double clipEnd = clip->startBeat + clip->lengthBeats;
    const auto before = model.getNotes();
    auto after = before;
    std::vector<NoteEvent> selected;
    for (const auto& n : after)
        if (n.isSelected) selected.push_back(n);
    if (selected.size() < 2)
        return false;

    std::map<int64_t, size_t> indexById;
    for (size_t i = 0; i < after.size(); ++i)
        indexById[after[i].id] = i;

    bool changed = false;
    for (auto group : groupSelectedHarmonyNotes(selected, tracks))
    {
        if (group.size() < 2)
            continue;

        double groupStart = group.front().startBeat;
        double groupEnd = group.front().startBeat + group.front().lengthBeats;
        for (const auto& n : group)
        {
            groupStart = std::min(groupStart, n.startBeat);
            groupEnd = std::max(groupEnd, n.startBeat + n.lengthBeats);
        }
        groupEnd = std::min(clipEnd, groupEnd);
        const double totalSpan = groupEnd - groupStart;
        if (totalSpan <= 0.01)
            continue;

        const double step = totalSpan / (double)group.size();
        if (step < 0.01)
            continue;

        std::sort(group.begin(), group.end(), [upwards](const NoteEvent& a, const NoteEvent& b) {
            if (a.pitch != b.pitch)
                return upwards ? (a.pitch < b.pitch) : (a.pitch > b.pitch);
            return a.id < b.id;
        });

        for (size_t i = 0; i < group.size(); ++i)
        {
            auto it = indexById.find(group[i].id);
            if (it == indexById.end()) continue;
            auto& dst = after[it->second];
            const double newStart = groupStart + (double)i * step;
            const double newLen = step;
            if (std::abs(newStart - dst.startBeat) > 1e-6
                || std::abs(newLen - dst.lengthBeats) > 1e-6)
            {
                dst.startBeat = newStart;
                dst.lengthBeats = newLen;
                changed = true;
            }
        }
    }

    if (!changed)
        return false;
    return commitEditedNotes(model, tracks, undo, before, after, "Arpeggiate Selected Chord");
}

} // namespace Harmonizer
