#include "ProjectFile.h"
#include "TrackModel.h"
#include "PluginPersistence.h"
#include "UndoActions.h"
#include <juce_cryptography/juce_cryptography.h>
#include <bitset>
#include <cmath>
#include <deque>
#include <map>
#include <limits>
#include <tuple>

namespace Harmonizer
{

static constexpr size_t maxProjectFileBytes = 256u * 1024u * 1024u;
static constexpr double maxImportedTrackId = 1.0e9;

static int pitchClassFromName(const juce::String& name)
{
    for (int pc = 0; pc < 12; ++pc)
        if (name.equalsIgnoreCase(KeySignature::getPitchClassName(pc, true))
            || name.equalsIgnoreCase(KeySignature::getPitchClassName(pc, false)))
            return pc;
    return 0;
}

static juce::Array<juce::var> encodeNotes(const std::vector<NoteEvent>& notes)
{
    juce::Array<juce::var> result;
    for (const auto& note : notes)
    {
        auto item = std::make_unique<juce::DynamicObject>();
        item->setProperty("id", (juce::int64)note.id);
        item->setProperty("pitch", note.pitch);
        item->setProperty("startBeat", note.startBeat);
        item->setProperty("lengthBeats", note.lengthBeats);
        item->setProperty("velocity", note.velocity);
        item->setProperty("muted", note.isMuted);
        if (note.midiChannel != 0) item->setProperty("midiChannel", note.midiChannel);
        result.add(juce::var(item.release()));
    }
    return result;
}

static NoteEvent decodeNote(const juce::DynamicObject& obj)
{
    NoteEvent n;
    n.id = (juce::int64)obj.getProperty("id");
    n.pitch = obj.getProperty("pitch");
    n.startBeat = obj.getProperty("startBeat");
    n.lengthBeats = obj.getProperty("lengthBeats");
    n.velocity = (float)(double)obj.getProperty("velocity");
    n.isMuted = obj.getProperty("muted");
    n.midiChannel = obj.hasProperty("midiChannel") ? (int)obj.getProperty("midiChannel") : 0;
    return n;
}

// Only these fixed-size MIDI messages are stored. No SysEx or arbitrary blobs.
static bool isPreservedMessage(const juce::uint8* bytes, int size)
{
    if (size == 5)
        return bytes[0] == 0xff && bytes[1] == 0x59 && bytes[2] == 2
            && (bytes[3] <= 7 || bytes[3] >= 249) && bytes[4] <= 1;
    if (size < 2 || bytes[1] >= 128) return false;
    const int kind = bytes[0] & 0xf0;
    if (size == 2) return kind == 0xc0 || kind == 0xd0;
    return size == 3 && bytes[2] < 128 && (kind == 0xa0 || kind == 0xb0 || kind == 0xe0);
}

static void encodeMidiEvents(juce::DynamicObject& target, const std::vector<juce::MidiMessage>& events)
{
    if (events.empty()) return;
    juce::Array<juce::var> rows;
    for (const auto& event : events)
    {
        juce::Array<juce::var> row;
        row.add(event.getTimeStamp());
        for (int i = 0; i < event.getRawDataSize(); ++i) row.add((int)event.getRawData()[i]);
        rows.add(row);
    }
    target.setProperty("midiEvents", rows);
}

static bool decodeMidiEvents(const juce::DynamicObject& source, std::vector<juce::MidiMessage>& events)
{
    if (!source.hasProperty("midiEvents")) return true;
    const auto* rows = source.getProperty("midiEvents").getArray();
    if (rows == nullptr) return false;
    for (const auto& value : *rows)
    {
        const auto* row = value.getArray();
        if (row == nullptr || row->size() < 3 || row->size() > 6) return false;
        const auto& stamp = row->getReference(0);
        if (!(stamp.isInt() || stamp.isInt64() || stamp.isDouble())
            || !std::isfinite((double)stamp) || (double)stamp < 0 || (double)stamp > 1.0e9) return false;
        juce::uint8 bytes[5] {};
        for (int i = 1; i < row->size(); ++i)
        {
            const auto& byte = row->getReference(i);
            if (!byte.isInt() || (int)byte < 0 || (int)byte > 255) return false;
            bytes[i - 1] = (juce::uint8)(int)byte;
        }
        if (!isPreservedMessage(bytes, row->size() - 1)) return false;
        events.emplace_back(bytes, row->size() - 1, (double)stamp);
    }
    return true;
}

// The saved document and the dirty check share all musical, mixer and plug-in
// fields. Only navigation state and the editor's duplicate clip are transient.
static juce::var projectDocument(const MidiModel& model, const juce::File* targetFile, const TrackModel* trackModel)
{
    const bool saving = targetFile != nullptr;
    auto obj = std::make_unique<juce::DynamicObject>();
    obj->setProperty("version", 6);
    obj->setProperty("bpm", model.getBpm());
    obj->setProperty("timeSigNum", model.getTimeSigNumerator());
    obj->setProperty("timeSigDenom", model.getTimeSigDenominator());
    obj->setProperty("keyRoot", model.getKeySignature().rootPitchClass);
    obj->setProperty("keyScale", (int)model.getKeySignature().scale);
    obj->setProperty("scaleName", model.getScaleName());
    juce::Array<juce::var> customScales;
    for (const auto& scale : ScaleDefinitions::getAllScales())
    {
        if (scale.category != "Custom") continue;
        auto item = std::make_unique<juce::DynamicObject>();
        item->setProperty("name", scale.name);
        juce::Array<juce::var> intervals, degrees;
        for (const auto interval : scale.intervals) intervals.add(interval);
        for (const auto& degree : scale.degrees) degrees.add(degree);
        item->setProperty("intervals", intervals);
        item->setProperty("degrees", degrees);
        customScales.add(juce::var(item.release()));
    }
    if (!customScales.isEmpty()) obj->setProperty("customScales", customScales);
    if (saving) obj->setProperty("coloringMode", (int)model.getColoringMode());
    obj->setProperty("loopStart", model.getLoopStart());
    obj->setProperty("loopEnd", model.getLoopEnd());
    obj->setProperty("loopEnabled", model.isLoopEnabled());

    const auto* active = trackModel != nullptr ? trackModel->getActiveClip() : nullptr;
    const bool mirrored = !saving && active != nullptr
        && std::equal(model.getNotes().begin(), model.getNotes().end(), active->notes.begin(), active->notes.end(),
            [](const NoteEvent& a, const NoteEvent& b) { return a.sameContent(b); });
    if (!mirrored && (saving || active != nullptr || !model.getNotes().empty()))
        obj->setProperty("notes", encodeNotes(saving && active ? active->notes : model.getNotes()));
    if (trackModel == nullptr) encodeMidiEvents(*obj, model.standaloneMidiEvents);

    if (trackModel != nullptr)
    {
        if (saving)
        {
            obj->setProperty("activeTrackId", trackModel->getActiveTrackId());
            if (const auto* source = trackModel->getAnalysisInstrumentTrack())
                obj->setProperty("lastInstrumentId", source->getId());
        }
        if (saving) obj->setProperty("activeClipId", (juce::int64)trackModel->getActiveClipId());
        obj->setProperty("barNumberOffset", trackModel->getBarNumberOffset());
        if (saving) obj->setProperty("chordDisplayMode", (int)trackModel->getChordDisplayMode());
        obj->setProperty("defaultTimeSigNum", trackModel->getDefaultTimeSigNumerator());
        obj->setProperty("defaultTimeSigDenom", trackModel->getDefaultTimeSigDenominator());

        juce::Array<juce::var> tracksArray;
        for (const auto& trk : trackModel->getTracks())
        {
            if (trk->getAssignedVstState().getSize() > 128u * 1024u * 1024u)
                return {}; // Do not overwrite a project with state the reader cannot restore.
            auto tObj = std::make_unique<juce::DynamicObject>();
            tObj->setProperty("id", trk->getId());
            tObj->setProperty("name", trk->getName());
            tObj->setProperty("type", (int)trk->getType());
            tObj->setProperty("color", trk->getColor().toDisplayString(true));
            tObj->setProperty("muted", trk->isMuted());
            tObj->setProperty("solo", trk->isSolo());
            tObj->setProperty("locked", trk->isLocked());
            if (trk->hasUneditedExampleHarmony() || std::any_of(trk->getChords().begin(),
                trk->getChords().end(), [&](const auto& chord) { return trk->isExampleChord(chord); }))
                tObj->setProperty("exampleHarmony", true);
            tObj->setProperty("harmonizeEnabled", trk->isHarmonizeEnabled());
            tObj->setProperty("volume", trk->getVolume());
            tObj->setProperty("pan", trk->getPan());
            tObj->setProperty("parentTrackId", trk->getParentTrackId());
            tObj->setProperty("parentFolderId", trk->getParentFolderId());
            if (saving) tObj->setProperty("folderCollapsed", trk->isFolderCollapsed());
            tObj->setProperty("folderNotes", trk->getFolderNotes());
            tObj->setProperty("hasAuxMarkerTrack", trk->hasAuxiliaryMarkerTrack());
            tObj->setProperty("assignedVstName", trk->getAssignedVstName());
            tObj->setProperty("assignedVstIdentifier", trk->getAssignedVstIdentifier());
            tObj->setProperty("assignedVstDescription", trk->getAssignedVstDescription());
            tObj->setProperty("assignedVstState", trk->getAssignedVstState().toBase64Encoding());

            // Clips
            juce::Array<juce::var> clipsArray;
            for (const auto& clip : trk->getClips())
            {
                auto cObj = std::make_unique<juce::DynamicObject>();
                cObj->setProperty("id", (juce::int64)clip.id);
                cObj->setProperty("name", clip.name);
                cObj->setProperty("startBeat", clip.startBeat);
                cObj->setProperty("lengthBeats", clip.lengthBeats);
                cObj->setProperty("color", clip.color.toDisplayString(true));
                cObj->setProperty("hasCustomColor", clip.hasCustomColor);
                cObj->setProperty("muted", clip.isMuted);

                cObj->setProperty("notes", encodeNotes(clip.notes));
                encodeMidiEvents(*cObj, clip.midiEvents);
                clipsArray.add(juce::var(cObj.release()));
            }
            tObj->setProperty("clips", clipsArray);

            juce::Array<juce::var> audioClipsArray;
            for (const auto& clip : trk->getAudioClips())
            {
                auto cObj = std::make_unique<juce::DynamicObject>();
                cObj->setProperty("id", (juce::int64)clip.id);
                cObj->setProperty("name", clip.name);
                if (saving)
                    cObj->setProperty("sourcePath", juce::File(clip.sourcePath)
                        .getRelativePathFrom(targetFile->getParentDirectory()));
                cObj->setProperty("absolutePath", clip.sourcePath);
                cObj->setProperty("startBeat", clip.startBeat);
                cObj->setProperty("lengthBeats", clip.lengthBeats);
                cObj->setProperty("sourceOffsetSeconds", clip.sourceOffsetSeconds);
                cObj->setProperty("durationSeconds", clip.durationSeconds);
                cObj->setProperty("muted", clip.isMuted);
                audioClipsArray.add(juce::var(cObj.release()));
            }
            tObj->setProperty("audioClips", audioClipsArray);

            // Chords
            juce::Array<juce::var> chordsArray;
            for (const auto& chord : trk->getChords())
            {
                auto chObj = std::make_unique<juce::DynamicObject>();
                chObj->setProperty("id", (juce::int64)chord.id);
                chObj->setProperty("startBeat", chord.startBeat);
                chObj->setProperty("lengthBeats", chord.lengthBeats);
                chObj->setProperty("root", chord.root);
                chObj->setProperty("name", chord.chordName);
                chObj->setProperty("roman", chord.romanNumeral);
                chObj->setProperty("color", chord.color.toDisplayString(true));
                chordsArray.add(juce::var(chObj.release()));
            }
            tObj->setProperty("chords", chordsArray);

            // Modes
            juce::Array<juce::var> modesArray;
            for (const auto& md : trk->getModes())
            {
                auto mObj = std::make_unique<juce::DynamicObject>();
                mObj->setProperty("id", (juce::int64)md.id);
                mObj->setProperty("startBeat", md.startBeat);
                mObj->setProperty("lengthBeats", md.lengthBeats);
                mObj->setProperty("name", md.name);
                mObj->setProperty("tonic", md.tonic);
                mObj->setProperty("tonicPc", md.tonicPc);
                mObj->setProperty("scaleName", md.scaleName);
                mObj->setProperty("color", md.color.toDisplayString(true));
                modesArray.add(juce::var(mObj.release()));
            }
            tObj->setProperty("modes", modesArray);

            juce::Array<juce::var> auxModesArray;
            for (const auto& md : trk->getAuxModes())
            {
                auto mObj = std::make_unique<juce::DynamicObject>();
                mObj->setProperty("id", (juce::int64)md.id);
                mObj->setProperty("startBeat", md.startBeat);
                mObj->setProperty("lengthBeats", md.lengthBeats);
                mObj->setProperty("name", md.name);
                mObj->setProperty("tonic", md.tonic);
                mObj->setProperty("tonicPc", md.tonicPc);
                mObj->setProperty("scaleName", md.scaleName);
                mObj->setProperty("color", md.color.toDisplayString(true));
                auxModesArray.add(juce::var(mObj.release()));
            }
            tObj->setProperty("auxModes", auxModesArray);

            // Markers
            juce::Array<juce::var> markersArray;
            for (const auto& mk : trk->getMarkers())
            {
                auto mkObj = std::make_unique<juce::DynamicObject>();
                mkObj->setProperty("id", mk.id);
                mkObj->setProperty("startBeat", mk.startBeat);
                mkObj->setProperty("lengthBeats", mk.lengthBeats);
                mkObj->setProperty("name", mk.name);
                mkObj->setProperty("color", mk.color.toDisplayString(true));
                mkObj->setProperty("stackLayer", mk.stackLayer);
                markersArray.add(juce::var(mkObj.release()));
            }
            tObj->setProperty("markers", markersArray);

            // Time Signatures
            juce::Array<juce::var> timeSigsArray;
            for (const auto& ts : trk->getTimeSignatures())
            {
                auto tsObj = std::make_unique<juce::DynamicObject>();
                tsObj->setProperty("id", (juce::int64)ts.id);
                tsObj->setProperty("startBeat", ts.startBeat);
                tsObj->setProperty("numerator", ts.numerator);
                tsObj->setProperty("denominator", ts.denominator);
                tsObj->setProperty("clocksPerClick", ts.clocksPerClick);
                tsObj->setProperty("thirtySecondsPerQuarter", ts.thirtySecondsPerQuarter);
                tsObj->setProperty("lengthBeats", ts.lengthBeats);
                tsObj->setProperty("color", ts.color.toDisplayString(true));
                timeSigsArray.add(juce::var(tsObj.release()));
            }
            tObj->setProperty("timeSignatures", timeSigsArray);

            juce::Array<juce::var> tempoArray;
            for (const auto& tempo : trk->getTempoEvents())
            {
                auto teObj = std::make_unique<juce::DynamicObject>();
                teObj->setProperty("id", (juce::int64)tempo.id);
                teObj->setProperty("startBeat", tempo.startBeat);
                teObj->setProperty("bpm", tempo.bpm);
                teObj->setProperty("type", (int)tempo.type);
                teObj->setProperty("color", tempo.color.toDisplayString(true));
                tempoArray.add(juce::var(teObj.release()));
            }
            tObj->setProperty("tempoEvents", tempoArray);

            tracksArray.add(juce::var(tObj.release()));
        }
        obj->setProperty("tracks", tracksArray);
        obj->setProperty("modeTrackOverrideEnabled", trackModel->isModeTrackOverrideEnabled());
        if (saving)
        {
            juce::Array<juce::var> visibleTrkIds;
            for (int id : trackModel->getPianoRollVisibleTrackIds())
                visibleTrkIds.add(id);
            obj->setProperty("pianoRollVisibleTrackIds", visibleTrkIds);
        }
    }

    return juce::var(obj.release());
}

juce::String ProjectFile::contentDigest(const MidiModel& model, const TrackModel& tracks)
{
    auto doc = projectDocument(model, nullptr, &tracks);
    if (!doc.isObject()) return {};
    const auto json = juce::JSON::toString(doc, true);
    return juce::SHA256(json.toRawUTF8(), json.getNumBytesAsUTF8()).toHexString();
}

bool ProjectFile::saveProject(const MidiModel& model, const juce::File& targetFile, const TrackModel* trackModel)
{
    auto rootVar = projectDocument(model, &targetFile, trackModel);
    if (!rootVar.isObject()) return false;
    auto jsonString = juce::JSON::toString(rootVar, true);
    if (jsonString.getNumBytesAsUTF8() > maxProjectFileBytes)
        return false;
    juce::TemporaryFile tempFile(targetFile);
    if (tempFile.getFile().replaceWithText(jsonString))
        return tempFile.overwriteTargetFileWithTemporary();
    return false;
}

bool ProjectFile::loadProject(MidiModel& model, const juce::File& sourceFile, TrackModel* trackModel)
{
    if (!sourceFile.existsAsFile() || sourceFile.getSize() > (juce::int64)maxProjectFileBytes)
        return false;

    auto jsonText = sourceFile.loadFileAsString();
    auto rootVar = juce::JSON::parse(jsonText);
    if (!rootVar.isObject())
        return false;

    auto* obj = rootVar.getDynamicObject();
    if (obj == nullptr)
        return false;

    auto finiteFields = [](juce::DynamicObject* item, std::initializer_list<const char*> names) {
        for (const char* name : names)
        {
            const juce::Identifier key(name);
            if (!item->hasProperty(key))
                continue;
            auto value = item->getProperty(key);
            if (!(value.isInt() || value.isInt64() || value.isDouble())
                || !std::isfinite((double)value))
                return false;
        }
        return true;
    };
    auto integralField = [](juce::DynamicObject* item, const char* name, double minimum, double maximum) {
        const juce::Identifier key(name);
        if (!item->hasProperty(key))
            return true;
        const auto value = item->getProperty(key);
        if (!(value.isInt() || value.isInt64() || value.isDouble()))
            return false;
        const double number = (double)value;
        return std::isfinite(number) && number >= minimum && number <= maximum
            && std::trunc(number) == number;
    };
    auto objectArray = [](juce::DynamicObject* item, const char* name) {
        const juce::Identifier key(name);
        if (!item->hasProperty(key))
            return true;
        auto* array = item->getProperty(key).getArray();
        if (array == nullptr)
            return false;
        for (const auto& entry : *array)
            if (!entry.isObject())
                return false;
        return true;
    };
    auto validNote = [&](juce::DynamicObject* note) {
        if (!finiteFields(note, { "id", "pitch", "startBeat", "lengthBeats", "velocity" })
            || !integralField(note, "id", 0.0, 9.0e15)
            || !integralField(note, "pitch", 0.0, 127.0)
            || !integralField(note, "midiChannel", 0.0, 16.0)
            || !note->hasProperty("pitch") || !note->hasProperty("startBeat")
            || !note->hasProperty("lengthBeats") || !note->hasProperty("velocity"))
            return false;
        double pitch = note->getProperty("pitch");
        double start = note->getProperty("startBeat");
        double length = note->getProperty("lengthBeats");
        double velocity = note->getProperty("velocity");
        return pitch >= 0.0 && pitch <= 127.0 && start >= 0.0 && start <= 1.0e9
            && length > 0.0 && length <= 1.0e9 && velocity >= 0.0 && velocity <= 1.0;
    };
    auto validTiming = [](juce::DynamicObject* event) {
        if (event->hasProperty("startBeat"))
        {
            double start = event->getProperty("startBeat");
            if (start < 0.0 || start > 1.0e9) return false;
        }
        if (event->hasProperty("lengthBeats"))
        {
            double length = event->getProperty("lengthBeats");
            if (length <= 0.0 || length > 1.0e9) return false;
        }
        return true;
    };

    if (!finiteFields(obj, { "bpm", "timeSigNum", "timeSigDenom", "keyRoot", "keyScale",
                             "loopStart", "loopEnd", "coloringMode", "barNumberOffset",
                             "defaultTimeSigNum", "defaultTimeSigDenom", "chordDisplayMode" })
        || !objectArray(obj, "notes") || !objectArray(obj, "tracks"))
        return false;
    for (const auto& field : { std::tuple { "version", 0.0, 6.0 },
                               { "timeSigNum", 1.0, 1024.0 }, { "timeSigDenom", 1.0, 1024.0 },
                               { "defaultTimeSigNum", 1.0, 1024.0 }, { "defaultTimeSigDenom", 1.0, 1024.0 },
                               { "keyRoot", 0.0, 11.0 }, { "keyScale", 0.0, 8.0 },
                               { "coloringMode", 0.0, (double)(int)ColoringMode::ClipColor },
                               { "chordDisplayMode", 0.0, (double)(int)ChordDisplayMode::RomanAndQuality },
                               { "barNumberOffset", -1000000.0, 1000000.0 },
                               { "activeTrackId", -1.0, maxImportedTrackId },
                               { "activeClipId", -1.0, 9.0e15 } })
        if (!integralField(obj, std::get<0>(field), std::get<1>(field), std::get<2>(field)))
            return false;
    if (obj->hasProperty("bpm") && ((double)obj->getProperty("bpm") < 20.0 || (double)obj->getProperty("bpm") > 400.0))
        return false;
    for (const char* name : { "timeSigNum", "timeSigDenom", "defaultTimeSigNum", "defaultTimeSigDenom" })
        if (obj->hasProperty(name) && ((double)obj->getProperty(name) < 1.0 || (double)obj->getProperty(name) > 1024.0))
            return false;
    for (const char* name : { "loopStart", "loopEnd" })
        if (obj->hasProperty(name) && ((double)obj->getProperty(name) < 0.0 || (double)obj->getProperty(name) > 1.0e9))
            return false;
    if (obj->hasProperty("pianoRollVisibleTrackIds"))
    {
        auto* visibleIds = obj->getProperty("pianoRollVisibleTrackIds").getArray();
        if (visibleIds == nullptr)
            return false;
        for (const auto& id : *visibleIds)
        {
            if (!(id.isInt() || id.isInt64() || id.isDouble()))
                return false;
            const double number = (double)id;
            if (!std::isfinite(number) || number < -1.0
                || number > maxImportedTrackId
                || std::trunc(number) != number)
                return false;
        }
    }
    if (auto* notes = obj->getProperty("notes").getArray())
        for (const auto& note : *notes)
            if (!validNote(note.getDynamicObject()))
                return false;
    if (auto* tracks = obj->getProperty("tracks").getArray())
    {
        for (const auto& track : *tracks)
        {
            auto* t = track.getDynamicObject();
            if (!finiteFields(t, { "id", "type", "volume", "pan", "parentTrackId", "parentFolderId" }))
                return false;
            if (t->hasProperty("volume") && ((double)t->getProperty("volume") < 0.0 || (double)t->getProperty("volume") > 2.0))
                return false;
            if (t->hasProperty("pan") && ((double)t->getProperty("pan") < -1.0 || (double)t->getProperty("pan") > 1.0))
                return false;
            for (const auto& field : { std::tuple { "id", 1.0, maxImportedTrackId },
                                       { "type", 0.0, (double)(int)TrackType::Audio },
                                       { "parentTrackId", -1.0, maxImportedTrackId },
                                       { "parentFolderId", -1.0, maxImportedTrackId } })
                if (!integralField(t, std::get<0>(field), std::get<1>(field), std::get<2>(field)))
                    return false;
            if ((double)t->getProperty("id") <= 0.0 || (double)t->getProperty("id") > maxImportedTrackId
                || (double)t->getProperty("type") < (double)(int)TrackType::Instrument
                || (double)t->getProperty("type") > (double)(int)TrackType::Audio)
                return false;
            for (const char* name : { "clips", "audioClips", "chords", "modes", "auxModes", "markers", "timeSignatures", "tempoEvents" })
            {
                if (!objectArray(t, name))
                    return false;
                if (auto* events = t->getProperty(name).getArray())
                    for (const auto& event : *events)
                    {
                        auto* e = event.getDynamicObject();
                        if (!finiteFields(e, { "startBeat", "lengthBeats", "sourceOffsetSeconds", "durationSeconds", "velocity", "bpm", "root",
                                                "tonicPc", "numerator", "denominator", "type", "stackLayer" }))
                            return false;
                        if (juce::String(name) != "markers" && !integralField(e, "id", 0.0, 9.0e15))
                            return false;
                        for (const auto& field : { std::tuple { "root", 0.0, 11.0 },
                                                   { "tonicPc", 0.0, 11.0 },
                                                   { "numerator", 1.0, 1024.0 },
                                                   { "denominator", 1.0, 1024.0 },
                                                   { "type", 0.0, (double)(int)TempoTransitionType::Ramp },
                                                   { "stackLayer", 0.0, 1000000.0 } })
                            if (!integralField(e, std::get<0>(field), std::get<1>(field), std::get<2>(field)))
                                return false;
                        if (!validTiming(e))
                            return false;
                        if (juce::String(name) == "audioClips"
                            && (!e->hasProperty("sourcePath") || !e->hasProperty("durationSeconds")
                                || !e->hasProperty("startBeat") || !e->hasProperty("lengthBeats")
                                || !e->getProperty("sourcePath").isString()
                                || e->getProperty("sourcePath").toString().isEmpty()
                                || e->getProperty("sourcePath").toString().length() > 4096
                                || (e->hasProperty("absolutePath")
                                    && (!e->getProperty("absolutePath").isString()
                                        || e->getProperty("absolutePath").toString().length() > 4096))
                                || (double)e->getProperty("durationSeconds") <= 0.0
                                || (double)e->getProperty("durationSeconds") > 24.0 * 3600.0
                                || (e->hasProperty("sourceOffsetSeconds")
                                    && ((double)e->getProperty("sourceOffsetSeconds") < 0.0
                                        || (double)e->getProperty("sourceOffsetSeconds") > 24.0 * 3600.0
                                        || (double)e->getProperty("sourceOffsetSeconds")
                                            + (double)e->getProperty("durationSeconds") > 24.0 * 3600.0))))
                            return false;
                        if (e->hasProperty("bpm") && ((double)e->getProperty("bpm") < 20.0 || (double)e->getProperty("bpm") > 400.0))
                            return false;
                        if (e->hasProperty("denominator") && ((double)e->getProperty("denominator") < 1.0 || (double)e->getProperty("denominator") > 1024.0))
                            return false;
                        if (e->hasProperty("numerator") && ((double)e->getProperty("numerator") < 1.0 || (double)e->getProperty("numerator") > 1024.0))
                            return false;
                        if (e->hasProperty("tonicPc") && ((double)e->getProperty("tonicPc") < 0.0 || (double)e->getProperty("tonicPc") > 11.0))
                            return false;
                        if (juce::String(name) == "tempoEvents" && e->hasProperty("type")
                            && ((double)e->getProperty("type") < (double)(int)TempoTransitionType::Jump
                                || (double)e->getProperty("type") > (double)(int)TempoTransitionType::Ramp))
                            return false;
                        if (juce::String(name) == "clips")
                        {
                            if (!objectArray(e, "notes"))
                                return false;
                            if (auto* clipNotes = e->getProperty("notes").getArray())
                                for (const auto& note : *clipNotes)
                                    if (!validNote(note.getDynamicObject()))
                                        return false;
                        }
                    }
            }
        }
    }

    MidiModel loadedModel;
    TrackModel loadedTracks;
    TrackModel* loadedTrackModel = trackModel != nullptr ? &loadedTracks : nullptr;

    if (obj->hasProperty("bpm"))
        loadedModel.setBpm(obj->getProperty("bpm"));
    loadedTracks.setFallbackTempoBpm(loadedModel.getBpm());

    if (obj->hasProperty("timeSigNum") && obj->hasProperty("timeSigDenom"))
        loadedModel.setTimeSignature(obj->getProperty("timeSigNum"), obj->getProperty("timeSigDenom"));

    loadedTracks.setDefaultTimeSignature(loadedModel.getTimeSigNumerator(), loadedModel.getTimeSigDenominator());
    if (obj->hasProperty("keyRoot") && obj->hasProperty("keyScale"))
    {
        KeySignature ks;
        ks.rootPitchClass = obj->getProperty("keyRoot");
        ks.scale = (ScaleType)(int)obj->getProperty("keyScale");
        if (ks.rootPitchClass < 0 || ks.rootPitchClass > 11
            || (int)ks.scale < (int)ScaleType::Major || (int)ks.scale > (int)ScaleType::Locrian)
            return false;
        loadedModel.setKeySignature(ks);
    }

    if (obj->hasProperty("scaleName"))
        loadedModel.setScaleName(obj->getProperty("scaleName").toString());
    if (obj->hasProperty("coloringMode"))
    {
        int mode = obj->getProperty("coloringMode");
        if (mode < (int)ColoringMode::ScaleAdaptive || mode > (int)ColoringMode::ClipColor)
            return false;
        loadedModel.setColoringMode((ColoringMode)mode);
    }

    if (obj->hasProperty("loopStart") && obj->hasProperty("loopEnd"))
        loadedModel.setLoopRange(obj->getProperty("loopStart"), obj->getProperty("loopEnd"));

    if (obj->hasProperty("loopEnabled"))
        loadedModel.setLoopEnabled(obj->getProperty("loopEnabled"));

    std::vector<NoteEvent> loadedNotes;
    if (auto* arr = obj->getProperty("notes").getArray())
        for (const auto& noteVar : *arr)
            loadedNotes.push_back(decodeNote(*noteVar.getDynamicObject()));
    loadedModel.setAllNotes(loadedNotes, false);
    if (!decodeMidiEvents(*obj, loadedModel.standaloneMidiEvents)) return false;

    const auto* trackRows = obj->getProperty("tracks").getArray();
    const bool modelOnly = !trackRows || (trackRows->isEmpty() && !loadedNotes.empty());
    if (loadedTrackModel != nullptr && !modelOnly)
    {
        loadedTrackModel->getTracks().clear();
        loadedTrackModel->lastInstrumentId = -1;

        if (obj->hasProperty("barNumberOffset"))
            loadedTrackModel->setBarNumberOffset(obj->getProperty("barNumberOffset"));
        if (obj->hasProperty("chordDisplayMode"))
        {
            int mode = obj->getProperty("chordDisplayMode");
            if (mode < (int)ChordDisplayMode::NameAndRoman || mode > (int)ChordDisplayMode::RomanAndQuality)
                return false;
            loadedTrackModel->setChordDisplayMode((ChordDisplayMode)mode);
        }
        if (obj->hasProperty("defaultTimeSigNum") && obj->hasProperty("defaultTimeSigDenom"))
            loadedTrackModel->setDefaultTimeSignature(obj->getProperty("defaultTimeSigNum"), obj->getProperty("defaultTimeSigDenom"));

        if (auto* tArr = obj->getProperty("tracks").getArray())
        {
            for (const auto& tVar : *tArr)
            {
                if (auto* tObj = tVar.getDynamicObject())
                {
                    int tid = tObj->getProperty("id");
                    juce::String tname = tObj->getProperty("name");
                    TrackType ttype = (TrackType)(int)tObj->getProperty("type");

                    if (tid <= 0 || tid > (int)maxImportedTrackId
                        || (int)ttype < (int)TrackType::Instrument || (int)ttype > (int)TrackType::Audio)
                        return false;
                    const bool isSingletonType = (ttype == TrackType::Chord
                        || ttype == TrackType::Mode
                        || ttype == TrackType::TimeSignature
                        || ttype == TrackType::Tempo);
                    for (const auto& existing : loadedTrackModel->getTracks())
                    {
                        if (existing->getId() == tid)
                            return false;
                        if (isSingletonType && existing->getType() == ttype)
                            return false;
                    }

                    auto newTrk = std::make_unique<Track>(tid, tname, ttype);
                    newTrk->initialHarmony = (int)obj->getProperty("version") >= 6
                        && tObj->getProperty("exampleHarmony").isBool()
                        && (bool)tObj->getProperty("exampleHarmony");
                    if (tObj->hasProperty("color"))
                        newTrk->setColor(juce::Colour::fromString(tObj->getProperty("color").toString()));
                    if (tObj->hasProperty("muted"))
                        newTrk->setMuted((bool)tObj->getProperty("muted"));
                    if (tObj->hasProperty("solo"))
                        newTrk->setSolo((bool)tObj->getProperty("solo"));
                    if (tObj->hasProperty("locked"))
                        newTrk->setLocked((bool)tObj->getProperty("locked"));
                    if (tObj->hasProperty("harmonizeEnabled"))
                        newTrk->setHarmonizeEnabled((bool)tObj->getProperty("harmonizeEnabled"));
                    if (tObj->hasProperty("volume"))
                        newTrk->setVolume((float)(double)tObj->getProperty("volume"));
                    if (tObj->hasProperty("pan"))
                        newTrk->setPan((float)(double)tObj->getProperty("pan"));
                    if (tObj->hasProperty("parentTrackId"))
                        newTrk->setParentTrackId(tObj->getProperty("parentTrackId"));
                    if (tObj->hasProperty("hasAuxMarkerTrack"))
                        newTrk->setHasAuxiliaryMarkerTrack((bool)tObj->getProperty("hasAuxMarkerTrack"));
                    if (tObj->hasProperty("parentFolderId"))
                        newTrk->setParentFolderId((int)tObj->getProperty("parentFolderId"));
                    if (tObj->hasProperty("folderCollapsed"))
                        newTrk->setFolderCollapsed((bool)tObj->getProperty("folderCollapsed"));
                    if (tObj->hasProperty("folderNotes"))
                        newTrk->setFolderNotes(tObj->getProperty("folderNotes").toString());
                    if (tObj->hasProperty("assignedVstName"))
                        newTrk->setAssignedVstName(tObj->getProperty("assignedVstName").toString());
                    if (tObj->hasProperty("assignedVstIdentifier"))
                        newTrk->setAssignedVstIdentifier(tObj->getProperty("assignedVstIdentifier").toString());
                    newTrk->setAssignedVstDescription(tObj->getProperty("assignedVstDescription").toString());
                    if (tObj->hasProperty("assignedVstState"))
                    {
                        juce::MemoryBlock mb;
                        if (!PluginPersistence::decodeState(tObj->getProperty("assignedVstState").toString(), mb))
                            return false;
                        newTrk->setAssignedVstState(mb);
                    }

                    // Clips
                    if (auto* cArr = tObj->getProperty("clips").getArray())
                    {
                        for (const auto& cVar : *cArr)
                        {
                            if (auto* cObj = cVar.getDynamicObject())
                            {
                                MidiClip clip;
                                clip.id = static_cast<int64_t>(static_cast<juce::int64>(cObj->getProperty("id")));
                                clip.name = cObj->getProperty("name").toString();
                                clip.startBeat = cObj->getProperty("startBeat");
                                clip.lengthBeats = cObj->getProperty("lengthBeats");
                                if (cObj->hasProperty("color"))
                                    clip.color = juce::Colour::fromString(cObj->getProperty("color").toString());
                                clip.hasCustomColor = cObj->hasProperty("hasCustomColor") ? (bool)cObj->getProperty("hasCustomColor") : false;
                                clip.isMuted = cObj->hasProperty("muted") ? (bool)cObj->getProperty("muted") : false;

                                if (auto* cnArr = cObj->getProperty("notes").getArray())
                                    for (const auto& cnVar : *cnArr)
                                    {
                                        auto note = decodeNote(*cnVar.getDynamicObject());
                                        loadedModel.ensureNextNoteIdAbove(note.id);
                                        clip.notes.push_back(note);
                                    }
                                // A legacy editor copy belongs only to the explicitly named
                                // part when that part has no note field. An empty array is
                                // an intentional deletion, even if the editor cache is stale.
                                if (!cObj->hasProperty("notes") && (int)obj->getProperty("version") < 6
                                    && ttype == TrackType::Instrument && obj->hasProperty("activeClipId")
                                    && tid == (int)obj->getProperty("activeTrackId")
                                    && clip.id == (juce::int64)obj->getProperty("activeClipId"))
                                    clip.notes = loadedNotes;
                                if (!decodeMidiEvents(*cObj, clip.midiEvents)) return false;
                                newTrk->addClip(clip);
                            }
                        }
                    }

                    if (auto* cArr = tObj->getProperty("audioClips").getArray())
                    {
                        for (const auto& cVar : *cArr)
                        {
                            auto* cObj = cVar.getDynamicObject();
                            AudioClip clip;
                            clip.id = static_cast<int64_t>(static_cast<juce::int64>(cObj->getProperty("id")));
                            clip.name = cObj->getProperty("name").toString();
                            const auto savedPath = cObj->getProperty("sourcePath").toString();
                            juce::File candidate = juce::File::isAbsolutePath(savedPath)
                                ? juce::File(savedPath)
                                : sourceFile.getParentDirectory().getChildFile(savedPath);
                            if (!candidate.existsAsFile() && cObj->hasProperty("absolutePath"))
                                candidate = juce::File(cObj->getProperty("absolutePath").toString());
                            clip.sourcePath = candidate.getFullPathName();
                            clip.startBeat = (double)cObj->getProperty("startBeat");
                            clip.lengthBeats = (double)cObj->getProperty("lengthBeats");
                            clip.sourceOffsetSeconds = cObj->hasProperty("sourceOffsetSeconds")
                                ? (double)cObj->getProperty("sourceOffsetSeconds") : 0.0;
                            clip.durationSeconds = (double)cObj->getProperty("durationSeconds");
                            clip.isMuted = (bool)cObj->getProperty("muted");
                            newTrk->getAudioClips().push_back(std::move(clip));
                        }
                    }

                    // Chords
                    if (auto* chArr = tObj->getProperty("chords").getArray())
                    {
                        for (const auto& chVar : *chArr)
                        {
                            if (auto* chObj = chVar.getDynamicObject())
                            {
                                ChordEvent ch;
                                ch.id = static_cast<int64_t>(static_cast<juce::int64>(chObj->getProperty("id")));
                                ch.startBeat = chObj->getProperty("startBeat");
                                ch.lengthBeats = chObj->getProperty("lengthBeats");
                                ch.root = chObj->getProperty("root");
                                ch.chordName = chObj->getProperty("name").toString();
                                ch.romanNumeral = chObj->getProperty("roman").toString();
                                if (chObj->hasProperty("color"))
                                    ch.color = juce::Colour::fromString(chObj->getProperty("color").toString());
                                newTrk->getChords().push_back(ch);
                            }
                        }
                    }

                    auto loadModes = [](const juce::var& value, std::vector<ModeEvent>& destination) {
                        if (auto* mArr = value.getArray())
                        {
                            for (const auto& mVar : *mArr)
                            {
                                if (auto* mObj = mVar.getDynamicObject())
                                {
                                    ModeEvent md;
                                    md.id = static_cast<int64_t>(static_cast<juce::int64>(mObj->getProperty("id")));
                                    md.startBeat = mObj->getProperty("startBeat");
                                    md.lengthBeats = mObj->getProperty("lengthBeats");
                                    md.name = mObj->getProperty("name").toString();
                                    md.tonic = mObj->getProperty("tonic").toString();
                                    md.tonicPc = mObj->hasProperty("tonicPc")
                                        ? (int)mObj->getProperty("tonicPc") : pitchClassFromName(md.tonic);
                                    md.scaleName = mObj->getProperty("scaleName").toString();
                                    if (mObj->hasProperty("color"))
                                        md.color = juce::Colour::fromString(mObj->getProperty("color").toString());
                                    destination.push_back(md);
                                }
                            }
                        }
                    };
                    loadModes(tObj->getProperty("modes"), newTrk->getModes());
                    loadModes(tObj->getProperty("auxModes"), newTrk->getAuxModes());

                    // Markers
                    if (auto* mkArr = tObj->getProperty("markers").getArray())
                    {
                        bool anyMissingStackLayer = false;
                        for (const auto& mkVar : *mkArr)
                        {
                            if (auto* mkObj = mkVar.getDynamicObject())
                            {
                                MarkerEvent mk;
                                mk.id = mkObj->getProperty("id").toString();
                                mk.startBeat = mkObj->getProperty("startBeat");
                                mk.lengthBeats = mkObj->getProperty("lengthBeats");
                                mk.name = mkObj->getProperty("name").toString();
                                if (mkObj->hasProperty("color"))
                                    mk.color = juce::Colour::fromString(mkObj->getProperty("color").toString());
                                if (mkObj->hasProperty("stackLayer"))
                                    mk.stackLayer = (int)mkObj->getProperty("stackLayer");
                                else
                                    anyMissingStackLayer = true;
                                newTrk->getMarkers().push_back(mk);
                            }
                        }
                        if (anyMissingStackLayer)
                            TrackModel::computeMarkerStackLayers(newTrk->getMarkers());
                    }

                    // Time Signatures
                    if (auto* tsArr = tObj->getProperty("timeSignatures").getArray())
                    {
                        for (const auto& tsVar : *tsArr)
                        {
                            if (auto* tsObj = tsVar.getDynamicObject())
                            {
                                TimeSignatureEvent ts;
                                ts.id = static_cast<int64_t>(static_cast<juce::int64>(tsObj->getProperty("id")));
                                ts.startBeat = tsObj->getProperty("startBeat");
                                if (tsObj->hasProperty("numerator")) ts.numerator = tsObj->getProperty("numerator");
                                if (tsObj->hasProperty("denominator")) ts.denominator = tsObj->getProperty("denominator");
                                if (!integralField(tsObj, "clocksPerClick", 0, 255)
                                    || !integralField(tsObj, "thirtySecondsPerQuarter", 0, 255)) return false;
                                if (tsObj->hasProperty("clocksPerClick"))
                                    ts.clocksPerClick = tsObj->getProperty("clocksPerClick");
                                if (tsObj->hasProperty("thirtySecondsPerQuarter"))
                                    ts.thirtySecondsPerQuarter = tsObj->getProperty("thirtySecondsPerQuarter");
                                if (tsObj->hasProperty("lengthBeats"))
                                    ts.lengthBeats = tsObj->getProperty("lengthBeats");
                                else
                                    ts.lengthBeats = 16.0;
                                if (tsObj->hasProperty("color"))
                                    ts.color = juce::Colour::fromString(tsObj->getProperty("color").toString());
                                newTrk->getTimeSignatures().push_back(ts);
                            }
                        }
                    }

                    if (auto* tempoArr = tObj->getProperty("tempoEvents").getArray())
                    {
                        for (const auto& tempoVar : *tempoArr)
                        {
                            if (auto* tempoObj = tempoVar.getDynamicObject())
                            {
                                TempoEvent tempo;
                                tempo.id = static_cast<int64_t>(static_cast<juce::int64>(tempoObj->getProperty("id")));
                                tempo.startBeat = tempoObj->getProperty("startBeat");
                                if (tempoObj->hasProperty("bpm")) tempo.bpm = tempoObj->getProperty("bpm");
                                tempo.type = (TempoTransitionType)(int)tempoObj->getProperty("type");
                                if (tempoObj->hasProperty("color"))
                                    tempo.color = juce::Colour::fromString(tempoObj->getProperty("color").toString());
                                newTrk->getTempoEvents().push_back(tempo);
                            }
                        }
                    }

                    loadedTrackModel->getTracks().push_back(std::move(newTrk));
                }
            }
        }

        loadedTrackModel->repairFolderHierarchy();

        if (obj->hasProperty("lastInstrumentId"))
        {
            if (!integralField(obj, "lastInstrumentId", 1.0, maxImportedTrackId)) return false;
            const int id = obj->getProperty("lastInstrumentId");
            if (const auto* track = loadedTrackModel->getTrackById(id);
                track && track->getType() == TrackType::Instrument)
                loadedTrackModel->lastInstrumentId = id;
        }
        if (obj->hasProperty("activeTrackId"))
            loadedTrackModel->setActiveTrackId(obj->getProperty("activeTrackId"));
        if (obj->hasProperty("activeClipId"))
            loadedTrackModel->setActiveClipId(static_cast<int64_t>(static_cast<juce::int64>(obj->getProperty("activeClipId"))));
        if (obj->hasProperty("modeTrackOverrideEnabled"))
            loadedTrackModel->setModeTrackOverrideEnabled(obj->getProperty("modeTrackOverrideEnabled"));
        if (auto* visArr = obj->getProperty("pianoRollVisibleTrackIds").getArray())
        {
            loadedTrackModel->clearPianoRollVisibleTracks();
            for (const auto& v : *visArr)
                loadedTrackModel->setPianoRollTrackVisible((int)v, true);
        }
    }

    // Parse the complete dictionary before publishing it. Invalid files cannot
    // leave a half-installed scale or replace the currently open project.
    std::vector<ScaleConfig> definitions;
    if (!objectArray(obj, "customScales")) return false;
    if (auto* scales = obj->getProperty("customScales").getArray())
        for (const auto& entry : *scales)
        {
            const auto& item = *entry.getDynamicObject();
            const auto* intervals = item.getProperty("intervals").getArray();
            const auto* degrees = item.getProperty("degrees").getArray();
            if (!item.getProperty("name").isString() || !intervals || intervals->size() > 12
                || !degrees || degrees->size() > 12) return false;
            ScaleConfig scale { item.getProperty("name").toString(), "Custom", {}, {} };
            for (const auto& i : *intervals)
            {
                if (!i.isInt()) return false;
                scale.intervals.push_back((int)i);
            }
            for (const auto& label : *degrees)
            {
                if (!label.isString()) return false;
                scale.degrees.push_back(label.toString());
            }
            definitions.push_back(std::move(scale));
        }
    if (!ScaleDefinitions::replaceCustomScales(definitions)) return false;
    if (trackModel != nullptr)
    {
        // Older model-only projects still replace the whole document.
        if (modelOnly)
        {
            loadedTracks.setTransportMeter(loadedModel, 0.0, loadedModel.getTimeSigNumerator(),
                                           loadedModel.getTimeSigDenominator());
            loadedTracks.syncActiveClipNotes(loadedModel.getNotes());
            if (auto* clip = loadedTracks.getActiveClip()) clip->midiEvents = loadedModel.standaloneMidiEvents;
            if (!loadedModel.getNotes().empty())
            {
                loadedTracks.getChordTrack()->getChords().clear();
                loadedTracks.getModeTrack()->getModes().clear();
            }
        }
        trackModel->replaceProjectData(loadedTracks);
        if (const auto* clip = trackModel->getActiveClip())
            loadedModel.setAllNotes(clip->notes, false);
        else
            loadedModel.clearAllNotes(false);
    }
    model.replaceProjectData(loadedModel);
    return true;
}

//==============================================================================
namespace
{
struct ParsedMidiTrack
{
    juce::String name;
    std::vector<NoteEvent> notes;
    double maxBeat = 0.0;
    std::vector<juce::MidiMessage> events;
};

// Preserve authored, locked and unmarked legacy timelines. Remove intact
// factory examples in the very same transaction as the incoming music.
void appendExampleCleanup(CompoundUndoAction& edits, TrackModel& tracks)
{
    if (auto* t = tracks.getChordTrack(); t && !t->isLocked() && t->hasUneditedExampleHarmony())
        edits.addAction(new ModifyChordsUndoAction(tracks, t->getId(), t->getChords(), {}, "Import MIDI File"));
    if (auto* t = tracks.getModeTrack(); t && !t->isLocked() && t->hasUneditedExampleHarmony())
        edits.addAction(new ModifyModesUndoAction(tracks, t->getId(), t->getModes(), {}, "Import MIDI File"));
}

// Only the tracks introduced by this import and the timelines it actually
// changes participate in undo. Existing instruments stay alive throughout.
class ImportMidiAction final : public juce::UndoableAction
{
public:
    ImportMidiAction(MidiModel& m, TrackModel& t, std::vector<ParsedMidiTrack> parts,
                     std::vector<TempoEvent> tempos, std::vector<TimeSignatureEvent> signatures)
        : model(m), tracks(t), pending(std::move(parts)), tempoEvents(std::move(tempos)),
          meterEvents(std::move(signatures)), changeTempo(!tempoEvents.empty()),
          changeMeter(!meterEvents.empty()), originalTrack(t.getActiveTrackId()),
          originalClip(t.getActiveClipId())
    {
        if (changeTempo && tempoEvents.front().startBeat == 0.0)
            bpm = tempoEvents.front().bpm;
        if (changeMeter && meterEvents.front().startBeat == 0.0)
        {
            numerator = meterEvents.front().numerator;
            denominator = meterEvents.front().denominator;
        }
        defaultNum = numerator;
        defaultDen = denominator;
        const auto* active = tracks.getTrackById(originalTrack);
        removePlaceholder = !pending.empty() && model.getNotes().empty()
            && active != nullptr && active->isBlankPianoPlaceholder()
            && std::none_of(t.getTracks().begin(), t.getTracks().end(), [&](const auto& track) {
                return track.get() != active && (track->getType() == TrackType::Instrument
                    || track->getParentTrackId() == originalTrack);
            });
    }

