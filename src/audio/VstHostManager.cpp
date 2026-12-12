#include "../core/AppPaths.h"
#include "VstHostManager.h"
#include <cmath>
#include "../core/Localization.h"
#include <thread>

namespace Harmonizer
{
namespace
{
constexpr int maxSupportedPluginChannels = 256;
constexpr int maxSupportedBlockSize = 65536;
}

// Temporary diagnostic logging to file (release builds have no console)
void VstHostManager::debugLog(const juce::String& message)
{
    auto dir = configDirectory;
    dir.createDirectory();
    dir.getChildFile("load_debug.log").appendText(juce::Time::getCurrentTime().toString(true, true) + "  " + message + "\n");
}

//==============================================================================
// Load guard ("dead man's switch")
//
// A plugin whose constructor can terminate the whole process (broken installs
// do this) leaves the guard file behind because execution never returns. The
// next start promotes that leftover marker into the blacklist and refuses to
// instantiate the plugin again. Explicitly retrying and successfully probing
// that plugin clears its blacklist entry after repair or reinstallation.
juce::File VstHostManager::loadGuardFile() const
{
    return configDirectory.getChildFile("vst_load_guard.xml");
}

void VstHostManager::writeLoadGuard(const juce::String& identifier, const juce::String& filePath)
{
    juce::XmlElement root("LoadGuard");
    if (identifier.isNotEmpty())
        root.setAttribute("loading", identifier);
    if (filePath.isNotEmpty())
        root.setAttribute("loadingPath", filePath);
    for (int i = 0; i < juce::jmax(blockedPluginIdentifiers.size(), blockedPluginPaths.size()); ++i)
    {
        auto* elem = root.createNewChildElement("Blacklisted");
        if (i < blockedPluginIdentifiers.size())
            elem->setAttribute("id", blockedPluginIdentifiers[i]);
        if (i < blockedPluginPaths.size())
            elem->setAttribute("path", blockedPluginPaths[i]);
    }
    auto file = loadGuardFile();
    file.getParentDirectory().createDirectory();
    juce::TemporaryFile temporary(file);
    if (root.writeTo(temporary.getFile()))
        temporary.overwriteTargetFileWithTemporary();
}

void VstHostManager::saveBlacklistFile()
{
    if (blockedPluginIdentifiers.isEmpty() && blockedPluginPaths.isEmpty())
    {
        loadGuardFile().deleteFile();
        return;
    }
    juce::XmlElement root("LoadGuard");
    const int count = juce::jmax(blockedPluginIdentifiers.size(), blockedPluginPaths.size());
    for (int i = 0; i < count; ++i)
    {
        auto* elem = root.createNewChildElement("Blacklisted");
        if (i < blockedPluginIdentifiers.size())
            elem->setAttribute("id", blockedPluginIdentifiers[i]);
        if (i < blockedPluginPaths.size())
            elem->setAttribute("path", blockedPluginPaths[i]);
    }
    auto file = loadGuardFile();
    file.getParentDirectory().createDirectory();
    juce::TemporaryFile temporary(file);
    if (root.writeTo(temporary.getFile()))
        temporary.overwriteTargetFileWithTemporary();
}

void VstHostManager::clearLoadGuard()
{
    saveBlacklistFile();
}

void VstHostManager::readLoadGuardState()
{
    blockedPluginIdentifiers.clear();
    blockedPluginPaths.clear();
    if (auto xml = juce::parseXML(loadGuardFile()))
    {
        const auto leftover = xml->getStringAttribute("loading");
        if (leftover.isNotEmpty())
        {
            blockedPluginIdentifiers.addIfNotAlreadyThere(leftover);
            debugLog("load guard: previous session died loading '" + leftover + "'; plugin blacklisted");
        }
        const auto leftoverPath = xml->getStringAttribute("loadingPath");
        if (leftoverPath.isNotEmpty())
        {
            blockedPluginPaths.addIfNotAlreadyThere(leftoverPath);
            debugLog("load guard: blacklisting plugin file '" + leftoverPath + "'");
        }
        for (auto* elem : xml->getChildIterator())
        {
            if (elem->hasTagName("Blacklisted"))
            {
                const auto id = elem->getStringAttribute("id");
                if (id.isNotEmpty())
                    blockedPluginIdentifiers.addIfNotAlreadyThere(id);
                const auto path = elem->getStringAttribute("path");
                if (path.isNotEmpty())
                    blockedPluginPaths.addIfNotAlreadyThere(path);
            }
        }
    }

    // A leftover JUCE scan pedal names the files that killed a scan; block
    // them from loading as well so they cannot kill the app outside of scans.
    auto pedal = configDirectory.getChildFile("vst_pedal.txt");
    if (pedal.existsAsFile())
    {
        for (const auto& lineRef : juce::StringArray::fromTokens(pedal.loadFileAsString(), "\r\n", ""))
        {
            auto path = lineRef.trim();
            if (path.isNotEmpty() && blockedPluginPaths.addIfNotAlreadyThere(path))
                debugLog("load guard: scan crash detected for '" + path + "'; plugin blacklisted");
        }
    }

    saveBlacklistFile(); // drops any leftover markers, keeps the blacklist
    if (loadGuardFile().existsAsFile()) pedal.deleteFile();
}

PluginEditorWindow::PluginEditorWindow(juce::AudioPluginInstance* plugin, const juce::String& pluginName, std::function<void()> onClose)
    : juce::DocumentWindow(pluginName + " (VST3 Editor)",
                           juce::Colour(0xff25272c),
                           juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton),
      onCloseCallback(std::move(onClose))
{
    setUsingNativeTitleBar(true);

    if (plugin != nullptr)
    {
        auto* editor = plugin->createEditorAndMakeActive();
        if (editor == nullptr) editor = new juce::GenericAudioProcessorEditor(*plugin);
        if (editor != nullptr)
        {
            setContentOwned(editor, true);
            setResizable(editor->isResizable(), false);
        }
    }

    centreWithSize(getWidth() > 100 ? getWidth() : 800, getHeight() > 100 ? getHeight() : 600);
    setVisible(true);
}

PluginEditorWindow::~PluginEditorWindow()
{
    clearContentComponent();
}

void PluginEditorWindow::closeButtonPressed()
{
    setVisible(false);
    clearContentComponent();
    if (onCloseCallback)
        onCloseCallback();
}

#if JUCE_WINDOWS
#include <windows.h>
#endif

// Plugin files are probed in a disposable child process (see scanPlugins and
// the --scan-plugin mode in main.cpp); in-process scanning is not used.

//==============================================================================
VstHostManager::VstHostManager(juce::File directory)
    : configDirectory(directory == juce::File()
        ? AppPaths::dataDirectory()
        : directory)
{
    juce::addDefaultFormatsToManager (formatManager);
    loadConfig();
}

VstHostManager::~VstHostManager()
{
    shouldCancelScan.store(true);
    if (scanThread.joinable())
        scanThread.join();
    if (scanResultReady.load()) handleAsyncUpdate();
    cancelPendingUpdate();
    closePluginEditor();
    unloadAllPlugins();
}

void VstHostManager::requestClosePluginEditor()
{
    closeEditorRequested.store(true);
    triggerAsyncUpdate();
}

void VstHostManager::handleAsyncUpdate()
{
    if (closeEditorRequested.exchange(false))
    {
        closePluginEditor();
    }

    if (scanResultReady.exchange(false))
    {
        const bool finished = scanComplete.exchange(false);
        juce::Array<juce::PluginDescription> results;
        juce::StringArray failuresSoFar;
        {
            const juce::ScopedLock sl(scanResultLock);
            results.swapWith(pendingScanResults);
            failuresSoFar = scanFailedFiles;
        }
        for (const auto& description : results)
            knownPluginList.addType(description);
        for (const auto& path : failuresSoFar)
            blockedPluginPaths.addIfNotAlreadyThere(path);
        if (!failuresSoFar.isEmpty()) saveBlacklistFile();
        if (!results.isEmpty())
            saveConfig(); // incremental: scan progress survives a crash

        if (finished)
        {
            isScanningFlag.store(false);
            juce::StringArray failures, succeeded;
            {
                const juce::ScopedLock sl(scanResultLock);
                failures.swapWith(scanFailedFiles);
                succeeded.swapWith(scanSucceededFiles);
            }
            // Only a successful probe unblocks that file; unrelated scans never
            // remove crash protection for plugins they did not inspect.
            for (const auto& path : succeeded)
            {
                blockedPluginPaths.removeString(path);
                for (const auto& desc : knownPluginList.getTypes())
                    if (desc.fileOrIdentifier == path)
                        blockedPluginIdentifiers.removeString(desc.createIdentifierString());
            }
            blockedPluginPaths.addArray(failures);
            blockedPluginPaths.removeDuplicates(false);
            saveBlacklistFile();
            saveConfig();
            {
                const juce::ScopedLock sl(scanStatusLock);
                currentScanningPlugin = (shouldCancelScan.load() ? tr("Scan cancelled") : tr("Scan complete"))
                    + " · " + juce::String(knownPluginList.getNumTypes()) + " " + tr("plugins")
                    + " · " + juce::String(failures.size()) + " " + tr("failed");
            }
            listeners.call([](Listener& l) { l.pluginListChanged(); });
        }
    }
}

juce::String VstHostManager::getScanStatusText() const
{
    const juce::ScopedLock sl(scanStatusLock);
    return currentScanningPlugin;
}

juce::StringArray VstHostManager::getDefaultSearchPaths()
{
    juce::StringArray paths;
#if JUCE_WINDOWS
    // STRICTLY scan standard 64-bit VST3 paths. DO NOT scan VST2 or arbitrary dll folders!
    paths.add("C:\\Program Files\\Common Files\\VST3");

    auto localVst3 = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                        .getParentDirectory().getChildFile("Local\\Programs\\Common\\VST3");
    if (localVst3.isDirectory())
        paths.add(localVst3.getFullPathName());
#elif JUCE_MAC
    paths.add("/Library/Audio/Plug-Ins/VST3");
    paths.add("~/Library/Audio/Plug-Ins/VST3");
#endif
    return paths;
}

void VstHostManager::addCustomSearchPath(const juce::String& path)
{
    if (path.isNotEmpty() && !customSearchPaths.contains(path))
    {
        customSearchPaths.add(path);
        saveConfig();
    }
}

void VstHostManager::removeCustomSearchPath(int index)
{
    if (index >= 0 && index < customSearchPaths.size())
    {
        customSearchPaths.remove(index);
        saveConfig();
    }
}

void VstHostManager::resetCustomSearchPaths()
{
    customSearchPaths.clear();
    saveConfig();
}

void VstHostManager::saveConfig()
{
    auto dir = configDirectory;
    dir.createDirectory();

    // 1. Save search paths
    auto file = dir.getChildFile("vst_paths.xml");
    juce::XmlElement root("VstPaths");
    for (const auto& p : customSearchPaths)
    {
        auto* elem = root.createNewChildElement("Path");
        elem->setAttribute("dir", p);
    }
    juce::TemporaryFile pathsTemporary(file);
    if (root.writeTo(pathsTemporary.getFile()))
        pathsTemporary.overwriteTargetFileWithTemporary();

    // 2. Cache known plugin list to avoid re-scanning
    auto pluginFile = dir.getChildFile("vst_plugins.xml");
    if (auto pluginXml = knownPluginList.createXml())
    {
        juce::TemporaryFile pluginsTemporary(pluginFile);
        if (pluginXml->writeTo(pluginsTemporary.getFile()))
            pluginsTemporary.overwriteTargetFileWithTemporary();
    }
}

void VstHostManager::loadConfig()
{
    auto dir = configDirectory;
    auto file = dir.getChildFile("vst_paths.xml");
    if (file.existsAsFile())
    {
        if (auto xml = juce::parseXML(file))
        {
            customSearchPaths.clear();
            for (auto* elem : xml->getChildIterator())
            {
                if (elem->hasTagName("Path"))
                {
                    auto p = elem->getStringAttribute("dir");
                    if (p.isNotEmpty() && !customSearchPaths.contains(p))
                        customSearchPaths.add(p);
                }
            }
        }
    }

    auto pluginFile = dir.getChildFile("vst_plugins.xml");
    if (pluginFile.existsAsFile())
    {
        if (auto pluginXml = juce::parseXML(pluginFile))
        {
            knownPluginList.recreateFromXml(*pluginXml);
            listeners.call([](Listener& l) { l.pluginListChanged(); });
        }
    }

    readLoadGuardState();
}

void VstHostManager::scanPlugins(const juce::StringArray& extraPaths, bool retryFailed)
{
    auto paths = getDefaultSearchPaths();
    paths.addArray(customSearchPaths);
    paths.addArray(extraPaths);
    startScan(paths, {}, retryFailed);
}

bool VstHostManager::scanSinglePluginFile(const juce::File& file)
{
    if (isScanning() || !file.exists() || !file.hasFileExtension("vst3")) return false;
    startScan({}, file, true);
    return true; // Completion and errors are reported through the scan status.
}

void VstHostManager::startScan(const juce::StringArray& paths, const juce::File& singleFile, bool retryFailed)
{
    if (isScanningFlag.exchange(true)) return;
    shouldCancelScan.store(false);
    if (scanThread.joinable()) scanThread.join();
    const auto known = knownPluginList.getTypes();
    auto blockedPaths = blockedPluginPaths;
    for (const auto& desc : known)
        if (blockedPluginIdentifiers.contains(desc.createIdentifierString()))
            blockedPaths.addIfNotAlreadyThere(desc.fileOrIdentifier);
    {
        const juce::ScopedLock sl(scanStatusLock);
        currentScanningPlugin = tr("Finding VST3 plugins...");
    }
    scanThread = std::thread([this, paths, singleFile, retryFailed, known, blockedPaths] {
        juce::Array<juce::File> files;
        // Stop at bundle directories: probing their inner binaries a second time
        // creates duplicate entries and non-portable saved identifiers.
        std::function<void(const juce::File&)> collect = [&](const juce::File& folder) {
            if (shouldCancelScan.load()) return;
            if (folder.hasFileExtension("vst3")) { files.addIfNotAlreadyThere(folder); return; }
            for (const auto& child : folder.findChildFiles(juce::File::findFilesAndDirectories, false))
            {
                if (shouldCancelScan.load()) break;
                if (child.hasFileExtension("vst3")) files.addIfNotAlreadyThere(child);
                else if (child.isDirectory() && !child.isSymbolicLink()) collect(child);
            }
        };
        if (singleFile != juce::File()) files.add(singleFile);
        else
        {
            for (const auto& path : paths) if (juce::File(path).isDirectory()) collect(juce::File(path));
            if (retryFailed)
                for (const auto& path : blockedPaths)
                    if (juce::File(path).exists()) files.addIfNotAlreadyThere(juce::File(path));
        }
        const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
        for (int i = 0; i < files.size() && !shouldCancelScan.load(); ++i)
        {
            const auto& file = files.getReference(i);
            const auto path = file.getFullPathName();
            if (singleFile == juce::File())
            {
                if (blockedPaths.contains(path) && !retryFailed) continue;
                const bool unchanged = std::any_of(known.begin(), known.end(), [&](const auto& desc) {
                    return desc.fileOrIdentifier == path && desc.lastFileModTime == file.getLastModificationTime();
                });
                if (unchanged && !blockedPaths.contains(path)) continue;
            }
            {
                const juce::ScopedLock sl(scanStatusLock);
                currentScanningPlugin = juce::String(i + 1) + "/" + juce::String(files.size()) + "  " + file.getFileName();
            }
            const auto scanDirectory = configDirectory.getChildFile("scan-results");
            if (scanDirectory.createDirectory().failed())
            {
                const juce::ScopedLock sl(scanResultLock);
                scanFailedFiles.addIfNotAlreadyThere(path);
                continue;
            }
            juce::TemporaryFile result(scanDirectory.getChildFile("result.xml"));
            juce::ChildProcess child;
            const auto command = "\"" + exe.getFullPathName() + "\" --scan-plugin=\"" + path
                + "\" --result=\"" + result.getFile().getFullPathName() + "\"";
            if (!child.start(command))
            {
                const juce::ScopedLock sl(scanResultLock);
                scanFailedFiles.addIfNotAlreadyThere(path);
                continue;
            }
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 60000.0;
            while (child.isRunning() && !shouldCancelScan.load()
                   && juce::Time::getMillisecondCounterHiRes() < deadline)
                child.waitForProcessToFinish(100);
            const bool timedOut = child.isRunning();
            if (timedOut) { child.kill(); child.waitForProcessToFinish(1000); }
            if (shouldCancelScan.load()) break;
            auto xml = juce::parseXML(result.getFile());
            juce::Array<juce::PluginDescription> found;
            if (!timedOut && child.getExitCode() == 0 && xml && xml->hasTagName("ScanResult")
                && xml->getStringAttribute("path") == path)
                for (auto* elem : xml->getChildIterator())
                {
                    juce::PluginDescription desc;
                    if (desc.loadFromXml(*elem)) found.add(desc);
                }
            {
                const juce::ScopedLock sl(scanResultLock);
                if (found.isEmpty()) scanFailedFiles.addIfNotAlreadyThere(path);
                else
                {
                    scanSucceededFiles.addIfNotAlreadyThere(path);
                    pendingScanResults.addArray(found);
                }
            }
            scanResultReady.store(true);
            triggerAsyncUpdate();
        }
        scanComplete.store(true);
        scanResultReady.store(true);
        triggerAsyncUpdate();
    });
}

bool VstHostManager::clearAllPlugins()
{
    if (isScanning()) return false;
    // The discovery cache is independent of instruments already in a project.
    knownPluginList.clear();
    saveConfig();
    listeners.call([](Listener& l) { l.pluginListChanged(); });
    return true;
}

juce::Array<juce::PluginDescription> VstHostManager::getInstrumentTypes() const
{
    juce::Array<juce::PluginDescription> result;
    for (const auto& desc : knownPluginList.getTypes())
        if (desc.isInstrument) result.add(desc);
    return result;
}

bool VstHostManager::loadPlugin(int trackId, const juce::PluginDescription& desc, double sampleRate, int samplesPerBlock, const juce::MemoryBlock& state)
{
    lastLoadError.clear();
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0 || samplesPerBlock <= 0
        || samplesPerBlock > maxSupportedBlockSize || state.getSize() > 128u * 1024u * 1024u)
    {
        lastLoadError = tr("Invalid audio configuration or plugin state.");
        return false;
    }
    if (trackId <= 0)
        return false;

