#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <map>
#include <vector>
#include <thread>

namespace Harmonizer
{

class PluginEditorWindow : public juce::DocumentWindow
{
public:
    PluginEditorWindow(juce::AudioPluginInstance* plugin, const juce::String& pluginName, std::function<void()> onClose = nullptr);
    ~PluginEditorWindow() override;
    void closeButtonPressed() override;

private:
    std::function<void()> onCloseCallback;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginEditorWindow)
};

class VstHostManager : private juce::AsyncUpdater
{
public:
    explicit VstHostManager(juce::File configDirectory = {});
    ~VstHostManager();

    class Listener
    {
    public:
        virtual ~Listener() = default;
        virtual void pluginListChanged() {}
        virtual void loadedPluginChanged(const juce::String& name) {}
        virtual void pluginEditorClosed(int /*trackId*/) {}
    };

    void addListener(Listener* l)       { listeners.add(l); }
    void removeListener(Listener* l)    { listeners.remove(l); }

    void scanPlugins(const juce::StringArray& extraPaths = {}, bool retryFailed = false);
    void cancelScan() { shouldCancelScan.store(true); }
    bool hasBlockedPlugins() const { return !blockedPluginIdentifiers.isEmpty() || !blockedPluginPaths.isEmpty(); }
    bool scanSinglePluginFile(const juce::File& file);
    bool clearAllPlugins();
    const juce::KnownPluginList& getPluginList() const { return knownPluginList; }
    juce::Array<juce::PluginDescription> getInstrumentTypes() const;
    juce::String getLastLoadError() const { return lastLoadError; }

    bool loadPlugin(int trackId, const juce::PluginDescription& desc, double sampleRate, int samplesPerBlock, const juce::MemoryBlock& state = {});
    bool loadPlugin(int trackId, const juce::PluginDescription& desc, const juce::MemoryBlock& state = {});
    bool loadPluginByName(int trackId, const juce::String& name);
    void unloadPlugin(int trackId);
    void unloadAllPlugins();
    std::vector<int> getLoadedTrackIds() const;

    juce::MemoryBlock getPluginState(int trackId) const;
    bool setPluginState(int trackId, const void* data, int sizeInBytes);

    bool hasLoadedPlugin(int trackId) const;
    juce::String getLoadedPluginName(int trackId) const;
    juce::String getLoadedPluginIdentifier(int trackId) const;
    juce::String getLoadedPluginDescription(int trackId) const;

    void openPluginEditor(int trackId);
    void closePluginEditor();
    bool isPluginEditorOpen(int trackId) const { return editorWindow != nullptr && editorTrackId == trackId; }

    void prepareToPlay(double sampleRate, int samplesPerBlock);
    void processBlock(int trackId, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages);
    void releaseResources();

    void sendMidiNoteOn(int trackId, int channel, int noteNumber, float velocity);
    void sendMidiNoteOff(int trackId, int channel, int noteNumber);
    void allNotesOff();

    bool isScanning() const { return isScanningFlag.load(); }
    juce::String getScanStatusText() const;

    // VST search paths
    static juce::StringArray getDefaultSearchPaths();
    void addCustomSearchPath(const juce::String& path);
    void removeCustomSearchPath(int index);
    const juce::StringArray& getCustomSearchPaths() const { return customSearchPaths; }
    void resetCustomSearchPaths();

    void saveConfig();
    void loadConfig();

    // Temporary diagnostic logging to file (release builds have no console)
    void debugLog(const juce::String& message);

    // Load guard: a plugin that killed the process mid-load is refused next time
    bool isPluginBlocked(const juce::String& identifier) const { return blockedPluginIdentifiers.contains(identifier); }
    bool isPluginBlocked(const juce::PluginDescription& description) const
    {
        return isPluginBlocked(description.createIdentifierString())
            || blockedPluginPaths.contains(description.fileOrIdentifier);
    }
    juce::String getBlockedPluginReport() const { return blockedPluginPaths.joinIntoString("\n"); }

private:
    friend int runVstSelfTests(const juce::String&);
    void handleAsyncUpdate() override;
    void startScan(const juce::StringArray& paths, const juce::File& singleFile, bool retryFailed);
    void requestClosePluginEditor();

    juce::File loadGuardFile() const;
    void writeLoadGuard(const juce::String& identifier, const juce::String& filePath);
    void clearLoadGuard();
    void readLoadGuardState();
    void saveBlacklistFile();

    struct PluginSlot
    {
        std::unique_ptr<juce::AudioPluginInstance> instance;
        juce::AudioBuffer<float> processBuffer;
        juce::MidiBuffer processMidi;
        juce::String identifier;
        juce::String descriptionXml;
    };

    juce::File configDirectory;
    juce::String lastLoadError;
    juce::StringArray customSearchPaths;
    juce::StringArray blockedPluginIdentifiers;
    juce::StringArray blockedPluginPaths;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPluginList;
    std::map<int, std::unique_ptr<PluginSlot>> plugins;
    std::unique_ptr<PluginEditorWindow> editorWindow;
    int editorTrackId = -1;

    std::atomic<bool> isScanningFlag { false };
    std::atomic<bool> scanResultReady { false };
    std::atomic<bool> scanComplete { false };
    std::atomic<bool> shouldCancelScan { false };
    std::thread scanThread;
    juce::String currentScanningPlugin;
    mutable juce::CriticalSection scanStatusLock;
    juce::Array<juce::PluginDescription> pendingScanResults;
    juce::StringArray scanSucceededFiles;
    juce::StringArray scanFailedFiles; // guarded by scanResultLock
    juce::CriticalSection scanResultLock;
    std::atomic<bool> closeEditorRequested { false };

    std::map<int, juce::MidiBuffer> pendingLiveMidi;
    juce::CriticalSection midiLock;
    mutable juce::SpinLock pluginLock;
    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;

    juce::ListenerList<Listener> listeners;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VstHostManager)
};

} // namespace Harmonizer
