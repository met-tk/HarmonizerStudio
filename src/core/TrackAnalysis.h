#pragma once

#include "TrackModel.h"

namespace Harmonizer::TrackAnalysis
{
// Whole-track tools share one source. NoteEvent positions already include
// clip placement. Selection analysis has a separate, time-independent contract.
std::vector<NoteEvent> collectNotes(const MidiModel&, const TrackModel&);

struct ChordExtraction
{
    std::vector<ChordEvent> after;
    std::vector<int> skippedBars;
    int written = 0;
    int replaced = 0;
    bool rangeTooLong = false;
};

ChordExtraction extractChords(const std::vector<NoteEvent>&, const MidiModel&,
                              const TrackModel&, const Track& destination);

// Keep authored sections outside the covered bars, including the portions
// of a section which straddle the left or right boundary.
std::vector<ModeEvent> fillModes(const std::vector<NoteEvent>&, const TrackModel&,
                                const Track& destination, ModeEvent requested);
}
