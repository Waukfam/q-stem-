#include "WaveformView.h"
#include "Theme.h"

namespace
{

    juce::String formatTime (double seconds)
    {
        const auto total = juce::jmax (0, (int) seconds);
        return juce::String (total / 60) + ":" + juce::String (total % 60).paddedLeft ('0', 2);
    }
}

WaveformView::WaveformView() : waveColour (QStemTheme::accent)
{
    setTitle ("Waveform");
    setHelpText ("Click or drag to move the playback position.");
    setMouseCursor (juce::MouseCursor::IBeamCursor);
}

void WaveformView::setOverview (std::shared_ptr<const TrackSession::Overview> newOverview, double newLengthSeconds)
{
    if (newOverview == overview && juce::exactlyEqual (newLengthSeconds, lengthSeconds))
        return;

    overview = std::move (newOverview);
    lengthSeconds = newLengthSeconds;
    cachedPath.clear();
    repaint();
}

void WaveformView::setWaveColour (juce::Colour c)   { waveColour = c; repaint(); }
void WaveformView::setDimmed (bool d)               { if (d != dimmed) { dimmed = d; repaint(); } }
void WaveformView::setShowsRuler (bool r)           { showsRuler = r; cachedPath.clear(); repaint(); }

void WaveformView::setPlayheadSeconds (double seconds)
{
    if (juce::exactlyEqual (seconds, playheadSeconds))
        return;

    // Only repaint the strip between the old and new playhead positions.
    const auto oldX = secondsToX (playheadSeconds);
    playheadSeconds = seconds;
    const auto newX = secondsToX (playheadSeconds);

    const auto left  = (int) std::floor (juce::jmin (oldX, newX)) - 2;
    const auto right = (int) std::ceil  (juce::jmax (oldX, newX)) + 2;
    repaint (left, 0, right - left, getHeight());
}

float WaveformView::secondsToX (double seconds) const
{
    if (lengthSeconds <= 0.0)
        return 0.0f;
    return (float) (getWidth() * juce::jlimit (0.0, 1.0, seconds / lengthSeconds));
}

void WaveformView::rebuildPath()
{
    cachedPath.clear();

    if (overview == nullptr || overview->maxValues.empty() || getWidth() <= 0)
        return;

    const auto waveHeight = (float) (getHeight() - rulerSpace());
    const auto centreY = waveHeight * 0.5f;
    const auto halfHeight = waveHeight * 0.46f;
    const auto width = getWidth();
    const auto buckets = (int) overview->maxValues.size();

    // One min/max per pixel column: walk the top edge, then the bottom edge back.
    std::vector<float> top ((size_t) width), bottom ((size_t) width);

    for (int x = 0; x < width; ++x)
    {
        const auto b0 = (int) ((juce::int64) x * buckets / width);
        const auto b1 = juce::jmax (b0 + 1, (int) ((juce::int64) (x + 1) * buckets / width));

        auto hi = 0.0f, lo = 0.0f;
        for (int b = b0; b < b1 && b < buckets; ++b)
        {
            hi = juce::jmax (hi, overview->maxValues[(size_t) b]);
            lo = juce::jmin (lo, overview->minValues[(size_t) b]);
        }

        top[(size_t) x]    = centreY - hi * halfHeight;
        bottom[(size_t) x] = centreY - lo * halfHeight;
    }

    cachedPath.startNewSubPath (0.0f, top[0]);
    for (int x = 1; x < width; ++x)
        cachedPath.lineTo ((float) x, top[(size_t) x]);
    for (int x = width - 1; x >= 0; --x)
        cachedPath.lineTo ((float) x, bottom[(size_t) x]);
    cachedPath.closeSubPath();
}

void WaveformView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    const auto waveArea = bounds.withTrimmedBottom (rulerSpace());

    g.setColour (QStemTheme::panelRaised);
    g.fillRoundedRectangle (waveArea.toFloat(), 4.0f);

    if (overview == nullptr || lengthSeconds <= 0.0)
        return;

    if (cachedPath.isEmpty())
        rebuildPath();

    const auto playX = secondsToX (playheadSeconds);

    // Unplayed part
    const auto colour = dimmed ? QStemTheme::textSecondary.withAlpha (0.35f) : waveColour;
    g.setColour (colour.withAlpha (dimmed ? 0.25f : 0.45f));
    g.fillPath (cachedPath);

    // Played part, brighter
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (juce::Rectangle<float> (0.0f, 0.0f, playX, (float) waveArea.getHeight()).toNearestInt());
        g.setColour (colour);
        g.fillPath (cachedPath);
    }

    // Centre line
    g.setColour (QStemTheme::border);
    g.drawHorizontalLine (waveArea.getCentreY(), 0.0f, (float) getWidth());

    // Playhead
    g.setColour (QStemTheme::textPrimary);
    g.fillRect (juce::Rectangle<float> (playX - 1.0f, 0.0f, 2.0f, (float) waveArea.getHeight()));

    if (! showsRuler)
        return;

    // Time ruler: a label every 30 s (or 60 s for long tracks)
    const auto step = lengthSeconds > 480.0 ? 60.0 : 30.0;
    g.setFont (QStemTheme::font (11.0f));
    for (auto t = 0.0; t <= lengthSeconds; t += step)
    {
        const auto x = secondsToX (t);
        g.setColour (QStemTheme::border);
        g.drawVerticalLine (juce::roundToInt (x), (float) waveArea.getBottom(), (float) waveArea.getBottom() + 4.0f);
        g.setColour (QStemTheme::textSecondary);
        g.drawText (formatTime (t), juce::Rectangle<float> (x + 3.0f, (float) waveArea.getBottom() + 1.0f, 40.0f, (float) rulerSpace() - 1.0f),
                    juce::Justification::centredLeft, false);
    }
}

void WaveformView::seekTo (float x)
{
    if (lengthSeconds <= 0.0 || getWidth() <= 0 || ! onSeek)
        return;

    onSeek (lengthSeconds * juce::jlimit (0.0, 1.0, (double) x / getWidth()));
}

void WaveformView::mouseDown (const juce::MouseEvent& e)  { seekTo ((float) e.x); }
void WaveformView::mouseDrag (const juce::MouseEvent& e)  { seekTo ((float) e.x); }