    bool perform() override
    {
        if (removePlaceholder)
        {
            placeholder = tracks.extractTrack(originalTrack, placeholderIndex);
            if (!placeholder) return false;
        }
        if (added.empty())
        {
            if (changeTempo && !tracks.getTempoTrack()) add("Tempo Track", TrackType::Tempo);
            if (changeMeter && !tracks.getTimeSignatureTrack()) add("Time Signature", TrackType::TimeSignature);
            swapTiming();

            int64_t clipId = 0;
            for (const auto& tr : tracks.getTracks())
                for (const auto& clip : tr->getClips()) clipId = std::max(clipId, clip.id);
            const double fourBars = pending.empty() ? 0.0 : tracks.barToStartBeat(5);
            for (auto& part : pending)
            {
                auto* track = add(part.name, TrackType::Instrument);
                MidiClip clip;
                clip.id = ++clipId;
                clip.name = part.name;
                clip.color = track->getColor();
                clip.lengthBeats = std::max(fourBars, tracks.getBarAtBeat(
                    std::nextafter(part.maxBeat, 0.0)).endBeat);
                clip.notes = std::move(part.notes);
                clip.midiEvents = std::move(part.events);
                if (firstTrack < 0)
                {
                    clip.isSelected = true;
                    firstTrack = track->getId();
                    firstClip = clip.id;
                }
                track->getClips().push_back(std::move(clip));
            }
            pending.clear();
        }
        else
        {
            for (auto& entry : added)
                tracks.insertTrack(entry.index, std::move(entry.saved));
            swapTiming();
        }
        if (firstTrack > 0) focus(firstTrack, firstClip);
        tracks.triggerTracksChanged();
        return true;
    }

