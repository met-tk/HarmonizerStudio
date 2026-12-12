#include "TrackModel.h"
#include "UndoActions.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>
#include <limits>

namespace Harmonizer
{

namespace
{
double readAudioDuration(const juce::File& file)
{
    if (!file.existsAsFile()) return 0.0;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        return 0.0;
    const double duration = (double)reader->lengthInSamples / reader->sampleRate;
    return std::isfinite(duration) && duration > 0.0 && duration <= 86400.0 ? duration : 0.0;
}
}

Track::Track(int id, const juce::String& name, TrackType type)
    : trackId(id), trackName(name), trackType(type)
{
    switch (type)
    {
        case TrackType::Instrument:
            trackColor = juce::Colour(0xff2575fc); // Blue
            break;
        case TrackType::Chord:
            trackColor = juce::Colour(0xfff59e0b); // Amber
            break;
        case TrackType::Mode:
            trackColor = juce::Colour(0xff10b981); // Emerald Green
            break;
        case TrackType::Marker:
            trackColor = juce::Colour(0xff06b6d4); // Cyan
            break;
        case TrackType::TimeSignature:
            trackColor = juce::Colour(0xff8b5cf6); // Purple
            break;
        case TrackType::Tempo:
            trackColor = juce::Colour(0xff3b82f6); // Blue
            break;
        case TrackType::Folder:
            trackColor = juce::Colour(0xff64748b); // Slate
            break;
        case TrackType::Audio:
            trackColor = juce::Colour(0xff49a7b8); // Teal waveform
            break;
    }
}

bool ChordEvent::setSymbol(const juce::String& name, const juce::String& roman)
{
    if (chordName == name && romanNumeral == roman) return false;
    if (chordName != name)
    {
        int length = 0;
        if (const int pc = ScaleDefinitions::readPitchClass(name, &length); pc >= 0) root = pc;
        chordName = name;
    }
    romanNumeral = roman;
    return true;
}

bool Track::isBlankPianoPlaceholder() const
{
    if (!initialPiano || clips.size() != 1 || trackName != "Piano" || muted || solo || locked
        || harmonizeEnabled || volume != 1.0f || pan != 0.0f || !hasAuxMarker || !auxModes.empty()
        || assignedVstName.isNotEmpty() || assignedVstIdentifier.isNotEmpty()
        || assignedVstDescription.isNotEmpty() || assignedVstState.getSize() != 0
        || parentFolderId != -1 || parentTrackId != -1 || folderNotes.isNotEmpty()
        || trackColor != juce::Colour(0xff2575fc) || !audioClips.empty() || !markers.empty()
        || !modes.empty() || !chords.empty() || !timeSignatures.empty() || !tempoEvents.empty())
        return false;
    const auto& clip = clips.front();
    return clip.id == 1 && clip.name == "Piano Melody" && clip.startBeat == 0.0
        && clip.lengthBeats == 16.0 && clip.notes.empty() && clip.midiEvents.empty() && !clip.isMuted
        && !clip.hasCustomColor && clip.color == trackColor;
}

namespace
{
const std::vector<ChordEvent>& exampleChords()
{
    static const std::vector<ChordEvent> events {
        { 1,  0.0, 4.0, 0, "Cmaj7", "I" },
        { 2,  4.0, 4.0, 9, "Am7", "vi" },
        { 3,  8.0, 4.0, 2, "Dm7", "ii" },
        { 4, 12.0, 4.0, 7, "G7", "V" }
    };
    return events;
}

const std::vector<ModeEvent>& exampleModes()
{
    static const std::vector<ModeEvent> events {
        { 1, 0.0, 8.0, "Section A (C Major)", "C", 0, "Ionian (Natural Major)", juce::Colour(0xff10b981) },
        { 2, 8.0, 8.0, "Section B (Modulation)", "A", 9, "Aeolian (Natural Minor)", juce::Colour(0xff06b6d4) }
    };
    return events;
}
}

bool Track::isExampleChord(const ChordEvent& chord) const
{
    if (!initialHarmony || trackType != TrackType::Chord) return false;
    auto original = chord;
    original.isSelected = false;
    return std::find(exampleChords().begin(), exampleChords().end(), original) != exampleChords().end();
}

bool Track::hasUneditedExampleHarmony() const
{
    if (!initialHarmony) return false;
    const auto unchanged = [](auto event, const auto& original) {
        event.isSelected = false;
        return event == original;
    };
    if (trackType == TrackType::Chord)
        return std::equal(chords.begin(), chords.end(), exampleChords().begin(), exampleChords().end(), unchanged);
    return trackType == TrackType::Mode
        && std::equal(modes.begin(), modes.end(), exampleModes().begin(), exampleModes().end(), unchanged);
}

TrackModel::TrackModel()
{
    auto* chordTrk = addTrack("Chord Track", TrackType::Chord);
    chordTrk->initialHarmony = true;
    chordTrk->getChords() = exampleChords();

    auto* modeTrk = addTrack("Mode Track", TrackType::Mode);
    modeTrk->initialHarmony = true;
    modeTrk->getModes() = exampleModes();

    // 3. Pure Cubase-Style Marker Track (For arrangement milestones & flags, allows overlap)
    auto* markerTrk = addTrack("Marker Track", TrackType::Marker);
    MarkerEvent m1;
    m1.id = "m1";
    m1.startBeat = 0.0;
    m1.lengthBeats = 8.0;
    m1.name = "Verse 1";
    m1.color = juce::Colour(0xff0284c7);
    markerTrk->getMarkers().push_back(m1);

    MarkerEvent m2;
    m2.id = "m2";
    m2.startBeat = 8.0;
    m2.lengthBeats = 8.0;
    m2.name = "Chorus";
    m2.color = juce::Colour(0xffec4899);
    markerTrk->getMarkers().push_back(m2);

    // 4. Primary Instrument Track
    auto* inst1 = addTrack("Piano", TrackType::Instrument);
    inst1->initialPiano = true;
    inst1->setHasAuxiliaryMarkerTrack(true);

    MidiClip clip1;
    clip1.id = 1;
    clip1.name = "Piano Melody";
    clip1.startBeat = 0.0;
    clip1.lengthBeats = 16.0;
    clip1.color = juce::Colour(0xff2575fc);
    inst1->addClip(clip1);

    // 5. Default Time Signature Track
    auto* timeSigTrk = addTrack("Tempo / Time Signature", TrackType::TimeSignature);
    TimeSignatureEvent ts1;
    ts1.id = 1;
    ts1.startBeat = 0.0;
    ts1.numerator = 4;
    ts1.denominator = 4;
    timeSigTrk->getTimeSignatures().push_back(ts1);

    activeTrackId = lastInstrumentId = inst1->getId();
    activeClipId = clip1.id;
    updatePlaybackSnapshot();
    updateTempoSnapshot();
}

void TrackModel::resetToDefaults()
{
    TrackModel defaults;
    replaceProjectData(defaults);
}

void TrackModel::replaceProjectData(TrackModel& loaded)
{
    ++projectGeneration;
    listeners.call([](Listener& l) { l.projectWillReplace(); });
    tracks = std::move(loaded.tracks);
    nextTrackId = 1;
    for (const auto& track : tracks)
        nextTrackId = std::max(nextTrackId, track->getId() + 1);
    activeTrackId = loaded.activeTrackId;
    lastInstrumentId = loaded.lastInstrumentId;
    activeClipId = loaded.activeClipId;
    barNumberOffset = loaded.barNumberOffset;
    chordDisplayMode = loaded.chordDisplayMode;
    pianoRollVisibleTrackIds = std::move(loaded.pianoRollVisibleTrackIds);
    modeTrackOverrideEnabled = loaded.modeTrackOverrideEnabled;
    defaultTimeSigNumerator = loaded.defaultTimeSigNumerator;
    defaultTimeSigDenominator = loaded.defaultTimeSigDenominator;
    fallbackTempoBpm = loaded.fallbackTempoBpm;
    if (getTrackById(activeTrackId) == nullptr)
    {
        activeTrackId = -1;
        activeClipId = -1;
        for (const auto& track : tracks)
            if (track->getType() == TrackType::Instrument && !track->getClips().empty())
            {
                activeTrackId = track->getId();
                activeClipId = track->getClips().front().id;
                break;
            }
    }
    triggerTracksChanged();
    triggerChordsChanged();
    triggerModesChanged();
    triggerMarkersChanged();
    triggerTimeSignaturesChanged();
    triggerTempoChanged();
}

Track* TrackModel::addTrack(const juce::String& name, TrackType type)
{
    if (type == TrackType::Tempo && getTempoTrack() != nullptr)
        return getTempoTrack();
    if (type == TrackType::Chord && getChordTrack() != nullptr)
        return getChordTrack();
    if (type == TrackType::TimeSignature && getTimeSignatureTrack() != nullptr)
        return getTimeSignatureTrack();
    if (type == TrackType::Mode && getModeTrack() != nullptr)
        return getModeTrack();

    auto trk = std::make_unique<Track>(nextTrackId++, name, type);
    auto* ptr = trk.get();
    tracks.push_back(std::move(trk));
    triggerTracksChanged();
    return ptr;
}

double TrackModel::getAudioFileDuration(const juce::File& file)
{
    return readAudioDuration(file);
}

bool TrackModel::importAudioClip(int trackId, const juce::File& file, double startBeat,
                                 double fallbackBpm, juce::UndoManager* undoManager)
{
    auto* track = getTrackById(trackId);
    if (track == nullptr || track->getType() != TrackType::Audio || track->isLocked()
        || !std::isfinite(startBeat) || startBeat < 0.0)
        return false;

    const double duration = readAudioDuration(file);
    if (duration <= 0.0) return false;
    if (std::isfinite(fallbackBpm) && fallbackBpm >= 20.0 && fallbackBpm <= 400.0)
        fallbackTempoBpm = fallbackBpm;

    AudioClip clip;
    clip.id = juce::Time::currentTimeMillis();
    auto oldClips = track->getAudioClips();
    for (const auto& existing : oldClips)
        clip.id = std::max(clip.id, existing.id + 1);
    clip.name = file.getFileNameWithoutExtension();
    clip.sourcePath = file.getFullPathName();
    clip.startBeat = startBeat;
    clip.durationSeconds = duration;
    clip.lengthBeats = getBeatAfterSeconds(startBeat, duration, fallbackBpm) - startBeat;
    auto newClips = oldClips;
    newClips.push_back(std::move(clip));
    return UndoActionHelper::performAtomic(undoManager,
        new ModifyAudioClipsUndoAction(*this, trackId, std::move(oldClips), std::move(newClips)),
        "Import Audio Clip");
}

bool TrackModel::replaceAudioClipSource(int trackId, int64_t clipId, const juce::File& file,
                                        double fallbackBpm, juce::UndoManager* undoManager)
{
    auto* track = getTrackById(trackId);
    if (track == nullptr || track->getType() != TrackType::Audio || track->isLocked())
        return false;
    const double duration = readAudioDuration(file);
    if (duration <= 0.0) return false;
    if (std::isfinite(fallbackBpm) && fallbackBpm >= 20.0 && fallbackBpm <= 400.0)
        fallbackTempoBpm = fallbackBpm;
    auto before = track->getAudioClips();
    auto after = before;
    auto found = std::find_if(after.begin(), after.end(), [clipId](const AudioClip& clip) {
        return clip.id == clipId;
    });
    if (found == after.end()) return false;
    found->sourcePath = file.getFullPathName();
    found->name = file.getFileNameWithoutExtension();
    if (found->sourceOffsetSeconds >= duration) return false;
    found->durationSeconds = std::min(found->durationSeconds,
                                      duration - found->sourceOffsetSeconds);
    found->lengthBeats = getBeatAfterSeconds(found->startBeat, found->durationSeconds,
                                             fallbackBpm) - found->startBeat;
    return UndoActionHelper::performAtomic(undoManager,
        new ModifyAudioClipsUndoAction(*this, trackId, std::move(before), std::move(after)),
        "Relink Audio Clip");
}

bool TrackModel::splitMidiClip(int trackId, int64_t clipId, double splitBeat,
                               juce::UndoManager* undoManager)
{
    auto* track = getTrackById(trackId);
    if (track == nullptr || track->getType() != TrackType::Instrument || track->isLocked()
        || !std::isfinite(splitBeat)) return false;
    auto before = track->getClips();
    auto after = before;
    auto found = std::find_if(after.begin(), after.end(), [clipId](const MidiClip& clip) {
        return clip.id == clipId;
    });
    if (found == after.end() || splitBeat <= found->startBeat + 0.01
        || splitBeat >= found->startBeat + found->lengthBeats - 0.01)
        return false;

    int64_t nextClipId = juce::Time::currentTimeMillis();
    int64_t nextNoteId = nextClipId;
    for (const auto& clip : before)
    {
        nextClipId = std::max(nextClipId, clip.id + 1);
        for (const auto& note : clip.notes)
            nextNoteId = std::max(nextNoteId, note.id + 1);
    }
    MidiClip right = *found;
    right.id = nextClipId;
    right.startBeat = splitBeat;
    right.lengthBeats = found->startBeat + found->lengthBeats - splitBeat;
    right.notes.clear();
    std::erase_if(right.midiEvents, [splitBeat](const auto& m) { return m.getTimeStamp() < splitBeat; });
    std::erase_if(found->midiEvents, [splitBeat](const auto& m) { return m.getTimeStamp() >= splitBeat; });
    right.isSelected = true;
    std::vector<NoteEvent> leftNotes;
    leftNotes.reserve(found->notes.size());
    for (const auto& note : found->notes)
    {
        const double noteEnd = note.startBeat + note.lengthBeats;
        if (noteEnd <= splitBeat)
            leftNotes.push_back(note);
        else if (note.startBeat >= splitBeat)
            right.notes.push_back(note);
        else
        {
            NoteEvent left = note;
            left.lengthBeats = splitBeat - note.startBeat;
            leftNotes.push_back(left);
            NoteEvent rightNote = note;
            rightNote.id = nextNoteId++;
            rightNote.startBeat = splitBeat;
            rightNote.lengthBeats = noteEnd - splitBeat;
            right.notes.push_back(rightNote);
        }
    }
    found->lengthBeats = splitBeat - found->startBeat;
    found->notes = std::move(leftNotes);
    found->isSelected = false;
    after.push_back(std::move(right));
    return UndoActionHelper::performAtomic(undoManager,
        new ModifyClipsUndoAction(*this, trackId, std::move(before), std::move(after),
                                  "Split MIDI Part"), "Split MIDI Part");
}

bool TrackModel::splitAudioClip(int trackId, int64_t clipId, double splitBeat,
                                double fallbackBpm, juce::UndoManager* undoManager)
{
    auto* track = getTrackById(trackId);
    if (track == nullptr || track->getType() != TrackType::Audio || track->isLocked()
        || !std::isfinite(splitBeat)) return false;
    auto before = track->getAudioClips();
    auto after = before;
    auto found = std::find_if(after.begin(), after.end(), [clipId](const AudioClip& clip) {
        return clip.id == clipId;
    });
    if (found == after.end() || splitBeat <= found->startBeat + 0.01
        || splitBeat >= found->startBeat + found->lengthBeats - 0.01)
        return false;
    const double leftSeconds = getSecondsBetweenBeats(found->startBeat, splitBeat,
                                                      fallbackBpm);
    if (leftSeconds <= 0.0001 || leftSeconds >= found->durationSeconds - 0.0001)
        return false;

    int64_t nextClipId = juce::Time::currentTimeMillis();
    for (const auto& clip : before)
        nextClipId = std::max(nextClipId, clip.id + 1);
    AudioClip right = *found;
    right.id = nextClipId;
    right.startBeat = splitBeat;
    right.sourceOffsetSeconds += leftSeconds;
    right.durationSeconds -= leftSeconds;
    right.lengthBeats = getBeatAfterSeconds(splitBeat, right.durationSeconds,
                                            fallbackBpm) - splitBeat;
    right.isSelected = true;
    found->durationSeconds = leftSeconds;
    found->lengthBeats = splitBeat - found->startBeat;
    found->isSelected = false;
    after.push_back(std::move(right));
    return UndoActionHelper::performAtomic(undoManager,
        new ModifyAudioClipsUndoAction(*this, trackId, std::move(before), std::move(after)),
        "Split Audio Clip");
}

Track* TrackModel::insertTrack(int index, std::unique_ptr<Track> track)
{
    if (track == nullptr) return nullptr;
    auto* ptr = track.get();
    if (ptr->getId() >= nextTrackId)
        nextTrackId = ptr->getId() + 1;

    int idx = std::clamp(index, 0, (int)tracks.size());
    tracks.insert(tracks.begin() + idx, std::move(track));
    triggerTracksChanged();
    return ptr;
}

std::unique_ptr<Track> TrackModel::extractTrack(int id, int& outIndex)
{
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        if (tracks[i]->getId() == id)
        {
            listeners.call([&](Listener& l) { l.trackWillBeRemoved(*tracks[i]); });
            outIndex = (int)i;
            auto trk = std::move(tracks[i]);
            tracks.erase(tracks.begin() + i);

            // Keep a folder's contents in the project when its header is removed.
            // Undo actions can restore these direct parent links on reinsertion.
            if (trk->getType() == TrackType::Folder)
            {
                const int parentId = trk->getParentFolderId();
                const auto* parent = getTrackById(parentId);
                const int replacementId = parent != nullptr && parent->getType() == TrackType::Folder
                    ? parentId : -1;
                for (auto& child : tracks)
                    if (child->getParentFolderId() == id)
                        child->setParentFolderId(replacementId);
            }

            const bool hadActive = (activeTrackId == id);

            if (hadActive)
            {
                activeTrackId = -1;
                activeClipId = -1;
                for (const auto& remaining : tracks)
                {
                    if (remaining->getType() == TrackType::Instrument && !remaining->getClips().empty())
                    {
                        activeTrackId = remaining->getId();
                        activeClipId = remaining->getClips().front().id;
                        break;
                    }
                }
                listeners.call([](Listener& l) { l.activeClipChanged(); });
            }

            triggerTracksChanged();
            return trk;
        }
    }
    outIndex = -1;
    return nullptr;
}

