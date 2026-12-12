#pragma once

#include "AudioEngine.h"
#include "../core/PluginPersistence.h"
#include "../core/ProjectFile.h"
#include "../ui/PreferencesDialog.h"
#include <limits>

namespace Harmonizer
{
inline int runVstSelfTests(const juce::String& commandLine)
{
    const auto log = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getSiblingFile("vst_tests.log");
    log.replaceWithText({});
    int failures = 0;
    auto check = [&](const juce::String& name, bool passed) {
        log.appendText((passed ? "PASS " : "FAIL ") + name + "\n");
        if (!passed) ++failures;
    };
    auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("HarmonizerVstTest-" + juce::Uuid().toString());
    directory.createDirectory();
    const juce::ScopeGuard cleanup { [&] { directory.deleteRecursively(); } };

    juce::MemoryBlock decoded;
    const char bytes[] = { 0, 1, 2, 127, -1 };
    const juce::MemoryBlock state(bytes, sizeof(bytes));
    check("binary state round trip", PluginPersistence::decodeState(state.toBase64Encoding(), decoded) && decoded == state);
    check("oversized state rejected", !PluginPersistence::decodeState("99999999999999999.", decoded));
    check("truncated state rejected", !PluginPersistence::decodeState("5.A", decoded));
    check("invalid alphabet rejected", !PluginPersistence::decodeState("1.??", decoded));
    check("empty state supported", PluginPersistence::decodeState("0.", decoded) && decoded.getSize() == 0);

    juce::PluginDescription description;
    description.name = "Test Instrument";
    description.pluginFormatName = "VST3";
    description.manufacturerName = "Test Manufacturer";
    description.uniqueId = 1234;
    description.isInstrument = true;
    description.fileOrIdentifier = directory.getChildFile("original.vst3").getFullPathName();
    const auto xml = description.createXml()->toString();
    auto moved = description;
    moved.fileOrIdentifier = directory.getChildFile("relocated.vst3").getFullPathName();
    auto resolved = PluginPersistence::resolve({ moved }, description.name, description.createIdentifierString(), xml);
    check("relocation matches plugin identity", resolved && resolved->fileOrIdentifier == moved.fileOrIdentifier);
    auto namesake = moved;
    namesake.uniqueId = 4567;
    check("different plugin with same name is never substituted", !PluginPersistence::resolve({ namesake }, description.name,
        description.createIdentifierString(), xml));
    check("ambiguous legacy names are rejected", !PluginPersistence::resolve({ moved, namesake }, description.name, {}, {}));
    check("legacy unique name still resolves", PluginPersistence::resolve({ moved }, description.name, {}, {}).has_value());
    namesake.isInstrument = false;
    check("effects excluded from instrument matching", !PluginPersistence::resolve({ namesake }, namesake.name, {}, {}));
    juce::File(description.fileOrIdentifier).replaceWithText("not a plugin");
    check("saved description works without scan cache", PluginPersistence::resolve({}, description.name,
        description.createIdentifierString(), xml).has_value());
    check("invalid saved description rejected", !PluginPersistence::readDescription("<bad/>"));

    const auto config = directory.getChildFile("config");
    auto waitForScan = [&](VstHostManager& host) {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 65000.0;
        while (host.isScanning() && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        if (host.isScanning()) host.cancelScan();
        return !host.isScanning();
    };
    const auto tokens = juce::StringArray::fromTokens(commandLine, true);
    for (auto token : tokens)
    {
        token = token.unquoted();
        if (token.startsWith("--vst-crash-fixture="))
        {
            const juce::File fixture(token.fromFirstOccurrenceOf("=", false, false).unquoted());
            const auto isolatedConfig = directory.getChildFile("crash-config");
            {
                VstHostManager host(isolatedConfig);
                check("crashing helper scan starts", host.scanSinglePluginFile(fixture));
                check("helper termination leaves main process alive and quarantines module", waitForScan(host)
                    && host.hasBlockedPlugins() && host.getPluginList().getNumTypes() == 0);
            }
            VstHostManager restarted(isolatedConfig);
            check("crashed module remains quarantined after restart",
                restarted.getBlockedPluginReport().contains(fixture.getFullPathName()));
        }
    }
    {
        VstHostManager host(config);
        check("invalid playback configuration rejected before loading", !host.loadPlugin(1, description,
            std::numeric_limits<double>::quiet_NaN(), 512) && host.getLastLoadError().isNotEmpty());
        check("invalid import starts isolated scan", host.scanSinglePluginFile(juce::File(description.fileOrIdentifier)));
        check("concurrent import refused", !host.scanSinglePluginFile(juce::File(description.fileOrIdentifier)));
        check("broken plugin cannot crash host", waitForScan(host) && host.getPluginList().getNumTypes() == 0 && host.hasBlockedPlugins());
        check("clearing cache preserves crash protection", host.clearAllPlugins() && host.hasBlockedPlugins());
        check("explicit single import retries blocked plugin", host.scanSinglePluginFile(juce::File(description.fileOrIdentifier)));
        host.cancelScan();
        check("scan cancellation finishes", waitForScan(host));
    }

    {
        VstHostManager restarted(config);
        check("scan blacklist survives restart", restarted.hasBlockedPlugins()
            && !restarted.loadPlugin(1, description));
    }

    {
        // A deterministic plug-in can exercise empty/late state callbacks
        // and the exact event order without requiring an installed instrument.
        struct Instrument final : juce::AudioPluginInstance
        {
            const juce::String getName() const override { return "State test"; }
            void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }
            void prepareToPlay(double, int) override {}
            void releaseResources() override {}
            void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer& midi) override
            {
                for (auto e : midi)
                {
                    const auto message = e.getMessage();
                    if (message.isAllNotesOff() || message.isAllSoundOff()) playing = false;
                    if (message.isNoteOn()) playing = true;
                    ++events;
                }
            }
            double getTailLengthSeconds() const override { return 0; }
            bool acceptsMidi() const override { return true; }
            bool producesMidi() const override { return false; }
            juce::AudioProcessorEditor* createEditor() override { return nullptr; }
            bool hasEditor() const override { return false; }
            int getNumPrograms() override { return 1; }
            int getCurrentProgram() override { return 0; }
            void setCurrentProgram(int) override {}
            const juce::String getProgramName(int) override { return {}; }
            void changeProgramName(int, const juce::String&) override {}
            void getStateInformation(juce::MemoryBlock& out) override { out = sound; }
            void setStateInformation(const void* data, int size) override { sound.replaceAll(data, (size_t)size); }
            juce::MemoryBlock sound;
            bool playing = false;
            int events = 0;
        };
        MidiModel m;
        TrackModel t;
        AudioEngine engine(m, false, directory.getChildFile("state-test"));
        engine.setTrackModel(&t);
        auto& host = engine.getVstHostManager();
        const int id = t.getActiveTrackId();
        auto* lane = t.getActiveInstrumentTrack();
        lane->setLocked(true);
        check("a locked track refuses assignment before loading any instrument",
              !engine.assignTrackInstrument(id, description) && !engine.configureDefaultInstrument(id, description)
              && host.getLastLoadError().isEmpty() && lane->getAssignedVstName().isEmpty());
        lane->setLocked(false);
        auto& slot = host.plugins[id];
        slot = std::make_unique<VstHostManager::PluginSlot>();
        slot->instance = std::make_unique<Instrument>();
        auto& instrument = static_cast<Instrument&>(*slot->instance);
        slot->identifier = "test";
        lane->setAssignedVstIdentifier(slot->identifier);
        lane->setAssignedVstName(instrument.getName());
        lane->setAssignedVstState(state);
        engine.capturePluginStatesToTracks();
        check("empty plugin state cannot erase a previously saved patch", lane->getAssignedVstState() == state);
        instrument.sound = juce::MemoryBlock("voice", 5);
        engine.capturePluginStatesToTracks();
        check("a fresh matching patch is captured", lane->getAssignedVstState() == instrument.sound);
        lane->setAssignedVstIdentifier("other");
        lane->setAssignedVstState(state);
        engine.capturePluginStatesToTracks();
        check("callbacks from an earlier assignment cannot overwrite a replacement patch",
              lane->getAssignedVstState() == state);
        juce::AudioBuffer<float> audio(2, 128);
        juce::MidiBuffer notes;
        notes.addEvent(juce::MidiMessage::noteOn(2, 60, 0.75f), 0);
        host.allNotesOff();
        host.processBlock(id, audio, notes);
        check("seek reset precedes the note at sample zero", instrument.events == 16 * 3 + 1 && instrument.playing);
        notes.clear();
        host.processBlock(id, audio, notes);
        check("reset and new gate are not replayed on subsequent blocks",
              instrument.events == 16 * 3 + 1 && instrument.playing);
    }