    const auto identifier = desc.createIdentifierString();
    if (isPluginBlocked(desc))
    {
        lastLoadError = tr("This plugin previously crashed. Repair it, then use Retry Failed in VST3 settings.");
        VstHostManager::debugLog("loadPlugin REFUSED '" + desc.name + "' (blacklisted: crashed the app during a previous load or scan)");
        return false;
    }

    writeLoadGuard(identifier, desc.fileOrIdentifier);
    juce::String errorMessage;
    const juce::ScopeGuard clearGuard { [this] { clearLoadGuard(); } };
    std::unique_ptr<juce::AudioPluginInstance> instance;
    try { instance = formatManager.createPluginInstance(desc, sampleRate, samplesPerBlock, errorMessage); }
    catch (...)
    {
        errorMessage = tr("The plugin threw an exception while loading.");
        blockedPluginIdentifiers.addIfNotAlreadyThere(identifier);
        blockedPluginPaths.addIfNotAlreadyThere(desc.fileOrIdentifier);
    }

    if (instance == nullptr)
    {
        lastLoadError = errorMessage.isNotEmpty() ? errorMessage : tr("Plugin could not be loaded.");
        juce::Logger::writeToLog("Failed to load plugin: " + errorMessage);
        VstHostManager::debugLog("loadPlugin FAILED for '" + desc.name + "' track " + juce::String(trackId) + ": " + errorMessage);
        return false;
    }
    // VST3 instruments may start with all buses disabled. Activate the main
    // output before preparation, otherwise a successful load can remain silent.
    auto* mainOutput = instance->getBus(false, 0);
    if (mainOutput == nullptr || !mainOutput->enable(true))
    {
        lastLoadError = tr("The instrument has no usable audio output.");
        return false;
    }