void TrackModel::removeTrack(int id)
{
    int dummy = -1;
    extractTrack(id, dummy);
}

bool TrackModel::moveTrack(int fromIndex, int toIndex)
{
    if (fromIndex < 0 || fromIndex >= (int)tracks.size()) return false;
    if (toIndex < 0 || toIndex >= (int)tracks.size()) return false;
    if (fromIndex == toIndex) return true;

    auto trk = std::move(tracks[fromIndex]);
    tracks.erase(tracks.begin() + fromIndex);
    tracks.insert(tracks.begin() + toIndex, std::move(trk));
    triggerTracksChanged();
    return true;
}

bool TrackModel::moveTrackUp(int id, juce::UndoManager* um)
{
    const int source = getTrackIndex(id);
    if (source < 0) return false;
    const int parentId = tracks[(size_t)source]->getParentFolderId();
    for (int i = source - 1; i >= 0; --i)
    {
        if (tracks[(size_t)i]->getParentFolderId() == parentId)
        {
            if (um != nullptr)
                return UndoActionHelper::performAtomic(um, new MoveTrackUndoAction(*this, source, i, id, parentId, parentId), "Move Track Up");
            return moveTrack(source, i);
        }
    }
    return false;
}

bool TrackModel::moveTrackDown(int id, juce::UndoManager* um)
{
    const int source = getTrackIndex(id);
    if (source < 0) return false;
    const int parentId = tracks[(size_t)source]->getParentFolderId();
    for (int i = source + 1; i < (int)tracks.size(); ++i)
    {
        if (tracks[(size_t)i]->getParentFolderId() == parentId)
        {
            if (um != nullptr)
                return UndoActionHelper::performAtomic(um, new MoveTrackUndoAction(*this, source, i, id, parentId, parentId), "Move Track Down");
            return moveTrack(source, i);
        }
    }
    return false;
}

