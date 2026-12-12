#ifdef _WIN32
#include <windows.h>
#endif
#include <juce_gui_basics/juce_gui_basics.h>
#include "ui/MainComponent.h"
#include "ui/CubaseTheme.h"
#include "core/AppStateManager.h"
#include "core/AppPathsSelfTests.h"
#include "core/UndoSelfTests.h"
#include "core/ProjectSelfTests.h"
#include "core/SecondaryDominantSelfTests.h"
#include "core/ReharmonizerSelfTests.h"
#include "core/ChordEditingSelfTests.h"
#include "core/QuickChordSelfTests.h"
#include "core/ModeAnalyzerSelfTests.h"
#include "core/ChordTheorySelfTests.h"
#include "audio/ChannelStripMathSelfTests.h"
#include "audio/VstSelfTests.h"

namespace Harmonizer
{

// Out-of-process plugin probe: the main app spawns itself with --scan-plugin
// so a broken plugin can only terminate this disposable child, never the app.
static int runPluginFileScan(const juce::String& pluginFile, const juce::String& resultFile)
{
    juce::AudioPluginFormatManager formats;
    juce::addDefaultFormatsToManager(formats);

    juce::OwnedArray<juce::PluginDescription> found;
    for (int i = 0; i < formats.getNumFormats(); ++i)
    {
        auto* format = formats.getFormat(i);
        if (format != nullptr && format->fileMightContainThisPluginType(pluginFile))
            format->findAllTypesForFile(found, pluginFile);
    }

    juce::XmlElement root("ScanResult");
    root.setAttribute("found", found.size());
    root.setAttribute("path", pluginFile);
    for (auto* desc : found)
        if (desc != nullptr)
            root.addChildElement(desc->createXml().release());

    return juce::File(resultFile).replaceWithText(root.toString()) ? 0 : 2;
}

class MainWindow : public juce::DocumentWindow,
                   private juce::ComponentListener
{
public:
    MainWindow(juce::String name)
        : DocumentWindow(name,
                         CubaseTheme::bgDeep(),
                         DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar(true);

        auto* mc = new MainComponent();
        mainComp = mc;
        setContentOwned(mc, true);

        setResizable(true, true);
        setResizeLimits(1024, 500, 3840, 2160);

        // Restore window geometry from AppStateManager
        auto& st = AppStateManager::getInstance();
        if (st.mainWindowMaximized)
        {
            centreWithSize(st.mainWindowW, st.mainWindowH);
            setFullScreen(true);
        }
        else
        {
            setBounds(st.mainWindowX, st.mainWindowY, st.mainWindowW, st.mainWindowH);
            // Keep window on screen
            auto screens = juce::Desktop::getInstance().getDisplays().getTotalBounds(true);
            if (!screens.intersects(getBounds().reduced(50)))
                centreWithSize(st.mainWindowW, st.mainWindowH);
        }

        addComponentListener(this);
        setVisible(true);
    }

    ~MainWindow() override
    {
        removeComponentListener(this);
    }

    void closeButtonPressed() override
    {
        // In full-screen Key Editor view the close button exits the view, not the app
        if (mainComp && mainComp->handleWindowCloseRequest())
            return;

        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }

    void saveWindowState()
    {
        auto& st = AppStateManager::getInstance();
        st.mainWindowMaximized = isFullScreen();
        if (!isFullScreen())
        {
            st.mainWindowX = getX();
            st.mainWindowY = getY();
            st.mainWindowW = getWidth();
            st.mainWindowH = getHeight();
        }
    }

private:
    MainComponent* mainComp = nullptr;

    // ComponentListener — save on every move/resize so crash doesn't lose geometry
    void componentMovedOrResized(juce::Component&, bool, bool) override
    {
        saveWindowState();
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
};

class HarmonizerStudioApp : public juce::JUCEApplication
{
public:
    HarmonizerStudioApp() = default;

    const juce::String getApplicationName() override       { return "Harmonizer Studio"; }
    const juce::String getApplicationVersion() override    { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override
    {
        // The self-test and plugin-scan helper modes exit without creating a
        // window and must remain runnable while the editor is open.
        return isSelfTestCommandLine(getCommandLineParameters())
            || getCommandLineParameters().contains("--scan-plugin=");
    }

    void initialise(const juce::String& commandLine) override
    {
#if JUCE_WINDOWS
        applicationMutex = CreateMutexW(nullptr, FALSE, L"Local\\HarmonizerStudio.Application.23D07A9A");
#endif
        if (commandLine.contains("--scan-plugin="))
        {
            // Usage: --scan-plugin=<plugin file> --result=<xml output file>.
            // Quote characters differ between spawn paths; paths never contain
            // them, so strip them outright.
            const auto pluginFile = commandLine.fromFirstOccurrenceOf("--scan-plugin=", false, false)
                                        .upToFirstOccurrenceOf(" --result=", false, false)
                                        .removeCharacters("\"").trim();
            const auto resultFile = commandLine.fromFirstOccurrenceOf(" --result=", false, false)
                                        .removeCharacters("\"").trim();
            const int code = runPluginFileScan(pluginFile, resultFile);
            setApplicationReturnValue(code);
            quit();
            return;
        }

        if (isSelfTestCommandLine(commandLine))
        {
#if JUCE_WINDOWS
            const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
            if ((output == nullptr || output == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS))
            {
                FILE* fDummy = nullptr;
                freopen_s(&fDummy, "CONOUT$", "w", stdout);
                freopen_s(&fDummy, "CONOUT$", "w", stderr);
            }
#endif
            int code = commandLine.contains("--run-storage-tests") ? runStorageSelfTests(commandLine)
                : commandLine.contains("--run-vst-tests") ? runVstSelfTests(commandLine)
                : commandLine.contains("--run-chord-theory-tests") ? runChordTheorySelfTests()
                : commandLine.contains("--run-channel-strip-tests") ? runChannelStripMathSelfTests()
                : commandLine.contains("--run-theme-preset-tests") ? runThemePresetSelfTests()
                : commandLine.contains("--run-mode-colour-tests") ? runModeAnalyzerSelfTests()
                : commandLine.contains("--run-reharmonization-tests") ? runReharmonizerSelfTests()
                : commandLine.contains("--run-chord-editing-tests") ? runChordEditingSelfTests()
                : commandLine.contains("--run-quick-chord-tests") ? runQuickChordSelfTests()
                : commandLine.contains("--run-harmony-tests") ? runSecondaryDominantSelfTests()
                : commandLine.contains("--run-project-tests") ? runProjectSelfTests()
                : runUndoSystemSelfTests();
            setApplicationReturnValue(code);
            quit();
            return;
        }

        if (const auto storage = AppPaths::prepareDataDirectory(AppPaths::dataDirectory()); storage.failed())
        {
            juce::AlertWindow::showMessageBox(juce::AlertWindow::WarningIcon, getApplicationName(),
                storage.getErrorMessage() + (AppPaths::isPortable()
                    ? "\n\nMove the portable application folder to a writable location and try again."
                    : "\n\nCheck your profile folder permissions and try again."));
            setApplicationReturnValue(3);
            quit();
            return;
        }

        // Load persisted state before creating any UI
        AppStateManager::getInstance().load();

        theme = std::make_unique<CubaseTheme>();
        theme->updateLookAndFeelColours();
        juce::LookAndFeel::setDefaultLookAndFeel(theme.get());
        mainWindow = std::make_unique<MainWindow>(getApplicationName() + " - Cubase Edition");
    }

    void shutdown() override
    {
        if (mainWindow != nullptr)
        {
            mainWindow->saveWindowState();
            if (auto* mc = dynamic_cast<MainComponent*>(mainWindow->getContentComponent()))
                mc->collectAndSaveUIState();
        }
        mainWindow.reset();
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
        theme.reset();
#if JUCE_WINDOWS
        if (applicationMutex != nullptr) CloseHandle(applicationMutex);
        applicationMutex = nullptr;
#endif
    }

    void systemRequestedQuit() override
    {
        if (mainWindow != nullptr)
            if (auto* mc = dynamic_cast<MainComponent*>(mainWindow->getContentComponent()))
                if (!mc->confirmProjectReplacement()) return;
        quit();
    }

    void anotherInstanceStarted(const juce::String&) override
    {
        if (mainWindow != nullptr)
        {
            mainWindow->setVisible(true);
            mainWindow->toFront(true);
        }
    }

private:
    static bool isSelfTestCommandLine(const juce::String& commandLine)
    {
        return commandLine.contains("--run-storage-tests")
            || commandLine.contains("--run-vst-tests")
            || commandLine.contains("--run-undo-tests")
            || commandLine.contains("--run-channel-strip-tests")
            || commandLine.contains("--run-chord-theory-tests")
            || commandLine.contains("--run-theme-preset-tests")
            || commandLine.contains("--run-project-tests")
            || commandLine.contains("--run-harmony-tests")
            || commandLine.contains("--run-reharmonization-tests")
            || commandLine.contains("--run-chord-editing-tests")
            || commandLine.contains("--run-quick-chord-tests")
            || commandLine.contains("--run-mode-colour-tests");
    }

    std::unique_ptr<CubaseTheme> theme;
    std::unique_ptr<MainWindow> mainWindow;
#if JUCE_WINDOWS
    HANDLE applicationMutex = nullptr;
#endif
};

} // namespace Harmonizer

START_JUCE_APPLICATION(Harmonizer::HarmonizerStudioApp)
