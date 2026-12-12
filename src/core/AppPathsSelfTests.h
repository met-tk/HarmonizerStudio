#pragma once

#include "AppPaths.h"
#include "AppStateManager.h"
#include "GeneralSettings.h"
#include "KeyCommandManager.h"
#include "Localization.h"
#include "../audio/VstHostManager.h"
#include "../ui/CubaseTheme.h"
#include <cstdio>

namespace Harmonizer
{

inline int runStorageSelfTests(const juce::String& commandLine)
{
    juce::String rootPath, expectedMode;
    for (auto token : juce::StringArray::fromTokens(commandLine, true))
    {
        token = token.unquoted();
        if (token.startsWith("--storage-test-root="))
            rootPath = token.fromFirstOccurrenceOf("=", false, false).unquoted();
        if (token.startsWith("--expect-storage-mode="))
            expectedMode = token.fromFirstOccurrenceOf("=", false, false).unquoted();
    }
    if (!juce::File::isAbsolutePath(rootPath))
    {
        std::fprintf(stderr, "Storage tests require --storage-test-root=<absolute new directory>.\n");
        return 2;
    }
    const juce::File sandbox(rootPath);
    if (sandbox.exists() || !sandbox.getParentDirectory().isDirectory())
    {
        std::fprintf(stderr, "The test directory must not exist and its parent must exist.\n");
        return 2;
    }
    if (sandbox.createDirectory().failed()) return 2;
    const juce::ScopeGuard cleanup { [&] { sandbox.deleteRecursively(); } };

    int failures = 0;
    const auto check = [&](const char* name, bool passed) {
        std::printf("[%s] %s\n", passed ? "PASS" : "FAIL", name);
        if (!passed) ++failures;
    };
    const auto liveDirectory = AppPaths::dataDirectory();
    const auto actualMode = AppPaths::isPortable() ? "portable" : "installed";
    std::printf("Storage mode: %s\nData directory: %s\n", actualMode,
        liveDirectory.getFullPathName().toRawUTF8());
    check("packaged storage mode", expectedMode.isEmpty() || expectedMode == actualMode);

    const auto exe = sandbox.getChildFile("Application");
    const auto userData = sandbox.getChildFile("UserAppData");
    check("create fake executable directory", exe.createDirectory().wasOk());
    check("installed mode uses its existing profile location",
        AppPaths::resolveDataDirectory(exe, userData) == userData.getChildFile("HarmonizerStudio"));
    const auto marker = exe.getChildFile("portable.flag");
    check("create portable marker", marker.replaceWithText("portable\n"));
    const auto portableData = exe.getChildFile("Data");
    check("portable marker selects adjacent Data", AppPaths::resolveDataDirectory(exe, userData) == portableData);
    check("create a blocked portable Data path", portableData.replaceWithText("not a directory"));
    check("blocked portable Data fails without fallback", AppPaths::prepareDataDirectory(portableData).failed()
        && !userData.exists());
    check("remove blocked path", portableData.deleteFile());
    check("portable Data supports durable writes", AppPaths::prepareDataDirectory(portableData).wasOk());
    check("write permission probe cleans up", portableData.getNumberOfChildFiles(juce::File::findFiles) == 0);

    {
        AppPaths::ScopedTestDirectory isolated(portableData);
        GeneralSettings::getInstance().saveConfig();
        Localization::getInstance().saveConfig();
        KeyCommandManager::getInstance().saveConfig();
        AppStateManager::getInstance().save();
        check("theme config saves", CubaseTheme::saveThemeConfig());
        VstHostManager host;
        host.saveConfig();
        host.debugLog("isolated storage self-test");
        for (const auto* name : { "general_settings.xml", "language_settings.xml", "key_commands.xml",
                                 "ui_state.xml", "theme_settings.xml", "vst_paths.xml", "vst_plugins.xml" })
            check(name, juce::parseXML(portableData.getChildFile(name)) != nullptr);
        check("diagnostic log stays inside the selected profile", portableData.getChildFile("load_debug.log").existsAsFile());
        check("workspace and drag export use the selected profile", AppStateManager::getAppDataDir() == portableData);
    }
    check("test override restores actual package path", AppPaths::dataDirectory() == liveDirectory);
    check("portable writes never create a roaming profile", !userData.exists());
    check("test sandbox is fully removed", sandbox.deleteRecursively() && !sandbox.exists());
    std::printf("Storage test failures: %d\n", failures);
    return failures == 0 ? 0 : 1;
}

} // namespace Harmonizer