Track* TrackModel::duplicateTrack(int id)
{
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        if (tracks[i]->getId() == id)
        {
            auto type = tracks[i]->getType();
            if (type == TrackType::Tempo || type == TrackType::Chord || type == TrackType::TimeSignature || type == TrackType::Mode)
                return nullptr;

            std::vector<int> sourceIds { id };
            if (type == TrackType::Folder)
            {
                const auto descendants = getChildTrackIds(id, true);
                for (int descendantId : descendants)
                    if (const auto* child = getTrackById(descendantId))
                        if (child->getType() != TrackType::Tempo && child->getType() != TrackType::Chord
                            && child->getType() != TrackType::TimeSignature && child->getType() != TrackType::Mode)
                            sourceIds.push_back(descendantId);
            }

            std::map<int, int> copiedIds;
            std::vector<std::unique_ptr<Track>> copies;
            for (int sourceId : sourceIds)
            {
                auto* original = getTrackById(sourceId);
                listeners.call([&](Listener& l) { l.trackWillBeDuplicated(*original); });
                const int newId = nextTrackId++;
                copiedIds[sourceId] = newId;
                auto copy = original->clone(newId);
                copy->setSelected(false);
                if (sourceId == id)
                    copy->setName(original->getName() + " (Copy)");
                copies.push_back(std::move(copy));
            }
            for (auto& copy : copies)
            {
                if (auto parent = copiedIds.find(copy->getParentFolderId()); parent != copiedIds.end())
                    copy->setParentFolderId(parent->second);
                if (auto parent = copiedIds.find(copy->getParentTrackId()); parent != copiedIds.end())
                    copy->setParentTrackId(parent->second);
            }

            Track* result = copies.front().get();
            int insertAt = (int)i + 1;
            for (auto& copy : copies)
                tracks.insert(tracks.begin() + insertAt++, std::move(copy));
            triggerTracksChanged();
            return result;
        }
    }
    return nullptr;
}

