#include "TrackAnalysis.h"
#include "ChordClassifier.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <numeric>

namespace Harmonizer::TrackAnalysis
{
namespace
{
struct EventIds
{
    template <typename Events>
    explicit EventIds(const Events& events)
    {
        for (const auto& event : events) used.insert(event.id);
    }

    int64_t take()
    {
        while (!used.insert(next).second)
            next = next == std::numeric_limits<int64_t>::max() ? 1 : next + 1;
        return next;
    }
    std::set<int64_t> used;
    int64_t next = juce::Time::currentTimeMillis();
};

bool earlier(const auto& a, const auto& b) { return a.startBeat < b.startBeat; }

const Track* sourceFor(const MidiModel& model, const TrackModel& tracks)
{
    const auto populated = [](const Track* track) {
        return track && track->getType() == TrackType::Instrument
            && std::any_of(track->getClips().begin(), track->getClips().end(),
                           [](const auto& clip) { return !clip.notes.empty(); });
    };
    const auto* source = tracks.getAnalysisInstrumentTrack();
    if (populated(source) || (source && tracks.getActiveClip() && !model.getNotes().empty()))
        return source;
    for (const auto& track : tracks.getTracks())
        if (populated(track.get())) return track.get();
    return nullptr;
}
}

std::vector<NoteEvent> collectNotes(const MidiModel& model, const TrackModel& tracks)
{
    std::vector<NoteEvent> notes;
    if (const auto* source = sourceFor(model, tracks))
        for (const auto& clip : source->getClips())
            notes.insert(notes.end(), clip.notes.begin(), clip.notes.end());
    if (notes.empty()) notes = model.getNotes();
    return notes;
}

ChordExtraction extractChords(const std::vector<NoteEvent>& notes, const MidiModel& model,
                              const TrackModel& timeline, const Track& destination)
{
    ChordExtraction plan;
    if (notes.empty() || destination.isLocked()) return plan;
    const auto& before = destination.getChords();
    EventIds ids(before);
    std::vector<const NoteEvent*> order, sounding;
    order.reserve(notes.size());
    for (const auto& note : notes)
        if (note.startBeat >= 0.0 && note.lengthBeats > 0.0
            && std::isfinite(note.startBeat + note.lengthBeats))
            order.push_back(&note);
    std::sort(order.begin(), order.end(), [](auto a, auto b) { return earlier(*a, *b); });
    size_t cursor = 0;
    double beat = 0.0;
    const bool examples = destination.hasUneditedExampleHarmony();
    const auto* source = sourceFor(model, timeline);
    std::vector<bool> replaced(before.size());
    // Some old documents have missing/duplicate IDs. Only replace events
    // which actually overlap a successfully analyzed bar.
    std::vector<size_t> byStart(before.size()), overlapping;
    std::iota(byStart.begin(), byStart.end(), size_t{});
    std::stable_sort(byStart.begin(), byStart.end(), [&](size_t a, size_t b) {
        return earlier(before[a], before[b]);
    });
    size_t nextOld = 0;
    while (cursor < order.size() || !sounding.empty())
    {
        // Skip empty regions. Bound the work for corrupted sustained notes.
        if (sounding.empty()) beat = order[cursor]->startBeat;
        const auto bar = timeline.getBarAtBeat(beat);
        if (bar.endBeat <= beat || plan.after.size() + plan.skippedBars.size() >= 100000)
        {
            plan = {};
            plan.rangeTooLong = true;
            return plan;
        }
        while (cursor < order.size() && order[cursor]->startBeat < bar.endBeat)
            sounding.push_back(order[cursor++]);

        std::vector<NoteEvent> local;
        local.reserve(sounding.size());
        for (auto* note : sounding)
        {
            local.push_back(*note);
            // Group within this actual bar, including notes held over the barline.
            local.back().startBeat = std::max(0.0, note->startBeat - bar.startBeat);
        }
        const auto groups = ChordClassifier::identifyChordGroups(local, bar.lengthBeats,
            [&](double offset) {
                const auto layout = model.getEffectiveLayoutAtBeat(bar.startBeat + offset, &timeline, source);
                return ChordAnalysisContext { layout.tonicPc, layout.scaleName, layout.tonicName };
            });
        bool safe = groups.size() == 1 && groups.front().chord.confidence >= 0.5;
        std::erase_if(overlapping, [&](size_t i) {
            return replaced[i] || before[i].startBeat + before[i].lengthBeats <= bar.startBeat;
        });
        while (nextOld < byStart.size() && before[byStart[nextOld]].startBeat < bar.endBeat)
        {
            const auto index = byStart[nextOld++];
            if (before[index].startBeat + before[index].lengthBeats > bar.startBeat)
                overlapping.push_back(index);
        }
        if (safe && !examples)
            for (auto index : overlapping)
            {
                const auto& old = before[index];
                if (old.startBeat < bar.startBeat || old.startBeat + old.lengthBeats > bar.endBeat)
                {
                    safe = false;
                    break;
                }
            }
        if (safe)
        {
            const auto& chord = groups.front().chord;
            plan.after.push_back({ ids.take(), bar.startBeat, bar.lengthBeats, chord.rootPitchClass,
                                   chord.fullName, chord.romanNumeral });
            for (auto index : overlapping) replaced[index] = true;
            ++plan.written;
        }
        else
            plan.skippedBars.push_back(bar.barIndex);
        beat = bar.endBeat;
        std::erase_if(sounding, [beat](auto n) { return n->startBeat + n->lengthBeats <= beat; });
    }
    for (size_t i = 0; i < before.size(); ++i)
        if (replaced[i]) ++plan.replaced;
        else plan.after.push_back(before[i]);
    std::stable_sort(plan.after.begin(), plan.after.end(), earlier<ChordEvent, ChordEvent>);
    return plan;
}

std::vector<ModeEvent> fillModes(const std::vector<NoteEvent>& notes, const TrackModel& timeline,
                                const Track& destination, ModeEvent requested)
{
    const auto& before = destination.getModes();
    if (destination.isLocked() || notes.empty()) return before;
    double first = std::numeric_limits<double>::infinity(), last = 0.0;
    for (const auto& note : notes)
    {
        first = std::min(first, note.startBeat);
        last = std::max(last, note.startBeat + note.lengthBeats);
    }
    if (!std::isfinite(first) || !std::isfinite(last) || last <= first) return before;
    const double start = timeline.getBarAtBeat(first).startBeat;
    const double end = timeline.getBarAtBeat(std::nextafter(last, first)).endBeat;
    EventIds ids(before);
    std::vector<ModeEvent> after;
    for (const auto& old : before)
    {
        const double oldEnd = old.startBeat + old.lengthBeats;
        if (old.startBeat >= end || oldEnd <= start)
        {
            after.push_back(old);
            continue;
        }
        if (old.startBeat < start)
        {
            after.push_back(old);
            after.back().lengthBeats = start - old.startBeat;
        }
        if (oldEnd > end)
        {
            after.push_back(old);
            after.back().startBeat = end;
            after.back().lengthBeats = oldEnd - end;
            if (old.startBeat < start) after.back().id = ids.take();
        }
    }
    requested.id = ids.take();
    requested.startBeat = start;
    requested.lengthBeats = end - start;
    after.push_back(requested);
    std::stable_sort(after.begin(), after.end(), earlier<ModeEvent, ModeEvent>);
    return after;
}
}
