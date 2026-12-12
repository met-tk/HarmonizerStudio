#pragma once

#include "ModeAnalyzer.h"
#include "ModalFunctionEngine.h"
#include "TrackModel.h"
#include <cmath>
#include <cstdio>
#include <algorithm>

namespace Harmonizer
{

inline int runModeAnalyzerSelfTests()
{
    const auto logFile = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                             .getSiblingFile("mode_colour_tests.log");
    logFile.deleteFile();
    int failures = 0;
    auto check = [&](const char* name, bool passed) {
        std::printf("[%s] %s\n", passed ? "PASS" : "FAIL", name);
        logFile.appendText(juce::String(passed ? "[PASS] " : "[FAIL] ") + name + "\n");
        if (!passed) ++failures;
    };
    auto note = [](int pitch) {
        NoteEvent result;
        result.pitch = pitch;
        result.startBeat = 0.0;
        result.lengthBeats = 1.0;
        result.velocity = 0.8f;
        return result;
    };

    const auto majorLayout = ScaleDefinitions::computeLayout(0, "Ionian (Natural Major)");
    auto preservesColourWhenSelected = [&](int pitch, ColoringMode mode,
                                            juce::Colour trackColour = juce::Colours::purple,
                                            juce::Colour clipColour = juce::Colours::orange) {
        const auto base = ScaleDefinitions::getNoteColor(majorLayout, pitch, mode, false,
                                                         trackColour, clipColour);
        const auto selected = ScaleDefinitions::getNoteColor(majorLayout, pitch, mode, true,
                                                             trackColour, clipColour);
        const float hueDistance = std::abs(base.getHue() - selected.getHue());
        return base != selected && selected.getPerceivedBrightness() > base.getPerceivedBrightness()
            && std::min(hueDistance, 1.0f - hueDistance) < 0.025f;
    };
    check("selected notes preserve scale-adaptive tonic, scale, and out-of-scale colours",
          preservesColourWhenSelected(60, ColoringMode::ScaleAdaptive)
          && preservesColourWhenSelected(62, ColoringMode::ScaleAdaptive)
          && preservesColourWhenSelected(61, ColoringMode::ScaleAdaptive)
          && ScaleDefinitions::getNoteColor(majorLayout, 60, ColoringMode::ScaleAdaptive, true)
              != ScaleDefinitions::getNoteColor(majorLayout, 61, ColoringMode::ScaleAdaptive, true));
    check("selected notes preserve function, uniform, track, and clip colour modes",
          preservesColourWhenSelected(60, ColoringMode::DegreeFunction)
          && preservesColourWhenSelected(65, ColoringMode::DegreeFunction)
          && preservesColourWhenSelected(67, ColoringMode::DegreeFunction)
          && preservesColourWhenSelected(60, ColoringMode::Uniform)
          && preservesColourWhenSelected(60, ColoringMode::TrackColor)
          && preservesColourWhenSelected(60, ColoringMode::ClipColor));
    check("IV, V, and VI retain distinct function colours",
          ScaleDefinitions::getNoteColor(majorLayout, 65, ColoringMode::DegreeFunction)
              == juce::Colour(0xff06b6d4)
          && ScaleDefinitions::getNoteColor(majorLayout, 67, ColoringMode::DegreeFunction)
              == juce::Colour(0xff0ea5e9)
          && ScaleDefinitions::getNoteColor(majorLayout, 69, ColoringMode::DegreeFunction)
              == juce::Colour(0xff10b981));

    const auto triad = ModeAnalyzer::analyzeSelection({ note(60), note(64), note(67) }, 48);
    check("C major triad has several exact modal possibilities",
          triad.distinctPitchClassCount == 3 && triad.exactMatchCount > 1);
    bool foundIonian = false;
    for (const auto& candidate : triad.topCandidates)
        if (candidate.tonicPc == 0 && candidate.scaleName.startsWithIgnoreCase("Ionian")
            && candidate.inScaleRatio == 100.0f)
            foundIonian = true;
    check("C Ionian appears as an exact candidate", foundIonian);

    const auto miyako = ModeAnalyzer::analyzeSelection(
        { note(60), note(61), note(65), note(67), note(68) }, 48);
    bool foundMiyako = false;
    for (const auto& candidate : miyako.topCandidates)
        if (candidate.tonicPc == 0 && candidate.scaleName == "Miyako-bushi"
            && candidate.inScaleRatio == 100.0f)
            foundMiyako = true;
    check("Chordior Miyako-bushi scale matches its five selected tones", foundMiyako);

    const auto singlePitch = ModeAnalyzer::analyzeSelection({ note(60), note(72) });
    check("octave doubles do not pretend to identify a mode",
          singlePitch.distinctPitchClassCount == 1 && singlePitch.topCandidates.empty());

    std::vector<NoteEvent> chromatic;
    for (int pitch = 60; pitch < 72; ++pitch)
        chromatic.push_back(note(pitch));
    const auto chromaticResult = ModeAnalyzer::analyzeSelection(chromatic, 5);
    check("chromatic selection reports partial matches without false exact hits",
          chromaticResult.exactMatchCount == 0
          && !chromaticResult.topCandidates.empty()
          && chromaticResult.topCandidates.front().inScaleRatio < 100.0f);

    const auto phrygian = ModeAnalyzer::analyzeSelection(
        { note(60), note(61), note(63), note(65), note(67), note(68), note(70) }, 5);
    check("characteristic flat second and tonic bass favour C Phrygian",
          !phrygian.topCandidates.empty()
          && phrygian.topCandidates.front().tonicPc == 0
          && phrygian.topCandidates.front().scaleName.startsWithIgnoreCase("Phrygian"));

    const auto noNotes = ModeAnalyzer::analyzeSelection({});
    check("empty selection produces no candidates", noNotes.topCandidates.empty());

    std::vector<NoteEvent> chronologicalNotes;
    for (int i = 0; i < 6; ++i)
    {
        auto n = note(60 + (i * 3) % 12);
        n.startBeat = (double)i;
        n.lengthBeats = 0.5 + (double)i * 0.25;
        chronologicalNotes.push_back(n);
    }
    auto reversedNotes = chronologicalNotes;
    std::reverse(reversedNotes.begin(), reversedNotes.end());
    const auto orderedTrack = ModeAnalyzer::analyze(chronologicalNotes, 3);
    const auto reversedTrack = ModeAnalyzer::analyze(reversedNotes, 3);
    check("whole-track analysis uses timeline order rather than clip storage order",
          !orderedTrack.topCandidates.empty() && !reversedTrack.topCandidates.empty()
          && orderedTrack.bestTonicPc == reversedTrack.bestTonicPc
          && orderedTrack.bestScale == reversedTrack.bestScale
          && std::abs(orderedTrack.confidence - reversedTrack.confidence) < 0.0001f);

    const bool addedInvalid = ScaleDefinitions::registerCustomScale("Extended Safety Test", { 0, 14, -1 },
                                          { "I", "II", "VII" });
    const auto custom = ModeAnalyzer::analyzeSelection({ note(60), note(62), note(71) });
    const auto customTrack = ModeAnalyzer::analyze({ note(60), note(62), note(71) }, 5);
    check("invalid custom intervals do not break subsequent analyses",
          !custom.topCandidates.empty() && !customTrack.topCandidates.empty());
    check("out-of-octave, unordered or repeated intervals are rejected without registering",
          !addedInvalid && !ScaleDefinitions::findScale("Extended Safety Test")
          && !ScaleDefinitions::registerCustomScale("Unordered", { 0, 5, 3 }, {})
          && !ScaleDefinitions::registerCustomScale("Duplicate", { 0, 4, 4 }, {})
          && !ScaleDefinitions::registerCustomScale("Rootless", { 1, 5 }, {}));

    std::vector<NoteEvent> stacked;
    for (const auto& triad : { std::array{ 60, 64, 67 }, std::array{ 65, 69, 72 }, std::array{ 67, 71, 74 } })
        for (int p : triad)
        {
            auto event = note(p);
            event.startBeat = (double)(stacked.size() / 3) * 2.0;
            stacked.push_back(event);
        }
    auto permuted = stacked;
    for (size_t i = 0; i < stacked.size(); i += 3)
        std::swap(permuted[i], permuted[i + 2]);
    const auto up = ModeAnalyzer::analyze(stacked, 192);
    const auto down = ModeAnalyzer::analyze(permuted, 192);
    check("simultaneous note order cannot change features, candidate scores or ranking",
          up.pitchDistribution == down.pitchDistribution && up.topCandidates.size() == 192
          && std::equal(up.topCandidates.begin(), up.topCandidates.end(),
                        down.topCandidates.begin(), down.topCandidates.end(), [](const auto& a, const auto& b) {
              return a.tonicPc == b.tonicPc && a.scaleName == b.scaleName
                  && a.combinedScore == b.combinedScore && a.inScaleRatio == b.inScaleRatio;
          }));
    TrackModel local;
    local.getTimeSignatureTrack()->getTimeSignatures() = { { 1, 0.0, 12.0, 3, 4 } };
    for (size_t i = 0; i < stacked.size(); ++i) stacked[i].startBeat = (double)(i / 3) * 3;
    check("whole-track metric weighting follows the actual local meter",
          ModeAnalyzer::analyze(stacked, 8, 4.0, &local).pitchDistribution
              == ModeAnalyzer::analyze(stacked, 8, 3.0).pitchDistribution);
    check("Locrian flat six descends a whole tone to flat five",
          ModalFunctionEngine::lookup("Locrian", 8).motionTendency == juce::String::fromUTF8(u8"下行全音至 ♭5"));
    check("major pentatonic does not label the omitted leading tone as a scale member",
          !ScaleDefinitions::computeLayout(0, "Major Pentatonic").isInScale(71)
          && ModalFunctionEngine::lookup("Major Pentatonic", 11).degree.contains(juce::String::fromUTF8(u8"调外")));
    check("unknown scales never substitute Ionian for degree-dependent analysis",
          !ScaleDefinitions::findScale("Missing mode")
          && !ScaleDefinitions::computeLayout(0, "Missing mode").isInScale(64)
          && ModalFunctionEngine::lookup("Missing mode", 4).degree == "--");

    const bool names = ScaleDefinitions::registerCustomScale("Major", { 0, 2, 3, 7, 9 }, {})
        && ScaleDefinitions::registerCustomScale("Dorian Study", { 0, 2, 3, 7, 9 }, {});
    const auto all = ModeAnalyzer::analyze(stacked, 256);
    const auto chosen = ModeAnalyzer::analyzeSelection({ note(60), note(63), note(69) }, 256);
    auto score = [](const AnalysisResult& result, const juce::String& name) {
        for (const auto& c : result.topCandidates)
            if (c.scaleName == name && c.tonicPc == 0) return c.combinedScore;
        return -1.0f;
    };
    check("custom scale names do not inherit unrelated key profiles or characteristic tones",
          names && score(all, "Major") >= 0 && score(all, "Major") == score(all, "Dorian Study")
          && score(chosen, "Major") >= 0 && score(chosen, "Major") == score(chosen, "Dorian Study"));
    ScaleDefinitions::replaceCustomScales({});
    return failures == 0 ? 0 : 1;
}

} // namespace Harmonizer