int TrackModel::getTrackIndex(int id) const
{
    for (size_t i = 0; i < tracks.size(); ++i)
        if (tracks[i]->getId() == id)
            return (int)i;
    return -1;
}

Track* TrackModel::getTrackById(int id)
{
    for (auto& t : tracks)
        if (t->getId() == id) return t.get();
    return nullptr;
}

const Track* TrackModel::getTrackById(int id) const
{
    for (const auto& t : tracks)
        if (t->getId() == id) return t.get();
    return nullptr;
}

const Track* TrackModel::getAnalysisInstrumentTrack() const
{
    const auto* track = getTrackById(activeTrackId);
    if (track && track->getType() == TrackType::Instrument) return track;
    const auto* last = getTrackById(lastInstrumentId);
    return last && last->getType() == TrackType::Instrument ? last : nullptr;
}

Track* TrackModel::getActiveInstrumentTrack()
{
    // Clip IDs need only be unique within a track. Global lanes retain
    // the last instrument explicitly, including when tracks share a clip ID.
    if (const auto* track = getAnalysisInstrumentTrack())
        return getTrackById(track->getId());

    for (auto& t : tracks)
        if (t->getType() == TrackType::Instrument)
            return t.get();

    return nullptr;
}

Track* TrackModel::getChordTrack()
{
    for (auto& t : tracks)
        if (t->getType() == TrackType::Chord) return t.get();
    return nullptr;
}

Track* TrackModel::getModeTrack()
{
    for (auto& t : tracks)
        if (t->getType() == TrackType::Mode) return t.get();
    return nullptr;
}

bool TrackModel::applyModeToRange(std::vector<ModeEvent>& modes, double startBeat,
                                  double endBeat, const ModeEvent& requested)
{
    if (!std::isfinite(startBeat) || !std::isfinite(endBeat)
        || startBeat < 0.0 || endBeat <= startBeat || requested.tonicPc < 0
        || requested.tonicPc > 11 || requested.scaleName.isEmpty())
        return false;

    bool intersects = false;
    bool changed = false;
    for (auto& mode : modes)
    {
        if (mode.startBeat >= endBeat || mode.startBeat + mode.lengthBeats <= startBeat)
            continue;
        intersects = true;
        if (mode.tonic != requested.tonic || mode.tonicPc != requested.tonicPc
            || mode.scaleName != requested.scaleName || mode.name != requested.name)
        {
            mode.tonic = requested.tonic;
            mode.tonicPc = requested.tonicPc;
            mode.scaleName = requested.scaleName;
            mode.name = requested.name;
            changed = true;
        }
    }
    if (intersects) return changed;

    ModeEvent inserted = requested;
    inserted.startBeat = startBeat;
    inserted.lengthBeats = endBeat - startBeat;
    inserted.isSelected = false;
    while (std::any_of(modes.begin(), modes.end(), [&inserted](const ModeEvent& mode) {
        return mode.id == inserted.id;
    }))
        inserted.id = inserted.id == std::numeric_limits<int64_t>::max() ? 1 : inserted.id + 1;
    modes.push_back(std::move(inserted));
    return true;
}

Track* TrackModel::getMarkerTrack()
{
    for (auto& t : tracks)
        if (t->getType() == TrackType::Marker) return t.get();
    return nullptr;
}

Track* TrackModel::getTimeSignatureTrack()
{
    for (auto& t : tracks)
        if (t->getType() == TrackType::TimeSignature) return t.get();
    return nullptr;
}

const Track* TrackModel::getTimeSignatureTrack() const
{
    for (const auto& t : tracks)
        if (t->getType() == TrackType::TimeSignature) return t.get();
    return nullptr;
}

Track* TrackModel::getTempoTrack()
{
    for (auto& t : tracks)
        if (t->getType() == TrackType::Tempo) return t.get();
    return nullptr;
}

const Track* TrackModel::getTempoTrack() const
{
    for (const auto& t : tracks)
        if (t->getType() == TrackType::Tempo) return t.get();
    return nullptr;
}

double TempoSegment::secondsForBeats(double delta) const
{
    if (std::abs(slope) < 1.0e-10) return delta * 60.0 / bpm;
    return (60.0 / slope) * std::log1p(delta * slope / bpm);
}

double TempoSegment::beatsForSeconds(double seconds) const
{
    if (std::abs(slope) < 1.0e-10) return seconds * bpm / 60.0;
    return (bpm / slope) * std::expm1(seconds * slope / 60.0);
}

TempoSegment TrackModel::getTempoSegment(double beat, double fallbackBpm) const
{
    std::shared_ptr<const std::vector<TempoEvent>> events;
    {
        const juce::SpinLock::ScopedLockType sl(tempoSnapshotLock);
        events = tempoSnapshot;
    }
    TempoSegment segment { std::max(20.0, fallbackBpm) };
    if (events == nullptr || events->empty()) return segment;
    const auto next = std::upper_bound(events->begin(), events->end(), beat,
        [](double position, const TempoEvent& event) { return position < event.startBeat; });
    if (next != events->end()) segment.endBeat = next->startBeat;
    if (next == events->begin()) return segment; // before the first explicit tempo

    const auto& current = *std::prev(next);
    segment.bpm = std::max(20.0, current.bpm);
    if (current.type == TempoTransitionType::Ramp && next != events->end())
    {
        segment.slope = (std::max(20.0, next->bpm) - segment.bpm) / (next->startBeat - current.startBeat);
        segment.bpm += segment.slope * (beat - current.startBeat);
    }
    return segment;
}

double TrackModel::getTempoAtBeat(double beat, double fallbackBpm) const
{
    return getTempoSegment(beat, fallbackBpm).bpm;
}

double TrackModel::getSecondsBetweenBeats(double startBeat, double endBeat, double fallbackBpm) const
{
    double beat = std::max(0.0, startBeat);
    if (!std::isfinite(beat) || !std::isfinite(endBeat) || endBeat <= beat) return 0.0;
    double seconds = 0.0;
    while (beat < endBeat)
    {
        const auto segment = getTempoSegment(beat, fallbackBpm);
        const double until = std::min(endBeat, segment.endBeat);
        seconds += segment.secondsForBeats(until - beat);
        beat = until;
    }
    return seconds;
}

double TrackModel::getBeatAfterSeconds(double startBeat, double seconds, double fallbackBpm) const
{
    double beat = std::max(0.0, startBeat);
    if (!std::isfinite(startBeat) || !std::isfinite(seconds) || seconds <= 0.0) return beat;
    while (seconds > 0.0)
    {
        const auto segment = getTempoSegment(beat, fallbackBpm);
        const double duration = segment.secondsForBeats(segment.endBeat - beat);
        if (seconds <= duration) return beat + segment.beatsForSeconds(seconds);
        seconds -= duration;
        beat = segment.endBeat;
    }
    return beat;
}

namespace
{
template <typename Events>
auto currentEvent(Events& events, double beat)
{
    auto current = events.end();
    for (auto it = events.begin(); it != events.end(); ++it)
        if (it->startBeat <= beat && (current == events.end() || it->startBeat >= current->startBeat))
            current = it;
    return current;
}
}

