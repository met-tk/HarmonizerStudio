#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <atomic>
#include <memory>

namespace Harmonizer
{
// JUCE's sequential read-ahead releases samples behind its cursor. Keep a
// small window at the loop/clip start so a backwards jump does not have to
// wait for disk. All reads after construction run on the same TimeSliceThread.
class AudioClipReader final : public juce::PositionableAudioSource, private juce::TimeSliceClient
{
public:
    AudioClipReader(std::unique_ptr<juce::AudioFormatReader> input, juce::TimeSliceThread& worker,
                    double clipSeconds, double cueSeconds)
        : thread(worker), reader(input.release(), true)
    {
        const bool shortFile = getTotalLength() <= readAheadFrames;
        const auto start = shortFile ? 0 : cueFrame(clipSeconds);
        prefix = readWindow(start, shortFile ? readAheadFrames : cueFrames);
        if (!shortFile || !prefix)
        {
            wanted.store(cueFrame(cueSeconds));
            if (wanted.load() != start) cue = readWindow(wanted.load(), cueFrames);
            stream = std::make_unique<juce::BufferingAudioSource>(&reader, thread, false, readAheadFrames, 2);
            thread.addTimeSliceClient(this);
        }
    }

    ~AudioClipReader() override
    {
        if (stream) thread.removeTimeSliceClient(this);
    }

    void setCueSeconds(double seconds)
    {
        if (!stream) return;
        const auto frame = cueFrame(seconds);
        if (wanted.exchange(frame) != frame) thread.moveToFrontOfQueue(this);
    }

    void prepareToPlay(int blockSize, double rate) override
    {
        if (stream) stream->prepareToPlay(blockSize, rate);
    }

    void releaseResources() override
    {
        if (stream) stream->releaseResources();
    }

    void setNextReadPosition(juce::int64 frame) override
    {
        position = frame;
        if (!stream) return;
        auto resumeAt = frame;
        {
            const juce::SpinLock::ScopedTryLockType guard(cueLock);
            if (const auto* window = windowAt(frame, guard.isLocked())) resumeAt = window->end();
        }
        // Start prefetching the continuation while the pinned samples play.
        stream->setNextReadPosition(resumeAt);
    }

    juce::int64 getNextReadPosition() const override { return position; }
    juce::int64 getTotalLength() const override { return reader.getTotalLength(); }
    bool isLooping() const override { return false; } // The sequencer owns loop boundaries.

    void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override
    {
        auto rest = info;
        juce::int64 resumeAt = -1;
        {
            const juce::SpinLock::ScopedTryLockType guard(cueLock);
            if (const auto* window = windowAt(position, guard.isLocked()))
            {
                const auto n = (int)std::min<juce::int64>(rest.numSamples, window->end() - position);
                for (int ch = 0; ch < rest.buffer->getNumChannels(); ++ch)
                    rest.buffer->copyFrom(ch, rest.startSample, window->data, std::min(ch, 1),
                                          (int)(position - window->start), n);
                resumeAt = window->end();
                position += n;
                rest.startSample += n;
                rest.numSamples -= n;
            }
        }
        if (stream && resumeAt >= 0 && stream->getNextReadPosition() != resumeAt)
            stream->setNextReadPosition(resumeAt);
        if (rest.numSamples <= 0) return;
        if (stream && position < getTotalLength())
        {
            if (stream->getNextReadPosition() != position) stream->setNextReadPosition(position);
            stream->getNextAudioBlock(rest);
        }
        else
            rest.clearActiveBufferRegion();
        position += rest.numSamples;
    }

private:
    static constexpr int readAheadFrames = 32768;
    static constexpr int cueFrames = 8192;

    struct Window
    {
        juce::int64 start;
        juce::AudioBuffer<float> data;
        juce::int64 end() const { return start + data.getNumSamples(); }
        bool contains(juce::int64 frame) const { return frame >= start && frame < end(); }
    };

    const Window* windowAt(juce::int64 frame, bool cueAvailable) const
    {
        if (cueAvailable && cue && cue->contains(frame)) return cue.get();
        return prefix && prefix->contains(frame) ? prefix.get() : nullptr;
    }

    juce::int64 cueFrame(double seconds) const
    {
        // Allow for conversion to device frames and back before resampling.
        const double frame = seconds * reader.getAudioFormatReader()->sampleRate;
        return (juce::int64)std::clamp(frame - 32.0, 0.0, (double)getTotalLength());
    }

    std::unique_ptr<Window> readWindow(juce::int64 start, int limit)
    {
        const int frames = (int)std::min<juce::int64>(limit, getTotalLength() - start);
        if (frames <= 0) return {};
        auto window = std::make_unique<Window>();
        window->start = start;
        window->data.setSize(2, frames);
        if (!reader.getAudioFormatReader()->read(&window->data, 0, frames, start, true, true)) return {};
        return window;
    }

    int useTimeSlice() override
    {
        const auto start = wanted.load();
        if ((!prefix || prefix->start != start) && (!cue || cue->start != start))
        {
            auto next = readWindow(start, cueFrames);
            if (next && wanted.load() == start)
            {
                const juce::SpinLock::ScopedLockType guard(cueLock);
                cue.swap(next);
            }
        }
        return wanted.load() == start ? 250 : 1;
    }

    juce::TimeSliceThread& thread;
    juce::AudioFormatReaderSource reader;
    std::unique_ptr<juce::BufferingAudioSource> stream;
    std::unique_ptr<Window> prefix, cue;
    juce::SpinLock cueLock;
    std::atomic<juce::int64> wanted { 0 };
    juce::int64 position = 0;
};
} // namespace Harmonizer