    bool undo() override
    {
        for (const auto& entry : added)
            if (tracks.getTrackById(entry.id) == nullptr) return false;
        swapTiming();
        for (auto it = added.rbegin(); it != added.rend(); ++it)
            it->saved = tracks.extractTrack(it->id, it->index);
        if (placeholder) tracks.insertTrack(placeholderIndex, std::move(placeholder));
        if (firstTrack > 0) focus(originalTrack, originalClip);
        tracks.triggerTracksChanged();
        return true;
    }

private:
    Track* add(const juce::String& name, TrackType type)
    {
        auto* track = tracks.addTrack(name, type);
        added.push_back({ track->getId(), (int)tracks.getTracks().size() - 1, {} });
        return track;
    }

    void focus(int id, int64_t clipId)
    {
        // extractTrack can already have changed the active ID. Never flush
        // the removed part's editor buffer over the newly active clip.
        tracks.setActiveClip(id, clipId);
        if (auto* clip = tracks.getActiveClip()) model.setAllNotes(clip->notes, true);
        else model.clearAllNotes(true);
    }

    void swapTiming()
    {
        if (changeTempo)
        {
            tracks.getTempoTrack()->getTempoEvents().swap(tempoEvents);
            const auto old = model.getBpm();
            model.setBpm(bpm);
            tracks.setFallbackTempoBpm(bpm);
            bpm = old;
            tracks.triggerTempoChanged();
        }
        if (changeMeter)
        {
            tracks.getTimeSignatureTrack()->getTimeSignatures().swap(meterEvents);
            const auto oldNum = model.getTimeSigNumerator(), oldDen = model.getTimeSigDenominator();
            const auto oldDefaultNum = tracks.getDefaultTimeSigNumerator();
            const auto oldDefaultDen = tracks.getDefaultTimeSigDenominator();
            model.setTimeSignature(numerator, denominator);
            tracks.setDefaultTimeSignature(defaultNum, defaultDen);
            numerator = oldNum;
            denominator = oldDen;
            defaultNum = oldDefaultNum;
            defaultDen = oldDefaultDen;
            tracks.triggerTimeSignaturesChanged();
        }
    }

