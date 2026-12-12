#pragma once

#include "ProjectFile.h"
#include "TrackModel.h"
#include "UndoActions.h"
#include "TimelineSnapping.h"
#include "../audio/AudioEngine.h"
#include "../ui/PianoRollComponent.h"
#include "../ui/TrackArrangerComponent.h"
#include "../ui/ArrangerHitTest.h"
#include "../ui/MainComponent.h"
#include "../ui/EventEditors.h"
#include "TrackAnalysis.h"
#include "MidiRoundTripSelfTests.h"
#include "TimelineAnalysisSelfTests.h"
#include "AppPaths.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <thread>

namespace Harmonizer
{

inline int runProjectSelfTests()
{
    struct TemporaryFiles
    {
        std::vector<juce::File> files;
        juce::File make(const juce::String& extension)
        {
            auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("harmonizer-project-" + juce::Uuid().toString() + extension);
            files.push_back(file);
            return file;
        }
        ~TemporaryFiles()
        {
            for (const auto& file : files)
                file.deleteFile();
        }
    } temporaryFiles;

    // Never initialise GUI settings or a plug-in registry against the user's profile.
    const auto isolatedDirectory = temporaryFiles.make(".settings");
    if (isolatedDirectory.createDirectory().failed()) return 1;
    struct ScopedSettingsCleanup
    {
        juce::File directory;
        ~ScopedSettingsCleanup() { directory.deleteRecursively(); }
    } settingsCleanup { isolatedDirectory };
    const AppPaths::ScopedTestDirectory isolate(isolatedDirectory);

    const auto logFile = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                             .getSiblingFile("project_tests.log");
    logFile.deleteFile();
    int failures = 0;
    auto check = [&](const char* name, bool passed) {
        std::printf("[%s] %s\n", passed ? "PASS" : "FAIL", name);
        logFile.appendText(juce::String(passed ? "[PASS] " : "[FAIL] ") + name + "\n");
        if (!passed) ++failures;
    };
    auto approx = [](double a, double b) { return std::abs(a - b) < 0.0001; };

    {
        MidiModel m;
        TrackModel t;
        const auto clean = ProjectFile::contentDigest(m, t);
        m.setLoopEnabled(true);
        m.resetToDefaults();
        check("new projects export the full timeline unless loop is explicitly enabled",
              !m.isLoopEnabled() && clean.isNotEmpty() && ProjectFile::contentDigest(m, t) == clean);
        auto* instrument = t.getActiveInstrumentTrack();
        instrument->setPan(0.25f);
        check("unsaved mixer changes are detected outside the note undo stack",
              ProjectFile::contentDigest(m, t) != clean);
        instrument->setPan(0.0f);
        auto* clip = t.getActiveClip();
        clip->notes = { { 1001, 60, 0.0, 1.0, 0.8f } };
        m.setAllNotes(clip->notes);
        const auto edited = ProjectFile::contentDigest(m, t);
        m.selectAll();
        clip->isSelected = true;
        t.setPianoRollTrackVisible(t.getActiveTrackId(), true);
        check("selection and view changes do not dirty an unchanged project",
              edited != clean && ProjectFile::contentDigest(m, t) == edited);
        m.getNotes().front().pitch = 61;
        check("pending editor edits are protected before the clip mirror is published",
              ProjectFile::contentDigest(m, t) != edited);
        m.getNotes().clear();
        check("pending deletion of the last note is detected before publication",
              ProjectFile::contentDigest(m, t) != edited);
        m.setAllNotes(clip->notes);
        instrument->setAssignedVstState(juce::MemoryBlock("patch", 5));
        check("a plug-in-only edit participates in the save guard", ProjectFile::contentDigest(m, t) != edited);
    }

    {
        // Only the user's answers are simulated. The real menu, model, undo
        // manager, save, re-open and shutdown guard run without an audio device.
        struct TestEditor final : MainComponent
        {
            TestEditor() : MainComponent(false) {}
            int answer = 0, prompts = 0, errors = 0;
            juce::File target;
            int askToSaveChanges(const juce::String&) override { ++prompts; return answer; }
            juce::File chooseProjectSaveFile() override { return target; }
            void showSaveFailure() override { ++errors; }
        };
        auto editor = std::make_unique<TestEditor>();
        auto& ui = *editor;
        const auto edit = [&]() {
            auto& t = ui.trackModel;
            const std::vector<NoteEvent> notes { { 451, 60 }, { 452, 64 }, { 453, 67 }, { 454, 71 } };
            return UndoActionHelper::performAtomic(&ui.undoManager, new ModifyClipNotesUndoAction(
                ui.midiModel, t, t.getActiveTrackId(), t.getActiveClipId(), {}, notes), "Add Cmaj7");
        };
        check("clean startup does not prompt on quit", ui.confirmProjectReplacement() && ui.prompts == 0);
        const bool edited = edit();
        const auto intact = [&]() {
            return ui.midiModel.getNotes().size() == 4 && ui.trackModel.getActiveClip()
                && ui.trackModel.getActiveClip()->notes.size() == 4 && ui.undoManager.canUndo()
                && ui.currentProjectFile == juce::File() && ui.hasProjectChanges();
        };
        ui.newProject();
        check("cancel New or Quit keeps the unsaved score and history",
              edited && ui.prompts == 1 && intact() && !ui.confirmProjectReplacement() && intact());
        ui.answer = 1;
        ui.newProject();
        check("cancel Save As aborts document replacement", intact() && ui.errors == 0);
        const auto blocker = temporaryFiles.make(".file");
        blocker.replaceWithText("not a directory");
        ui.target = blocker.getChildFile("cannot-write.reharm");
        ui.newProject();
        check("save failure does not replace the project or clear history",
              intact() && ui.errors == 1 && blocker.loadFileAsString() == "not a directory");
        const bool backToClean = ui.undoManager.undo() && !ui.hasProjectChanges();
        check("undo back to saved content clears dirty status, redo restores it",
              backToClean && ui.undoManager.redo() && intact());
        ui.target = temporaryFiles.make(".reharm");
        ui.newProject();
        MidiModel reopened;
        TrackModel reopenedTracks;
        check("saving before New writes the previous score before clearing the editor",
              ui.target.existsAsFile() && !ui.undoManager.canUndo() && !ui.hasProjectChanges()
              && ui.midiModel.getNotes().empty() && ProjectFile::loadProject(reopened, ui.target, &reopenedTracks)
              && reopened.getNotes().size() == 4 && reopenedTracks.getActiveClip()->notes.size() == 4);
        edit();
        ui.answer = 0;
        ui.openProjectFile(ui.target);
        check("cancel opening another project preserves the active document", intact());
        ui.filesDropped({ ui.target.getFullPathName() }, 0, 0);
        check("a dropped project uses the same replacement guard", intact());
        ui.answer = 2;
        ui.newProject();
        check("explicit discard starts a clean project", !ui.hasProjectChanges()
              && ui.midiModel.getNotes().empty() && !ui.undoManager.canUndo());

        edit();
        ui.midiModel.selectAll();
        auto* active = ui.trackModel.getActiveInstrumentTrack();
        active->setLocked(true);
        ui.setActiveFocusArea(MainComponent::FocusArea::KeyEditor);
        ui.midiModel.deleteSelectedNotes(&ui.undoManager, &ui.trackModel);
        ui.midiModel.duplicateSelectedNotes(&ui.undoManager, 0, 16, &ui.trackModel);
        ui.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
        check("locked notes reject shortcuts, delete and duplicate without changing the undo stack",
              ui.midiModel.getNotes().size() == 4 && ui.trackModel.getActiveClip()->notes.size() == 4
              && ui.undoManager.undo() && ui.midiModel.getNotes().empty()
              && ui.undoManager.redo() && ui.midiModel.getNotes().size() == 4);
        active->setLocked(false);
        ui.midiModel.getNotes()[0].pitch = 68;
        const auto pending = temporaryFiles.make(".reharm");
        const bool pitched = ui.writeProjectFile(pending)
            && ProjectFile::loadProject(reopened, pending, &reopenedTracks)
            && !reopened.getNotes().empty() && reopened.getNotes()[0].pitch == 68
            && reopenedTracks.getActiveClip()->notes[0].pitch == 68;
        ui.midiModel.getNotes().clear();
        const bool cleared = ui.hasProjectChanges() && ui.writeProjectFile(pending)
            && !ui.hasProjectChanges() && ProjectFile::loadProject(reopened, pending, &reopenedTracks)
            && reopenedTracks.getActiveClip()->notes.empty() && reopened.getNotes().empty();
        check("saving during pending edits writes both the active clip and editor including all-deleted",
              pitched && cleared);

        ui.newProject();
        auto* chordTrack = ui.trackModel.getChordTrack();
        chordTrack->getChords().clear();
        ui.midiModel.setAllNotes({ { 41, 62, 1, 1, 0.8f, true }, { 42, 65, 1, 1, 0.8f, true },
                                   { 43, 69, 1, 1, 0.8f, true } });
        chordTrack->setLocked(true);
        ui.pianoRoll->getCanvas().addSelectedChordsToTrack();
        check("right-click chord insertion respects the destination lock",
              chordTrack->getChords().empty() && !ui.undoManager.canUndo());
        chordTrack->setLocked(false);
        ui.pianoRoll->getCanvas().addSelectedChordsToTrack();
        check("adding a selected Dm writes the recognized root and undoes in one step",
              chordTrack->getChords().size() == 1 && chordTrack->getChords()[0].chordName == "Dm"
              && chordTrack->getChords()[0].root == 2 && ui.undoManager.undo() && chordTrack->getChords().empty()
              && ui.undoManager.redo() && chordTrack->getChords().size() == 1);
    }

    {
        bool preserved = true, noDuplicates = true;
        for (auto name : { "Cmaj13#11", "Db7/Ab", "D7(b9)/F#", "F#7/A#", "Bb6/9/D", "Gm(add9)",
                           "Cmaj7(#11)", "E7(9,13)/G#", "C7alt", "Cm(maj7)", "C6/9", "Fmaj9", "Cmaj7" })
        {
            ChordEvent c { 1, 0, 4, 0, name, "V/V" };
            juce::String symbol, roman;
            ChordEditorDialog dialog(c, [&](const auto& n, const auto& r) { symbol = n; roman = r; });
            juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
            dialog.btnOk.onClick();
            preserved &= symbol == name && roman == "V/V" && !c.setSymbol(symbol, roman);
            dialog.updatePreview();
            noDuplicates &= dialog.lblPreview.getText() == name;
        }
        check("opening and confirming chord blocks preserves authored names and Roman analysis", preserved);
        check("extensions, alterations, 6/9 and slash spellings round-trip through editor controls", noDuplicates);
        const auto key = ScaleDefinitions::computeLayout(7, "Ionian (Natural Major)");
        ChordEvent c { 1, 0, 4, 1, "Db7/Ab", "V/V" };
        ChordEditorDialog dialog(c, [&](const auto& n, const auto& r) { c.setSymbol(n, r); }, key);
        dialog.bassInversionCombo.setSelectedId(6 + 4, juce::sendNotificationSync);
        check("changing just the bass keeps the existing root spelling and quality",
              dialog.lblPreview.getText() == "Db7/E");
        dialog.rootCombo.setSelectedId(3, juce::sendNotificationSync);
        dialog.bassInversionCombo.setSelectedId(1, juce::sendNotificationSync);
        dialog.btnOk.onClick();
        check("an edited D7 in G uses the local key and updates the stored root",
              c.chordName == "D7" && c.root == 2 && c.romanNumeral == "V7");
        dialog.romanEditor.setText("V/V", false);
        dialog.btnOk.onClick();
        check("manual Roman edits leave the stored chord name and root intact",
              c.chordName == "D7" && c.root == 2 && c.romanNumeral == "V/V");
    }

    {
        // Observe the actual MIDI gate positions, independent of a synth's ADSR release.
        auto gates = [](bool multi, int rate, int block, double start, double length,
                        double loopStart, double loopEnd, int renderSamples) {
            MidiModel m;
            TrackModel t;
            m.setLoopRange(loopStart, loopEnd);
            m.setLoopEnabled(true);
            m.setAllNotes({ { 1, 60, start, length, 0.8f } });
            t.syncActiveClipNotes(m.getNotes());
            AudioEngine engine(m, false);
            engine.currentSampleRate.store((double)rate);
            if (multi) engine.setTrackModel(&t);
            juce::AudioBuffer<float> buffer(2, block);
            std::vector<int> events;
            for (int first = 0; first < renderSamples; first += block)
            {
                juce::MidiBuffer fallback;
                auto& midi = multi ? engine.findTrackRuntime(t.getActiveTrackId())->midi : fallback;
                midi.clear();
                engine.processSequencerBlock(std::min(block, renderSamples - first), fallback,
                                              buffer.getArrayOfWritePointers(), 2, buffer);
                for (auto event : midi)
                    events.push_back((event.getMessage().isNoteOn() ? 1 : -1) * (first + event.samplePosition));
            }
            return events;
        };
        bool longGates = true, wraps = true, beforeLoop = true, shortNotes = true;
        for (bool multi : { false, true })
            for (int rate : { 44100, 48000 })
                for (int block : { 64, 128, 256, 512, 1024 })
                {
                    longGates &= gates(multi, rate, block, 0, 2, 0, 16, rate + 2)
                        == std::vector<int>{ 0, -rate };
                    beforeLoop &= gates(multi, rate, block, 0, 2, 1, 4, rate + 2)
                        == std::vector<int>{ 0, -rate };
                    wraps &= gates(multi, rate, block, 1, 1, 1, 3, 2 * rate + 2)
                        == std::vector<int>{ rate / 2, -rate, rate * 3 / 2, -2 * rate };
                    shortNotes &= gates(multi, rate, block, 0.005, 0.005, 0, 16, 512)
                        == std::vector<int>{ rate / 400, -rate / 200 };
                }
        check("loop head gates last two beats at both sample rates and five buffer sizes", longGates);
        check("sustains before a non-zero loop are not mistaken for a wrap", beforeLoop);
        check("second pass triggers exactly one on and one off per gate", wraps);
        check("a short note can start and end in the same audio block", shortNotes);
        const auto cut = gates(true, 48000, 512, 0.015, 1.0, 0.0, 0.02, 1100);
        check("notes starting just before wrap are cut at the boundary without stale offs",
              cut == std::vector<int>{ 360, -480, 840, -960 });
        const auto repeated = gates(false, 48000, 1024, 0.0, 0.002, 0.0, 0.005, 480);
        check("several complete loops fit into one device buffer",
              repeated == std::vector<int>{ 0, -48, 120, -168, 240, -288, 360, -408 });
    }

    {
        MidiModel m;
        TrackModel t;
        m.setAllNotes({ { 1, 60, 0.0,    0.010, 0.8f, false, false, 2 },
                        { 2, 60, 0.0025, 0.010, 0.8f, false, false, 10 },
                        { 3, 60, 0.005,  0.010, 0.8f, false, false, 2 } });
        t.syncActiveClipNotes(m.getNotes());
        AudioEngine engine(m, false);
        engine.currentSampleRate.store(48000);
        engine.setTrackModel(&t);
        juce::AudioBuffer<float> scratch(2, 512);
        juce::MidiBuffer fallback;
        auto& midi = engine.findTrackRuntime(t.getActiveTrackId())->midi;
        auto render = [&] {
            midi.clear();
            engine.processSequencerBlock(512, fallback, scratch.getArrayOfWritePointers(), 2, scratch);
        };
        render();
        std::vector<std::pair<int, int>> gates;
        for (auto event : midi)
        {
            const auto message = event.getMessage();
            gates.emplace_back(event.samplePosition, message.getChannel() * (message.isNoteOn() ? 1 : -1));
        }
        check("retrigger cancels only the earlier gate on the same channel, before the new attack",
              gates == std::vector<std::pair<int, int>>{ { 0, 2 }, { 60, 10 }, { 120, -2 },
                                                          { 120, 2 }, { 300, -10 }, { 360, -2 } });
        engine.setPlayheadBeat(0);
        t.syncActiveClipNotes({ { 4, 64, 0.0, 4.25, 0.75f } });
        auto* tempo = t.addTrack("Ramp", TrackType::Tempo);
        tempo->getTempoEvents() = { { 20, 0, 120, TempoTransitionType::Ramp }, { 21, 4, 60 } };
        t.triggerTempoChanged();
        const auto target = (int)std::floor((4.0 * std::log(2.0) + 0.25) * 48000.0);
        std::vector<int> releases;
        for (int pos = 0; pos <= target + 512; pos += 512)
        {
            render();
            for (auto event : midi)
                if (event.getMessage().isNoteOff()) releases.push_back(pos + event.samplePosition);
        }
        check("note ends at the integrated sample across a tempo ramp and a fixed section",
              releases == std::vector<int>{ target });
    }

    {
        MidiModel m;
        TrackModel t;
        const int id = t.getActiveTrackId();
        t.syncActiveClipNotes({ { 1, 60, 0, 8, 0.75f } });
        AudioEngine engine(m, false);
        engine.setTrackModel(&t);
        engine.audioDeviceAboutToStart(nullptr);
        engine.play();
        juce::AudioBuffer<float> output(2, 128);
        auto render = [&] {
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, output.getArrayOfWritePointers(), 2, 128, {});
        };
        render();
        const auto before = engine.getPlayheadBeat();
        juce::WaitableEvent published;
        std::thread controls;
        bool independent = false;
        {
            // Simulate a busy renderer. The timeout prevents a regression
            // from deadlocking the test. No callback deadline is assumed.
            const juce::ScopedLock renderInProgress(engine.trackRuntimeLock);
            controls = std::thread([&] {
                engine.setTrackVolume(id, 0.75f);
                engine.setTrackPan(id, -1.0f);
                published.signal();
            });
            independent = published.wait(2000);
        }
        controls.join();
        render();
        check("track controls publish during render and pan the next block without losing the sustained voice",
              independent && engine.getPlayheadBeat() > before && output.getMagnitude(0, 0, 128) > 0.001f
              && output.getMagnitude(1, 0, 128) == 0.0f);
        engine.setTrackVolume(id, 0.0f);
        render();
        const bool silent = output.getMagnitude(0, 128) == 0.0f;
        engine.setTrackVolume(id, 1.0f);
        engine.setTrackPan(id, 1.0f);
        render();
        check("fader silence and the opposite pan leave note scheduling intact",
              silent && output.getMagnitude(1, 0, 128) > 0.001f && output.getMagnitude(0, 0, 128) == 0.0f);
        t.getActiveInstrumentTrack()->setMuted(true);
        t.triggerTracksChanged();
        render();
        const bool muted = output.getMagnitude(0, 128) == 0.0f;
        t.getActiveInstrumentTrack()->setMuted(false);
        t.triggerTracksChanged();
        render();
        check("non-structural track updates apply mute without discarding the current voice",
              muted && output.getMagnitude(0, 128) > 0.001f);
    }