    // AudioProcessor::processBlock requires a buffer wide enough for every active
    // input/output channel, even when the audio device itself is only stereo.
    const int requiredChannels = (std::max)({ 1, instance->getTotalNumInputChannels(),
                                               instance->getTotalNumOutputChannels() });
    if (requiredChannels > maxSupportedPluginChannels || samplesPerBlock <= 0
        || samplesPerBlock > maxSupportedBlockSize || !std::isfinite(sampleRate)
        || sampleRate <= 0.0)
    {
        lastLoadError = tr("Unsupported plugin channel count.");
        juce::Logger::writeToLog("Unsupported plugin channel count or playback configuration: " + desc.name);
        return false;
    }

    auto replacement = std::make_unique<PluginSlot>();
    replacement->processMidi.ensureSize(8192);
    replacement->identifier = desc.createIdentifierString();
    replacement->descriptionXml = desc.createXml()->toString();
    replacement->processBuffer.setSize(requiredChannels, (std::max)(2048, samplesPerBlock));
    try
    {
        instance->setRateAndBufferSizeDetails(sampleRate, samplesPerBlock);
        instance->prepareToPlay(sampleRate, samplesPerBlock);
        if (state.getSize() > 0) instance->setStateInformation(state.getData(), (int)state.getSize());
    }
    catch (...)
    {
        blockedPluginIdentifiers.addIfNotAlreadyThere(identifier);
        blockedPluginPaths.addIfNotAlreadyThere(desc.fileOrIdentifier);
        lastLoadError = tr("The plugin could not prepare or restore its sound. The previous instrument is unchanged.");
        return false;
    }
    replacement->instance = std::move(instance);