    MidiModel midi;
    TrackModel tracks;
    auto* track = tracks.addTrack("Saved sound", TrackType::Instrument);
    const int trackId = track->getId();
    track->setAssignedVstName(description.name);
    track->setAssignedVstIdentifier(description.createIdentifierString());
    track->setAssignedVstDescription(xml);
    track->setAssignedVstState(state);
    const auto project = directory.getChildFile("roundtrip.reharm");
    {
        AudioEngine engine(midi, false, config);
        engine.setTrackModel(&tracks);
        engine.capturePluginStatesToTracks();
        check("failed load preserves saved sound", !engine.getVstHostManager().hasLoadedPlugin(trackId)
            && track->getAssignedVstState() == state && track->getAssignedVstDescription() == xml);
        check("failed load explains recovery", engine.getTrackInstrumentError(trackId).isNotEmpty());
        check("unavailable plugin project saves", ProjectFile::saveProject(midi, project, &tracks));
    }
    MidiModel restoredMidi;
    TrackModel restoredTracks;
    check("project with unavailable plugin reopens", ProjectFile::loadProject(restoredMidi, project, &restoredTracks));
    const auto* restored = restoredTracks.getTrackById(trackId);
    check("description and binary sound survive project round trip", restored && restored->getAssignedVstDescription() == xml
        && restored->getAssignedVstState() == state);
    auto duplicate = track->clone(trackId + 1000);
    check("track copy preserves plugin description", duplicate->getAssignedVstDescription() == xml);