bool TrackModel::canEditTempoAt(double beat) const
{
    const auto* track = getTempoTrack();
    if (track == nullptr) return true;
    if (track->isLocked()) return false;
    // Interpolated points have no editable value of their own. Changing a
    // neighbouring anchor to match them could distort the entire ramp.
    const auto& events = track->getTempoEvents();
    const auto active = currentEvent(events, beat);
    return active == events.end() || active->startBeat == beat
        || active->type != TempoTransitionType::Ramp || getTempoSegment(beat, 120.0).slope == 0.0;
}

bool TrackModel::setTransportTempo(MidiModel& model, double beat, double bpm)
{
    if (!std::isfinite(beat) || !std::isfinite(bpm) || bpm < 20.0 || bpm > 400.0
        || !canEditTempoAt(beat)) return false;
    bool initial = true;
    if (auto* track = getTempoTrack())
    {
        auto& events = track->getTempoEvents();
        if (auto it = currentEvent(events, beat); it != events.end())
        {
            initial = it->startBeat == 0.0;
            it->bpm = bpm;
        }
    }
    if (initial)
    {
        model.setBpm(bpm);
        setFallbackTempoBpm(bpm);
    }
    triggerTempoChanged();
    return true;
}

bool TrackModel::setTransportMeter(MidiModel& model, double beat, int numerator, int denominator)
{
    if (!std::isfinite(beat) || beat < 0.0 || numerator < 1 || numerator > 255
        || denominator < 1 || denominator > 1024 || (denominator & (denominator - 1)) != 0)
        return false;
    bool initial = true;
    if (auto* track = getTimeSignatureTrack())
    {
        if (track->isLocked()) return false;
        auto& events = track->getTimeSignatures();
        if (auto it = currentEvent(events, beat); it != events.end())
        {
            initial = it->startBeat == 0.0;
            it->numerator = numerator;
            it->denominator = denominator;
        }
    }
    if (initial)
    {
        setDefaultTimeSignature(numerator, denominator);
        model.setTimeSignature(numerator, denominator);
    }
    triggerTimeSignaturesChanged();
    return true;
}

void TrackModel::setFallbackTempoBpm(double bpm)
{
    if (!std::isfinite(bpm) || bpm < 20.0 || bpm > 400.0
        || std::abs(fallbackTempoBpm - bpm) < 1.0e-6)
        return;
    fallbackTempoBpm = bpm;
    triggerTempoChanged();
}

int TrackModel::getTrackDepth(int trackId) const
{
    int depth = 0;
    int curId = trackId;
    std::set<int> visited;
    while (visited.insert(curId).second)
    {
        const Track* t = getTrackById(curId);
        if (!t) break;
        int pId = t->getParentFolderId();
        const Track* parent = getTrackById(pId);
        if (pId <= 0 || parent == nullptr || parent->getType() != TrackType::Folder) break;
        curId = pId;
        depth++;
    }
    return depth;
}

int TrackModel::getSubtreeDepth(int trackId) const
{
    int maximum = 0;
    std::set<int> visited { trackId };
    std::function<void(int, int)> visit = [&](int parentId, int depth)
    {
        for (const auto& child : tracks)
            if (child->getParentFolderId() == parentId && visited.insert(child->getId()).second)
            {
                maximum = std::max(maximum, depth + 1);
                if (child->getType() == TrackType::Folder)
                    visit(child->getId(), depth + 1);
            }
    };
    visit(trackId, 0);
    return maximum;
}

bool TrackModel::canNestInFolder(int trackId, int targetFolderId) const
{
    if (getTrackById(trackId) == nullptr) return false;
    if (targetFolderId <= 0) return true; // root level is always allowed
    if (trackId == targetFolderId) return false;

    const Track* target = getTrackById(targetFolderId);
    if (!target || target->getType() != TrackType::Folder) return false;

    // Check circular dependency: targetFolderId cannot be a descendant of trackId
    auto descendants = getChildTrackIds(trackId, true);
    if (std::find(descendants.begin(), descendants.end(), targetFolderId) != descendants.end())
        return false;

    // Depth check: max 3 levels of nesting (depth 1, 2, 3)
    int targetDepth = getTrackDepth(targetFolderId);
    int subtreeD = getSubtreeDepth(trackId);
    if (targetDepth + 1 + subtreeD > 3)
        return false;

    return true;
}

bool TrackModel::setTrackParent(int trackId, int folderId)
{
    auto* track = getTrackById(trackId);
    if (track == nullptr || !canNestInFolder(trackId, folderId))
        return false;
    const int normalizedId = folderId > 0 ? folderId : -1;
    if (track->getParentFolderId() == normalizedId)
        return true;
    track->setParentFolderId(normalizedId);
    triggerTracksChanged();
    return true;
}

void TrackModel::repairFolderHierarchy()
{
    // Older projects could contain orphan references or cycles because parent
    // IDs were assigned directly. Detach only the invalid link and keep tracks.
    for (auto& track : tracks)
    {
        int parentId = track->getParentFolderId();
        std::set<int> visited { track->getId() };
        int depth = 0;
        while (parentId > 0)
        {
            const auto* parent = getTrackById(parentId);
            if (parent == nullptr || parent->getType() != TrackType::Folder
                || !visited.insert(parentId).second || ++depth > 3)
            {
                track->setParentFolderId(-1);
                break;
            }
            parentId = parent->getParentFolderId();
        }
    }
}

bool TrackModel::isTrackEffectivelyVisible(int trackId) const
{
    int curId = trackId;
    std::set<int> visited;
    while (true)
    {
        visited.insert(curId);
        const Track* t = getTrackById(curId);
        if (!t) return true;
        int pId = t->getParentFolderId();
        if (pId <= 0 || visited.count(pId)) return true;
        const Track* p = getTrackById(pId);
        if (!p) return true;
        if (p->getType() == TrackType::Folder && p->isFolderCollapsed())
            return false;
        curId = pId;
    }
    return true;
}

std::vector<int> TrackModel::getChildTrackIds(int folderId, bool recursive) const
{
    std::vector<int> children;
    std::set<int> visited { folderId };
    std::function<void(int)> visit = [&](int parentId)
    {
        for (const auto& t : tracks)
            if (t->getParentFolderId() == parentId && visited.insert(t->getId()).second)
            {
                children.push_back(t->getId());
                if (recursive && t->getType() == TrackType::Folder)
                    visit(t->getId());
            }
    };
    visit(folderId);
    return children;
}

std::vector<Track*> TrackModel::getVisibleTracks() const
{
    std::vector<Track*> list;
    std::set<int> visited;
    std::function<void(Track*, bool)> visit = [&](Track* track, bool hidden)
    {
        if (!visited.insert(track->getId()).second)
            return;
        if (!hidden)
            list.push_back(track);
        const bool hideChildren = hidden || (track->getType() == TrackType::Folder && track->isFolderCollapsed());
        for (const auto& child : tracks)
            if (child->getParentFolderId() == track->getId())
                visit(child.get(), hideChildren);
    };
    for (const auto& t : tracks)
    {
        const auto* parent = getTrackById(t->getParentFolderId());
        if (parent == nullptr || parent->getType() != TrackType::Folder)
            visit(t.get(), false);
    }
    // Defensive fallback for a cyclic project that has not yet been repaired.
    for (const auto& t : tracks)
        if (visited.count(t->getId()) == 0)
            visit(t.get(), false);
    return list;
}

namespace
{
// Quarter-note positions are absolute. A meter change starts a new bar even
// when it shortens the preceding bar. The common sorted case needs no heap
// allocation for point queries, including the transport and snap grid.
struct MeterSection
{
    double start, end;
    int firstBar, numerator, denominator;
    double length() const { return 4.0 * numerator / denominator; }