    {
        MidiModel clickMidi;
        AudioEngine clickEngine(clickMidi, false);
        clickEngine.audioDeviceAboutToStart(nullptr);
        clickEngine.setMetronomeEnabled(true, false);
        clickEngine.setMetronomeSound(MetronomeSound::Classic, false);
        juce::AudioIODeviceCallbackContext context;
        float left[512] = {}, right[512] = {};
        float* outputs[] = { left, right };
        auto render = [&](double beat) {
            clickEngine.setPlayheadBeat(beat);
            clickEngine.play();
            clickEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 512, context);
            double level = 0.0;
            for (float sample : left) level += std::abs(sample);
            return level;
        };
        const double accent = render(0.0);
        const double between = render(0.25);
        const double regular = render(1.0);
        clickEngine.setMetronomeSound(MetronomeSound::Electronic, false);
        const double electronic = render(0.0);
        check("metronome sounds on beat, accents bar start and stays silent between beats",
              accent > regular * 1.25 && regular > 0.1 && between < 0.001
              && electronic > 0.1 && !approx(electronic, accent));
        TrackModel clickTracks;
        if (auto* meter = clickTracks.getTimeSignatureTrack())
        {
            meter->getTimeSignatures().front().numerator = 3;
            meter->getTimeSignatures().push_back({ 99123, 4.0, 8.0, 5, 8 });
        }
        clickEngine.setTrackModel(&clickTracks);
        const double threeFourAccent = render(3.0);
        const double threeFourRegular = render(2.0);
        const double fiveEightAccent = render(4.0);
        const double fiveEightRegular = render(4.5);
        check("metronome follows time-signature accents and eighth-note beats",
              threeFourAccent > threeFourRegular * 1.25
              && fiveEightAccent > fiveEightRegular * 1.25
              && fiveEightRegular > 0.1);
        clickTracks.setDefaultTimeSignature(3, 4);
        clickTracks.getTimeSignatureTrack()->getTimeSignatures().clear();
        clickTracks.triggerTimeSignaturesChanged();
        clickEngine.setMetronomeSound(MetronomeSound::Classic, false);
        check("metronome uses the same default meter as the ruler without explicit events",
              render(3.0) > render(4.0) * 1.25 && clickTracks.getBarAtBeat(3).startBeat == 3);
        clickEngine.stop();
        clickEngine.setTrackModel(nullptr);
    }

    {
        MidiModel previewMidi;
        TrackModel previewTracks;
        AudioEngine previewEngine(previewMidi, false);
        previewEngine.audioDeviceAboutToStart(nullptr);
        previewEngine.setTrackModel(&previewTracks);
        juce::AudioIODeviceCallbackContext context;
        float left[512] = {}, right[512] = {};
        float* outputs[] = { left, right };
        auto render = [&] {
            previewEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 512, context);
            double energy = 0.0;
            for (float sample : left) energy += sample * sample;
            return std::sqrt(energy / 512.0);
        };
        previewEngine.previewNoteOn(69, 0.5f, true);
        for (int i = 0; i < 32; ++i) render();
        const double initial = render();
        previewEngine.updatePreviewNoteVelocity(69, 0.1f);
        const double falling = render();
        for (int i = 0; i < 4; ++i) render();
        const double quiet = render();
        previewEngine.updatePreviewNoteVelocity(69, 0.9f);
        const double rising = render();
        for (int i = 0; i < 4; ++i) render();
        const double loud = render();
        check("dragging velocity changes a sustained preview smoothly in both directions",
              initial > 0.001 && quiet < initial * 0.3
              && falling < initial * 0.98 && falling > quiet * 1.2
              && loud > initial * 1.5 && rising > quiet * 1.2
              && rising < loud * 0.9);

        previewEngine.previewNoteOff(69);
        for (int i = 0; i < 40; ++i) render();
        previewEngine.previewNoteOn(69, 0.5f);
        for (int i = 0; i < 32; ++i) render();
        const double normalPreview = render();
        check("ordinary note previews keep their original volume after velocity dragging",
              normalPreview > initial * 0.9 && normalPreview < initial * 1.1);
        previewEngine.allPreviewNotesOff();
    }

    {
        MidiModel transportMidi;
        AudioEngine transportEngine(transportMidi, false);
        transportEngine.audioDeviceAboutToStart(nullptr);
        juce::AudioIODeviceCallbackContext context;
        float left[512] = {}, right[512] = {};
        float* outputs[] = { left, right };
        auto advance = [&] {
            transportEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 512, context);
        };
        transportEngine.setPausePlayheadMode(PausePlayheadMode::ReturnToPlaybackStart);
        transportEngine.setPlayheadBeat(7.0);
        transportEngine.play();
        advance();
        const bool advancedFromStart = transportEngine.getPlayheadBeat() > 7.0;
        transportEngine.pause();
        check("pause can return to this playback's starting cursor position",
              advancedFromStart && approx(transportEngine.getPlayheadBeat(), 7.0)
              && !transportEngine.isPlaying());

        transportEngine.setPausePlayheadMode(PausePlayheadMode::StayAtPause);
        transportEngine.play();
        advance();
        const double pausedBeat = transportEngine.getPlayheadBeat();
        transportEngine.pause();
        check("pause can leave the cursor where playback stopped",
              pausedBeat > 7.0 && approx(transportEngine.getPlayheadBeat(), pausedBeat));
        transportEngine.setPausePlayheadMode(PausePlayheadMode::ReturnToPlaybackStart);
        transportEngine.play();
        transportEngine.setPlayheadBeat(9.0);
        advance();
        transportEngine.pause();
        check("seeking during playback updates the return position",
              approx(transportEngine.getPlayheadBeat(), 9.0));
        transportEngine.stop();
        check("Stop still returns to the project start in either pause mode",
              approx(transportEngine.getPlayheadBeat(), 0.0));
    }

    check("ordinary drag snaps an off-grid part back to the timeline grid",
          approx(1.13 + snapDraggedItemDelta(1.13, 0.37, 0.25), 1.5)
          && approx(1.13 + snapDraggedItemDelta(1.13, -0.12, 0.25), 1.0)
          && approx(1.13 + clampDraggedItemDelta(1.13,
              snapDraggedItemDelta(1.13, 2.0, 0.25), 0.0, 0.8, 0.25), 1.75));

    {
        TrackModel longTimeline;
        const auto originalBars = longTimeline.getBarTimeline(64.0);
        const auto rangedBars = longTimeline.getBarTimelineRange(0.0, 64.0);
        bool sameEarlyBars = originalBars.size() == rangedBars.size();
        for (size_t i = 0; sameEarlyBars && i < originalBars.size(); ++i)
            sameEarlyBars = originalBars[i].barIndex == rangedBars[i].barIndex
                && approx(originalBars[i].startBeat, rangedBars[i].startBeat)
                && approx(originalBars[i].lengthBeats, rangedBars[i].lengthBeats);
        check("visible-range bar generation preserves the original early timeline", sameEarlyBars);
        auto bars = longTimeline.getBarTimelineRange(8192.0, 8212.0);
        check("distant measures keep their grid and absolute bar numbers",
              !bars.empty() && bars.front().barIndex == 2049
              && approx(bars.front().startBeat, 8192.0)
              && longTimeline.getBarAtBeat(8200.0).barIndex == 2051
              && approx(longTimeline.barToStartBeat(2049), 8192.0));
        auto* meterTrack = longTimeline.getTimeSignatureTrack();
        TimeSignatureEvent change;
        change.id = 9999;
        change.startBeat = 8193.0;
        change.numerator = 5;
        change.denominator = 4;
        meterTrack->getTimeSignatures().push_back(change);
        bars = longTimeline.getBarTimelineRange(8192.0, 8212.0);
        check("far time-signature changes preserve shortened transition bars",
              bars.size() >= 2 && approx(bars[0].lengthBeats, 1.0)
              && approx(bars[1].startBeat, 8193.0)
              && bars[1].barIndex == 2050 && bars[1].numerator == 5
              && approx(longTimeline.barToStartBeat(2050), 8193.0));
    }

    {
        MidiModel longMidi;
        TrackModel longTracks;
        auto* track = longTracks.getActiveInstrumentTrack();
        MidiClip latePart;
        latePart.id = 92001;
        latePart.startBeat = 1600.0;
        latePart.lengthBeats = 16.0;
        NoteEvent lateNote;
        lateNote.id = 92002;
        lateNote.startBeat = 1601.0;
        lateNote.pitch = 72;
        latePart.notes.push_back(lateNote);
        track->addClip(latePart);
        longTracks.triggerTracksChanged();
        AudioEngine longEngine(longMidi, false);
        longEngine.setTrackModel(&longTracks);
        juce::UndoManager longUndo;
        PianoRollComponent roll(longMidi, longTracks, longEngine, longUndo);
        roll.setBounds(0, 0, 1100, 620);
        const bool hasLatePart = roll.getCanvas().getTimelineExtentBeats() > 1616.0;
        roll.scrollToBeat(1600.0);
        const bool scrollsPastOldLimit = roll.getViewportScrollX() > 400 * 40;
        roll.zoomInHorizontal();
        const bool zoomKeepsPart = roll.getCanvas().getTimelineExtentBeats() > 1616.0;
        roll.scrollToBeat(3200.0);
        check("piano roll expands to distant MIDI parts and keeps them through zoom",
              hasLatePart && scrollsPastOldLimit && zoomKeepsPart
              && roll.getCanvas().getTimelineExtentBeats() > 3200.0);
    }

    std::string malformedUtf8(16, '\x80');
    malformedUtf8 += "trailing";
    auto repairedString = juce::String(juce::CharPointer_UTF8(malformedUtf8.c_str()));
    check("malformed UTF-8 string stays within a valid result",
          juce::CharPointer_UTF8::isValidString(repairedString.toRawUTF8(), std::numeric_limits<int>::max())
          && repairedString.endsWith("trailing"));

    MidiModel model;
    TrackModel tracks;
    auto* instrument = tracks.getActiveInstrumentTrack();
    auto* clip = tracks.getActiveClip();
    NoteEvent note;
    note.id = 3001;
    note.pitch = 64;
    note.startBeat = 9.0;
    note.lengthBeats = 2.0;
    clip->startBeat = 8.0;
    clip->notes.push_back(note);
    instrument->setVolume(0.45f);
    instrument->setPan(-0.25f);
    const char pluginBytes[] = { 1, 2, 3, 4 };
    juce::MemoryBlock pluginState(pluginBytes, sizeof(pluginBytes));
    instrument->setAssignedVstName("Kontakt");
    instrument->setAssignedVstIdentifier("test-vst-identifier");
    instrument->setAssignedVstState(pluginState);
    ModeEvent auxMode;
    auxMode.id = 4001;
    auxMode.tonic = "G";
    auxMode.tonicPc = 7;
    instrument->getAuxModes().push_back(auxMode);
    tracks.getModeTrack()->getModes().front().tonicPc = 5;
    auto* tempoTrack = tracks.addTrack("Tempo Track", TrackType::Tempo);
    TempoEvent firstTempo;
    firstTempo.id = 5001;
    firstTempo.bpm = 120.0;
    firstTempo.type = TempoTransitionType::Ramp;
    TempoEvent secondTempo;
    secondTempo.id = 5002;
    secondTempo.startBeat = 4.0;
    secondTempo.bpm = 180.0;
    tempoTrack->getTempoEvents() = { firstTempo, secondTempo };
    auto sampleFile = temporaryFiles.make(".wav");
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(
            sampleFile.createOutputStream().release(), 48000.0, 2, 16, {}, 0));
        if (writer != nullptr)
        {
            juce::AudioBuffer<float> samples(2, 4800);
            for (int i = 0; i < samples.getNumSamples(); ++i)
                for (int ch = 0; ch < samples.getNumChannels(); ++ch)
                    samples.setSample(ch, i, (i < 2400 ? 0.08f : 0.7f)
                        * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / 48000.0));
            writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples());
        }
    }
    {
        // Longer than the streaming buffer. The loop starts away from zero
        // and crosses from the pinned samples into the sequential reader.
        auto streamedFile = temporaryFiles.make(".wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> out = streamedFile.createOutputStream();
        auto writer = wav.createWriterFor(out, juce::AudioFormatWriterOptions{}.withSampleRate(44100)
            .withNumChannels(1).withBitsPerSample(16));
        juce::AudioBuffer<float> input(1, 44100);
        for (int i = 0; i < 44100; ++i)
            input.setSample(0, i, i >= 13230 && i < 26460 ? 0.28f : 0.65f);
        bool continuous = writer && writer->writeFromAudioSampleBuffer(input, 0, 44100);
        writer.reset();
        MidiModel streamedModel;
        TrackModel streamedTracks;
        const int id = streamedTracks.addTrack("Stream", TrackType::Audio)->getId();
        continuous &= streamedTracks.importAudioClip(id, streamedFile, 0, 120);
        streamedModel.setLoopRange(0.6, 1.2);
        streamedModel.setLoopEnabled(true);
        AudioEngine engine(streamedModel, false);
        engine.setTrackModel(&streamedTracks);
        engine.audioDeviceAboutToStart(nullptr);
        engine.setPlayheadBeat(0.6);
        engine.play();
        juce::AudioBuffer<float> buffer(2, 441);
        auto render = [&] {
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, buffer.getArrayOfWritePointers(), 2, 441, {});
            return buffer.getRMSLevel(0, 30, 380);
        };
        for (int i = 0; i < 90; ++i)
        {
            continuous &= std::abs(render() - 0.28f) < 0.0001f;
            juce::Thread::sleep(3);
        }
        check("streamed audio loops across the cached head with no missing first block", continuous);
        engine.pause();
        streamedModel.setLoopEnabled(false);
        engine.setPlayheadBeat(0);
        engine.play();
        check("immediate return to the clip start after a nonzero loop plays its first block",
              std::abs(render() - 0.65f) < 0.0001f);
        engine.stop();
    }

    auto* audioTrack = tracks.addTrack("Imported Audio", TrackType::Audio);
    audioTrack->setVolume(0.6f);
    audioTrack->setPan(0.3f);
    juce::UndoManager audioUndo;
    const bool importedAudio = tracks.importAudioClip(audioTrack->getId(), sampleFile, 2.0, 120.0, &audioUndo);
    check("audio import reads duration and timeline placement", importedAudio
          && audioTrack->getAudioClips().size() == 1
          && approx(audioTrack->getAudioClips().front().durationSeconds, 0.1)
          && approx(audioTrack->getAudioClips().front().startBeat, 2.0));
    const bool audioUndone = audioUndo.undo() && audioTrack->getAudioClips().empty();
    const bool audioRedone = audioUndo.redo() && audioTrack->getAudioClips().size() == 1;
    check("audio import undo and redo", audioUndone && audioRedone);
    auto replacementAudioFile = temporaryFiles.make(".wav");
    const bool replacementCopied = sampleFile.copyFileTo(replacementAudioFile);
    const int64_t importedAudioClipId = audioTrack->getAudioClips().empty()
        ? -1 : audioTrack->getAudioClips().front().id;
    const bool relinked = replacementCopied && importedAudioClipId >= 0
        && tracks.replaceAudioClipSource(audioTrack->getId(),
        importedAudioClipId, replacementAudioFile, 120.0, &audioUndo);
    const bool relinkPathChanged = relinked
        && audioTrack->getAudioClips().front().sourcePath == replacementAudioFile.getFullPathName();
    const bool relinkUndone = relinked && audioUndo.undo()
        && audioTrack->getAudioClips().front().sourcePath == sampleFile.getFullPathName();
    check("audio source relink is undoable", relinkPathChanged && relinkUndone);

    {
        TrackModel droppedAudioTracks;
        juce::UndoManager dropUndo;
        const auto initialCount = droppedAudioTracks.getTracks().size();
        const bool dropped = ProjectFile::importAudioAsClip(droppedAudioTracks,
            sampleFile, -1, 7.5, 120.0, &dropUndo);
        const auto* newAudioTrack = dropped ? droppedAudioTracks.getTracks().back().get() : nullptr;
        check("audio file drop creates a track and waveform part at its timeline position",
              newAudioTrack != nullptr && newAudioTrack->getType() == TrackType::Audio
              && newAudioTrack->getAudioClips().size() == 1
              && approx(newAudioTrack->getAudioClips().front().startBeat, 7.5));
        const bool undone = dropped && dropUndo.undo()
            && droppedAudioTracks.getTracks().size() == initialCount;
        const bool redone = undone && dropUndo.redo()
            && droppedAudioTracks.getTracks().size() == initialCount + 1
            && droppedAudioTracks.getTracks().back()->getAudioClips().size() == 1;
        check("new audio track and waveform part undo and redo together", undone && redone);

        const int occupiedTrackId = redone
            ? droppedAudioTracks.getTracks().back()->getId() : -1;
        const auto countBeforeOverlap = droppedAudioTracks.getTracks().size();
        const bool overlapImported = redone && ProjectFile::importAudioAsClip(
            droppedAudioTracks, sampleFile, occupiedTrackId, 7.5, 120.0, &dropUndo);
        check("overlapping audio drop creates a selectable separate track",
              overlapImported && droppedAudioTracks.getTracks().size() == countBeforeOverlap + 1
              && droppedAudioTracks.getTracks().back()->getType() == TrackType::Audio
              && droppedAudioTracks.getTracks().back()->getAudioClips().size() == 1);
        check("overlapping audio drop undo removes its new track",
              overlapImported && dropUndo.undo()
              && droppedAudioTracks.getTracks().size() == countBeforeOverlap);
        const bool sameTrackImported = ProjectFile::importAudioAsClip(
            droppedAudioTracks, sampleFile, occupiedTrackId, 8.0, 120.0, &dropUndo);
        const auto* occupiedTrack = droppedAudioTracks.getTrackById(occupiedTrackId);
        check("nonoverlapping audio drop stays on the selected audio track",
              sameTrackImported && droppedAudioTracks.getTracks().size() == countBeforeOverlap
              && occupiedTrack != nullptr && occupiedTrack->getAudioClips().size() == 2
              && approx(occupiedTrack->getAudioClips().back().startBeat, 8.0));
        if (sameTrackImported)
            dropUndo.undo();

        auto invalidAudio = temporaryFiles.make(".wav");
        invalidAudio.replaceWithText("not an audio file");
        const auto countBeforeFailure = droppedAudioTracks.getTracks().size();
        check("invalid dropped audio leaves no empty track",
              !ProjectFile::importAudioAsClip(droppedAudioTracks, invalidAudio,
                  -1, 0.0, 120.0, &dropUndo)
              && droppedAudioTracks.getTracks().size() == countBeforeFailure);
    }

    {
        TrackModel splitTracks;
        auto* splitInstrument = splitTracks.getActiveInstrumentTrack();
        auto* splitClip = splitTracks.getActiveClip();
        splitClip->startBeat = 8.0;
        splitClip->lengthBeats = 4.0;
        NoteEvent crossingNote;
        crossingNote.id = 8001;
        crossingNote.pitch = 60;
        crossingNote.startBeat = 9.0;
        crossingNote.lengthBeats = 2.0;
        NoteEvent rightNote = crossingNote;
        rightNote.id = 8002;
        rightNote.pitch = 67;
        rightNote.startBeat = 10.5;
        rightNote.lengthBeats = 0.5;
        splitClip->notes = { crossingNote, rightNote };
        juce::UndoManager splitUndo;
        const bool midiSplit = splitTracks.splitMidiClip(splitInstrument->getId(), splitClip->id,
                                                         10.0, &splitUndo);
        const auto& pieces = splitInstrument->getClips();
        bool separatedNotes = midiSplit && pieces.size() == 2;
        if (separatedNotes)
            separatedNotes = approx(pieces[0].lengthBeats, 2.0)
                && pieces[0].notes.size() == 1
                && approx(pieces[0].notes[0].lengthBeats, 1.0)
                && approx(pieces[1].startBeat, 10.0)
                && pieces[1].notes.size() == 2
                && pieces[1].notes[0].id != pieces[0].notes[0].id
                && approx(pieces[1].notes[0].startBeat, 10.0)
                && approx(pieces[1].notes[0].lengthBeats, 1.0)
                && approx(pieces[1].notes[1].startBeat, 10.5);
        check("MIDI split separates crossing notes at the absolute beat", separatedNotes);
        check("MIDI split undo and redo", midiSplit && splitUndo.undo()
              && splitInstrument->getClips().size() == 1
              && splitUndo.redo() && splitInstrument->getClips().size() == 2);
    }

    {
        MidiModel splitMidi;
        TrackModel splitTracks;
        auto* splitAudio = splitTracks.addTrack("Split Audio", TrackType::Audio);
        juce::UndoManager splitUndo;
        const bool imported = splitTracks.importAudioClip(splitAudio->getId(), sampleFile,
                                                           0.0, 120.0);
        const int64_t sourceId = imported ? splitAudio->getAudioClips().front().id : -1;
        const bool divided = imported && splitTracks.splitAudioClip(splitAudio->getId(),
                                                sourceId, 0.1, 120.0, &splitUndo);
        const auto& pieces = splitAudio->getAudioClips();
        check("audio split retains the second segment source offset", divided
              && pieces.size() == 2
              && approx(pieces[0].durationSeconds, 0.05)
              && approx(pieces[1].startBeat, 0.1)
              && approx(pieces[1].sourceOffsetSeconds, 0.05)
              && approx(pieces[1].durationSeconds, 0.05));
        check("audio split undo and redo", divided && splitUndo.undo()
              && splitAudio->getAudioClips().size() == 1
              && splitUndo.redo() && splitAudio->getAudioClips().size() == 2);

        auto splitProject = temporaryFiles.make(".reharm");
        TrackModel restoredTracks;
        MidiModel restoredMidi;
        const bool restored = divided
            && ProjectFile::saveProject(splitMidi, splitProject, &splitTracks)
            && ProjectFile::loadProject(restoredMidi, splitProject, &restoredTracks);
        const auto* restoredAudio = restoredTracks.getTrackById(splitAudio->getId());
        check("audio source offset survives project reopen", restored
              && restoredAudio != nullptr && restoredAudio->getAudioClips().size() == 2
              && approx(restoredAudio->getAudioClips()[1].sourceOffsetSeconds, 0.05));

        if (divided)
        {
            AudioEngine splitEngine(splitMidi, false);
            splitEngine.setTrackModel(&splitTracks);
            splitEngine.audioDeviceAboutToStart(nullptr);
            juce::AudioIODeviceCallbackContext context;
            float left[512] = {}, right[512] = {};
            float* outputs[] = { left, right };
            auto measure = [&](double beat) {
                splitEngine.setPlayheadBeat(beat);
                juce::Thread::sleep(30);
                splitEngine.play();
                double level = 0.0;
                for (int block = 0; block < 4; ++block)
                {
                    splitEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 512, context);
                    if (block >= 1)
                        for (float value : left) level += std::abs(value);
                    juce::Thread::sleep(5);
                }
                splitEngine.stop();
                return level;
            };
            const double firstHalf = measure(0.0);
            const double secondHalf = measure(0.1);
            check("audio split plays the correct source segment", firstHalf > 0.1
                  && secondHalf > firstHalf * 3.0);
        }
    }

    TrackModel tempoAudioTracks;
    auto* tempoForAudio = tempoAudioTracks.addTrack("Tempo", TrackType::Tempo);
    TempoEvent tempoAtZero;
    tempoAtZero.id = 7101;
    tempoAtZero.bpm = 120.0;
    TempoEvent tempoAtFour;
    tempoAtFour.id = 7102;
    tempoAtFour.startBeat = 4.0;
    tempoAtFour.bpm = 60.0;
    tempoForAudio->getTempoEvents() = { tempoAtZero, tempoAtFour };
    tempoAudioTracks.triggerTempoChanged();
    auto* crossingAudio = tempoAudioTracks.addTrack("Crossing tempo", TrackType::Audio);
    const bool crossingImported = tempoAudioTracks.importAudioClip(crossingAudio->getId(),
                                                                    sampleFile, 3.9, 120.0);
    check("audio timing follows tempo changes", crossingImported
          && approx(tempoAudioTracks.getSecondsBetweenBeats(0.0, 6.0), 4.0)
          && approx(crossingAudio->getAudioClips().front().lengthBeats, 0.15));
    if (crossingImported)
    {
        crossingAudio->getAudioClips().front().startBeat = 4.0;
        tempoAudioTracks.triggerTracksChanged();
    }
    check("moving audio updates its end across tempo regions", crossingImported
          && approx(crossingAudio->getAudioClips().front().lengthBeats, 0.1));
    tempoForAudio->getTempoEvents()[1].bpm = 120.0;
    tempoAudioTracks.triggerTempoChanged();
    check("audio block length refreshes after tempo edit",
          crossingImported && approx(crossingAudio->getAudioClips().front().lengthBeats, 0.2));

    {
        MidiModel fallbackModel;
        fallbackModel.setBpm(90.0);
        TrackModel fallbackTracks;
        auto* fallbackAudio = fallbackTracks.addTrack("No tempo track", TrackType::Audio);
        AudioEngine fallbackEngine(fallbackModel, false);
        fallbackEngine.setTrackModel(&fallbackTracks);
        const bool imported = fallbackTracks.importAudioClip(fallbackAudio->getId(), sampleFile,
                                                               0.0, fallbackModel.getBpm());
        check("audio timing uses project tempo without a tempo track", imported
              && approx(fallbackAudio->getAudioClips().front().lengthBeats, 0.15));
        fallbackModel.setBpm(60.0);
        check("audio timing responds to project BPM change", imported
              && approx(fallbackAudio->getAudioClips().front().lengthBeats, 0.1));
        auto fallbackProjectFile = temporaryFiles.make(".reharm");
        MidiModel restoredFallbackModel;
        TrackModel restoredFallbackTracks;
        const bool fallbackRestored = imported
            && ProjectFile::saveProject(fallbackModel, fallbackProjectFile, &fallbackTracks)
            && ProjectFile::loadProject(restoredFallbackModel, fallbackProjectFile,
                                        &restoredFallbackTracks);
        auto* restoredFallbackAudio = restoredFallbackTracks.getTrackById(fallbackAudio->getId());
        check("audio BPM survives project reopen without a tempo track", fallbackRestored
              && approx(restoredFallbackModel.getBpm(), 60.0)
              && restoredFallbackAudio != nullptr
              && restoredFallbackAudio->getAudioClips().size() == 1
              && approx(restoredFallbackAudio->getAudioClips().front().lengthBeats, 0.1));
    }

    {
        MidiModel offlineModel;
        TrackModel offlineTracks;
        auto* offlineAudio = offlineTracks.addTrack("Playback", TrackType::Audio);
        offlineAudio->setVolume(0.6f);
        offlineAudio->setPan(0.5f);
        const bool prepared = offlineTracks.importAudioClip(offlineAudio->getId(), sampleFile,
                                                              0.0, 120.0);
        AudioEngine offlineEngine(offlineModel, false);
        offlineEngine.setTrackModel(&offlineTracks);
        offlineEngine.audioDeviceAboutToStart(nullptr);
        juce::Thread::sleep(30); // Allow the read-ahead thread to fill its first block.
        offlineEngine.play();
        juce::AudioIODeviceCallbackContext context;
        float left[512] = {}, right[512] = {};
        float* outputs[] = { left, right };
        double leftLevel = 0.0, rightLevel = 0.0;
        for (int block = 0; block < 5; ++block)
        {
            offlineEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 512, context);
            for (int i = 0; i < 512; ++i)
            {
                leftLevel += std::abs(left[i]);
                rightLevel += std::abs(right[i]);
            }
            juce::Thread::sleep(5);
        }
        check("audio playback and track pan", prepared && rightLevel > 1.0
              && leftLevel > 0.1 && rightLevel > leftLevel * 1.5);
        offlineEngine.setPlayheadBeat(0.0);
        offlineModel.setLoopRange(0, 0.02); // Exactly 441 source-time frames at 44.1 kHz.
        offlineModel.setLoopEnabled(true);
        std::vector<float> firstPass;
        bool repeats = true;
        for (int pass = 0; pass < 6; ++pass)
        {
            offlineEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 441, context);
            if (pass == 0) firstPass.assign(left, left + 441);
            else
                for (int sample = 0; sample < 441; ++sample)
                    repeats &= std::abs(firstPass[(size_t)sample] - left[sample]) < 1.0e-5f;
        }
        check("short audio loops seek at every wrap despite sample-rate conversion",
              repeats && juce::FloatVectorOperations::findMaximum(left, 441) > 0.01f);
        const auto pauseTime = juce::Time::getMillisecondCounterHiRes();
        offlineEngine.pause();
        const double pauseMs = juce::Time::getMillisecondCounterHiRes() - pauseTime;
        offlineEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 512, context);
        check("pausing an audio clip neither waits for a future callback nor leaks sound",
              pauseMs < 500.0 && juce::FloatVectorOperations::findMaximum(left, 512) == 0.0f);
        offlineModel.setLoopEnabled(false);
        offlineEngine.setPlayheadBeat(0.12);
        offlineEngine.play();
        offlineEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 512, context);
        check("audio seeks to the correct source position after a paused loop",
              juce::FloatVectorOperations::findMaximum(left, 512) > 0.1f);
        offlineAudio->setMuted(true);
        offlineTracks.triggerTracksChanged();
        offlineEngine.audioDeviceIOCallbackWithContext(nullptr, 0, outputs, 2, 512, context);
        bool silent = true;
        for (int i = 0; i < 512; ++i)
            silent = silent && std::abs(left[i]) < 1.0e-5f && std::abs(right[i]) < 1.0e-5f;
        check("audio track mute is silent", silent);
        offlineEngine.stop();
    }
    tracks.getTimeSignatureTrack()->getTimeSignatures().push_back({ 6001, 8.0, 16.0, 3, 4 });
    tracks.setChordDisplayMode(ChordDisplayMode::RomanOnly);
    tracks.triggerTracksChanged();
    tracks.triggerTempoChanged();
    model.setScaleName("Dorian");
    model.setColoringMode(ColoringMode::DegreeFunction);
    model.setAllNotes(clip->notes);

    auto playback = tracks.getPlaybackSnapshot();
    check("absolute note position in playback snapshot", playback != nullptr && playback->size() == 1
          && approx(playback->front().startBeat, 9.0));
    check("ramped tempo snapshot", approx(tracks.getTempoAtBeat(2.0), 150.0));

    auto projectFile = temporaryFiles.make(".reharm");
    bool saved = ProjectFile::saveProject(model, projectFile, &tracks);
    MidiModel loadedModel;
    TrackModel loadedTracks;
    bool loaded = saved && ProjectFile::loadProject(loadedModel, projectFile, &loadedTracks);
    auto* loadedInstrument = loadedTracks.getTrackById(instrument->getId());
    auto* loadedAudio = loadedTracks.getTrackById(audioTrack->getId());
    auto* loadedTempo = loadedTracks.getTempoTrack();
    auto* loadedMode = loadedTracks.getModeTrack();
    check("project round trip", loaded && loadedInstrument != nullptr && loadedTempo != nullptr
          && loadedMode != nullptr && loadedModel.getScaleName() == "Dorian"
          && loadedModel.getColoringMode() == ColoringMode::DegreeFunction
          && approx(loadedInstrument->getVolume(), 0.45) && approx(loadedInstrument->getPan(), -0.25)
          && loadedInstrument->getAssignedVstIdentifier() == "test-vst-identifier"
          && loadedInstrument->getAssignedVstState() == pluginState
          && loadedInstrument->getAuxModes().size() == 1
          && loadedInstrument->getAuxModes().front().tonicPc == 7
          && loadedMode->getModes().front().tonicPc == 5
          && loadedTempo->getTempoEvents().size() == 2
          && approx(loadedTracks.getTempoAtBeat(2.0), 150.0)
          && loadedTracks.getChordDisplayMode() == ChordDisplayMode::RomanOnly);
    check("audio track project round trip", loadedAudio != nullptr
          && loadedAudio->getType() == TrackType::Audio
          && approx(loadedAudio->getVolume(), 0.6)
          && approx(loadedAudio->getPan(), 0.3)
          && loadedAudio->getAudioClips().size() == 1
          && loadedAudio->getAudioClips().front().sourcePath == sampleFile.getFullPathName()
          && approx(loadedAudio->getAudioClips().front().durationSeconds, 0.1));
    int maxTrackId = 0;
    for (const auto& track : loadedTracks.getTracks())
        maxTrackId = std::max(maxTrackId, track->getId());
    auto* addedTrack = loadedTracks.addTrack("After Load", TrackType::Instrument);
    check("track IDs remain unique after load", addedTrack != nullptr && addedTrack->getId() > maxTrackId);

    auto brokenFile = temporaryFiles.make(".reharm");
    brokenFile.replaceWithText("{\"version\":3,\"tracks\":\"invalid\"}");
    auto notesBefore = loadedModel.getNotes().size();
    auto tracksBefore = loadedTracks.getTracks().size();
    check("invalid project preserves current data",
          !ProjectFile::loadProject(loadedModel, brokenFile, &loadedTracks)
          && loadedModel.getNotes().size() == notesBefore
          && loadedTracks.getTracks().size() == tracksBefore);

    auto overflowFile = temporaryFiles.make(".reharm");
    overflowFile.replaceWithText("{\"version\":3,\"tracks\":[{\"id\":1,\"type\":0,"
                                 "\"clips\":[{\"id\":1e300,\"startBeat\":0,\"lengthBeats\":16}]}]}");
    check("out-of-range event ID is rejected without changing the project",
          !ProjectFile::loadProject(loadedModel, overflowFile, &loadedTracks)
          && loadedModel.getNotes().size() == notesBefore
          && loadedTracks.getTracks().size() == tracksBefore);

    auto maliciousStateFile = temporaryFiles.make(".reharm");
    maliciousStateFile.replaceWithText("{\"version\":3,\"tracks\":[{\"id\":1,\"type\":0,"
                                       "\"assignedVstState\":\"9999999999999999.\"}]}");
    check("invalid plugin state length is rejected without changing the project",
          !ProjectFile::loadProject(loadedModel, maliciousStateFile, &loadedTracks)
          && loadedModel.getNotes().size() == notesBefore
          && loadedTracks.getTracks().size() == tracksBefore);

    auto midiFile = temporaryFiles.make(".mid");
    bool exported = loaded && ProjectFile::exportMidi(loadedModel, midiFile, &loadedTracks, -1.0, -1.0);
    juce::FileInputStream midiStream(midiFile);
    juce::MidiFile exportedMidi;
    bool parsedExport = exported && midiStream.openedOk() && exportedMidi.readFrom(midiStream);
    bool foundTempoChange = false, foundSignatureChange = false, foundNoteAtNine = false;
    if (parsedExport)
        for (int t = 0; t < exportedMidi.getNumTracks(); ++t)
            for (int i = 0; i < exportedMidi.getTrack(t)->getNumEvents(); ++i)
            {
                const auto& message = exportedMidi.getTrack(t)->getEventPointer(i)->message;
                foundTempoChange |= message.isTempoMetaEvent() && approx(message.getTimeStamp(), 4.0 * 960.0);
                foundSignatureChange |= message.isTimeSignatureMetaEvent() && approx(message.getTimeStamp(), 8.0 * 960.0);
                foundNoteAtNine |= message.isNoteOn() && approx(message.getTimeStamp(), 9.0 * 960.0);
            }
    check("MIDI export keeps tempo and signature changes", parsedExport && foundTempoChange && foundSignatureChange);
    check("MIDI export uses absolute note positions", parsedExport && foundNoteAtNine);

    loadedInstrument->setMuted(true);
    loadedTracks.triggerTracksChanged();
    auto mutedFile = temporaryFiles.make(".mid");
    bool mutedExport = ProjectFile::exportMidi(loadedModel, mutedFile, &loadedTracks, -1.0, -1.0);
    juce::FileInputStream mutedStream(mutedFile);
    juce::MidiFile mutedMidi;
    bool parsedMuted = mutedExport && mutedStream.openedOk() && mutedMidi.readFrom(mutedStream);
    int noteOns = 0;
    if (parsedMuted)
        for (int t = 0; t < mutedMidi.getNumTracks(); ++t)
            for (int i = 0; i < mutedMidi.getTrack(t)->getNumEvents(); ++i)
                if (mutedMidi.getTrack(t)->getEventPointer(i)->message.isNoteOn()) ++noteOns;
    check("muted tracks stay silent in MIDI export", parsedMuted && noteOns == 0);

    juce::MidiFile channelMidi;
    channelMidi.setTicksPerQuarterNote(960);
    juce::MidiMessageSequence sequence;
    sequence.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
    sequence.addEvent(juce::MidiMessage::noteOn(2, 60, (juce::uint8)100), 240);
    sequence.addEvent(juce::MidiMessage::noteOff(1, 60), 480);
    sequence.addEvent(juce::MidiMessage::noteOff(2, 60), 960);
    channelMidi.addTrack(sequence);
    auto channelFile = temporaryFiles.make(".mid");
    juce::FileOutputStream channelStream(channelFile);
    bool channelWritten = channelStream.openedOk() && channelMidi.writeTo(channelStream);
    channelStream.flush();
    MidiModel imported;
    bool channelImported = channelWritten && ProjectFile::importMidi(imported, channelFile);
    check("MIDI channels pair note offs independently", channelImported && imported.getNotes().size() == 2
          && approx(imported.getNotes()[0].lengthBeats, 0.5)
          && approx(imported.getNotes()[1].lengthBeats, 0.75));

    {
        bool preserved = true, reversible = true;
        for (int kind = 0; kind < 7; ++kind)
        {
            MidiModel m;
            TrackModel t;
            juce::UndoManager history;
            auto* original = t.getActiveInstrumentTrack();
            const int id = original->getId();
            if (kind == 1) original->setName("Personal Rhodes");
            if (kind == 2) original->setLocked(true);
            if (kind == 3) original->setVolume(0.35f);
            if (kind == 4) original->setAssignedVstState(juce::MemoryBlock("patch", 5));
            if (kind == 5) original->setAssignedVstIdentifier("custom");
            if (kind == 6) t.getActiveClip()->name = "My part";
            const auto before = ProjectFile::contentDigest(m, t);
            const auto startId = t.getActiveClipId();
            const bool ok = ProjectFile::importMidi(m, channelFile, &t, &history);
            const auto after = ProjectFile::contentDigest(m, t);
            preserved &= ok && m.getNotes().size() == 2 && t.getActiveTrackId() != id
                && (kind == 0 ? t.getTrackById(id) == nullptr : t.getTrackById(id) == original);
            reversible &= history.undo() && !history.canUndo() && t.getActiveTrackId() == id
                && t.getActiveClipId() == startId && ProjectFile::contentDigest(m, t) == before
                && history.redo() && ProjectFile::contentDigest(m, t) == after;
        }
        check("MIDI import removes only a pristine factory placeholder", preserved);
        check("menu MIDI import is one reversible transaction with active clip restored", reversible);
    }

    {
        MidiModel droppedModel;
        droppedModel.setBpm(137.0);
        TrackModel droppedTracks;
        juce::UndoManager dropUndo;
        const int targetId = droppedTracks.getActiveTrackId();
        auto* target = droppedTracks.getTrackById(targetId);
        const auto originalCount = target->getClips().size();
        const auto originalTrackCount = droppedTracks.getTracks().size();
        const bool dropped = ProjectFile::importMidiAsClips(droppedModel,
            channelFile, droppedTracks, targetId, 20.25, &dropUndo);
        const auto& clips = target->getClips();
        bool placed = dropped && clips.size() == originalCount + 1
            && approx(droppedModel.getBpm(), 137.0)
            && droppedTracks.getTracks().size() == originalTrackCount;
        if (placed)
        {
            const auto& part = clips.back();
            placed = approx(part.startBeat, 20.25) && part.notes.size() == 2
                && approx(part.notes[0].startBeat, 20.25)
                && approx(part.notes[1].startBeat, 20.5)
                && part.notes[0].id != part.notes[1].id;
        }
        check("MIDI drop adds a part at the target beat without changing the project", placed);
        const bool undone = dropped && dropUndo.undo()
            && target->getClips().size() == originalCount;
        const bool redone = undone && dropUndo.redo()
            && target->getClips().size() == originalCount + 1;
        check("dropped MIDI part undo and redo", undone && redone);

        const auto beforeOverlapCount = droppedTracks.getTracks().size();
        const auto beforeTargetCount = target->getClips().size();
        const bool overlapImported = ProjectFile::importMidiAsClips(droppedModel,
            channelFile, droppedTracks, targetId, 5.25, &dropUndo);
        const auto* overlapTrack = overlapImported ? droppedTracks.getTracks().back().get() : nullptr;
        check("overlapping MIDI drop creates a usable separate track",
              overlapTrack != nullptr && overlapTrack->getType() == TrackType::Instrument
              && droppedTracks.getTracks().size() == beforeOverlapCount + 1
              && target->getClips().size() == beforeTargetCount
              && overlapTrack->getClips().size() == 1
              && approx(overlapTrack->getClips().front().startBeat, 5.25));
        check("overlapping MIDI drop undo removes its new track",
              overlapImported && dropUndo.undo()
              && droppedTracks.getTracks().size() == beforeOverlapCount);
    }

    {
        juce::MidiFile multiTrackMidi;
        multiTrackMidi.setTicksPerQuarterNote(960);
        for (int pitch : { 60, 67 })
        {
            juce::MidiMessageSequence part;
            part.addEvent(juce::MidiMessage::noteOn(1, pitch, (juce::uint8)100), 0);
            part.addEvent(juce::MidiMessage::noteOff(1, pitch), 960);
            multiTrackMidi.addTrack(part);
        }
        auto multiFile = temporaryFiles.make(".mid");
        juce::FileOutputStream multiStream(multiFile);
        const bool written = multiStream.openedOk() && multiTrackMidi.writeTo(multiStream);
        multiStream.flush();
        MidiModel multiModel;
        TrackModel multiTracks;
        juce::UndoManager multiUndo;
        const auto trackCount = multiTracks.getTracks().size();
        auto* preferred = multiTracks.getActiveInstrumentTrack();
        const auto partCount = preferred->getClips().size();
        const bool dropped = written && ProjectFile::importMidiAsClips(multiModel,
            multiFile, multiTracks, preferred->getId(), 20.0, &multiUndo);
        const bool placed = dropped && multiTracks.getTracks().size() == trackCount + 1
            && preferred->getClips().size() == partCount + 1
            && multiTracks.getTracks().back()->getClips().size() == 1
            && approx(multiTracks.getTracks().back()->getClips().front().startBeat, 20.0);
        check("multitrack MIDI drop keeps each source part on its own track", placed);
        const bool undone = dropped && multiUndo.undo()
            && multiTracks.getTracks().size() == trackCount
            && preferred->getClips().size() == partCount;
        const bool redone = undone && multiUndo.redo()
            && multiTracks.getTracks().size() == trackCount + 1
            && preferred->getClips().size() == partCount + 1;
        check("multitrack MIDI drop is one undo step", undone && redone);
    }

    juce::MidiFile smpteMidi;
    smpteMidi.setSmpteTimeFormat(25, 40);
    juce::MidiMessageSequence smpteSequence;
    smpteSequence.addEvent(juce::MidiMessage::tempoMetaEvent(500000), 0);
    smpteSequence.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
    smpteSequence.addEvent(juce::MidiMessage::noteOff(1, 60), 1000);
    smpteMidi.addTrack(smpteSequence);
    auto smpteFile = temporaryFiles.make(".mid");
    juce::FileOutputStream smpteStream(smpteFile);
    bool smpteWritten = smpteStream.openedOk() && smpteMidi.writeTo(smpteStream);
    smpteStream.flush();
    MidiModel smpteImported;
    bool smpteLoaded = smpteWritten && ProjectFile::importMidi(smpteImported, smpteFile);
    check("SMPTE MIDI timing", smpteLoaded && smpteImported.getNotes().size() == 1
          && approx(smpteImported.getNotes().front().lengthBeats, 2.0));

    TrackModel duplicateModel;
    auto* sourceTrack = duplicateModel.getActiveInstrumentTrack();
    sourceTrack->setAssignedVstName("Kontakt");
    sourceTrack->setAssignedVstIdentifier("test-vst-identifier");
    sourceTrack->setAssignedVstState(pluginState);
    const int sourceTrackId = sourceTrack->getId();
    auto* duplicate = duplicateModel.duplicateTrack(sourceTrackId);
    const int duplicateId = duplicate != nullptr ? duplicate->getId() : -1;
    check("duplicated instrument tracks keep independent IDs and plugin assignments",
          duplicate != nullptr && duplicateId != sourceTrackId
          && duplicate->getAssignedVstIdentifier() == "test-vst-identifier"
          && duplicate->getAssignedVstState() == pluginState);
    duplicateModel.removeTrack(duplicateId);
    check("removing a copied track does not change the active source track",
          duplicateModel.getActiveTrackId() == sourceTrackId);

    TrackModel focusTracks;
    MidiModel focusMidi;
    auto* sourceClip = focusTracks.getActiveClip();
    auto* focusTarget = focusTracks.addTrack("Second Instrument", TrackType::Instrument);
    MidiClip targetClip;
    targetClip.id = 9001;
    NoteEvent targetNote;
    targetNote.id = 9002;
    targetNote.pitch = 72;
    targetClip.notes.push_back(targetNote);
    focusTarget->addClip(targetClip);
    NoteEvent editedSourceNote;
    editedSourceNote.id = 9003;
    editedSourceNote.pitch = 60;
    focusMidi.setAllNotes({ editedSourceNote }, false);
    focusTracks.setActiveClip(focusTarget->getId(), targetClip.id, &focusMidi);
    check("switching instrument tracks preserves and displays each clip's own notes",
          sourceClip != nullptr && sourceClip->notes.size() == 1 && sourceClip->notes.front().pitch == 60
          && focusTracks.getActiveTrackId() == focusTarget->getId()
          && focusMidi.getNotes().size() == 1 && focusMidi.getNotes().front().pitch == 72);

    {
        MidiModel partMidi;
        TrackModel partTracks;
        auto* partTrack = partTracks.getActiveInstrumentTrack();
        auto* firstPart = partTracks.getActiveClip();
        const int64_t firstPartId = firstPart->id;
        NoteEvent firstNote;
        firstNote.id = 9301;
        firstNote.pitch = 60;
        firstNote.startBeat = 1.0;
        firstPart->notes = { firstNote };
        MidiClip secondPart;
        secondPart.id = 9302;
        secondPart.startBeat = 16.0;
        secondPart.lengthBeats = 8.0;
        NoteEvent secondNote = firstNote;
        secondNote.id = 9303;
        secondNote.pitch = 64;
        secondNote.startBeat = 18.0;
        secondPart.notes = { secondNote };
        partTrack->getClips().push_back(secondPart);
        partMidi.setAllNotes({ firstNote }, false);
        AudioEngine partAudio(partMidi, false);
        partAudio.setTrackModel(&partTracks);
        juce::UndoManager partUndo;
        PianoRollCanvas canvas(partMidi, partTracks, partAudio, partUndo);
        TrackArrangerComponent arranger(partTracks, partMidi, partAudio, partUndo, {});
        arranger.setBounds(0, 0, 900, 600);
        arranger.setVisible(true);
        const auto visibleTracks = partTracks.getVisibleTracks();
        int instrumentRow = -1;
        for (int i = 0; i < (int)visibleTracks.size(); ++i)
            if (visibleTracks[(size_t)i]->getId() == partTrack->getId())
                instrumentRow = i;
        int droppedTrackId = -1;
        double droppedBeat = -1.0;
        const bool hitInstrument = instrumentRow >= 0
            && arranger.getFileDropTarget({ 298, 24 + instrumentRow * 44 + 22 },
                                          droppedTrackId, droppedBeat);
        check("file drop chooses the arranger track and snapped time",
              hitInstrument && droppedTrackId == partTrack->getId()
              && approx(droppedBeat, partMidi.quantizeBeat(108.0 / 25.0)));
        const bool hitEmptySpace = arranger.getFileDropTarget(
            { 298, 24 + (int)visibleTracks.size() * 44 + 10 }, droppedTrackId, droppedBeat);
        check("file drop on empty arranger space keeps its time and creates a track",
              hitEmptySpace && droppedTrackId == -1
              && approx(droppedBeat, partMidi.quantizeBeat(108.0 / 25.0)));
        auto click = [&](double beat, int pitch) {
            const juce::Point<float> position(canvas.beatToX(beat),
                canvas.pitchToY(pitch) + canvas.getNoteHeight() * 0.5f);
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(),
                position, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &canvas, &canvas,
                now, position, now, 1, false);
            canvas.mouseDown(event);
            canvas.mouseUp(event);
        };
        click(17.0, 60);
        check("clicking another MIDI part background changes piano-roll focus",
              partTracks.getActiveClipId() == secondPart.id
              && partMidi.getNotes().size() == 1
              && partMidi.getNotes().front().pitch == 64);
        click(1.2, 60);
        check("clicking a dimmed note changes MIDI part without an empty undo step",
              partTracks.getActiveClipId() == firstPartId
              && partMidi.getNotes().size() == 1
              && partMidi.getNotes().front().pitch == 60
              && !partUndo.canUndo());
        partMidi.setCurrentTool(ToolType::Draw);
        click(17.0, 60);
        check("draw tool first focuses another part without adding a note",
              partTracks.getActiveClipId() == secondPart.id
              && partTrack->getClips()[1].notes.size() == 1 && !partUndo.canUndo());
        partMidi.setCurrentTool(ToolType::Erase);
        click(1.2, 60);
        check("erase tool first focuses a dimmed note without deleting it",
              partTracks.getActiveClipId() == firstPartId
              && partTrack->getClips()[0].notes.size() == 1 && !partUndo.canUndo());

        auto clickBoundary = [&] {
            const juce::Point<float> p(190.0f + 16.0f * arranger.getPixelsPerBeat(), 24.0f + instrumentRow * 44.0f + 22.0f);
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(),
                p, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &arranger, &arranger, now, p, now, 1, false);
            arranger.mouseDown(e);
            arranger.mouseUp(e);
        };
        partMidi.setCurrentTool(ToolType::Erase);
        clickBoundary();
        check("one eraser click on a shared arranger edge removes only the right part and supports undo",
              partTrack->getClips().size() == 1 && partTrack->getClips()[0].id == firstPartId
              && partUndo.undo() && partTrack->getClips().size() == 2 && partTrack->getClips()[1].id == secondPart.id);
        partMidi.setCurrentTool(ToolType::Mute);
        clickBoundary();
        check("mute at the same boundary targets only the right part and can be undone",
              partTrack->getClips().size() == 2 && !partTrack->getClips()[0].isMuted
              && partTrack->getClips()[1].isMuted && partUndo.undo() && !partTrack->getClips()[1].isMuted);
        partTrack->setLocked(true);
        partMidi.setCurrentTool(ToolType::Erase);
        clickBoundary();
        check("locked arranger parts are unchanged by erasing a boundary",
              partTrack->getClips().size() == 2 && !partUndo.canUndo());
        partTrack->setLocked(false);
        partTrack->getClips().clear();
        partTracks.triggerTracksChanged();
        const auto beforeDraw = ProjectFile::contentDigest(partMidi, partTracks);
        auto drawWithoutPart = [&](ToolType tool, int modifiers, int clicks) {
            partMidi.setCurrentTool(tool);
            const juce::Point<float> p(canvas.beatToX(1.0), canvas.pitchToY(60) + canvas.getNoteHeight() * 0.5f);
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), p,
                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | modifiers),
                1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &canvas, &canvas, now, p, now, clicks, false);
            canvas.mouseDown(e);
            canvas.mouseUp(e);
            return !partTracks.getActiveClip() && partMidi.getNotes().empty() && !partUndo.canUndo()
                && beforeDraw == ProjectFile::contentDigest(partMidi, partTracks);
        };
        check("draw, Alt-click and double-click never create unsavable notes on an empty track",
              drawWithoutPart(ToolType::Draw, 0, 1)
              && drawWithoutPart(ToolType::Select, juce::ModifierKeys::altModifier, 1)
              && drawWithoutPart(ToolType::Select, 0, 2));
    }

    {
        MidiModel previewMidi;
        TrackModel previewTracks;
        AudioEngine previewAudio(previewMidi, false);
        previewAudio.setTrackModel(&previewTracks);
        juce::UndoManager previewUndo;
        PianoRollCanvas previewCanvas(previewMidi, previewTracks, previewAudio, previewUndo);
        NoteEvent note;
        note.id = 94001;
        note.pitch = 60;
        previewMidi.setAllNotes({ note }, true);
        previewMidi.getNotes().front().pitch = 62;
        previewMidi.triggerNotePreviewChanged(true);
        const bool stoppedPreviewDeferred = previewTracks.getPlaybackSnapshot()->front().pitch == 60
            && previewTracks.getActiveClip()->notes.front().pitch == 62;
        previewAudio.play();
        const bool playStartsWithLatestNote = previewTracks.getPlaybackSnapshot()->front().pitch == 62;
        previewMidi.getNotes().front().pitch = 64;
        previewMidi.triggerNotePreviewChanged(true);
        const auto position = juce::Point<float>(0.0f, 0.0f);
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent release(juce::Desktop::getInstance().getMainMouseSource(),
            position, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
            &previewCanvas, &previewCanvas, now, position, now, 1, false);
        previewCanvas.mouseUp(release);
        const bool releaseFlushesPreview = previewTracks.getPlaybackSnapshot()->front().pitch == 64
            && previewTracks.getActiveClip()->notes.front().pitch == 64
            && previewMidi.getNotesSnapshot()->front().pitch == 64;
        previewAudio.pause();
        check("piano-roll preview batches snapshots and flushes on Play and mouse release",
              stoppedPreviewDeferred && playStartsWithLatestNote && releaseFlushesPreview);
    }

    {
        auto legacy = temporaryFiles.make(".reharm");
        legacy.replaceWithText(R"({"version":3,"tracks":[
            {"id":20,"type":3,"timeSignatures":[{"id":101,"startBeat":0}]},
            {"id":21,"type":6,"tempoEvents":[{"id":102,"startBeat":0,"type":1},{"id":103,"startBeat":4,"bpm":90}]}
        ]})");
        MidiModel m;
        TrackModel t;
        check("missing legacy meter and ramp values retain valid 4/4 and 120 BPM defaults",
              ProjectFile::loadProject(m, legacy, &t)
              && t.getTimeSignatureTrack() && !t.getTimeSignatureTrack()->getTimeSignatures().empty()
              && t.getTimeSignatureTrack()->getTimeSignatures().front().numerator == 4
              && t.getTimeSignatureTrack()->getTimeSignatures().front().denominator == 4
              && t.getTempoTrack() && !t.getTempoTrack()->getTempoEvents().empty()
              && t.getTempoTrack()->getTempoEvents().front().bpm == 120
              && approx(t.getTempoAtBeat(2), 105));
    }

    {
        std::vector<TempoEvent> points { { 1, 3.75, 128 }, { 2, 4, 90 }, { 3, 4.25, 110 } };
        const int index = ArrangerHitTest::tempo(points, 4.05);
        check("a tempo popup targets only the closest node even after reordering",
              index == 1 && [&] {
                  const auto id = points[(size_t)index].id;
                  std::swap(points[0], points[1]);
                  return ArrangerHitTest::eraseOne(points, id) && points.size() == 2
                      && points[0].id == 1 && points[1].id == 3
                      && !ArrangerHitTest::eraseOne(points, id);
              }());
        std::vector<TimeSignatureEvent> signatures { { 11, 0, 16, 4, 4 }, { 12, 4, 16, 3, 4 } };
        check("an overlapping meter change wins at its left edge, with no hit on the final right edge",
              ArrangerHitTest::block(signatures, 4) == 1 && ArrangerHitTest::block(signatures, 20) == -1
              && ArrangerHitTest::eraseOne(signatures, 12) && signatures.size() == 1 && signatures.front().id == 11);
        std::vector<MarkerEvent> markers { { "second", 2, 6 }, { "first", 0, 4 }, { "third", 7, 4 } };
        const ArrangerHitTest::MarkerLayout layout(markers);
        const auto* upper = layout.hit(3, 8, 44);
        const auto* lower = layout.hit(3, 30, 44);
        check("stacked markers are picked by visible row and painting leaves stored order alone",
              upper && lower && upper->id == "first" && lower->id == "second"
              && markers[0].id == "second" && layout.counts == std::vector<int> { 2, 2, 2 }
              && ArrangerHitTest::eraseOne(markers, lower->id)
              && markers.size() == 2 && markers[0].id == "first" && markers[1].id == "third");
        const ArrangerHitTest::MarkerLayout crowded({ { "a", 0, 4 }, { "b", 1, 4 }, { "c", 2, 4 } });
        check("compact tracks keep every marker layer within the clickable lane",
              crowded.slot(2, 26).getEnd() <= 26 && crowded.hit(3, 18, 26)
              && crowded.hit(3, 18, 26)->id == "c");
        markers[1].id = markers[0].id;
        check("a stale or ambiguous popup identifier never bulk deletes events",
              !ArrangerHitTest::eraseOne(markers, juce::String("first")) && markers.size() == 2);
    }

    {
        TrackModel t;
        auto* track = t.getActiveInstrumentTrack();
        auto& parts = track->getClips();
        const int id = track->getId();
        juce::UndoManager undo;
        MidiClip first, second;
        first.id = 11;
        first.isMuted = true;
        first.lengthBeats = 0.25;
        first.notes = { { 1, 60, 0, 0.25, 0.8f } };
        second.id = 12;
        second.startBeat = second.lengthBeats = 0.25;
        second.notes = { { 2, 64, 0.25, 0.25, 0.8f } };
        parts = { first, second };
        check("mixed merge preserves audible notes, short part boundaries and undo",
              t.mergeClips(id, {11, 12}, &undo) && parts.size() == 1 && !parts.front().isMuted
              && parts.front().lengthBeats == 0.5 && parts.front().notes.size() == 2
              && parts.front().notes[0].isMuted && !parts.front().notes[1].isMuted
              && t.getPlaybackSnapshot()->size() == 1 && t.getPlaybackSnapshot()->front().pitch == 64
              && undo.undo() && parts.size() == 2 && parts[0].isMuted && !parts[0].notes[0].isMuted);
        first.midiEvents.push_back(juce::MidiMessage::controllerEvent(2, 64, 127));
        parts = { first, second };
        check("mixed merge refuses to revive muted pedal data and keeps both source parts",
              !t.mergeClips(id, {11, 12}, &undo) && !undo.canUndo() && parts.size() == 2
              && parts.front().isMuted && parts.front().midiEvents.size() == 1);
        parts[1].isMuted = true;
        check("all-muted merge retains clip mute, original note flags and passive messages",
              t.mergeClips(id, {11, 12}, &undo) && parts.size() == 1 && parts.front().isMuted
              && !parts.front().notes[0].isMuted && parts.front().midiEvents.size() == 1
              && t.getPlaybackSnapshot()->empty() && undo.undo() && parts.size() == 2 && parts[1].isMuted);
    }

    TrackModel folderTracks;
    MidiModel folderMidi;
    auto* folderRoot = folderTracks.addTrack("Folder", TrackType::Folder);
    auto* folderChild = folderTracks.addTrack("Child", TrackType::Instrument);
    const int folderRootId = folderRoot->getId(), folderChildId = folderChild->getId();
    const bool grouped = folderTracks.setTrackParent(folderChildId, folderRootId);
    folderRoot->setFolderCollapsed(true);
    auto folderFile = temporaryFiles.make(".reharm");
    const bool folderSaved = ProjectFile::saveProject(folderMidi, folderFile, &folderTracks);
    TrackModel reloadedFolders;
    MidiModel reloadedMidi;
    const bool folderLoaded = folderSaved && ProjectFile::loadProject(reloadedMidi, folderFile, &reloadedFolders);
    auto* restoredRoot = reloadedFolders.getTrackById(folderRootId);
    auto* restoredChild = reloadedFolders.getTrackById(folderChildId);
    check("folder parent and collapse state survive project round trip",
          grouped && folderLoaded && restoredRoot != nullptr && restoredChild != nullptr
          && restoredRoot->isFolderCollapsed() && restoredChild->getParentFolderId() == folderRootId
          && !reloadedFolders.isTrackEffectivelyVisible(folderChildId));

    auto brokenFolderFile = temporaryFiles.make(".reharm");
    brokenFolderFile.replaceWithText("{\"version\":3,\"tracks\":["
        "{\"id\":101,\"type\":5,\"parentFolderId\":102},"
        "{\"id\":102,\"type\":5,\"parentFolderId\":101},"
        "{\"id\":103,\"type\":0,\"parentFolderId\":999},"
        "{\"id\":104,\"type\":0,\"parentFolderId\":103}]}");
    TrackModel repairedFolders;
    MidiModel repairedMidi;
    const bool repaired = ProjectFile::loadProject(repairedMidi, brokenFolderFile, &repairedFolders);
    check("legacy folder cycles and missing parents are repaired without losing tracks",
          repaired && repairedFolders.getTrackById(101) != nullptr
          && repairedFolders.getTrackById(101)->getParentFolderId() == -1
          && repairedFolders.getTrackById(103) != nullptr
          && repairedFolders.getTrackById(103)->getParentFolderId() == -1
          && repairedFolders.getTrackById(104) != nullptr
          && repairedFolders.getTrackById(104)->getParentFolderId() == -1
          && repairedFolders.getVisibleTracks().size() == 4);

    sampleFile.deleteFile();
    MidiModel missingAudioModel;
    TrackModel missingAudioTracks;
    const bool missingAudioLoaded = ProjectFile::loadProject(missingAudioModel, projectFile, &missingAudioTracks);
    auto* missingAudioTrack = missingAudioTracks.getTrackById(audioTrack->getId());
    check("missing external audio does not invalidate project", missingAudioLoaded
          && missingAudioTrack != nullptr && missingAudioTrack->getAudioClips().size() == 1
          && missingAudioTrack->getAudioClips().front().sourcePath == sampleFile.getFullPathName());

    {
        MidiModel dragModel;
        TrackModel dragTracks;
        auto* dragClip = dragTracks.getActiveClip();
        dragClip->startBeat = 8.0;
        dragClip->lengthBeats = 8.0;
        auto makeSelNote = [](int64_t id, int pitch, double start) {
            NoteEvent n;
            n.id = id;
            n.pitch = pitch;
            n.startBeat = start;
            n.lengthBeats = 1.0;
            n.velocity = 0.8f;
            n.isSelected = true;
            return n;
        };
        dragClip->notes = {
            makeSelNote(8001, 60, 8.0),
            makeSelNote(8002, 64, 8.0),
            makeSelNote(8003, 67, 9.0)
        };
        dragModel.setAllNotes(dragClip->notes, false);

        auto dragFile = temporaryFiles.make(".mid");
        const bool exportedDrag = ProjectFile::exportSelectionOrActiveClipMidi(
            dragModel, &dragTracks, dragFile);

        MidiModel reimportedDragModel;
        TrackModel reimportedDragTracks;
        const bool importedDrag = exportedDrag && ProjectFile::importMidi(
            reimportedDragModel, dragFile, &reimportedDragTracks);
        const auto& importedNotes = reimportedDragModel.getNotes();
        double minImportedBeat = 1e9;
        double maxImportedBeat = -1e9;
        for (const auto& n : importedNotes)
        {
            minImportedBeat = std::min(minImportedBeat, n.startBeat);
            maxImportedBeat = std::max(maxImportedBeat, n.startBeat);
        }
        check("selection drag-export MIDI aligns first note to beat zero and preserves notes",
              exportedDrag && importedDrag && importedNotes.size() == 3
              && approx(minImportedBeat, 0.0) && approx(maxImportedBeat, 1.0));
        juce::MemoryBlock prior, after;
        dragFile.loadFileAsData(prior);
        dragModel.getNotes()[0].isMuted = true;
        dragModel.getNotes()[1].isSelected = dragModel.getNotes()[2].isSelected = false;
        const bool rejected = !ProjectFile::exportSelectionOrActiveClipMidi(dragModel, &dragTracks, dragFile);
        dragClip->notes.clear();
        dragModel.clearAllNotes(false);
        auto* other = dragTracks.addTrack("Other", TrackType::Instrument);
        MidiClip otherClip;
        otherClip.notes.push_back(makeSelNote(9009, 72, 0.0));
        other->addClip(otherClip);
        const bool empty = !ProjectFile::exportSelectionOrActiveClipMidi(dragModel, &dragTracks, dragFile);
        dragFile.loadFileAsData(after);
        check("muted-only selection and empty clip never overwrite a file with unrelated tracks",
              rejected && empty && prior.getSize() > 0 && prior == after);
    }

    checkMidiRoundTrips(temporaryFiles, check);
    checkTimelineAnalysis(temporaryFiles, check);
    return failures == 0 ? 0 : 1;
}

} // namespace Harmonizer