    struct AddedTrack { int id, index; std::unique_ptr<Track> saved; };
    MidiModel& model;
    TrackModel& tracks;
    std::vector<ParsedMidiTrack> pending;
    std::vector<TempoEvent> tempoEvents;
    std::vector<TimeSignatureEvent> meterEvents;
    const bool changeTempo, changeMeter;
    const int originalTrack;
    const int64_t originalClip;
    std::vector<AddedTrack> added;
    std::unique_ptr<Track> placeholder;
    bool removePlaceholder = false;
    int placeholderIndex = -1, firstTrack = -1;
    int64_t firstClip = -1;
    double bpm = 120.0;
    int numerator = 4, denominator = 4, defaultNum = 4, defaultDen = 4;
};
} // namespace

bool ProjectFile::importMidi(MidiModel& model, const juce::File& midiFile, TrackModel* trackModel,
                             juce::UndoManager* undoManager)
{
    if (midiFile.getSize() > (juce::int64)maxProjectFileBytes) return false;
    juce::FileInputStream stream(midiFile);
    if (!stream.openedOk())
        return false;

    juce::MidiFile mf;
    // Our channel-aware FIFO owns pairing. JUCE must not insert artificial note-offs.
    if (!mf.readFrom(stream, false))
        return false;

    const short timeFormat = mf.getTimeFormat();
    if (timeFormat == 0) return false;
    double secondsPerTick = 0.0;
    if (timeFormat < 0)
    {
        const int code = -(timeFormat >> 8);
        const int subframes = timeFormat & 0xff;
        if (subframes == 0 || (code != 24 && code != 25 && code != 29 && code != 30))
            return false;
        // SMF -29 denotes 30 drop-frame, not 29 frames per second.
        const double fps = code == 29 ? 30000.0 / 1001.0 : (double)code;
        secondsPerTick = 1.0 / (fps * subframes);
    }

    // Validate fixed fields before the JUCE helpers read three tempo bytes
    // or shift 1 by the denominator exponent.
    for (int track = 0; track < mf.getNumTracks(); ++track)
        for (const auto* entry : *mf.getTrack(track))
        {
            const auto& msg = entry->message;
            if (msg.getMetaEventType() == 0x51
                && (msg.getMetaEventLength() < 3 || msg.getTempoSecondsPerQuarterNote() <= 0.0))
                return false;
            if (msg.getMetaEventType() == 0x58
                && (msg.getMetaEventLength() < 4 || msg.getMetaEventData()[0] == 0
                    || msg.getMetaEventData()[1] > 10)) return false;
        }

    struct SmpteTempoPoint { double seconds, beat, bpm; };
    std::vector<SmpteTempoPoint> smpteTempos;
    if (timeFormat < 0)
    {
        std::vector<std::pair<double, double>> tempoChanges;
        for (int t = 0; t < mf.getNumTracks(); ++t)
        {
            const auto* track = mf.getTrack(t);
            for (int i = 0; i < track->getNumEvents(); ++i)
            {
                const auto& message = track->getEventPointer(i)->message;
                if (message.isTempoMetaEvent() && message.getTempoSecondsPerQuarterNote() > 0.0)
                    tempoChanges.emplace_back(message.getTimeStamp() * secondsPerTick,
                                              60.0 / message.getTempoSecondsPerQuarterNote());
            }
        }
        std::stable_sort(tempoChanges.begin(), tempoChanges.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
        smpteTempos.push_back({ 0.0, 0.0, 120.0 });
        for (const auto& change : tempoChanges)
        {
            const auto& previous = smpteTempos.back();
            double beat = previous.beat + (change.first - previous.seconds) * previous.bpm / 60.0;
            smpteTempos.push_back({ change.first, beat, change.second });
        }
    }
    auto timestampToBeat = [&](double timestamp) {
        if (timeFormat > 0)
            return timestamp / (double)timeFormat;
        timestamp *= secondsPerTick;
        auto it = std::upper_bound(smpteTempos.begin(), smpteTempos.end(), timestamp,
                                   [](double value, const SmpteTempoPoint& point) { return value < point.seconds; });
        const auto& point = *(it == smpteTempos.begin() ? it : std::prev(it));
        return point.beat + (timestamp - point.seconds) * point.bpm / 60.0;
    };

    // 1. Scan and parse tempo meta events
    std::vector<TempoEvent> importedTempos;
    for (int t = 0; t < mf.getNumTracks(); ++t)
    {
        const auto* track = mf.getTrack(t);
        for (int i = 0; i < track->getNumEvents(); ++i)
        {
            const auto& msg = track->getEventPointer(i)->message;
            if (msg.isTempoMetaEvent())
            {
                double beat = timestampToBeat(msg.getTimeStamp());
                double secondsPerQuarter = msg.getTempoSecondsPerQuarterNote();
                double bpm = (secondsPerQuarter > 0.0001) ? (60.0 / secondsPerQuarter) : 120.0;
                if (bpm >= 20.0 && bpm <= 400.0)
                {
                    TempoEvent te;
                    te.id = juce::Time::currentTimeMillis() + (int64_t)importedTempos.size() + 1;
                    te.startBeat = std::max(0.0, beat);
                    te.bpm = bpm;
                    te.type = TempoTransitionType::Jump;
                    te.color = juce::Colour(0xff3b82f6);
                    importedTempos.push_back(te);
                }
            }
        }
    }

    std::stable_sort(importedTempos.begin(), importedTempos.end(), [](const TempoEvent& a, const TempoEvent& b) {
        return a.startBeat < b.startBeat;
    });

    // 2. Scan and parse time signature meta events
    std::vector<TimeSignatureEvent> importedTimeSigs;
    for (int t = 0; t < mf.getNumTracks(); ++t)
    {
        const auto* track = mf.getTrack(t);
        for (int i = 0; i < track->getNumEvents(); ++i)
        {
            const auto& msg = track->getEventPointer(i)->message;
            if (msg.isTimeSignatureMetaEvent())
            {
                int num = 4, denom = 4;
                msg.getTimeSignatureInfo(num, denom);
                if (num <= 0 || denom <= 0 || denom > 1024)
                    continue;
                double beat = timestampToBeat(msg.getTimeStamp());
                TimeSignatureEvent ts;
                ts.id = juce::Time::currentTimeMillis() + (int64_t)importedTimeSigs.size() + 1;
                ts.startBeat = std::max(0.0, beat);
                ts.lengthBeats = 16.0;
                ts.numerator = num;
                ts.denominator = denom;
                ts.clocksPerClick = msg.getMetaEventData()[2];
                ts.thirtySecondsPerQuarter = msg.getMetaEventData()[3];
                ts.color = juce::Colour(0xff8b5cf6);
                importedTimeSigs.push_back(ts);
            }
        }
    }

    std::stable_sort(importedTimeSigs.begin(), importedTimeSigs.end(), [](const TimeSignatureEvent& a, const TimeSignatureEvent& b) {
        return a.startBeat < b.startBeat;
    });

    // 3. Match note-ons and note-offs per track
    std::vector<ParsedMidiTrack> parsedTracks;
    std::vector<juce::MidiMessage> conductorEvents;

    juce::String baseFileName = midiFile.getFileNameWithoutExtension();
    if (baseFileName.isEmpty())
        baseFileName = "Instrument";

    int64_t currentId = 1000;
    for (const auto& note : model.getNotes())
        currentId = std::max(currentId, note.id);
    if (trackModel != nullptr)
        for (const auto& existingTrack : trackModel->getTracks())
            for (const auto& clip : existingTrack->getClips())
                for (const auto& note : clip.notes)
                    currentId = std::max(currentId, note.id);

    struct PendingNote
    {
        double startBeat = 0.0;
        float velocity = 0.8f;
    };

    for (int t = 0; t < mf.getNumTracks(); ++t)
    {
        const auto* track = mf.getTrack(t);
        juce::String trackName;
        std::map<std::pair<int, int>, std::deque<PendingNote>> pendingNotes;
        std::vector<NoteEvent> trackNotes;
        std::vector<juce::MidiMessage> partEvents;

        for (int i = 0; i < track->getNumEvents(); ++i)
        {
            const auto& msg = track->getEventPointer(i)->message;
            if (msg.isTrackNameEvent() && trackName.isEmpty())
            {
                trackName = msg.getTextFromTextMetaEvent().trim();
            }

            double beat = timestampToBeat(msg.getTimeStamp());

            if (msg.isNoteOn())
            {
                int pitch = msg.getNoteNumber();
                float vel = msg.getFloatVelocity();
                pendingNotes[{ msg.getChannel(), pitch }].push_back({ beat, vel });
            }
            else if (msg.isNoteOff())
            {
                int pitch = msg.getNoteNumber();
                auto key = std::make_pair(msg.getChannel(), pitch);
                auto it = pendingNotes.find(key);
                if (it != pendingNotes.end() && !it->second.empty())
                {
                    auto prev = it->second.front();
                    it->second.pop_front();
                    const double len = beat > prev.startBeat ? beat - prev.startBeat
                        : 1.0 / (timeFormat > 0 ? timeFormat : 960);
                    NoteEvent n;
                    if (currentId == std::numeric_limits<int64_t>::max()) return false;
                    n.id = ++currentId;
                    n.pitch = pitch;
                    n.midiChannel = msg.getChannel();
                    n.startBeat = prev.startBeat;
                    n.lengthBeats = len;
                    n.velocity = prev.velocity;
                    trackNotes.push_back(n);
                    if (it->second.empty())
                        pendingNotes.erase(it);
                }
            }
            else if (isPreservedMessage(msg.getRawData(), msg.getRawDataSize()))
                partEvents.push_back(msg.withTimeStamp(beat));
        }

        // Close any remaining dangling notes
        for (const auto& pair : pendingNotes)
            for (const auto& pending : pair.second)
            {
                NoteEvent n;
                if (currentId == std::numeric_limits<int64_t>::max()) return false;
                n.id = ++currentId;
                n.pitch = pair.first.second;
                n.midiChannel = pair.first.first;
                n.startBeat = pending.startBeat;
                n.lengthBeats = 1.0;
                n.velocity = pending.velocity;
                trackNotes.push_back(n);
            }

        if (!trackNotes.empty())
        {
            double maxB = 0.0;
            for (const auto& n : trackNotes)
                maxB = std::max(maxB, n.startBeat + n.lengthBeats);

            if (trackName.isEmpty())
            {
                if (mf.getNumTracks() == 1 || parsedTracks.empty())
                    trackName = baseFileName;
                else
                    trackName = baseFileName + " " + juce::String((int)parsedTracks.size() + 1);
            }
            if (!partEvents.empty()) maxB = std::max(maxB, partEvents.back().getTimeStamp());
            parsedTracks.push_back({ trackName, std::move(trackNotes), maxB, std::move(partEvents) });
        }
        else
            conductorEvents.insert(conductorEvents.end(), partEvents.begin(), partEvents.end());
    }
    // A format-1 conductor track can carry a key signature without any notes.
    if (!parsedTracks.empty() && !conductorEvents.empty())
    {
        auto& first = parsedTracks.front();
        first.events.insert(first.events.begin(), conductorEvents.begin(), conductorEvents.end());
        std::stable_sort(first.events.begin(), first.events.end(),
            [](const auto& a, const auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });
        first.maxBeat = std::max(first.maxBeat, first.events.back().getTimeStamp());
    }

    if (trackModel != nullptr)
    {
        if (auto* t = trackModel->getTempoTrack(); t != nullptr && t->isLocked()) importedTempos.clear();
        if (auto* t = trackModel->getTimeSignatureTrack(); t != nullptr && t->isLocked()) importedTimeSigs.clear();
        for (const auto& track : trackModel->getTracks())
            for (const auto& clip : track->getClips())
                if (clip.id > std::numeric_limits<int64_t>::max() - (int64_t)parsedTracks.size()) return false;
    }
    if (parsedTracks.empty() && importedTempos.empty() && importedTimeSigs.empty()) return false;
    if (trackModel != nullptr)
    {
        const bool hasMusic = !parsedTracks.empty();
        auto edits = std::make_unique<CompoundUndoAction>("Import MIDI File");
        edits->addAction(new ImportMidiAction(model, *trackModel, std::move(parsedTracks),
                                              std::move(importedTempos), std::move(importedTimeSigs)));
        if (hasMusic) appendExampleCleanup(*edits, *trackModel);
        return UndoActionHelper::performAtomic(undoManager, edits.release(), "Import MIDI File");
    }

    if (!importedTempos.empty())
        model.setBpm(importedTempos.front().startBeat == 0.0 ? importedTempos.front().bpm : 120.0);
    if (!importedTimeSigs.empty())
    {
        const auto& first = importedTimeSigs.front();
        model.setTimeSignature(first.startBeat == 0.0 ? first.numerator : 4,
                               first.startBeat == 0.0 ? first.denominator : 4);
    }
    if (!parsedTracks.empty())
    {
        model.standaloneMidiEvents = std::move(parsedTracks.front().events);
        model.setAllNotes(parsedTracks.front().notes, true);
    }
    return true;
}

bool ProjectFile::importMidiAsClips(MidiModel& model, const juce::File& midiFile,
                                    TrackModel& trackModel, int preferredTrackId,
                                    double startBeat, juce::UndoManager* undoManager)
{
    if (!std::isfinite(startBeat) || startBeat < 0.0 || !midiFile.existsAsFile()
        || midiFile.getSize() > (juce::int64)maxProjectFileBytes)
        return false;

    // Parse into a separate project so a dropped MIDI part cannot change the
    // current tempo, time signature, tracks or active notes.
    MidiModel importedModel;
    TrackModel importedTracks;
    if (!importMidi(importedModel, midiFile, &importedTracks))
        return false;

    struct ImportPart { juce::String trackName; MidiClip clip; };
    std::vector<ImportPart> parts;
    for (const auto& track : importedTracks.getTracks())
        if (track->getType() == TrackType::Instrument)
            for (const auto& clip : track->getClips())
                if (!clip.notes.empty())
                    parts.push_back({ track->getName(), clip });
    if (parts.empty())
        return false;

    size_t noteCount = 0;
    for (const auto& part : parts)
    {
        if (!std::isfinite(part.clip.startBeat + startBeat)
            || !std::isfinite(part.clip.lengthBeats) || part.clip.lengthBeats <= 0.0)
            return false;
        noteCount += part.clip.notes.size();
        for (const auto& note : part.clip.notes)
            if (!std::isfinite(note.startBeat + startBeat)
                || !std::isfinite(note.lengthBeats) || note.lengthBeats <= 0.0)
                return false;
    }

    int64_t nextClipId = 0;
    int64_t nextNoteId = 0;
    for (const auto& track : trackModel.getTracks())
        for (const auto& clip : track->getClips())
        {
            nextClipId = std::max(nextClipId, clip.id);
            for (const auto& note : clip.notes)
                nextNoteId = std::max(nextNoteId, note.id);
        }
    for (const auto& note : model.getNotes())
        nextNoteId = std::max(nextNoteId, note.id);
    if (parts.size() >= (size_t)(std::numeric_limits<int64_t>::max() - nextClipId)
        || noteCount >= (size_t)(std::numeric_limits<int64_t>::max() - nextNoteId))
        return false;

    auto* preferred = trackModel.getTrackById(preferredTrackId);
    const bool usePreferred = preferred != nullptr
        && preferred->getType() == TrackType::Instrument && !preferred->isLocked()
        && trackModel.canPlaceEvent(preferredTrackId,
            parts.front().clip.startBeat + startBeat, parts.front().clip.lengthBeats);
    if (undoManager != nullptr)
        undoManager->beginNewTransaction("Import MIDI File");

    bool succeeded = true;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        auto* destination = (i == 0 && usePreferred) ? preferred : nullptr;
        if (destination == nullptr)
        {
            if (undoManager != nullptr)
            {
                if (!undoManager->perform(new AddTrackUndoAction(trackModel,
                        parts[i].trackName, TrackType::Instrument), "Import MIDI File"))
                {
                    succeeded = false;
                    break;
                }
                destination = trackModel.getTracks().back().get();
            }
            else
                destination = trackModel.addTrack(parts[i].trackName, TrackType::Instrument);
        }
        if (destination == nullptr)
        {
            succeeded = false;
            break;
        }

        auto clip = parts[i].clip;
        clip.id = ++nextClipId;
        clip.startBeat += startBeat;
        clip.color = destination->getColor();
        clip.hasCustomColor = false;
        clip.isSelected = true;
        clip.shiftContents(startBeat);
        for (auto& note : clip.notes) note.id = ++nextNoteId;

        if (undoManager != nullptr)
        {
            auto after = destination->getClips();
            after.push_back(std::move(clip));
            if (!undoManager->perform(new ModifyClipsUndoAction(trackModel,
                    destination->getId(), destination->getClips(), after,
                    "Import MIDI Part"), "Import MIDI File"))
            {
                succeeded = false;
                break;
            }
        }
        else
            destination->addClip(clip);
    }

    if (succeeded)
    {
        auto cleanup = std::make_unique<CompoundUndoAction>("Import MIDI File");
        appendExampleCleanup(*cleanup, trackModel);
        if (!cleanup->isEmpty())
            succeeded = undoManager ? undoManager->perform(cleanup.release(), "Import MIDI File")
                                    : cleanup->perform();
    }
    if (undoManager != nullptr)
    {
        if (!succeeded)
            undoManager->undoCurrentTransactionOnly();
        undoManager->beginNewTransaction();
    }
    else if (succeeded)
        trackModel.triggerTracksChanged();
    return succeeded;
}

bool ProjectFile::importAudioAsClip(TrackModel& trackModel, const juce::File& audioFile,
                                    int preferredTrackId, double startBeat, double bpm,
                                    juce::UndoManager* undoManager)
{
    if (!std::isfinite(startBeat) || startBeat < 0.0 || !audioFile.existsAsFile())
        return false;

    const double duration = TrackModel::getAudioFileDuration(audioFile);
    if (duration <= 0.0)
        return false;

    auto* destination = trackModel.getTrackById(preferredTrackId);
    const double endBeat = trackModel.getBeatAfterSeconds(startBeat, duration, bpm);
    bool destinationIsFree = destination != nullptr
        && destination->getType() == TrackType::Audio && !destination->isLocked();
    if (destinationIsFree)
        for (const auto& clip : destination->getAudioClips())
            if (startBeat < clip.startBeat + clip.lengthBeats - 0.001
                && endBeat > clip.startBeat + 0.001)
            {
                destinationIsFree = false;
                break;
            }
    if (destinationIsFree)
        return trackModel.importAudioClip(destination->getId(), audioFile, startBeat,
                                          bpm, undoManager);

    if (undoManager != nullptr)
    {
        undoManager->beginNewTransaction("Import Audio File");
        if (!undoManager->perform(new AddTrackUndoAction(trackModel,
                audioFile.getFileNameWithoutExtension(), TrackType::Audio), "Import Audio File"))
        {
            undoManager->beginNewTransaction();
            return false;
        }
        destination = trackModel.getTracks().back().get();
        // The add-track action captures the clip with the whole new track.
        const bool imported = destination != nullptr && trackModel.importAudioClip(
            destination->getId(), audioFile, startBeat, bpm, nullptr);
        if (!imported)
            undoManager->undoCurrentTransactionOnly();
        undoManager->beginNewTransaction();
        return imported;
    }

    destination = trackModel.addTrack(audioFile.getFileNameWithoutExtension(), TrackType::Audio);
    if (destination == nullptr)
        return false;
    const int newTrackId = destination->getId();
    if (trackModel.importAudioClip(newTrackId, audioFile, startBeat, bpm, nullptr))
        return true;
    trackModel.removeTrack(newTrackId);
    return false;
}

namespace
{
bool writeMidiFileAtomically(juce::MidiFile& mf, const juce::File& targetFile)
{
    // JUCE writes signed int ticks. SMF deltas may use at most four VLQ
    // bytes. Reject unrepresentable positions before touching the target.
    for (int track = 0; track < mf.getNumTracks(); ++track)
    {
        double previous = 0.0;
        for (const auto* event : *mf.getTrack(track))
        {
            const double tick = std::round(event->message.getTimeStamp());
            if (!std::isfinite(tick) || tick < previous || tick > std::numeric_limits<int>::max()
                || tick - previous > 0x0fffffff) return false;
            previous = tick;
        }
    }

    targetFile.getParentDirectory().createDirectory();
    juce::TemporaryFile tempFile(targetFile);
    {
        juce::FileOutputStream stream(tempFile.getFile());
        if (!stream.openedOk())
            return false;
        if (!mf.writeTo(stream))
            return false;
        stream.flush();
        if (stream.getStatus().failed())
            return false;
    }
    return tempFile.overwriteTargetFileWithTemporary();
}
constexpr short ticksPerQuarter = 960;

struct ExportSpan
{
    double start = 0.0;
    double end = std::numeric_limits<double>::infinity();