    BarSpan atOffset(int offset) const
    {
        const double first = start + offset * length();
        const double last = std::min(end, first + length());
        return { firstBar + offset, first, last, last - first, numerator, denominator };
    }

    int offsetAt(double beat) const
    {
        return (int)std::clamp(std::floor((beat - start) / length()), 0.0,
                               (double)(std::numeric_limits<int>::max() - firstBar));
    }
};

template <typename Visit>
void visitMeterSections(const TrackModel& model, int num, int den, Visit visit)
{
    if (num <= 0) num = model.getDefaultTimeSigNumerator();
    if (den <= 0) den = model.getDefaultTimeSigDenominator();
    MeterSection section { 0.0, 0.0, 1, std::clamp(num, 1, 1024), std::clamp(den, 1, 1024) };
    if (const auto* track = model.getTimeSignatureTrack())
    {
        const auto earlier = [](const auto& a, const auto& b) { return a.startBeat < b.startBeat; };
        const auto* events = &track->getTimeSignatures();
        std::vector<TimeSignatureEvent> sorted;
        if (!std::is_sorted(events->begin(), events->end(), earlier))
        {
            sorted = *events;
            std::stable_sort(sorted.begin(), sorted.end(), earlier);
            events = &sorted;
        }
        for (const auto& event : *events)
        {
            if (!std::isfinite(event.startBeat) || event.startBeat < 0.0) continue;
            if (event.startBeat > section.start)
            {
                section.end = event.startBeat;
                if (!visit(section)) return;
                const double count = std::ceil((section.end - section.start) / section.length());
                section.firstBar += (int)std::min(count, (double)(std::numeric_limits<int>::max() - section.firstBar));
                section.start = section.end;
            }
            section.numerator = std::clamp(event.numerator, 1, 1024);
            section.denominator = std::clamp(event.denominator, 1, 1024);
        }
    }
    section.end = std::numeric_limits<double>::infinity();
    visit(section);
}

std::vector<BarSpan> barsInRange(const TrackModel& model, double first, double last,
                                 int num, int den, size_t limit)
{
    std::vector<BarSpan> spans;
    if (!std::isfinite(first) || !std::isfinite(last) || last < first) return spans;
    const double end = std::max(64.0, last + 16.0);
    visitMeterSections(model, num, den, [&](const MeterSection& section) {
        if (section.end <= first) return true;
        for (int offset = section.offsetAt(first); spans.size() < limit; ++offset)
        {
            const auto span = section.atOffset(offset);
            if (span.startBeat >= std::min(end, section.end)) break;
            spans.push_back(span);
            if (span.barIndex == std::numeric_limits<int>::max()) return false;
        }
        return section.end < end && spans.size() < limit;
    });
    return spans;
}
} // namespace

std::vector<BarSpan> TrackModel::getBarTimeline(double maxBeat, int num, int den) const
{
    return barsInRange(*this, 0.0, std::max(0.0, maxBeat), num, den, 1999);
}

std::vector<BarSpan> TrackModel::getBarTimelineRange(double firstBeat, double lastBeat,
                                                     int num, int den) const
{
    return barsInRange(*this, firstBeat, lastBeat, num, den, std::numeric_limits<size_t>::max());
}

BarSpan TrackModel::getBarAtBeat(double beat) const
{
    BarSpan result;
    beat = std::isfinite(beat) ? std::max(0.0, beat) : 0.0;
    visitMeterSections(*this, -1, -1, [&](const MeterSection& section) {
        if (beat >= section.end) return true;
        result = section.atOffset(section.offsetAt(beat));
        return false;
    });
    return result;
}

int TrackModel::beatToBarNumber(double beat) const
{
    return getBarAtBeat(beat).barIndex;
}

double TrackModel::barToStartBeat(int barNumber) const
{
    if (barNumber <= 1) return 0.0;
    double result = 0.0;
    visitMeterSections(*this, -1, -1, [&](const MeterSection& section) {
        result = section.atOffset(barNumber - section.firstBar).startBeat;
        return result >= section.end;
    });
    return result;
}

bool TrackModel::canPlaceEvent(int trackId, double startBeat, double lengthBeats, int64_t ignoreSelfId, const juce::String& ignoreSelfStrId) const
{
    juce::ignoreUnused(ignoreSelfStrId);
    auto* trk = const_cast<TrackModel*>(this)->getTrackById(trackId);
    if (!trk) return false;

    if (trk->getType() == TrackType::Marker || trk->getType() == TrackType::Folder)
        return true;

    double newEnd = startBeat + lengthBeats;
    double eps = 0.001;

    if (trk->getType() == TrackType::Instrument)
    {
        for (const auto& c : trk->getClips())
        {
            if (c.id == ignoreSelfId) continue;
            double cEnd = c.startBeat + c.lengthBeats;
            if (startBeat < cEnd - eps && newEnd > c.startBeat + eps)
                return false;
        }
    }
    else if (trk->getType() == TrackType::Audio)
    {
        for (const auto& c : trk->getAudioClips())
        {
            if (c.id == ignoreSelfId) continue;
            double cEnd = c.startBeat + c.lengthBeats;
            if (startBeat < cEnd - eps && newEnd > c.startBeat + eps)
                return false;
        }
    }
    else if (trk->getType() == TrackType::Chord)
    {
        for (const auto& c : trk->getChords())
        {
            if (c.id == ignoreSelfId) continue;
            double cEnd = c.startBeat + c.lengthBeats;
            if (startBeat < cEnd - eps && newEnd > c.startBeat + eps)
                return false;
        }
    }
    else if (trk->getType() == TrackType::Mode)
    {
        for (const auto& m : trk->getModes())
        {
            if (m.id == ignoreSelfId) continue;
            double mEnd = m.startBeat + m.lengthBeats;
            if (startBeat < mEnd - eps && newEnd > m.startBeat + eps)
                return false;
        }
    }
    else if (trk->getType() == TrackType::TimeSignature)
    {
        for (const auto& ts : trk->getTimeSignatures())
        {
            if (ts.id == ignoreSelfId) continue;
            double tsEnd = ts.startBeat + ts.lengthBeats;
            if (startBeat < tsEnd - eps && newEnd > ts.startBeat + eps)
                return false;
        }
    }
    else if (trk->getType() == TrackType::Tempo)
    {
        for (const auto& te : trk->getTempoEvents())
        {
            if (te.id == ignoreSelfId) continue;
            if (std::abs(te.startBeat - startBeat) < eps)
                return false;
        }
    }

    return true;
}

void TrackModel::clearAllArrangerSelection()
{
    for (auto& t : tracks)
    {
        for (auto& c : t->getClips()) c.isSelected = false;
        for (auto& c : t->getAudioClips()) c.isSelected = false;
        for (auto& c : t->getChords()) c.isSelected = false;
        for (auto& m : t->getModes()) m.isSelected = false;
        for (auto& m : t->getMarkers()) m.isSelected = false;
        for (auto& ts : t->getTimeSignatures()) ts.isSelected = false;
        for (auto& te : t->getTempoEvents()) te.isSelected = false;
    }
    triggerTracksChanged();
}

