cmake_minimum_required(VERSION 3.22)

project(HarmonizerStudio VERSION 0.1.1 LANGUAGES C CXX)

# Ship a self-contained executable without installing a global VC++ runtime.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Explicit opt-in target for out-of-process scan crash regression checks.
if (WIN32)
    add_library(HarmonizerVstCrashProbe MODULE EXCLUDE_FROM_ALL src/audio/tests/CrashProbe.cpp)
    set_target_properties(HarmonizerVstCrashProbe PROPERTIES
        PREFIX "" SUFFIX ".vst3"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/vst-test-fixtures")
endif()

# Add JUCE from local third_party folder
add_subdirectory(third_party/JUCE)

juce_add_gui_app(HarmonizerStudio
    PRODUCT_NAME "Harmonizer Studio"
    COMPANY_NAME "Harmonizer Studio"
    BUNDLE_ID "studio.harmonizer.app"
    VERSION "${PROJECT_VERSION}"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/HarmonizerStudio.svg"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/HarmonizerStudio.svg"
)

if (TARGET HarmonizerStudio_rc_lib)
    # JUCE's resource rule tracks the icon but also reads the version from Info.txt.
    # Regenerate the Windows version resource when only the project version changes.
    get_target_property(juce_code_dir HarmonizerStudio JUCE_GENERATED_SOURCES_DIRECTORY)
    get_target_property(juce_info_file HarmonizerStudio JUCE_INFO_FILE)
    add_custom_command(OUTPUT "${juce_code_dir}/HarmonizerStudio_resources.rc"
        APPEND DEPENDS "${juce_info_file}")
endif()

target_sources(HarmonizerStudio PRIVATE
    src/main.cpp

    # Core Data & Undo
    src/core/ScaleDefinitions.h
    src/core/ScaleDefinitions.cpp
    src/core/TrackModel.h
    src/core/TrackModel.cpp
    src/core/TrackAnalysis.h
    src/core/TrackAnalysis.cpp
    src/core/KeyCommandManager.h
    src/core/KeyCommandManager.cpp
    src/core/MidiModel.h
    src/core/MidiModel.cpp
    src/core/UndoActions.h
    src/core/UndoActions.cpp
    src/core/UndoSelfTests.h
    src/core/TimelineSnapping.h
    src/core/ProjectFile.h
    src/core/ProjectFile.cpp
    src/core/ProjectSelfTests.h
    src/core/MidiRoundTripSelfTests.h
    src/core/TimelineAnalysisSelfTests.h
    src/core/PluginPersistence.h
    src/core/Localization.h
    src/core/Localization.cpp
    src/core/ModalFunctionEngine.h
    src/core/ModalFunctionEngine.cpp
    src/core/AppStateManager.h
    src/core/AppPaths.h
    src/core/AppPathsSelfTests.h
    src/core/SectionLayout.h
    src/core/GeneralSettings.h

    # Audio Engine & VST3 Host
    src/audio/BuiltinSynth.h
    src/audio/BuiltinSynth.cpp
    src/audio/VstHostManager.h
    src/audio/VstHostManager.cpp
    src/audio/VstSelfTests.h
    src/audio/AudioClipReader.h
    src/audio/AudioEngine.h
    src/audio/AudioEngine.cpp
    src/audio/ChannelStripMath.h
    src/audio/ChannelStripMathSelfTests.h

    # Core Analysis
    src/core/ModeAnalyzer.h
    src/core/ModeAnalyzer.cpp
    src/core/ModeAnalyzerSelfTests.h
    src/core/ChordClassifier.h
    src/core/ChordClassifier.cpp
    src/core/ChordTheorySelfTests.h
    src/core/ChordPlanAnalysis.h
    src/core/SecondaryDominant.h
    src/core/SecondaryDominant.cpp
    src/core/SecondaryDominantSelfTests.h
    src/core/QuickChordCatalog.h
    src/core/QuickChord.h
    src/core/QuickChord.cpp
    src/core/QuickChordSelfTests.h
    src/core/Reharmonizer.h
    src/core/Reharmonizer.cpp
    src/core/HarmonyGrouping.h
    src/core/ReharmonizerSelfTests.h
    src/core/ChordEditing.h
    src/core/ChordEditing.cpp
    src/core/ChordEditingSelfTests.h
    src/core/NoteEditOperations.h
    src/core/NoteEditOperations.cpp

    # UI Components
    src/ui/CubaseTheme.h
    src/ui/CubaseTheme.cpp
    src/ui/ChannelStripSlider.h
    src/ui/ChannelStripSlider.cpp
    src/ui/EventEditors.h
    src/ui/EventEditors.cpp
    src/ui/FloatingToolbox.h
    src/ui/FloatingToolbox.cpp
    src/ui/TimelineRuler.h
    src/ui/TimelineRuler.cpp
    src/ui/PianoKeyboardComponent.h
    src/ui/PianoKeyboardComponent.cpp
    src/ui/VelocityLaneComponent.h
    src/ui/VelocityLaneComponent.cpp
    src/ui/GlobalTrackOverviewLane.h
    src/ui/GlobalTrackOverviewLane.cpp
    src/ui/ArrangerHitTest.h
    src/ui/TrackArrangerComponent.h
    src/ui/TrackArrangerComponent.cpp
    src/ui/PianoRollComponent.h
    src/ui/PianoRollComponent.cpp
    src/ui/ChordPlacementGroup.h
    src/ui/ToolbarComponent.h
    src/ui/ToolbarComponent.cpp
    src/ui/TransportBar.h
    src/ui/TransportBar.cpp
    src/ui/InspectorComponent.h
    src/ui/InspectorComponent.cpp
    src/ui/SecondaryDominantAction.h
    src/ui/SecondaryDominantAction.cpp
    src/ui/PreferencesDialog.h
    src/ui/PreferencesDialog.cpp
    src/ui/MainComponent.h
    src/ui/MainComponent.cpp
)

target_include_directories(HarmonizerStudio PRIVATE
    src
)

target_compile_definitions(HarmonizerStudio PRIVATE
    JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}"
    JUCE_PLUGINHOST_VST3=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
)

if (WIN32)
    target_compile_definitions(HarmonizerStudio PRIVATE
        JUCE_WASAPI=1
        JUCE_DIRECTSOUND=1
        _UNICODE
        UNICODE
    )
endif()

if (MSVC)
    target_compile_options(HarmonizerStudio PRIVATE /utf-8 /MP)
endif()

target_link_libraries(HarmonizerStudio PRIVATE
    juce::juce_core
    juce::juce_cryptography
    juce::juce_events
    juce::juce_graphics
    juce::juce_data_structures
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_audio_basics
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_audio_utils
)
