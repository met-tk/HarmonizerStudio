#pragma once

#include "ProjectFile.h"
#include "ChordClassifier.h"
#include "TrackAnalysis.h"
#include "../ui/MainComponent.h"
#include "ScaleDefinitions.h"
#include <cmath>

namespace Harmonizer
{
struct TimelineEditSessionTests
{
    static void run(auto& files, const auto& check)
    {
        TrackModel tracks;
        MidiModel midi;
        juce::UndoManager undo;
        GlobalTrackOverviewLane lane(tracks, midi, undo);
        lane.setSize(900, 36);
        lane.setLaneVisibility(false, false, true, false);
        const auto hit = lane.hitTestEvent({ 100, 16 });
        const auto generation = tracks.getProjectGeneration();
        const auto select = [&] {
            lane.selectedType = hit.type;
            lane.selectedId = hit.intId;
            lane.selectedMarkerStrId = hit.strId;
        };
        select();
        auto* markers = tracks.getMarkerTrack();
        const auto count = markers->getMarkers().size();
        markers->setLocked(true);
        lane.handleContextMenuResult(hit, generation, 2);
        lane.handleContextMenuResult(hit, generation, 4);
        lane.handleContextMenuResult(hit, generation, 3);
        check("overview rechecks the lock on menu completion but permits looping a locked marker",
              markers->getMarkers().size() == count && !undo.canUndo() && midi.isLoopEnabled()
              && midi.getLoopStart() == hit.startBeat && midi.getLoopEnd() == hit.startBeat + hit.lengthBeats);
        markers->setLocked(false);
        lane.handleContextMenuResult(hit, generation, 2);
        check("overview duplicate targets a single marker and remains undoable",
              markers->getMarkers().size() == count + 1 && lane.selectedMarkerStrId == hit.strId
              && undo.undo() && markers->getMarkers().size() == count);
        lane.isDragging = true;
        tracks.resetToDefaults();
        const bool cancelled = !lane.hasSelection() && !lane.isDragging;
        select(); // The next project really does use the same track and marker IDs.
        lane.handleContextMenuResult(hit, generation, 4);
        check("project replacement cancels overview gestures and ignores menus with reused event IDs",
              cancelled && tracks.getMarkerTrack()->getMarkers().size() == count && !undo.canUndo());

        struct Editor final : MainComponent
        {
            Editor() : MainComponent(false) {}
            int askToSaveChanges(const juce::String&) override { return 2; }
            void showSaveFailure() override {}
        };
        auto editor = std::make_unique<Editor>();
        auto& ui = *editor;
        ui.midiModel.setAllNotes({ { 71, 60, 0, 1, 0.8f, true }, { 72, 64, 0, 1, 0.8f, true },
                                   { 73, 67, 0, 1, 0.8f, true } });
        ui.applyChordQuality(ChordShapeQuality::Minor);
        for (auto& note : ui.midiModel.getNotes()) note.midiChannel = 10;
        ui.midiModel.triggerNoteListChanged();
        ui.applyChordQuality(ChordShapeQuality::Major);
        const auto& baseline = ui.qualityEditSession.baseline;
        check("changing MIDI channels invalidates the previous chord-quality baseline",
              baseline.size() == 3 && baseline.front().midiChannel == 10
              && std::any_of(baseline.begin(), baseline.end(), [](const auto& n) { return n.pitch == 63; }));
        const auto file = files.make(".reharm");
        const bool written = ui.writeProjectFile(file);
        if (written) ui.openProjectFile(file);
        const bool resetOnOpen = written && ui.qualityEditSession.baseline.empty();
        ui.midiModel.selectAll();
        ui.applyChordQuality(ChordShapeQuality::Minor);
        const bool edited = !ui.qualityEditSession.baseline.empty();
        ui.newProject();
        check("opening or creating a project clears the chord-quality baseline",
              resetOnOpen && edited && ui.qualityEditSession.baseline.empty());
    }
};

inline void checkTimelineAnalysis(auto& files, const auto& check)
{
    TimelineEditSessionTests::run(files, check);
    const auto approx = [](double a, double b) { return std::abs(a - b) <= 1.0e-8; };
    using Notes = std::vector<NoteEvent>;
    const auto chord = [](double beat, int root = 60, double duration = 0.75) {
        return Notes { { 91, root, beat, duration }, { 92, root + 4, beat, duration },
                       { 93, root + 7, beat, duration } };
    };
    {
        TrackModel timeline;
        MidiModel midi;
        auto& signatures = timeline.getTimeSignatureTrack()->getTimeSignatures();
        signatures = { { 10, 4.0, 3.0, 3, 4 }, { 11, 0.0, 4.0, 4, 4 }, { 12, 9.5, 4.0, 6, 8 } };
        midi.setSnapDivision(SnapDivision::Bar);
        midi.setSnapEnabled(true);
        check("bar floor and nearest snap match the ruler across an unsorted meter change",
              midi.quantizeBeat(7, &timeline) == 7 && midi.snapBeatToCellStart(7, &timeline) == 7
              && midi.quantizeBeat(9, &timeline) == 9.5 && midi.snapBeatToCellStart(9, &timeline) == 7
              && timeline.getBarAtBeat(9).lengthBeats == 2.5 && timeline.barToStartBeat(5) == 12.5);
        const Notes run { { 1, 60, 6.25, 0.25 }, { 2, 64, 6.50, 0.25 }, { 3, 67, 6.75, 0.25 },
                          { 4, 69, 7.00, 0.25 }, { 5, 72, 7.25, 0.25 }, { 6, 76, 7.50, 0.25 } };
        const auto groups = ChordClassifier::identifyChordGroups(run, 4.0, {}, &timeline);
        check("arpeggios split on the actual 3/4 barline after a meter change",
              groups.size() == 2 && groups[0].chord.fullName == "C"
              && groups[1].startBeat == 7.0 && groups[1].chord.fullName == "Am");
        check("transport meter edits the effective event without rewriting later changes",
              timeline.setTransportMeter(midi, 5, 5, 8) && signatures[0].numerator == 5
              && signatures[2].numerator == 6 && midi.getTimeSigNumerator() == 4
              && timeline.getBarAtBeat(4).lengthBeats == 2.5);
        check("default meter, bar position and snapping agree after a first-bar edit",
              timeline.setTransportMeter(midi, 0, 3, 4) && midi.getTimeSigNumerator() == 3
              && timeline.getBarAtBeat(3).barIndex == 2 && midi.quantizeBeat(3, &timeline) == 3);
        check("fine meters retain denominators above 32 throughout bar lookup",
              timeline.setTransportMeter(midi, 0, 7, 64) && timeline.getBarAtBeat(0).lengthBeats == 0.4375
              && !timeline.setTransportMeter(midi, 0, 7, 3));
        timeline.getTimeSignatureTrack()->setLocked(true);
        check("locked signatures cannot be edited from transport", !timeline.setTransportMeter(midi, 0, 4, 4)
              && timeline.getBarAtBeat(0).denominator == 64);

        auto* tempo = timeline.addTrack("Tempo", TrackType::Tempo);
        tempo->getTempoEvents() = { { 11, 0, 120, TempoTransitionType::Ramp }, { 12, 4, 60 },
                                    { 13, 8, 90, TempoTransitionType::Ramp }, { 14, 12, 180 } };
        timeline.triggerTempoChanged();
        bool inverse = true;
        for (double a : { 0.0, 0.25, 2.0, 3.99, 4.0, 6.0, 9.5, 12.0 })
            for (double delta : { 0.00001, 0.5, 2.0, 5.0, 20.0 })
                inverse &= approx(timeline.getBeatAfterSeconds(a, timeline.getSecondsBetweenBeats(a, a + delta)),
                                a + delta);
        check("tempo integration and inversion agree across rising, falling and stepped sections",
              inverse && approx(timeline.getSecondsBetweenBeats(0, 4), 4.0 * std::log(2.0)));
        check("ramp interior is read-only and step edit preserves following tempo points",
              !timeline.setTransportTempo(midi, 2, 72) && timeline.getTempoAtBeat(2) == 90
              && timeline.setTransportTempo(midi, 5, 90) && timeline.getTempoAtBeat(4) == 90
              && timeline.getTempoAtBeat(12) == 180 && midi.getBpm() == 120);
        tempo->setLocked(true);
        check("locked tempo track rejects transport writes", !timeline.setTransportTempo(midi, 0, 95)
              && timeline.getTempoAtBeat(0) == 120);
    }

    {
        MidiModel m;
        TrackModel t;
        auto* destination = t.getChordTrack();
        auto* second = t.addTrack("Guitar", TrackType::Instrument);
        MidiClip part;
        part.id = 931;
        part.startBeat = 8;
        part.notes = chord(8);
        second->addClip(part);
        second->setHasAuxiliaryMarkerTrack(true);
        second->getAuxModes() = { { 17, 8, 4, "G Major", "G", 7, "Ionian (Natural Major)" } };
        t.setModeTrackOverrideEnabled(true);
        const auto fallback = TrackAnalysis::collectNotes(m, t);
        check("whole-track collection skips blank tracks and never adds the clip offset twice",
              fallback.size() == 3 && fallback[0].startBeat == 8);
        auto* first = t.getActiveInstrumentTrack();
        first->getClips().front().notes = chord(0, 62);
        t.setActiveClip(second->getId(), part.id, &m);
        t.setActiveTrackId(destination->getId());
        m.clearAllNotes(false);
        auto fromLane = TrackAnalysis::collectNotes(m, t);
        const auto plan = TrackAnalysis::extractChords(fromLane, m, t, *destination);
        check("global lane preserves last instrument and its auxiliary G-major context",
              fromLane.size() == 3 && plan.written == 1 && plan.after.size() == 4
              && plan.after[2].startBeat == 8 && plan.after[2].chordName == "C"
              && plan.after[2].romanNumeral == "IV");
        auto file = files.make(".reharm");
        TrackModel reloaded;
        MidiModel reopened;
        const bool saved = ProjectFile::saveProject(m, file, &t) && ProjectFile::loadProject(reopened, file, &reloaded);
        const auto same = TrackAnalysis::collectNotes(reopened, reloaded);
        check("saving on a global lane keeps the analysis source without copying notes into that lane",
              saved && same.size() == 3 && same.front().startBeat == 8 && reopened.getNotes().empty()
              && reloaded.getChordTrack()->hasUneditedExampleHarmony());
        destination->getChords().clear();
        t.setTransportMeter(m, 0, 3, 4);
        const auto held = TrackAnalysis::extractChords(chord(3, 60, 3.5), m, t, *destination);
        check("3/4 extraction covers holds over the next bar but skips preceding silence",
              held.written == 2 && held.after.size() == 2 && held.after[0].startBeat == 3
              && held.after[1].startBeat == 6 && held.after[1].lengthBeats == 3);
        const auto single = TrackAnalysis::extractChords({ { 91, 60, 0, 1 } }, m, t, *destination);
        const auto third = TrackAnalysis::extractChords({ { 91, 60, 0, 1 }, { 92, 64, 0, 1 } }, m, t, *destination);
        const auto fifth = TrackAnalysis::extractChords({ { 91, 60, 0, 1 }, { 92, 67, 0, 1 } }, m, t, *destination);
        check("extraction skips single pitches and ambiguous thirds but keeps a recognized power chord",
              single.written == 0 && third.written == 0 && fifth.written == 1 && fifth.after[0].chordName == "C5");
        const auto gap = TrackAnalysis::extractChords(chord(120000, 60), m, t, *destination);
        check("distant isolated music skips empty bars", gap.written == 1 && gap.after[0].startBeat == 120000
              && gap.skippedBars.empty());
        t.setTransportMeter(m, 0, 4, 4);
        destination->getChords() = { { 0, 0, 4, 0, "Original" }, { 0, 4, 4, 2, "Old" },
                                     { 0, 8, 8, 5, "Boundary" } };
        auto selection = chord(0);
        for (const auto& notes : { chord(2, 65), chord(4, 67), chord(8, 64) })
            selection.insert(selection.end(), notes.begin(), notes.end());
        const auto mixed = TrackAnalysis::extractChords(selection, m, t, *destination);
        check("partial extraction preserves skipped, crossing and duplicate-ID events",
              mixed.written == 1 && mixed.replaced == 1 && mixed.skippedBars == std::vector<int>{ 1, 3 }
              && mixed.after.size() == 3 && mixed.after[0].chordName == "Original"
              && mixed.after[1].chordName == "G" && mixed.after[2].chordName == "Boundary");
        destination->setLocked(true);
        check("locked harmony cannot be replaced by extraction",
              TrackAnalysis::extractChords(chord(4), m, t, *destination).written == 0);

        auto* modes = t.getModeTrack();
        modes->getModes() = { { 7, 0, 16, "Authored", "C", 0, "Dorian" } };
        ModeEvent requested { 99, 0, 0, "Analysis", "D", 2, "Dorian" };
        const auto after = TrackAnalysis::fillModes(chord(4, 60, 4), t, *modes, requested);
        check("mode fill uses the exact covered bars with distinct IDs on both preserved sides",
              after.size() == 3 && after[0].name == "Authored" && after[0].lengthBeats == 4
              && after[1].startBeat == 4 && after[1].lengthBeats == 4 && after[1].name == "Analysis"
              && after[2].name == "Authored" && after[2].startBeat == 8 && after[2].lengthBeats == 8
              && after[0].id != after[2].id);
        modes->setLocked(true);
        check("locked mode range is unchanged", TrackAnalysis::fillModes(chord(4), t, *modes, requested)
              == modes->getModes());
    }

    {
        MidiModel m;
        TrackModel t;
        auto legacy = files.make(".reharm");
        bool works = true;
        for (int version = 0; version <= 5; ++version)
        {
            auto json = juce::String("{\"version\":") + juce::String(version)
                + R"(,"bpm":95,"timeSigNum":3,"timeSigDenom":4,"loopEnabled":true,"notes":[{"id":91,"pitch":73,"startBeat":1,"lengthBeats":1,"velocity":0.75}]})";
            works &= legacy.replaceWithText(json) && ProjectFile::loadProject(m, legacy, &t)
                && m.getBpm() == 95 && m.isLoopEnabled() && m.getNotes().size() == 1 && t.getActiveClip()
                && t.getActiveClip()->notes.size() == 1 && t.getActiveClip()->notes[0].pitch == 73
                && t.getBarAtBeat(0).lengthBeats == 3 && t.getChordTrack()->getChords().empty();
        }
        check("v0 through v5 model-only projects restore editor, playable clip, loop and meter", works);
        const auto oldDocument = juce::String(R"({"version":5,"activeTrackId":20,"activeClipId":3,)")
            + R"("notes":[{"id":91,"pitch":67,"startBeat":1,"lengthBeats":1,"velocity":0.75}],)"
            + R"("tracks":[{"id":20,"type":0,"locked":true,"clips":[{"id":3,"startBeat":0,"lengthBeats":4)";
        const auto loadPart = [&](const juce::String& tail) {
            return legacy.replaceWithText(oldDocument + tail + "}]}]}")
                && ProjectFile::loadProject(m, legacy, &t) && t.getActiveClip();
        };
        check("only a missing legacy active part field can inherit the matching editor copy",
              loadPart("") && m.getNotes().size() == 1 && t.getActiveClip()->notes.size() == 1
              && t.getActiveClip()->notes.front().pitch == 67);
        check("a stale editor copy cannot resurrect deleted notes in an explicitly empty locked part",
              loadPart(",\"notes\":[]") && m.getNotes().empty() && t.getActiveClip()->notes.empty()
              && t.getActiveInstrumentTrack()->isLocked());
        const auto file = files.make(".reharm");
        MidiModel fresh;
        TrackModel templateTracks;
        const bool saved = ProjectFile::saveProject(fresh, file, &templateTracks);
        auto legacyJson = juce::JSON::parse(file.loadFileAsString());
        if (auto* object = legacyJson.getDynamicObject()) object->setProperty("version", 5);
        const bool restored = saved && legacy.replaceWithText(juce::JSON::toString(legacyJson))
            && ProjectFile::loadProject(m, legacy, &t);
        check("unmarked legacy harmony can never be removed as a template",
              restored && t.getChordTrack()->getChords().size() == 4
              && !t.getChordTrack()->hasUneditedExampleHarmony() && !t.getModeTrack()->hasUneditedExampleHarmony());
        const std::vector<int> intervals { 0, 2, 3, 7, 8 };
        const auto name = "Audit Hirajoshi";
        const bool valid = ScaleDefinitions::registerCustomScale(name, intervals, { "I", "II", "bIII", "V", "bVI" });
        m.setScaleName(name);
        t.getModeTrack()->getModes()[0].scaleName = name;
        const bool written = valid && ProjectFile::saveProject(m, file, &t);
        ScaleDefinitions::replaceCustomScales({});
        const bool absent = !ScaleDefinitions::findScale(name);
        const bool reloaded = ProjectFile::loadProject(m, file, &t);
        const auto* scale = ScaleDefinitions::findScale(name);
        bool matches = scale && scale->intervals == intervals && scale->degrees.size() == intervals.size();
        auto layout = m.getEffectiveLayoutAtBeat(0, &t);
        for (int pc = 0; pc < 12; ++pc)
            matches &= layout.isInScale(pc) == (std::find(intervals.begin(), intervals.end(), pc) != intervals.end());
        check("independent custom scale dictionary round-trips all twelve membership flags",
              written && absent && reloaded && m.getScaleName() == name && matches);
        check("custom definitions do not replace built-in canonical names or short mode names",
              !ScaleDefinitions::registerCustomScale("Dorian", intervals, {})
              && !ScaleDefinitions::registerCustomScale("ionian", intervals, {})
              && ScaleDefinitions::findScale("Dorian")->intervals == std::vector<int>{ 0, 2, 3, 5, 7, 9, 10 });
        const auto before = ProjectFile::contentDigest(m, t);
        bool rejected = true;
        for (const auto* bad : {
            R"({"version":6,"customScales":[{"name":"New","intervals":[0,3],"degrees":[]},{"name":"Dorian","intervals":[0,4],"degrees":[]}]})",
            R"({"version":6,"customScales":[{"name":"Bad","intervals":[0,3,3],"degrees":[]}]})",
            R"({"version":6,"midiEvents":[[0,255,88,255]]})",
            R"({"version":6,"notes":[{"id":1,"pitch":65,"velocity":0.7,"startBeat":0,"lengthBeats":1,"midiChannel":17}]})",
            R"({"version":7,"notes":[]})" })
            rejected &= legacy.replaceWithText(bad) && !ProjectFile::loadProject(m, legacy, &t)
                && !ScaleDefinitions::findScale("New") && ProjectFile::contentDigest(m, t) == before;
        check("a failed scale, channel, event or version check cannot replace the open document", rejected);
        ScaleDefinitions::replaceCustomScales({});
    }
}
} // namespace Harmonizer
