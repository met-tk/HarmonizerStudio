#pragma once

#include <juce_core/juce_core.h>

namespace Harmonizer
{

class AppPaths
{
public:
    static bool isPortable()
    {
        return executableDirectory().getChildFile("portable.flag").existsAsFile();
    }

    static juce::File dataDirectory()
    {
        if (testDirectory != juce::File())
            return testDirectory;
        return resolveDataDirectory(executableDirectory(),
            juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory));
    }

    static juce::File resolveDataDirectory(const juce::File& executableDir,
                                          const juce::File& userApplicationDataDir)
    {
        return executableDir.getChildFile("portable.flag").existsAsFile()
            ? executableDir.getChildFile("Data")
            : userApplicationDataDir.getChildFile("HarmonizerStudio");
    }

    static juce::Result prepareDataDirectory(const juce::File& directory)
    {
        if (const auto result = directory.createDirectory(); result.failed())
            return juce::Result::fail("Cannot create the application data folder: "
                + directory.getFullPathName());

        juce::TemporaryFile probe(directory.getChildFile("storage-write-check.tmp"));
        if (!probe.getFile().replaceWithText("Harmonizer Studio storage check")
            || !probe.getFile().deleteFile())
            return juce::Result::fail("The application data folder is not writable: "
                + directory.getFullPathName());
        return juce::Result::ok();
    }

    // Command-line tests select their sandbox before constructing settings objects.
    class ScopedTestDirectory
    {
    public:
        explicit ScopedTestDirectory(const juce::File& directory) : previous(testDirectory)
        {
            testDirectory = directory;
        }
        ~ScopedTestDirectory() { testDirectory = previous; }

    private:
        juce::File previous;
        JUCE_DECLARE_NON_COPYABLE(ScopedTestDirectory)
    };

private:
    static juce::File executableDirectory()
    {
        return juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    }

    inline static juce::File testDirectory;
};

} // namespace Harmonizer