    if (editorTrackId == trackId)
        closePluginEditor();
    std::unique_ptr<PluginSlot> oldSlot;
    {
        const juce::SpinLock::ScopedLockType sl(pluginLock);
        auto& slot = plugins[trackId];
        oldSlot = std::move(slot);
        slot = std::move(replacement);
        currentSampleRate = sampleRate;
        currentBlockSize = samplesPerBlock;
    }
    if (oldSlot != nullptr)
        oldSlot->instance->releaseResources();
    {
        const juce::ScopedLock sl(midiLock);
        pendingLiveMidi.erase(trackId);
    }

    const auto loadedName = getLoadedPluginName(trackId);
    listeners.call([&](Listener& l) { l.loadedPluginChanged(loadedName); });
    return true;
}

bool VstHostManager::loadPlugin(int trackId, const juce::PluginDescription& desc, const juce::MemoryBlock& state)
{
    double sampleRate;
    int samplesPerBlock;
    {
        const juce::SpinLock::ScopedLockType sl(pluginLock);
        sampleRate = currentSampleRate;
        samplesPerBlock = currentBlockSize;
    }
    return loadPlugin(trackId, desc, sampleRate, samplesPerBlock, state);
}

bool VstHostManager::loadPluginByName(int trackId, const juce::String& name)
{
    if (name.isEmpty()) return false;
    for (const auto& desc : knownPluginList.getTypes())
    {
        if (desc.name.equalsIgnoreCase(name) || desc.descriptiveName.equalsIgnoreCase(name) || desc.fileOrIdentifier.equalsIgnoreCase(name))
        {
            return loadPlugin(trackId, desc);
        }
    }
    return false;
}

