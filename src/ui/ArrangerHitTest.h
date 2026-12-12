#pragma once

#include "../core/TrackModel.h"
#include <algorithm>
#include <cmath>

namespace Harmonizer::ArrangerHitTest
{
// Blocks are painted in vector order. A shared edge belongs to the next
// block, and a click on overlapping blocks belongs to the one on top.
template <typename Event>
int block(const std::vector<Event>& events, double beat)
{
    for (int i = (int)events.size() - 1; i >= 0; --i)
    {
        const auto& event = events[(size_t)i];
        if (beat >= event.startBeat && beat < event.startBeat + event.lengthBeats)
            return i;
    }
    return -1;
}

inline int tempo(const std::vector<TempoEvent>& events, double beat)
{
    int nearest = -1;
    double distance = 1.0;
    for (int i = 0; i < (int)events.size(); ++i)
    {
        const auto delta = std::abs(events[(size_t)i].startBeat - beat);
        if (delta <= distance)
        {
            nearest = i;
            distance = delta;
        }
    }
    return nearest;
}

// A popup outlives the hit test. Never delete a replacement at the old
// index, or multiple items in an old project with ambiguous identifiers.
template <typename Event, typename Id>
bool eraseOne(std::vector<Event>& events, const Id& id)
{
    const auto matches = [&id](const Event& event) { return event.id == id; };
    auto it = std::find_if(events.begin(), events.end(), matches);
    if (it == events.end() || std::find_if(it + 1, events.end(), matches) != events.end())
        return false;
    events.erase(it);
    return true;
}

// Drawing and picking use identical vertical slots. Lay out a copy so even
// repainting an unsorted legacy project cannot reorder its stored events.
struct MarkerLayout
{
    std::vector<MarkerEvent> markers;
    std::vector<int> counts;

    explicit MarkerLayout(const std::vector<MarkerEvent>& source)
        : markers(source), counts(source.size())
    {
        TrackModel::computeMarkerStackLayers(markers);
        for (size_t first = 0; first < markers.size();)
        {
            size_t end = first + 1;
            double right = markers[first].startBeat + markers[first].lengthBeats;
            int layers = markers[first].stackLayer + 1;
            while (end < markers.size() && markers[end].startBeat < right - 0.001)
            {
                const auto& next = markers[end++];
                right = std::max(right, next.startBeat + next.lengthBeats);
                layers = std::max(layers, next.stackLayer + 1);
            }
            std::fill(counts.begin() + first, counts.begin() + end, layers);
            first = end;
        }
    }

    juce::Range<float> slot(size_t i, int height) const
    {
        const float step = (height - 6.0f) / counts[i];
        const float y = 4.0f + markers[i].stackLayer * step;
        return { y, y + step - std::min(3.0f, step * 0.25f) };
    }

    const MarkerEvent* hit(double beat, float localY, int height, double margin = 0.0) const
    {
        const MarkerEvent* nearEdge = nullptr;
        for (size_t i = 0; i < markers.size(); ++i)
        {
            const auto& marker = markers[i];
            if (!slot(i, height).contains(localY)) continue;
            if (beat >= marker.startBeat && beat < marker.startBeat + marker.lengthBeats)
                return &marker;
            if (margin > 0.0 && beat >= marker.startBeat - margin
                && beat <= marker.startBeat + marker.lengthBeats + margin)
                nearEdge = &marker;
        }
        return nearEdge;
    }
};
} // namespace Harmonizer::ArrangerHitTest
