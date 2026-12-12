#pragma once

#include "MidiModel.h"
#include "TrackModel.h"

namespace Harmonizer
{

class NoteEditOperations
{
public:
    // Moves the entire selected chord by exactly one octave. An out-of-range
    // note cancels the whole edit instead of flattening its interval at 0/127.
    static bool transposeSelectedOctave(MidiModel& model, TrackModel& tracks,
                                        juce::UndoManager& undo, int direction);

    static bool transposeSelectedSemitone(MidiModel& model, TrackModel& tracks,
                                          juce::UndoManager& undo, int semitones);

    static bool transposeSelectedInScale(MidiModel& model, TrackModel& tracks,
                                         juce::UndoManager& undo, int scaleSteps);

    static bool quantizeSelectedNotes(MidiModel& model, TrackModel& tracks,
                                      juce::UndoManager& undo);

    static bool legatoSelectedNotes(MidiModel& model, TrackModel& tracks,
                                    juce::UndoManager& undo);

    static bool strumSelectedChord(MidiModel& model, TrackModel& tracks,
                                   juce::UndoManager& undo,
                                   double stepBeats = 0.0625, bool upwards = true);

    static bool arpeggiateSelectedChord(MidiModel& model, TrackModel& tracks,
                                        juce::UndoManager& undo, bool upwards = true);
};

} // namespace Harmonizer