juce::MemoryBlock VstHostManager::getPluginState(int trackId) const
{
    juce::MemoryBlock mb;
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    if (auto it = plugins.find(trackId); it != plugins.end())
        it->second->instance->getStateInformation(mb);
    return mb;
}

bool VstHostManager::setPluginState(int trackId, const void* data, int sizeInBytes)
{
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    if (auto it = plugins.find(trackId); it != plugins.end() && data != nullptr && sizeInBytes > 0)
    {
        it->second->instance->setStateInformation(data, sizeInBytes);
        return true;
    }
    return false;
}

void VstHostManager::unloadPlugin(int trackId)
{
    if (editorTrackId == trackId)
        closePluginEditor();
    std::unique_ptr<PluginSlot> oldSlot;
    {
        const juce::SpinLock::ScopedLockType sl(pluginLock);
        if (auto it = plugins.find(trackId); it != plugins.end())
        {
            oldSlot = std::move(it->second);
            plugins.erase(it);
        }
    }
    {
        const juce::ScopedLock sl(midiLock);
        pendingLiveMidi.erase(trackId);
    }
    if (oldSlot != nullptr)
    {
        oldSlot->instance->releaseResources();
        oldSlot.reset();
        listeners.call([](Listener& l) { l.loadedPluginChanged(""); });
    }
}