    bool addNote(juce::MidiMessageSequence& seq, const NoteEvent& note, int fallbackChannel) const
    {
        const double from = std::max(start, note.startBeat);
        const double to = std::min(end, note.startBeat + note.lengthBeats);
        if (note.isMuted || to <= from) return false;
        const auto channel = note.midiChannel > 0 ? note.midiChannel : fallbackChannel;
        const auto vel = (juce::uint8)std::clamp(juce::roundToInt(note.velocity * 127.0f), 1, 127);
        const double on = std::round((from - start) * ticksPerQuarter);
        const double off = std::max(on + 1.0, std::round((to - start) * ticksPerQuarter));
        seq.addEvent(juce::MidiMessage::noteOn(channel, note.pitch, vel), on);
        seq.addEvent(juce::MidiMessage::noteOff(channel, note.pitch), off);
        return true;
    }

    using Events = std::vector<const juce::MidiMessage*>;

    // Conductor events are stored with a part for project round trips.
    // Muting that carrier must not change the key of the other parts.
    static Events keySignatures(const TrackModel& tracks)
    {
        Events keys;
        for (const auto& track : tracks.getTracks())
            if (track->getType() == TrackType::Instrument)
                for (const auto& clip : track->getClips())
                    for (const auto& event : clip.midiEvents)
                        if (event.isKeySignatureMetaEvent()) keys.push_back(&event);
        return keys;
    }