void TrackModel::selectAllArrangerEvents()
{
    for (auto& t : tracks)
    {
        for (auto& c : t->getClips()) c.isSelected = true;
        for (auto& c : t->getAudioClips()) c.isSelected = true;
        for (auto& c : t->getChords()) c.isSelected = true;
        for (auto& m : t->getModes()) m.isSelected = true;
        for (auto& m : t->getMarkers()) m.isSelected = true;
        for (auto& ts : t->getTimeSignatures()) ts.isSelected = true;
        for (auto& te : t->getTempoEvents()) te.isSelected = true;
    }
    triggerTracksChanged();
}

int TrackModel::getSelectedArrangerEventCount(bool editableOnly) const
{
    int count = 0;
    for (const auto& t : tracks)
    {
        if (editableOnly && t->isLocked()) continue;
        for (const auto& c : t->getClips()) if (c.isSelected) count++;
        for (const auto& c : t->getAudioClips()) if (c.isSelected) count++;
        for (const auto& c : t->getChords()) if (c.isSelected) count++;
        for (const auto& m : t->getModes()) if (m.isSelected) count++;
        for (const auto& m : t->getMarkers()) if (m.isSelected) count++;
        for (const auto& ts : t->getTimeSignatures()) if (ts.isSelected) count++;
        for (const auto& te : t->getTempoEvents()) if (te.isSelected) count++;
    }
    return count;
}

void TrackModel::setActiveTrackId(int id)
{
    if (activeTrackId != id)
    {
        activeTrackId = id;
        if (const auto* source = getTrackById(id); source && source->getType() == TrackType::Instrument)
            lastInstrumentId = id;
        if (auto* trk = getTrackById(id))
        {
            if (!trk->getClips().empty())
                activeClipId = trk->getClips()[0].id;
        }
        listeners.call([](Listener& l) { l.activeClipChanged(); });
    }
}

void TrackModel::setActiveClipId(int64_t clipId)
{
    if (activeClipId != clipId)
    {
        activeClipId = clipId;
        listeners.call([](Listener& l) { l.activeClipChanged(); });
    }
}

void TrackModel::setActiveClip(int trackId, int64_t clipId, MidiModel* midiModelToSync)
{
    if (activeTrackId == trackId && activeClipId == clipId)
        return;

    // 1. Save current midiModel notes into currently active clip if requested
    if (midiModelToSync != nullptr && canEditActiveClip())
        getActiveClip()->notes = midiModelToSync->getNotes();

    activeTrackId = trackId;
    if (const auto* source = getTrackById(trackId); source && source->getType() == TrackType::Instrument)
        lastInstrumentId = trackId;
    activeClipId = clipId;

    // 2. Load newly active clip notes into midiModel
    if (midiModelToSync != nullptr)
    {
        if (auto* newClip = getActiveClip())
        {
            midiModelToSync->setAllNotes(newClip->notes, false);
        }
        else
        {
            midiModelToSync->clearAllNotes(false);
        }
    }

    updatePlaybackSnapshot();
    listeners.call([](Listener& l) { l.activeClipChanged(); });
    if (midiModelToSync != nullptr)
        midiModelToSync->triggerNoteListChanged();
}

void TrackModel::syncActiveClipNotes(const std::vector<NoteEvent>& notes,
                                     bool refreshPlaybackSnapshot)
{
    if (auto* clip = getActiveClip())
    {
        clip->notes = notes;
        if (refreshPlaybackSnapshot)
            updatePlaybackSnapshot();
        else
            playbackSnapshotDirty = true;
        listeners.call([](Listener& l) { l.clipNotesChanged(); });
    }
}

void TrackModel::setBarNumberOffset(int offset)
{
    if (barNumberOffset != offset)
    {
        barNumberOffset = offset;
        triggerTimeSignaturesChanged();
        triggerTracksChanged();
    }
}

void TrackModel::validateActiveClip()
{
    auto* trk = getTrackById(activeTrackId);
    if (trk == nullptr || trk->getType() != TrackType::Instrument)
    {
        if (activeClipId != -1)
        {
            activeClipId = -1;
            listeners.call([](Listener& l) { l.activeClipChanged(); });
        }
        return;
    }

    bool exists = false;
    for (const auto& c : trk->getClips())
    {
        if (c.id == activeClipId)
        {
            exists = true;
            break;
        }
    }

    if (!exists)
    {
        if (!trk->getClips().empty())
        {
            activeClipId = trk->getClips().front().id;
        }
        else
        {
            activeClipId = -1;
        }
        listeners.call([](Listener& l) { l.activeClipChanged(); });
    }
}

void TrackModel::updatePlaybackSnapshot()
{
    auto snapshot = std::make_shared<std::vector<PlaybackNoteEvent>>();

    bool hasSolo = false;
    for (const auto& t : tracks)
    {
        if ((t->getType() == TrackType::Instrument || t->getType() == TrackType::Audio) && t->isSolo())
        {
            hasSolo = true;
            break;
        }
    }

    for (const auto& t : tracks)
    {
        if (t->getType() != TrackType::Instrument)
            continue;

        bool trackPlayable = !t->isMuted() && (!hasSolo || t->isSolo());
        if (!trackPlayable)
            continue;

        for (const auto& clip : t->getClips())
        {
            if (clip.isMuted)
                continue;

            for (const auto& n : clip.notes)
            {
                if (n.isMuted)
                    continue;

                PlaybackNoteEvent pne;
                pne.id = n.id;
                pne.trackId = t->getId();
                pne.pitch = n.pitch;
                pne.startBeat = n.startBeat;
                pne.lengthBeats = n.lengthBeats;
                pne.velocity = n.velocity;
                pne.midiChannel = n.midiChannel;
                pne.isMuted = false;
                snapshot->push_back(pne);
            }
        }
    }

    std::sort(snapshot->begin(), snapshot->end(), [](const PlaybackNoteEvent& a, const PlaybackNoteEvent& b) {
        if (a.startBeat != b.startBeat) return a.startBeat < b.startBeat;
        if (a.trackId != b.trackId) return a.trackId < b.trackId;
        if (a.pitch != b.pitch) return a.pitch < b.pitch;
        return a.id < b.id;
    });

    const juce::SpinLock::ScopedLockType sl(playbackSnapshotLock);
    playbackSnapshot = snapshot;
    playbackSnapshotDirty = false;
}

void TrackModel::updateTempoSnapshot()
{
    auto snapshot = std::make_shared<std::vector<TempoEvent>>();
    if (const auto* tempoTrack = getTempoTrack())
        *snapshot = tempoTrack->getTempoEvents();
    std::stable_sort(snapshot->begin(), snapshot->end(), [](const TempoEvent& a, const TempoEvent& b) {
        return a.startBeat < b.startBeat;
    });
    {
        const juce::SpinLock::ScopedLockType sl(tempoSnapshotLock);
        tempoSnapshot = snapshot;
    }
    for (auto& track : tracks)
        if (track->getType() == TrackType::Audio)
            for (auto& clip : track->getAudioClips())
                if (clip.durationSeconds > 0.0)
                    clip.lengthBeats = getBeatAfterSeconds(clip.startBeat, clip.durationSeconds,
                                                           fallbackTempoBpm) - clip.startBeat;
}

MidiClip* TrackModel::getActiveClip()
{
    auto* trk = getTrackById(activeTrackId);
    if (trk == nullptr) return nullptr;

    for (auto& c : trk->getClips())
        if (c.id == activeClipId) return &c;

    return nullptr;
}