void VstHostManager::unloadAllPlugins()
{
    closePluginEditor();
    std::map<int, std::unique_ptr<PluginSlot>> oldSlots;
    {
        const juce::SpinLock::ScopedLockType sl(pluginLock);
        oldSlots.swap(plugins);
    }
    {
        const juce::ScopedLock sl(midiLock);
        pendingLiveMidi.clear();
    }
    for (auto& [trackId, slot] : oldSlots)
        slot->instance->releaseResources();
    if (!oldSlots.empty())
        listeners.call([](Listener& l) { l.loadedPluginChanged(""); });
}

std::vector<int> VstHostManager::getLoadedTrackIds() const
{
    std::vector<int> ids;
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    ids.reserve(plugins.size());
    for (const auto& [trackId, slot] : plugins)
        ids.push_back(trackId);
    return ids;
}

bool VstHostManager::hasLoadedPlugin(int trackId) const
{
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    return plugins.find(trackId) != plugins.end();
}

juce::String VstHostManager::getLoadedPluginName(int trackId) const
{
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    if (auto it = plugins.find(trackId); it != plugins.end())
        return it->second->instance->getName();
    return "";
}

juce::String VstHostManager::getLoadedPluginIdentifier(int trackId) const
{
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    if (auto it = plugins.find(trackId); it != plugins.end())
        return it->second->identifier;
    return {};
}