    // Chase the state in effect just before a crop. Retain chronological
    // order across clip boundaries, e.g. bank select before program change.
    // Parameter entry, increments and channel-mode commands are not state.
    void addEvents(juce::MidiMessageSequence& seq, juce::MidiMessageSequence& meta, Events events,
                   const std::bitset<17>* channels = nullptr,
                   const std::bitset<128>* selectedKeys = nullptr) const
    {
        if (events.empty()) return;
        auto earlier = [](auto* a, auto* b) { return a->getTimeStamp() < b->getTimeStamp(); };
        if (!std::is_sorted(events.begin(), events.end(), earlier))
            std::stable_sort(events.begin(), events.end(), earlier);

        using Message = juce::MidiMessage;
        std::map<std::pair<int, int>, size_t> state;
        std::bitset<17> pedalDown;
        auto append = [&](const Message& message, double tick) {
            auto& target = message.isMetaEvent() ? meta : seq;
            target.addEvent(message.withTimeStamp(tick));
            if (message.isController())
            {
                if (message.getControllerNumber() == 64)
                    pedalDown.set((size_t)message.getChannel(), message.getControllerValue() >= 64);
                else if (message.getControllerNumber() == 121)
                    pedalDown.reset((size_t)message.getChannel());
            }
        };
        auto accepts = [&](const Message& event) {
            if (event.isMetaEvent()) return true;
            if (channels && !channels->test((size_t)event.getChannel())) return false;
            return !selectedKeys || !event.isAftertouch()
                || selectedKeys[event.getChannel()].test((size_t)event.getNoteNumber());
        };

        size_t first = 0;
        for (; first < events.size() && events[first]->getTimeStamp() < start; ++first)
        {
            const auto& event = *events[first];
            if (!accepts(event)) continue;
            const int channel = event.getChannel();
            if (event.isKeySignatureMetaEvent()) state[{ 0, 0 }] = first;
            else if (event.isProgramChange()) state[{ channel, 128 }] = first;
            else if (event.isPitchWheel()) state[{ channel, 129 }] = first;
            else if (event.isChannelPressure()) state[{ channel, 130 }] = first;
            else if (event.isController())
            {
                const int cc = event.getControllerNumber();
                if (cc == 121)
                {
                    // Never replay Reset All Controllers itself, or stale
                    // expression/pedal/bend values predating a reset.
                    std::erase_if(state, [channel](const auto& item) {
                        auto [ch, key] = item.first;
                        return ch == channel && key != 0 && key != 32 && key != 128
                            && key != 7 && key != 10 && key != 39 && key != 42;
                    });
                }
                else if (cc < 96 && cc != 6 && cc != 38 && cc != 84 && cc != 88)
                    state[{ channel, cc }] = first;
            }
        }
        std::vector<size_t> ordered;
        for (const auto& [key, index] : state) ordered.push_back(index);
        std::sort(ordered.begin(), ordered.end());
        for (auto index : ordered) append(*events[index], 0.0);
        for (size_t i = first; i < events.size() && events[i]->getTimeStamp() < end; ++i)
        {
            const auto& event = *events[i];
            if (accepts(event)) append(event, std::round((event.getTimeStamp() - start) * ticksPerQuarter));
        }
        if (std::isfinite(end))
            for (int channel = 1; channel <= 16; ++channel)
                if (pedalDown.test((size_t)channel))
                    append(Message::controllerEvent(channel, 64, 0),
                           std::max(1.0, std::round((end - start) * ticksPerQuarter)));
    }
};

// SMF has step tempos only. Keep the explicit (or cropped) initial tempo
// for one tick, then match the elapsed time of the linear-in-beats ramp at
// each step boundary. Carry the microsecond rounding error into the next step.
void addRampSteps(juce::MidiMessageSequence& meta, const TempoEvent& first,
                  const TempoEvent& last, const ExportSpan& span)
{
    const double from = std::max(first.startBeat, span.start);
    const double to = std::min(last.startBeat, span.end);
    if (to <= from || first.bpm == last.bpm) return;
    const double startTick = std::round((from - span.start) * ticksPerQuarter);
    const double ticks = std::round((to - span.start) * ticksPerQuarter) - startTick;
    if (ticks <= 1.0) return;

    const double slope = (last.bpm - first.bpm) / (last.startBeat - first.startBeat);
    const double startBpm = first.bpm + slope * (from - first.startBeat);
    const double endBpm = first.bpm + slope * (to - first.startBeat);
    const double beats = ticks / ticksPerQuarter;
    const double change = std::abs(endBpm - startBpm);
    const TempoSegment ramp { startBpm, (endBpm - startBpm) / beats };

    // For t'(b) = 60 / bpm(b), linear interpolation error is at most
    // max |t''| * stepBeats^2 / 8. Aim for 0.25 ms even on long shallow
    // ramps, bounded by available ticks and a per-ramp event budget.
    const double precision = std::sqrt(7.5 * change * beats / 0.00025) / std::min(startBpm, endBpm);
    const int steps = (int)std::clamp(std::ceil(std::max(change, precision)),
                                      1.0, std::min(4096.0, ticks - 1.0));
    double elapsed = std::round(60000000.0 / startBpm);
    double position = 1.0;
    for (int step = 1; step <= steps; ++step)
    {
        const double next = 1.0 + std::round((ticks - 1.0) * step / steps);
        const double target = ramp.secondsForBeats(next / ticksPerQuarter) * 1.0e6 * ticksPerQuarter;
        const double micros = std::clamp(std::round((target - elapsed) / (next - position)),
                                          150000.0, 3000000.0);
        meta.addEvent(juce::MidiMessage::tempoMetaEvent((int)micros), startTick + position);
        elapsed += (next - position) * micros;
        position = next;
    }
}

bool addTimeline(juce::MidiMessageSequence& metaSeq, const MidiModel& model,
                 const TrackModel* trackModel, const ExportSpan& span)
{
    const double offsetBeat = span.start;
    auto addTempo = [&](double beat, double bpm) {
        if (beat < offsetBeat || beat >= span.end)
            return;
        int micros = (int)std::round(60000000.0 / std::clamp(bpm, 20.0, 400.0));
        metaSeq.addEvent(juce::MidiMessage::tempoMetaEvent(micros),
                         std::round((beat - offsetBeat) * ticksPerQuarter));
    };
    bool valid = true;
    auto addTimeSignature = [&](double beat, const TimeSignatureEvent& meter) {
        if (beat < offsetBeat || beat >= span.end) return;
        const int d = meter.denominator;
        if (meter.numerator < 1 || meter.numerator > 255 || d < 1 || d > 1024 || (d & (d - 1)) != 0)
        {
            valid = false; // SMF cannot represent a fractional power of two.
            return;
        }
        int exponent = 0;
        while ((1 << exponent) < d) ++exponent;
        const juce::uint8 bytes[] { 0xff, 0x58, 4, (juce::uint8)meter.numerator, (juce::uint8)exponent,
            (juce::uint8)meter.clocksPerClick, (juce::uint8)meter.thirtySecondsPerQuarter };
        metaSeq.addEvent(juce::MidiMessage(bytes, 7, std::round((beat - offsetBeat) * ticksPerQuarter)));
    };

    double initialBpm = model.getBpm();
    if (trackModel != nullptr)
        initialBpm = trackModel->getTempoAtBeat(offsetBeat, initialBpm);
    addTempo(offsetBeat, initialBpm);

    TimeSignatureEvent initialMeter;
    initialMeter.numerator = trackModel ? trackModel->getDefaultTimeSigNumerator() : model.getTimeSigNumerator();
    initialMeter.denominator = trackModel ? trackModel->getDefaultTimeSigDenominator() : model.getTimeSigDenominator();
    if (trackModel != nullptr)
    {
        if (const auto* tempoTrack = trackModel->getTempoTrack())
        {
            auto tempos = tempoTrack->getTempoEvents();
            std::stable_sort(tempos.begin(), tempos.end(), [](const TempoEvent& a, const TempoEvent& b) {
                return a.startBeat < b.startBeat;
            });
            for (size_t i = 0; i < tempos.size(); ++i)
            {
                if (tempos[i].startBeat > offsetBeat)
                    addTempo(tempos[i].startBeat, tempos[i].bpm);
                if (i + 1 < tempos.size() && tempos[i].type == TempoTransitionType::Ramp)
                    addRampSteps(metaSeq, tempos[i], tempos[i + 1], span);
            }
        }
        if (const auto* signatureTrack = trackModel->getTimeSignatureTrack())
        {
            auto signatures = signatureTrack->getTimeSignatures();
            std::stable_sort(signatures.begin(), signatures.end(), [](const TimeSignatureEvent& a, const TimeSignatureEvent& b) {
                return a.startBeat < b.startBeat;
            });
            for (const auto& signature : signatures)
                if (signature.startBeat <= offsetBeat)
                    initialMeter = signature;
                else
                    addTimeSignature(signature.startBeat, signature);
        }
    }
    addTimeSignature(offsetBeat, initialMeter);
    return valid;
}
} // namespace

bool ProjectFile::exportMidi(const MidiModel& model, const juce::File& targetFile,
                             const TrackModel* tracks, double rangeStartBeat, double rangeEndBeat)
{
    ExportSpan span;
    if (rangeStartBeat != -1.0 || rangeEndBeat != -1.0)
    {
        if (!std::isfinite(rangeStartBeat) || !std::isfinite(rangeEndBeat)
            || rangeStartBeat < 0 || rangeEndBeat <= rangeStartBeat) return false;
        span = { rangeStartBeat, rangeEndBeat };
    }

    juce::MidiFile mf;
    mf.setTicksPerQuarterNote(ticksPerQuarter);
    juce::MidiMessageSequence meta;
    if (!addTimeline(meta, model, tracks, span)) return false;
    if (tracks != nullptr)
    {
        std::vector<juce::MidiMessageSequence> parts;
        int fallbackChannel = 1;
        for (const auto& track : tracks->getTracks())
        {
            if (track->getType() != TrackType::Instrument || track->isMuted()) continue;
            juce::MidiMessageSequence seq;
            seq.addEvent(juce::MidiMessage::textMetaEvent(3, track->getName()));
            ExportSpan::Events events;
            for (const auto& clip : track->getClips())
                if (!clip.isMuted)
                    for (const auto& event : clip.midiEvents)
                        if (!event.isMetaEvent()) events.push_back(&event);
            span.addEvents(seq, meta, std::move(events));
            bool hasNotes = false;
            for (const auto& clip : track->getClips())
                if (!clip.isMuted)
                    for (const auto& note : clip.notes) hasNotes |= span.addNote(seq, note, fallbackChannel);
            if (hasNotes)
            {
                parts.push_back(std::move(seq));
                fallbackChannel = fallbackChannel % 16 + 1;
            }
        }
        span.addEvents(meta, meta, ExportSpan::keySignatures(*tracks));
        mf.addTrack(meta);
        for (const auto& part : parts) mf.addTrack(part);
    }
    else
    {
        juce::MidiMessageSequence seq;
        ExportSpan::Events events;
        for (const auto& event : model.standaloneMidiEvents) events.push_back(&event);
        span.addEvents(seq, meta, std::move(events));
        for (const auto& note : model.getNotes()) span.addNote(seq, note, 1);
        mf.addTrack(meta);
        mf.addTrack(seq);
    }
    return writeMidiFileAtomically(mf, targetFile);
}

bool ProjectFile::hasExportableNotes(const MidiModel& model, const TrackModel* tracks)
{
    const auto* clip = tracks != nullptr ? tracks->getActiveClip() : nullptr;
    const bool selected = model.hasSelection();
    if (tracks != nullptr)
    {
        const auto* track = tracks->getTrackById(tracks->getActiveTrackId());
        if (!track || track->isMuted() || !clip || clip->isMuted) return false;
    }
    const auto& notes = selected || clip == nullptr ? model.getNotes() : clip->notes;
    return std::any_of(notes.begin(), notes.end(), [selected](const auto& note) {
        return !note.isMuted && (!selected || note.isSelected);
    });
}

bool ProjectFile::exportSelectionOrActiveClipMidi(const MidiModel& model,
                                                const TrackModel* trackModel,
                                                const juce::File& targetFile)
{
    if (!hasExportableNotes(model, trackModel)) return false;
    const bool selected = model.hasSelection();
    const auto* clip = trackModel != nullptr ? trackModel->getActiveClip() : nullptr;
    const auto& source = selected || clip == nullptr ? model.getNotes() : clip->notes;
    ExportSpan span { std::numeric_limits<double>::infinity(), 0.0 };
    std::bitset<17> channels;
    std::bitset<128> selectedKeys[17];
    for (const auto& n : source)
        if (!n.isMuted && (!selected || n.isSelected))
        {
            span.start = std::min(span.start, n.startBeat);
            span.end = std::max(span.end, n.startBeat + n.lengthBeats);
            const auto channel = (size_t)std::clamp(n.midiChannel, 1, 16);
            channels.set(channel);
            selectedKeys[channel].set((size_t)std::clamp(n.pitch, 0, 127));
        }
    if (!selected && clip != nullptr)
        span.end = std::max(span.end, clip->startBeat + clip->lengthBeats);
    span.start = std::max(0.0, span.start);
    if (!std::isfinite(span.start) || span.end <= span.start) return false;

    juce::MidiFile mf;
    mf.setTicksPerQuarterNote(ticksPerQuarter);
    juce::MidiMessageSequence seq;
    if (!addTimeline(seq, model, trackModel, span)) return false;
    const auto label = clip && clip->name.isNotEmpty() ? clip->name : juce::String("Harmonizer");
    seq.addEvent(juce::MidiMessage::textMetaEvent(3, label));
    ExportSpan::Events events;
    if (trackModel != nullptr)
    {
        events = ExportSpan::keySignatures(*trackModel);
        // Chase only earlier channel state from audible sibling clips.
        if (const auto* track = trackModel->getTrackById(trackModel->getActiveTrackId()))
            for (const auto& part : track->getClips())
            {
                if (part.isMuted) continue;
                for (const auto& event : part.midiEvents)
                    if (!event.isMetaEvent() && (&part == clip
                        || (event.getTimeStamp() < span.start && channels.test((size_t)event.getChannel()))))
                        events.push_back(&event);
            }
    }
    else
        for (const auto& event : model.standaloneMidiEvents) events.push_back(&event);
    span.addEvents(seq, seq, std::move(events), selected ? &channels : nullptr, selected ? selectedKeys : nullptr);
    for (const auto& note : source)
        if (!selected || note.isSelected) span.addNote(seq, note, 1);
    mf.addTrack(seq);
    return writeMidiFileAtomically(mf, targetFile);
}

} // namespace Harmonizer
