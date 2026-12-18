#include "WaveformView.h"
#include "Theme.h"
#include "Separation/SeparationSafety.h"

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
    spectrogramImage = {};
    scaledSpectrogram = {};
    repaint();
}

void WaveformView::setMode (Mode newMode)
{
    if (newMode == mode)
        return;
    mode = newMode;
    setHelpText (mode == Mode::spectrogram ? "Spectrogram: time across, frequency up (log), level as colour. Click or drag to move the playback position."
                                           : "Click or drag to move the playback position.");
    repaint();
}

WaveformView::Mode WaveformView::getSavedMode()
{
    return SeparationSafety::getSetting ("viewMode", "waveform") == "spectrogram" ? Mode::spectrogram : Mode::waveform;
}

void WaveformView::saveMode (Mode m)
{
    SeparationSafety::setSetting ("viewMode", m == Mode::spectrogram ? "spectrogram" : "waveform");
}

juce::Colour WaveformView::spectrogramColour (float level) noexcept
{
    // RX-like heat map, perceptually increasing in brightness.
    struct Stop { float at; juce::uint32 argb; };
    static constexpr Stop stops[] = {
        { 0.00f, 0xff05050c }, { 0.22f, 0xff2a0b4f }, { 0.42f, 0xff6e1a7a },
        { 0.60f, 0xffc23b5a }, { 0.76f, 0xfff07a2a }, { 0.90f, 0xfffcd24a }, { 1.00f, 0xfffffbe6 },
    };
    level = juce::jlimit (0.0f, 1.0f, level);
    for (size_t i = 1; i < std::size (stops); ++i)
    {
        if (level <= stops[i].at)
        {
            const auto t = (level - stops[i - 1].at) / (stops[i].at - stops[i - 1].at);
            return juce::Colour (stops[i - 1].argb).interpolatedWith (juce::Colour (stops[i].argb), t);
        }
    }
    return juce::Colour (stops[std::size (stops) - 1].argb);
}

void WaveformView::rebuildSpectrogramImage()
{
    spectrogramImage = {};
    if (overview == nullptr || overview->spectrogram == nullptr || overview->spectrogram->columns <= 0)
        return;

    const auto& s = *overview->spectrogram;
    // Show 90 dB below the loudest cell (at most down to -110 dBFS).
    const auto top = s.peakDb;
    const auto range = 90.0f;
    juce::Image image (juce::Image::RGB, s.columns, s.rows, false);
    juce::Image::BitmapData pixels (image, juce::Image::BitmapData::writeOnly);
    for (int r = 0; r < s.rows; ++r)
    {
        const auto y = s.rows - 1 - r;   // low frequencies at the bottom
        for (int c = 0; c < s.columns; ++c)
        {
            const auto level = (s.at (r, c) - (top - range)) / range;
            pixels.setPixelColour (c, y, spectrogramColour (level));
        }
    }
    spectrogramImage = image;
}

void WaveformView::paintSpectrogram (juce::Graphics& g, juce::Rectangle<int> area, float playX)
{
    if (! spectrogramImage.isValid())
        rebuildSpectrogramImage();

    if (! spectrogramImage.isValid())
    {
        g.setColour (QStemTheme::textSecondary);
        g.setFont (QStemTheme::font (12.0f));
        g.drawText ("No spectrogram", area, juce::Justification::centred);
        return;
    }

    if (scaledSpectrogram.getWidth() != area.getWidth() || scaledSpectrogram.getHeight() != area.getHeight())
        scaledSpectrogram = spectrogramImage.rescaled (juce::jmax (1, area.getWidth()), juce::jmax (1, area.getHeight()),
                                                        juce::Graphics::highResamplingQuality);
    g.setOpacity (dimmed ? 0.3f : 1.0f);
    g.drawImageAt (scaledSpectrogram, area.getX(), area.getY());
    g.setOpacity (1.0f);

    // Frequency labels (main view only)
    if (showsRuler && area.getHeight() > 60)
    {
        const auto& s = *overview->spectrogram;
        g.setFont (QStemTheme::font (10.0f));
        for (const auto hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        {
            if (hz >= s.maxHz)
                continue;
            const auto row = s.rowOfFrequency (hz) + 0.5f;
            const auto y = (float) area.getBottom() - row / (float) s.rows * (float) area.getHeight();
            g.setColour (juce::Colours::white.withAlpha (0.25f));
            g.drawHorizontalLine (juce::roundToInt (y), (float) area.getX(), (float) area.getX() + 6.0f);
            g.setColour (juce::Colours::white.withAlpha (0.7f));
            const auto text = hz >= 1000.0f ? juce::String (hz / 1000.0f, 0) + "k" : juce::String ((int) hz);
            g.drawText (text, juce::Rectangle<float> ((float) area.getX() + 8.0f, y - 6.0f, 36.0f, 12.0f),
                        juce::Justification::centredLeft, false);
        }
    }

    // Playhead
    g.setColour (juce::Colours::white.withAlpha (0.9f));
    g.fillRect (juce::Rectangle<float> (playX - 1.0f, (float) area.getY(), 2.0f, (float) area.getHeight()));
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

    const auto playX = secondsToX (playheadSeconds);

    if (mode == Mode::spectrogram)
    {
        paintSpectrogram (g, waveArea, playX);
    }
    else
    {
        if (cachedPath.isEmpty())
            rebuildPath();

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
    }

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