juce::String VstHostManager::getLoadedPluginDescription(int trackId) const
{
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    if (auto it = plugins.find(trackId); it != plugins.end()) return it->second->descriptionXml;
    return {};
}

void VstHostManager::openPluginEditor(int trackId)
{
    juce::AudioPluginInstance* instance = nullptr;
    {
        const juce::SpinLock::ScopedLockType sl(pluginLock);
        if (auto it = plugins.find(trackId); it != plugins.end())
            instance = it->second->instance.get();
    }
    if (instance == nullptr) return;

    if (editorWindow == nullptr || editorTrackId != trackId)
    {
        closePluginEditor();
        const auto description = instance->getPluginDescription();
        writeLoadGuard(getLoadedPluginIdentifier(trackId), description.fileOrIdentifier);
        const juce::ScopeGuard clearGuard { [this] { clearLoadGuard(); } };
        editorTrackId = trackId;
        try
        {
            editorWindow = std::make_unique<PluginEditorWindow>(instance, instance->getName(), [this]() {
                requestClosePluginEditor();
            });
        }
        catch (...)
        {
            editorTrackId = -1;
            blockedPluginIdentifiers.addIfNotAlreadyThere(getLoadedPluginIdentifier(trackId));
            blockedPluginPaths.addIfNotAlreadyThere(description.fileOrIdentifier);
            lastLoadError = tr("The plugin editor failed. This plugin has been blocked for future loads.");
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon, tr("VST Load Failed"), lastLoadError);
            listeners.call([](Listener& l) { l.pluginListChanged(); });
        }
    }
    else
    {
        editorWindow->toFront(true);
    }
}

void VstHostManager::closePluginEditor()
{
    closeEditorRequested.store(false);
    if (editorWindow != nullptr)
    {
        const int closedTrackId = editorTrackId;
        editorWindow.reset();
        editorTrackId = -1;
        if (closedTrackId >= 0)
            listeners.call([closedTrackId](Listener& l) { l.pluginEditorClosed(closedTrackId); });
    }
    editorTrackId = -1;
}

void VstHostManager::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    currentSampleRate = sampleRate;
    currentBlockSize = samplesPerBlock;
    for (auto& [trackId, slot] : plugins)
    {
        auto& instance = *slot->instance;
        const int requiredChannels = (std::max)({ 1, instance.getTotalNumInputChannels(),
                                                   instance.getTotalNumOutputChannels() });
        if (requiredChannels <= maxSupportedPluginChannels && samplesPerBlock > 0
            && samplesPerBlock <= maxSupportedBlockSize)
            slot->processBuffer.setSize(requiredChannels, (std::max)(2048, samplesPerBlock));
        instance.prepareToPlay(sampleRate, samplesPerBlock);
    }
}