const MidiClip* TrackModel::getActiveClip() const
{
    const auto* trk = getTrackById(activeTrackId);
    if (trk == nullptr) return nullptr;

    for (const auto& c : trk->getClips())
        if (c.id == activeClipId) return &c;

    return nullptr;
}

const ModeEvent* TrackModel::findEffectiveModeAtBeat(double beat, const Track* source) const
{
    if (!modeTrackOverrideEnabled)
        return nullptr;

    // Whole-track analysis may be launched from a global lane.
    if (const auto* activeTrk = source ? source : getTrackById(activeTrackId))
    {
        if (activeTrk->hasAuxiliaryMarkerTrack())
        {
            for (const auto& m : activeTrk->getAuxModes())
            {
                if (beat >= m.startBeat && beat < (m.startBeat + m.lengthBeats))
                    return &m;
            }
        }
    }

    // 2. Check dedicated global mode track
    for (const auto& t : tracks)
    {
        if (t->getType() == TrackType::Mode)
        {
            for (const auto& m : t->getModes())
            {
                if (beat >= m.startBeat && beat < (m.startBeat + m.lengthBeats))
                    return &m;
            }
        }
    }

    return nullptr;
}

void TrackModel::computeMarkerStackLayers(std::vector<MarkerEvent>& markers)
{
    // Sort markers by startBeat
    std::sort(markers.begin(), markers.end(), [](const MarkerEvent& a, const MarkerEvent& b) {
        if (a.startBeat != b.startBeat) return a.startBeat < b.startBeat;
        return a.lengthBeats < b.lengthBeats;
    });

    // Greedy interval graph coloring to assign minimal stackLayer to prevent visual collision
    std::vector<double> layerEndBeats;
    for (auto& m : markers)
    {
        int chosenLayer = -1;
        for (size_t l = 0; l < layerEndBeats.size(); ++l)
        {
            if (m.startBeat >= layerEndBeats[l] - 0.001)
            {
                chosenLayer = (int)l;
                layerEndBeats[l] = m.startBeat + m.lengthBeats;
                break;
            }
        }

        if (chosenLayer == -1)
        {
            chosenLayer = (int)layerEndBeats.size();
            layerEndBeats.push_back(m.startBeat + m.lengthBeats);
        }

        m.stackLayer = chosenLayer;
    }
}

void TrackModel::setChordDisplayMode(ChordDisplayMode mode)
{
    if (chordDisplayMode != mode)
    {
        chordDisplayMode = mode;
        triggerChordsChanged();
        triggerTracksChanged();
    }
}

void TrackModel::getModeAtBeat(double beat, int defaultTonicPc, const juce::String& defaultScaleName, int& outTonicPc, juce::String& outScaleName) const
{
    outTonicPc = defaultTonicPc;
    outScaleName = defaultScaleName;

    if (const auto* modeEv = findEffectiveModeAtBeat(beat))
    {
        outTonicPc = modeEv->tonicPc;
        if (modeEv->scaleName.isNotEmpty())
            outScaleName = modeEv->scaleName;
    }
}

bool Track::mergeWouldUnmuteChannelEvents(const std::vector<int64_t>& clipIds) const
{
    bool hasAudiblePart = false;
    bool hasMutedMessages = false;
    for (const auto& part : clips)
    {
        if (std::find(clipIds.begin(), clipIds.end(), part.id) == clipIds.end()) continue;
        if (!part.isMuted) hasAudiblePart = true;
        else if (std::any_of(part.midiEvents.begin(), part.midiEvents.end(),
                             [](const auto& event) { return !event.isMetaEvent(); }))
            hasMutedMessages = true;
        if (hasAudiblePart && hasMutedMessages) return true;
    }
    return false;
}

bool TrackModel::mergeClips(int trackId, const std::vector<int64_t>& clipIds, juce::UndoManager* undoManager)
{
    auto* trk = getTrackById(trackId);
    if (!trk || trk->isLocked() || trk->getType() != TrackType::Instrument || clipIds.size() < 2)
        return false;

    auto oldClips = trk->getClips();
    std::vector<MidiClip> toMerge;
    std::vector<MidiClip> remaining;

    for (const auto& c : oldClips)
    {
        if (std::find(clipIds.begin(), clipIds.end(), c.id) != clipIds.end())
            toMerge.push_back(c);
        else
            remaining.push_back(c);
    }

    // Note mutes can be represented on individual notes. Channel events
    // have no independent mute state, so reject a lossy mixed merge.
    if (toMerge.size() < 2 || trk->mergeWouldUnmuteChannelEvents(clipIds))
        return false;
    const bool allMuted = std::all_of(toMerge.begin(), toMerge.end(),
                                      [](const auto& part) { return part.isMuted; });

    double minStart = 1e9;
    double maxEnd = -1e9;
    std::vector<NoteEvent> mergedNotes;
    juce::String mergedName = toMerge.front().name + " (Merged)";
    juce::Colour mergedColor = toMerge.front().color;
    bool mergedHasCustomColor = toMerge.front().hasCustomColor;

    int64_t nextNoteId = 1000;
    for (const auto& c : oldClips)
        for (const auto& n : c.notes)
            if (n.id >= nextNoteId)
                nextNoteId = n.id == std::numeric_limits<int64_t>::max() ? n.id : n.id + 1;

    std::set<int64_t> seenNoteIds;
    for (const auto& c : toMerge)
    {
        minStart = std::min(minStart, c.startBeat);
        maxEnd = std::max(maxEnd, c.startBeat + c.lengthBeats);
        for (auto n : c.notes)
        {
            if (n.id <= 0 || !seenNoteIds.insert(n.id).second)
            {
                n.id = nextNoteId++;
                seenNoteIds.insert(n.id);
            }
            if (!allMuted && c.isMuted) n.isMuted = true;
            mergedNotes.push_back(n);
        }
    }

    if (minStart >= maxEnd) return false;

    int64_t nextClipId = juce::Time::currentTimeMillis();
    for (const auto& existing : oldClips)
        nextClipId = std::max(nextClipId, existing.id + 1);

    MidiClip newClip;
    newClip.id = nextClipId;
    newClip.name = mergedName;
    newClip.startBeat = minStart;
    newClip.lengthBeats = maxEnd - minStart;
    newClip.isMuted = allMuted;
    newClip.notes = std::move(mergedNotes);
    for (const auto& part : toMerge)
        newClip.midiEvents.insert(newClip.midiEvents.end(), part.midiEvents.begin(), part.midiEvents.end());
    std::stable_sort(newClip.midiEvents.begin(), newClip.midiEvents.end(),
        [](const auto& a, const auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });
    newClip.color = mergedColor;
    newClip.hasCustomColor = mergedHasCustomColor;
    newClip.isSelected = true;

    auto newClips = remaining;
    newClips.push_back(newClip);

    std::sort(newClips.begin(), newClips.end(), [](const MidiClip& a, const MidiClip& b) {
        return a.startBeat < b.startBeat;
    });

    if (undoManager != nullptr)
    {
        UndoActionHelper::performAtomic(undoManager, new ModifyClipsUndoAction(*this, trackId, oldClips, newClips, "Merge MIDI Parts"), "Merge MIDI Parts");
    }
    else
    {
        trk->getClips() = newClips;
        triggerTracksChanged();
    }

    setActiveTrackId(trackId);
    setActiveClipId(newClip.id);
    return true;
}

} // namespace Harmonizer
