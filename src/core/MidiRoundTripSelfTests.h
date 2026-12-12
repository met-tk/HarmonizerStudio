#pragma once

#include "ProjectFile.h"
#include "TrackModel.h"
#include "UndoActions.h"
#include "SecondaryDominant.h"
#include "../audio/AudioEngine.h"
#include <cmath>
#include <thread>

namespace Harmonizer
{
// Exercise the actual SMF and .reharm readers and writers. Use raw events
// when checking the result so the importer cannot mask an exporter bug.
inline void checkMidiRoundTrips(auto& files, const auto& check)
{
    using M = juce::MidiMessage;
    using Sequence = juce::MidiMessageSequence;
    auto write = [&](const Sequence& part) {
        const auto path = files.make(".mid");
        juce::MidiFile file;
        file.setTicksPerQuarterNote(960);
        file.addTrack(part);
        juce::MemoryOutputStream bytes;
        if (!file.writeTo(bytes, 0) || !path.replaceWithData(bytes.getData(), bytes.getDataSize()))
            return juce::File();
        return path;
    };
    auto read = [](const juce::File& path) {
        std::vector<M> result;
        juce::MidiFile file;
        juce::FileInputStream input(path);
        if (input.openedOk() && file.readFrom(input, false) && file.getTimeFormat() == 960)
            for (int track = 0; track < file.getNumTracks(); ++track)
                for (const auto* event : *file.getTrack(track))
                    result.push_back(event->message);
        return result;
    };
    auto count = [](const auto& contents, const M& event, double tick) {
        return std::count_if(contents.begin(), contents.end(), [&](const M& m) {
            return m.getTimeStamp() == tick && m.getRawDataSize() == event.getRawDataSize()
                && std::equal(m.getRawData(), m.getRawData() + m.getRawDataSize(), event.getRawData());
        });
    };
    auto on = [](int channel, int pitch) { return M::noteOn(channel, pitch, (juce::uint8)97); };
    auto meter = [](int n, int exponent) {
        const juce::uint8 bytes[] { 0xff, 0x58, 4, (juce::uint8)n, (juce::uint8)exponent, 36, 8 };
        return M(bytes, 7);
    };
    const auto expression = M::controllerEvent(2, 11, 87);
    const auto pedal = M::controllerEvent(2, 64, 127);
    const auto lift = M::controllerEvent(2, 64, 0);
    const auto bend = M::pitchWheel(2, 9000);
    const auto patch = M::programChange(2, 25);
    const auto key = M::keySignatureMetaEvent(-2, false);
    const auto touch = M::aftertouchChange(2, 60, 67);
    const auto pressure = M::channelPressureChange(2, 74);
    Sequence part;
    part.addEvent(meter(6, 3), 0);
    part.addEvent(M::tempoMetaEvent(1000000), 0);
    part.addEvent(key, 0);
    part.addEvent(patch, 5);
    part.addEvent(M::programChange(10, 3), 8);
    part.addEvent(pedal, 70);
    part.addEvent(bend, 75);
    part.addEvent(pressure, 81);
    part.addEvent(M::controllerEvent(2, 11, 25), 100);
    part.addEvent(expression, 200);
    part.addEvent(M::controllerEvent(2, 96, 1), 222);
    part.addEvent(on(2, 60), 960);
    part.addEvent(on(10, 60), 965);
    part.addEvent(touch, 968);
    part.addEvent(M::aftertouchChange(2, 62, 45), 969);
    part.addEvent(M::noteOff(2, 60), 975);
    part.addEvent(M::noteOff(10, 60), 1445);
    part.addEvent(lift, 2140);
    const auto source = write(part);
    MidiModel model;
    TrackModel tracks;
    juce::UndoManager history;
    const bool imported = ProjectFile::importMidi(model, source, &tracks, &history);
    const auto* clip = tracks.getActiveClip();
    check("SMF preserves 15-tick notes and overlapping voices on channels 2 and 10",
          imported && clip && clip->notes.size() == 2 && clip->notes[0].midiChannel == 2
          && clip->notes[1].midiChannel == 10 && clip->notes[0].lengthBeats == 15.0 / 960.0
          && std::abs(clip->notes[1].lengthBeats - 0.5) < 1.0e-10);
    check("four bars in 6/8 cover twelve quarter notes",
          imported && clip && clip->lengthBeats == 12 && tracks.barToStartBeat(5) == 12);
    const auto project = files.make(".reharm");
    const auto exported = files.make(".mid");
    MidiModel reopened;
    TrackModel reloaded;
    const bool ok = imported && ProjectFile::saveProject(model, project, &tracks)
        && ProjectFile::loadProject(reopened, project, &reloaded)
        && ProjectFile::exportMidi(reopened, exported, &reloaded);
    const auto raw = read(exported);
    bool intact = ok && !raw.empty();
    for (const auto* e : part)
        intact &= count(raw, e->message, e->message.getTimeStamp()) == 1;
    check("project and SMF retain pressure, controllers, key, pitch bend, meter bytes and note gates", intact);
    MidiModel standalone;
    const auto simple = files.make(".mid");
    bool modelOnly = ProjectFile::importMidi(standalone, source)
        && ProjectFile::exportMidi(standalone, simple);
    const auto flat = read(simple);
    check("model-only MIDI path retains expression, channels and short duration",
          modelOnly && count(flat, bend, 75) == 1 && count(flat, M::noteOff(2, 60), 975) == 1
          && count(flat, on(10, 60), 965) == 1);

    const auto crop = files.make(".mid");
    if (ok && !reopened.getNotes().empty()) reopened.selectNote(reopened.getNotes().front().id, false);
    const bool selected = ok && ProjectFile::exportSelectionOrActiveClipMidi(reopened, &reloaded, crop);
    const auto excerpt = read(crop);
    check("selection chases latest controller, patch, pressure, key and pitch wheel before note-on",
          selected && count(excerpt, on(2, 60), 0) == 1 && count(excerpt, key, 0) == 1
          && count(excerpt, expression, 0) == 1 && count(excerpt, pressure, 0) == 1
          && count(excerpt, patch, 0) == 1 && count(excerpt, bend, 0) == 1
          && count(excerpt, M::controllerEvent(2, 11, 25), 0) == 0);
    check("selection excludes other channels, unrelated note pressure and parameter increments",
          selected && count(excerpt, touch, 8) == 1 && std::none_of(excerpt.begin(), excerpt.end(), [](const M& m) {
              return m.getChannel() == 10 || (m.isAftertouch() && m.getNoteNumber() != 60)
                  || (m.isController() && m.getControllerNumber() == 96);
          }));
    check("a cropped sustain pedal is released at the selected note end",
          selected && count(excerpt, pedal, 0) == 1 && count(excerpt, lift, 15) == 1
          && count(excerpt, M::noteOff(2, 60), 15) == 1);
    auto* instrument = reloaded.getActiveInstrumentTrack();
    if (instrument) instrument->setMuted(true);
    check("muted track cannot export a live selection through the toolbar",
          ok && instrument && !ProjectFile::hasExportableNotes(reopened, &reloaded)
          && !ProjectFile::exportSelectionOrActiveClipMidi(reopened, &reloaded, crop)
          && count(read(crop), on(2, 60), 0) == 1);
    if (instrument) instrument->setMuted(false);

    {
        // Seek through the reopened file while the real callback is active.
        // With looping off, no block may subsequently publish a position
        // from before the last seek, regardless of which thread ran first.
        AudioEngine engine(reopened, false);
        engine.setTrackModel(&reloaded);
        engine.audioDeviceAboutToStart(nullptr);
        engine.setPausePlayheadMode(PausePlayheadMode::ReturnToPlaybackStart);
        engine.play();
        juce::AudioBuffer<float> output(2, 128);
        std::thread renderer([&] {
            for (int i = 0; i < 1024; ++i)
                engine.audioDeviceIOCallbackWithContext(nullptr, 0, output.getArrayOfWritePointers(), 2, 128, {});
        });
        bool consistent = ok;
        for (int i = 1; i <= 256; ++i)
        {
            const double beat = i / 32.0;
            engine.setPlayheadBeat(beat);
            std::this_thread::yield();
            consistent &= engine.getPlayheadBeat() >= beat;
        }
        renderer.join();
        consistent &= engine.getPlayheadBeat() >= 8.0;
        engine.pause();
        check("concurrent rendering cannot undo a seek or change the pause return point",
              consistent && engine.getPlayheadBeat() == 8.0);
    }

    if (imported && clip)
    {
        const int id = tracks.getActiveTrackId();
        const auto n = clip->midiEvents.size();
        const bool divided = tracks.splitMidiClip(id, clip->id, 1, &history);
        const auto& parts = tracks.getTrackById(id)->getClips();
        const bool placed = divided && parts.size() == 2 && parts[0].midiEvents.size() + parts[1].midiEvents.size() == n
            && !parts[0].midiEvents.empty() && !parts[1].midiEvents.empty()
            && parts[0].midiEvents.back().getTimeStamp() < 1 && parts[1].midiEvents.front().getTimeStamp() >= 1;
        check("split places each controller on exactly one side of the boundary", placed);
        const auto ranged = files.make(".mid");
        const bool rangeOk = placed && ProjectFile::exportMidi(model, ranged, &tracks, 1.0, 1.25);
        const auto loop = read(ranged);
        check("range export chases state across split clips and releases once at the range end",
              rangeOk && count(loop, patch, 0) == 1 && count(loop, pedal, 0) == 1 && count(loop, lift, 240) == 1
              && count(loop, M::noteOff(10, 60), 240) == 1);
        if (placed && !parts[1].notes.empty())
        {
            tracks.setActiveClip(id, parts[1].id);
            model.setAllNotes(parts[1].notes);
            model.selectNote(model.getNotes().front().id, false);
        }
        const bool rightOk = placed && ProjectFile::exportSelectionOrActiveClipMidi(model, &tracks, ranged);
        const auto right = read(ranged);
        check("toolbar export of the right split chases earlier state but keeps only the selected voice",
              rightOk && count(right, patch, 0) == 1 && count(right, pedal, 0) == 1 && count(right, lift, 15) == 1
              && count(right, bend, 0) == 1 && count(right, key, 0) == 1 && count(right, on(2, 60), 0) == 1
              && std::none_of(right.begin(), right.end(), [](const M& e) { return e.getChannel() == 10; }));
        const bool merged = placed && tracks.mergeClips(id, { parts[0].id, parts[1].id }, &history);
        check("merge keeps all MIDI events in absolute time and undo restores the split",
              merged && parts.size() == 1 && parts[0].midiEvents.size() == n
              && parts[0].midiEvents.back().getTimeStamp() == 2140.0 / 960.0
              && history.undo() && parts.size() == 2 && history.redo() && parts.size() == 1);
    }

    {
        MidiModel m;
        TrackModel t;
        const int trackId = t.getActiveTrackId();
        auto* first = t.getActiveClip();
        first->notes = { { 11, 41, 0, 1, 0.7f } };
        first->midiEvents = { key, patch, bend };
        auto* instrument = t.addTrack("Piano 2", TrackType::Instrument);
        MidiClip active;
        active.id = 201;
        active.notes = { { 12, 67, 2.0, 1, 0.8f } };
        active.notes[0].midiChannel = 2;
        instrument->addClip(active);
        MidiClip muted;
        muted.id = 202;
        muted.isMuted = true;
        muted.midiEvents = { pedal };
        instrument->addClip(muted);
        t.setActiveClip(instrument->getId(), active.id, &m);
        const auto out = files.make(".mid");
        const bool wrote = ProjectFile::exportSelectionOrActiveClipMidi(m, &t, out);
        const auto events = read(out);
        check("conductor key reaches other parts but their patches, muted pedal and notes stay isolated",
              wrote && count(events, key, 0) == 1 && count(events, patch, 0) == 0 && count(events, bend, 0) == 0
              && count(events, pedal, 0) == 0 && std::count_if(events.begin(), events.end(), [](const M& e) {
                  return e.isNoteOn(); }) == 1 && trackId != t.getActiveTrackId());
    }

    {
        // A format-1 conductor has no notes, so its key is stored in the first
        // imported part. The active part below is a different instrument.
        Sequence conductor, carrier, melody;
        const auto newKey = M::keySignatureMetaEvent(3, true);
        conductor.addEvent(key, 0);
        conductor.addEvent(newKey, 1440);
        carrier.addEvent(patch, 0);
        carrier.addEvent(on(2, 41), 0);
        carrier.addEvent(M::noteOff(2, 41), 1920);
        melody.addEvent(on(2, 67), 960);
        melody.addEvent(M::noteOff(2, 67), 1920);
        juce::MidiFile smf;
        smf.setTicksPerQuarterNote(960);
        smf.addTrack(conductor);
        smf.addTrack(carrier);
        smf.addTrack(melody);
        juce::MemoryOutputStream bytes;
        const auto file = files.make(".mid");
        const auto out = files.make(".mid");
        MidiModel m;
        TrackModel t;
        const bool loaded = smf.writeTo(bytes, 1) && file.replaceWithData(bytes.getData(), bytes.getDataSize())
            && ProjectFile::importMidi(m, file, &t);
        auto* first = t.getActiveInstrumentTrack();
        auto* last = t.getTracks().back().get();
        auto isolated = [&](bool muteTrack) {
            if (!loaded || !first || first == last || first->getClips().empty() || last->getClips().empty())
                return false;
            first->setMuted(muteTrack);
            first->getClips().front().isMuted = !muteTrack;
            t.setActiveClip(last->getId(), last->getClips().front().id, &m);
            auto matches = [&](double offset) {
                const auto data = read(out);
                return count(data, key, 0) == 1 && count(data, newKey, 1440 - offset) == 1
                    && count(data, on(2, 67), 960 - offset) == 1 && count(data, patch, 0) == 0
                    && std::count_if(data.begin(), data.end(), [](const M& e) { return e.isNoteOn(); }) == 1;
            };
            return ProjectFile::exportMidi(m, out, &t) && matches(0)
                && ProjectFile::exportSelectionOrActiveClipMidi(m, &t, out) && matches(960);
        };
        check("muting the conductor key's carrier track preserves key changes without its patch or notes", isolated(true));
        check("muting the carrier clip retains the global key in full and toolbar MIDI", isolated(false));
    }

    {
        MidiModel m;
        TrackModel t;
        const auto file = files.make(".mid");
        auto writeSmpte = [&](int rate, int resolution) {
            juce::MidiFile smf;
            smf.setSmpteTimeFormat(rate, resolution);
            Sequence source;
            source.addEvent(on(2, 60), 0);
            source.addEvent(M::tempoMetaEvent(400000), 3000);
            source.addEvent(M::tempoMetaEvent(1000000), 3000);
            source.addEvent(M::noteOff(2, 60), 6000);
            smf.addTrack(source);
            juce::MemoryOutputStream bytes;
            return smf.writeTo(bytes, 0) && file.replaceWithData(bytes.getData(), bytes.getDataSize());
        };
        check("SMPTE -29 uses 30000/1001 fps and the final tempo at coincident ticks",
              writeSmpte(29, 100) && ProjectFile::importMidi(m, file, &t) && m.getNotes().size() == 1
              && std::abs(m.getNotes()[0].lengthBeats - 3.003) < 1.0e-9
              && std::abs(t.getSecondsBetweenBeats(0, 3.003) - 2.002) < 1.0e-9);
        const auto before = ProjectFile::contentDigest(m, t);
        check("invalid SMPTE frame codes and zero subframes leave the project intact",
              writeSmpte(26, 100) && !ProjectFile::importMidi(m, file, &t)
              && writeSmpte(30, 0) && !ProjectFile::importMidi(m, file, &t)
              && ProjectFile::contentDigest(m, t) == before);
    }

    {
        MidiModel m;
        const auto file = files.make(".mid");
        const bool ready = file.replaceWithText("existing");
        m.setAllNotes({ { 123, 65, (0x0fffffff + 1.0) / 960.0, 1, 0.7f } });
        check("SMF refuses a five-byte delta without overwriting an existing target",
              ready && !ProjectFile::exportMidi(m, file) && file.loadFileAsString() == "existing");
        std::vector<NoteEvent> spaced;
        for (int i = 0; i <= 9; ++i)
            spaced.push_back({ i + 1, 65, i * 250000.0, 1, 0.75f });
        m.setAllNotes(spaced);
        check("SMF rejects absolute tick overflow even when separate deltas are legal",
              !ProjectFile::exportMidi(m, file) && file.loadFileAsString() == "existing");
        m.setAllNotes({ { 123, 65, 0x0fffffff / 960.0, 1, 0.7f } });
        const bool written = ProjectFile::exportMidi(m, file);
        const auto maximum = read(file);
        check("SMF accepts a four-byte maximum delta", written
              && std::any_of(maximum.begin(), maximum.end(), [](const M& e) {
                  return e.isNoteOn() && e.getTimeStamp() == 0x0fffffff;
              }));
    }

    {
        const auto ramp = [&](double a, double b, double length, double from) {
            MidiModel m;
            TrackModel t;
            auto* tempo = t.addTrack("Ramp", TrackType::Tempo);
            tempo->getTempoEvents() = { { 1, 0, a, TempoTransitionType::Ramp }, { 2, length, b } };
            t.triggerTempoChanged();
            auto* active = t.getActiveClip();
            active->lengthBeats = length + 1.0;
            for (int i = 0; i <= 32; ++i)
                active->notes.push_back({ i + 1, 60, from + (length - from) * i / 32.0, 0.01, 0.75f });
            auto file = files.make(".mid");
            if (!ProjectFile::exportMidi(m, file, &t, from, length + 1.0)) return false;
            juce::MidiFile midi;
            juce::FileInputStream input(file);
            if (!midi.readFrom(input, false) || midi.getNumTracks() != 2) return false;
            const double slope = (b - a) / length;
            const double initial = a + slope * from;
            const auto events = read(file);
            if (count(events, M::tempoMetaEvent(juce::roundToInt(6.0e7 / initial)), 0) != 1
                || count(events, M::tempoMetaEvent(juce::roundToInt(6.0e7 / b)), (length - from) * 960) != 1)
                return false;
            midi.convertTimestampTicksToSeconds();
            int seen = 0;
            for (auto* e : *midi.getTrack(1))
                if (e->message.isNoteOn())
                {
                    const double beat = std::round(960 * (length - from) * seen++ / 32.0) / 960;
                    const double target = 60.0 / slope * std::log1p(slope * beat / initial);
                    if (std::abs(e->message.getTimeStamp() - target) > 0.0003) return false;
                }
            return seen == 33;
        };
        check("rising, falling and cropped SMF ramps match analytic time within 0.3 ms at sampled ticks",
              ramp(120, 60, 4, 0) && ramp(60, 180, 32, 12) && ramp(120, 120.5, 128, 0)
              && ramp(400, 20, 16, 6) && ramp(20, 400, 16, 0));
    }

    {
        MidiModel drop;
        TrackModel destination;
        juce::UndoManager undo;
        const int id = destination.getActiveTrackId();
        const auto original = destination.getActiveClipId();
        const auto before = ProjectFile::contentDigest(drop, destination);
        const bool dropped = ProjectFile::importMidiAsClips(drop, source, destination, id, 18.5, &undo);
        const auto& parts = destination.getTrackById(id)->getClips();
        const auto after = ProjectFile::contentDigest(drop, destination);
        check("drop shifts passive events with notes, leaves the active clip and local tempo alone",
              dropped && destination.getActiveTrackId() == id && destination.getActiveClipId() == original
              && parts.size() == 2 && !parts.back().midiEvents.empty()
              && parts.back().midiEvents.front().getTimeStamp() == 18.5 && parts.back().notes.front().startBeat == 19.5
              && drop.getBpm() == 120 && drop.getTimeSigNumerator() == 4 && drop.getNotes().empty());
        check("drop and example removal undo and redo together",
              dropped && destination.getChordTrack()->getChords().empty()
              && destination.getModeTrack()->getModes().empty() && undo.undo()
              && ProjectFile::contentDigest(drop, destination) == before && undo.redo()
              && ProjectFile::contentDigest(drop, destination) == after);
    }

    {
        MidiModel detached;
        TrackModel original;
        juce::UndoManager history;
        const int id = original.getActiveTrackId();
        original.syncActiveClipNotes({ { 8111, 62, 0, 1, 0.75f } });
        detached.setAllNotes({ { 8222, 81, 0, 1, 0.75f } });
        const bool added = ProjectFile::importMidi(detached, source, &original, &history);
        check("library import never flushes a detached editor over existing track data",
              added && original.getTrackById(id)->getClips()[0].notes[0].pitch == 62
              && history.undo() && original.getActiveClip() && detached.getNotes().size() == 1
              && detached.getNotes()[0].pitch == 62);
    }

    {
        Sequence changes;
        changes.addEvent(M::tempoMetaEvent(1000000), 3840);
        changes.addEvent(meter(3, 2), 3840);
        const auto timingOnly = write(changes);
        MidiModel m;
        TrackModel t;
        juce::UndoManager undo;
        m.setBpm(85);
        t.setFallbackTempoBpm(85);
        const auto original = t.getActiveTrackId();
        const auto before = ProjectFile::contentDigest(m, t);
        const bool added = ProjectFile::importMidi(m, timingOnly, &t, &undo);
        const auto after = ProjectFile::contentDigest(m, t);
        check("a conductor-only file leaves examples, selection and the active instrument alone",
              added && t.getActiveTrackId() == original && t.getModeTrack()->hasUneditedExampleHarmony()
              && t.getChordTrack()->hasUneditedExampleHarmony() && t.getTempoAtBeat(0, m.getBpm()) == 120
              && t.getBarAtBeat(3).numerator == 4 && t.getTempoAtBeat(4) == 60 && t.getBarAtBeat(4).numerator == 3);
        check("tempo-only and meter changes restore the previous timeline on undo and redo",
              added && undo.undo() && !t.getTempoTrack() && ProjectFile::contentDigest(m, t) == before
              && undo.redo() && ProjectFile::contentDigest(m, t) == after);
        changes.addEvent(on(4, 60), 960);
        changes.addEvent(M::noteOff(4, 60), 1440);
        changes.addEvent(on(4, 64), 4800);
        changes.addEvent(M::noteOff(4, 64), 5280);
        const auto music = write(changes);
        const bool merged = ProjectFile::importMidi(m, music, &t, &undo);
        m.selectAll();
        const auto excerptFile = files.make(".mid");
        const bool rendered = merged && ProjectFile::exportSelectionOrActiveClipMidi(m, &t, excerptFile);
        const auto messages = read(excerptFile);
        check("selection rebases later meter and tempo changes against the first selected note",
              rendered && count(messages, meter(3, 2), 2880) == 1
              && count(messages, M::tempoMetaEvent(1000000), 2880) == 1
              && count(messages, M::tempoMetaEvent(500000), 0) == 1 && count(messages, on(4, 60), 0) == 1);
        const auto combined = ProjectFile::contentDigest(m, t);
        check("music plus two timelines undo as one step without losing earlier import history",
              merged && undo.undo() && ProjectFile::contentDigest(m, t) == after
              && undo.undo() && ProjectFile::contentDigest(m, t) == before
              && undo.redo() && undo.redo() && ProjectFile::contentDigest(m, t) == combined);
    }

    {
        MidiModel m;
        TrackModel t;
        auto* tempo = t.addTrack("Tempo", TrackType::Tempo);
        tempo->getTempoEvents() = { { 777, 0, 90 } };
        tempo->setLocked(true);
        t.triggerTempoChanged();
        t.getTimeSignatureTrack()->setLocked(true);
        t.getChordTrack()->getChords()[0].chordName = "C6";
        t.getModeTrack()->setLocked(true);
        const bool added = ProjectFile::importMidi(m, source, &t);
        check("import respects locked timing, user harmony and a locked example mode lane",
              added && t.getTempoAtBeat(0) == 90 && t.getBarAtBeat(0).numerator == 4
              && t.getChordTrack()->getChords().front().chordName == "C6"
              && t.getModeTrack()->getModes().size() == 2);
        auto invalid = [&](const M& message) {
            Sequence broken;
            broken.addEvent(message);
            broken.addEvent(on(3, 71), 960);
            broken.addEvent(M::noteOff(3, 71), 1920);
            const auto digest = ProjectFile::contentDigest(m, t);
            return !ProjectFile::importMidi(m, write(broken), &t)
                && ProjectFile::contentDigest(m, t) == digest;
        };
        const juce::uint8 truncated[] { 0xff, 0x51, 1, 0x07 };
        check("invalid tempo payload or denominator exponent fails before changing the score",
              invalid(M(truncated, 4)) && invalid(meter(4, 35)));
    }
}
} // namespace Harmonizer