void VstHostManager::processBlock(int trackId, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    const juce::SpinLock::ScopedTryLockType stl(pluginLock);
    if (!stl.isLocked())
        return;
    auto it = plugins.find(trackId);
    if (it == plugins.end())
        return;
    auto& slot = *it->second;
    auto& instance = *slot.instance;

    const int requiredChannels = (std::max)({ 1, instance.getTotalNumInputChannels(),
                                               instance.getTotalNumOutputChannels() });
    if (requiredChannels > maxSupportedPluginChannels || buffer.getNumSamples() > maxSupportedBlockSize)
    {
        buffer.clear();
        return;
    }

    auto& combinedMidi = slot.processMidi;
    combinedMidi.clear();

    {
        const juce::ScopedLock sl(midiLock);
        if (auto pending = pendingLiveMidi.find(trackId); pending != pendingLiveMidi.end())
        {
            combinedMidi.addEvents(pending->second, 0, buffer.getNumSamples(), 0);
            pending->second.clear();
        }
    }

    // Pending All Notes Off from a seek must precede any new note at sample zero.
    combinedMidi.addEvents(midiMessages, 0, buffer.getNumSamples(), 0);
    if (buffer.getNumChannels() >= requiredChannels)
    {
        instance.processBlock(buffer, combinedMidi);
        const int outputChannels = instance.getTotalNumOutputChannels();
        if (outputChannels <= 0)
        {
            buffer.clear();
        }
        else if (outputChannels < buffer.getNumChannels())
        {
            for (int channel = outputChannels; channel < buffer.getNumChannels(); ++channel)
                buffer.copyFrom(channel, 0, buffer, outputChannels - 1, 0, buffer.getNumSamples());
        }
        return;
    }

    // Keep the device's channel layout unchanged. The wider scratch buffer is
    // prepared when the plugin or audio device starts; resize only if a driver
    // unexpectedly supplies a larger block than it advertised.
    if (slot.processBuffer.getNumChannels() < requiredChannels
        || slot.processBuffer.getNumSamples() < buffer.getNumSamples())
        slot.processBuffer.setSize(requiredChannels,
                                    (std::max)(buffer.getNumSamples(), slot.processBuffer.getNumSamples()));

    juce::AudioBuffer<float> pluginView(slot.processBuffer.getArrayOfWritePointers(),
                                        requiredChannels, buffer.getNumSamples());
    pluginView.clear();
    const int inputChannels = (std::min)(buffer.getNumChannels(), instance.getTotalNumInputChannels());
    for (int channel = 0; channel < inputChannels; ++channel)
        pluginView.copyFrom(channel, 0, buffer, channel, 0, buffer.getNumSamples());

    instance.processBlock(pluginView, combinedMidi);

    const int outputChannels = instance.getTotalNumOutputChannels();
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
    {
        if (outputChannels > 0)
            buffer.copyFrom(channel, 0, pluginView, (std::min)(channel, outputChannels - 1),
                            0, buffer.getNumSamples());
        else
            buffer.clear(channel, 0, buffer.getNumSamples());
    }
}

void VstHostManager::releaseResources()
{
    const juce::SpinLock::ScopedLockType sl(pluginLock);
    for (auto& [trackId, slot] : plugins)
        slot->instance->releaseResources();
}

void VstHostManager::sendMidiNoteOn(int trackId, int channel, int noteNumber, float velocity)
{
    const juce::ScopedLock sl(midiLock);
    pendingLiveMidi[trackId].addEvent(juce::MidiMessage::noteOn(channel, noteNumber, velocity), 0);
}

void VstHostManager::sendMidiNoteOff(int trackId, int channel, int noteNumber)
{
    const juce::ScopedLock sl(midiLock);
    pendingLiveMidi[trackId].addEvent(juce::MidiMessage::noteOff(channel, noteNumber), 0);
}

void VstHostManager::allNotesOff()
{
    const auto trackIds = getLoadedTrackIds();
    const juce::ScopedLock sl(midiLock);
    pendingLiveMidi.clear();
    for (int trackId : trackIds)
    {
        auto& pending = pendingLiveMidi[trackId];
        for (int ch = 1; ch <= 16; ++ch)
        {
            pending.addEvent(juce::MidiMessage::allNotesOff(ch), 0);
            pending.addEvent(juce::MidiMessage::allControllersOff(ch), 0);
            pending.addEvent(juce::MidiMessage::allSoundOff(ch), 0);
        }
    }
}

} // namespace Harmonizer