    juce::String pluginPath;
    for (auto token : tokens)
    {
        token = token.unquoted();
        if (token.startsWith("--vst-test-file=")) pluginPath = token.fromFirstOccurrenceOf("=", false, false).unquoted();
    }
    if (pluginPath.isNotEmpty())
    {
        VstHostManager scanner(config);
        check("real plugin isolated scan starts", scanner.scanSinglePluginFile(juce::File(pluginPath)));
        check("real plugin discovered", waitForScan(scanner) && !scanner.getInstrumentTypes().isEmpty());
        check("successful unrelated scan preserves previous blacklist", scanner.hasBlockedPlugins());
        if (!scanner.getInstrumentTypes().isEmpty())
        {
            const auto real = scanner.getInstrumentTypes().getFirst();
            AudioEngine engine(midi, false, config);
            track->setAssignedVstName({});
            engine.setTrackModel(&tracks);
            auto& host = engine.getVstHostManager();
            check("real instrument assigned", engine.assignTrackInstrument(trackId, real));
            if (host.hasLoadedPlugin(trackId))
            {
                auto& parameters = host.plugins.at(trackId)->instance->getParameters();
                int parameterIndex = -1;
                for (int i = 0; i < parameters.size(); ++i)
                    if (!parameters[i]->isBoolean() && !parameters[i]->isDiscrete()
                        && parameters[i] != host.plugins.at(trackId)->instance->getBypassParameter())
                    { parameterIndex = i; break; }
                check("real plugin exposes editable parameter", parameterIndex >= 0);
                if (parameterIndex >= 0) parameters[parameterIndex]->setValueNotifyingHost(0.37f);
                // VST3 delivers parameter changes to the processor in its next block.
                juce::AudioBuffer<float> warmup(2, 512);
                juce::MidiBuffer noNotes;
                warmup.clear();
                host.processBlock(trackId, warmup, noNotes);
                const float expectedParameter = parameterIndex < 0 ? 0.0f : parameters[parameterIndex]->getValue();
                log.appendText("Parameter: " + (parameterIndex < 0 ? juce::String("none") : parameters[parameterIndex]->getName(100))
                    + " = " + juce::String(expectedParameter) + "\n");
                engine.capturePluginStatesToTracks();
                const auto savedSound = track->getAssignedVstState();
                check("real plugin supplies saved state", savedSound.getSize() > 0);
                auto invalid = real;
                invalid.fileOrIdentifier = directory.getChildFile("missing.vst3").getFullPathName();
                check("failed replacement keeps live instrument and assignment", !engine.assignTrackInstrument(trackId, invalid)
                    && host.getLoadedPluginIdentifier(trackId) == real.createIdentifierString()
                    && track->getAssignedVstIdentifier() == real.createIdentifierString()
                    && track->getAssignedVstState() == savedSound);
                check("clearing cache keeps live instrument", host.clearAllPlugins() && host.hasLoadedPlugin(trackId));
                check("real project saves", ProjectFile::saveProject(midi, project, &tracks));
                check("real project reopens without scan cache", ProjectFile::loadProject(midi, project, &tracks)
                    && host.hasLoadedPlugin(trackId));
                if (host.hasLoadedPlugin(trackId))
                {
                    auto& restoredParameters = host.plugins.at(trackId)->instance->getParameters();
                    log.appendText("Restored: " + juce::String(parameterIndex < 0 ? 0.0f : restoredParameters[parameterIndex]->getValue())
                        + " channels: " + juce::String(host.plugins.at(trackId)->instance->getTotalNumOutputChannels()) + "\n");
                    check("edited parameter restored from saved sound", parameterIndex >= 0
                        && std::abs(restoredParameters[parameterIndex]->getValue() - expectedParameter) < 0.001f);
                    juce::AudioBuffer<float> buffer(2, 512);
                    juce::MidiBuffer notes;
                    notes.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
                    float peak = 0;
                    for (int block = 0; block < 32; ++block)
                    {
                        buffer.clear();
                        host.processBlock(trackId, buffer, notes);
                        peak = juce::jmax(peak, buffer.getMagnitude(0, buffer.getNumSamples()));
                        notes.clear();
                    }
                    check("restored real instrument renders MIDI audio", std::isfinite(peak) && peak > 0.00001f);

                    auto& settings = GeneralSettings::getInstance();
                    const auto originalDirectory = settings.configDirectory;
                    const auto originalName = settings.defaultVstName;
                    const auto originalId = settings.defaultVstIdentifier;
                    const auto originalState = settings.defaultVstStateB64;
                    const auto originalDescription = settings.defaultVstDescription;
                    const juce::ScopeGuard restoreSettings { [&] {
                        settings.configDirectory = originalDirectory;
                        settings.defaultVstName = originalName;
                        settings.defaultVstIdentifier = originalId;
                        settings.defaultVstStateB64 = originalState;
                        settings.defaultVstDescription = originalDescription;
                    } };
                    settings.configDirectory = directory.getChildFile("default-settings");
                    settings.setDefaultVst(real.name, real.createIdentifierString(), real.createXml()->toString());
                    settings.setDefaultVstState(savedSound);
                    auto preferences = std::make_unique<PreferencesComponent>(engine);
                    check("default configuration opens real editor", engine.configureDefaultInstrument(trackId, real)
                        && host.isPluginEditorOpen(trackId));
                    preferences.reset();
                    auto& configured = host.plugins.at(trackId)->instance->getParameters();
                    if (parameterIndex >= 0) configured[parameterIndex]->setValueNotifyingHost(0.63f);
                    warmup.clear();
                    host.processBlock(trackId, warmup, noNotes);
                    const float expectedDefault = parameterIndex < 0 ? 0 : configured[parameterIndex]->getValue();
                    host.closePluginEditor();
                    settings.defaultVstStateB64.clear();
                    settings.loadConfig();
                    check("default sound persists after preferences closed first",
                        settings.getDefaultVstState().getSize() > 0 && settings.getDefaultVstIdentifier() == real.createIdentifierString()
                        && host.loadPlugin(trackId, real, settings.getDefaultVstState())
                        && parameterIndex >= 0
                        && std::abs(host.plugins.at(trackId)->instance->getParameters()[parameterIndex]->getValue() - expectedDefault) < 0.001f);
                    check("default description persists", settings.getDefaultVstDescription() == real.createXml()->toString());
                }
            }
        }
    }
    log.appendText("Failures: " + juce::String(failures) + "\n");
    return failures == 0 ? 0 : 1;
}
} // namespace Harmonizer
