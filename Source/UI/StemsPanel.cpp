#include "StemsPanel.h"
#include "QStemLookAndFeel.h"
#include "Theme.h"
#include "Separation/SeparationSafety.h"

using namespace QStemTheme;
using SepStage = TrackSession::Separation::Stage;

namespace
{
    int idForProcessor (SeparationSafety::Processor p)
    {
        switch (p)
        {
            case SeparationSafety::Processor::cpuFull:  return 1;
            case SeparationSafety::Processor::cpuLight: return 2;
            case SeparationSafety::Processor::gpu:      return 3;
        }
        return 1;
    }

    SeparationSafety::Processor processorForId (int id)
    {
        return id == 3 ? SeparationSafety::Processor::gpu
             : id == 2 ? SeparationSafety::Processor::cpuLight
                       : SeparationSafety::Processor::cpuFull;
    }
}

namespace
{
    constexpr int headerHeight = 44;
    constexpr int laneGap = 6;
    constexpr int labelWidth = 74;
    constexpr int handleWidth = 92;
}

//==============================================================================
StemsPanel::DragHandle::DragHandle (juce::String l, juce::String tooltipText) : label (std::move (l))
{
    setTitle (label);
    setHelpText (tooltipText);
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    setRepaintsOnMouseActivity (true);
}

void StemsPanel::DragHandle::paint (juce::Graphics& g)
{
    const auto active = isEnabled() && ! files.isEmpty();
    auto r = getLocalBounds().toFloat().reduced (0.5f);

    g.setColour (active && isMouseOver() ? panelRaised.brighter (0.08f) : panelRaised);
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour (active ? border.brighter (0.4f) : border);
    g.drawRoundedRectangle (r, 5.0f, 1.0f);

    // Grip dots
    auto grip = getLocalBounds().removeFromLeft (22).toFloat().withSizeKeepingCentre (8.0f, 14.0f);
    g.setColour (active ? textPrimary : textSecondary.withAlpha (0.5f));
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 2; ++col)
            g.fillEllipse (grip.getX() + (float) col * 5.0f, grip.getY() + (float) row * 5.5f, 3.0f, 3.0f);

    g.setFont (font (13.0f));
    g.setColour (active ? textPrimary : textSecondary.withAlpha (0.6f));
    g.drawText (label, getLocalBounds().withTrimmedLeft (24).withTrimmedRight (6), juce::Justification::centredLeft, true);
}

void StemsPanel::DragHandle::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || files.isEmpty() || e.getDistanceFromDragStart() < 6)
        return;

    juce::StringArray paths;
    for (const auto& f : files)
        if (f.existsAsFile())
            paths.add (f.getFullPathName());

    if (paths.isEmpty())
        return;

    dragging = true;
    // Hands the files to Windows' drag and drop, exactly like dragging them
    // from Explorer, so any DAW or folder can take them. Never moves them.
    juce::DragAndDropContainer::performExternalDragDropOfFiles (paths, false, this, [safe = juce::Component::SafePointer<DragHandle> (this)]
    {
        if (safe != nullptr)
            safe->dragging = false;
    });
}

//==============================================================================
StemsPanel::StemsPanel (TrackSession& s) : session (s)
{
    setTitle ("Stems");

    QStemLookAndFeel::makePrimary (separateButton);
    separateButton.setTooltip ("Split the track into vocals, drums, bass and other. "
                               "Stems are saved as WAV files in Desktop\\Q Stem.");
    separateButton.onClick = [this] { session.startSeparation(); };
    addAndMakeVisible (separateButton);

    cancelButton.onClick = [this] { session.cancelSeparation(); };
    addChildComponent (cancelButton);

    folderButton.setTooltip ("Show the saved stem files in Explorer");
    folderButton.onClick = [this]
    {
        const auto& sep = session.getSeparation();
        if (! sep.files.isEmpty() && sep.files.getFirst().existsAsFile())
            sep.files.getFirst().revealToUser();
        else if (sep.folder.isDirectory())
            sep.folder.revealToUser();
    };
    addChildComponent (folderButton);

    processorBox.setTitle ("Processor");
    processorBox.addItem ("CPU (full)",  idForProcessor (SeparationSafety::Processor::cpuFull));
    processorBox.addItem ("CPU (light)", idForProcessor (SeparationSafety::Processor::cpuLight));
    processorBox.addItem ("GPU (fast)",  idForProcessor (SeparationSafety::Processor::gpu));
    processorBox.setTooltip ("CPU (full): all your processor cores. Fastest safe choice.\n"
                             "CPU (light): half the cores, so a DAW playing at the same time stays smooth.\n"
                             "GPU (fast): the graphics card. Needs a power supply that can handle it at full load. "
                             "If a GPU run ever stops your PC, Q Stem switches back to CPU by itself.");
    processorBox.setSelectedId (idForProcessor (SeparationSafety::getProcessor()), juce::dontSendNotification);
    processorBox.onChange = [this]
    {
        const auto chosen = processorForId (processorBox.getSelectedId());

        if (chosen == SeparationSafety::Processor::gpu && SeparationSafety::gpuHasFailedBefore())
        {
            // The GPU has restarted this PC before: make that a deliberate choice.
            auto options = juce::MessageBoxOptions()
                               .withIconType (juce::MessageBoxIconType::WarningIcon)
                               .withTitle ("Use the graphics card?")
                               .withMessage ("A GPU run has restarted this PC before (most likely the power supply "
                                             "couldn't handle the graphics card at full load).\n\n"
                                             "Only switch to GPU if the power supply has been upgraded. "
                                             "Save your work in other programs first.")
                               .withButton ("Use GPU", 1)
                               .withButton ("Stay on CPU", 0)
                               .withAssociatedComponent (this);

            juce::AlertWindow::showAsync (options, [safe = juce::Component::SafePointer<StemsPanel> (this)] (int button)
            {
                if (safe == nullptr)
                    return;
                if (button == 1)
                    SeparationSafety::setProcessor (SeparationSafety::Processor::gpu);
                safe->refresh();   // re-reads the setting: back to CPU if cancelled
            });
            return;
        }

        SeparationSafety::setProcessor (chosen);
        SeparationSafety::clearCrashNotice();
        refresh();
    };
    addAndMakeVisible (processorBox);

    logButton.setTooltip ("Show the separation log (send it to AL when something goes wrong)");
    logButton.onClick = []
    {
        using namespace SeparationSafety;
        if (! getCrashNotice().isEmpty() && crashLogFile().existsAsFile())
            crashLogFile().revealToUser();
        else if (logFile().existsAsFile())
            logFile().revealToUser();
        else
        {
            logFolder().createDirectory();
            logFolder().revealToUser();
        }
    };
    addAndMakeVisible (logButton);

    dragAll.setTooltip (dragAll.getHelpText());
    addChildComponent (dragAll);

    struct Def { const char* name; const char* title; juce::Colour colour; };
    const Def defs[] = { { "vocals", "Vocals", stemVocals }, { "drums", "Drums", stemDrums },
                         { "bass",   "Bass",   stemBass   }, { "other", "Other", stemOther } };

    for (size_t i = 0; i < lanes.size(); ++i)
    {
        auto& lane = lanes[i];
        lane.name   = defs[i].name;
        lane.title  = defs[i].title;
        lane.colour = defs[i].colour;

        lane.mute.setClickingTogglesState (true);
        lane.mute.getProperties().set ("onFill", (juce::int64) warn.getARGB());
        lane.mute.setColour (juce::TextButton::textColourOnId, background);
        lane.mute.setTitle ("Mute " + lane.title);
        lane.mute.setTooltip ("Mute " + lane.title + " in the preview");
        lane.mute.onClick = [this, &lane]
        {
            const auto index = sessionIndexOf (lane);
            if (index >= 0)
                session.setStemMuted (index, lane.mute.getToggleState());
        };

        lane.solo.setClickingTogglesState (true);
        lane.solo.getProperties().set ("onFill", (juce::int64) accent.getARGB());
        lane.solo.setColour (juce::TextButton::textColourOnId, background);
        lane.solo.setTitle ("Solo " + lane.title);
        lane.solo.setTooltip ("Solo " + lane.title + " in the preview");
        lane.solo.onClick = [this, &lane]
        {
            const auto index = sessionIndexOf (lane);
            if (index >= 0)
                session.setStemSoloed (index, lane.solo.getToggleState());
        };

        lane.wave.setWaveColour (lane.colour);
        lane.wave.setShowsRuler (false);
        lane.wave.setTitle (lane.title + " waveform");
        lane.wave.onSeek = [this] (double seconds) { session.setPositionSeconds (seconds); };

        lane.handle = std::make_unique<DragHandle> ("Drag " + lane.title,
                                                    "Drag the " + lane.title + " stem into a Studio Pro track or a folder");
        lane.handle->setTooltip (lane.handle->getHelpText());

        addAndMakeVisible (lane.mute);
        addAndMakeVisible (lane.solo);
        addChildComponent (lane.wave);
        addAndMakeVisible (*lane.handle);
    }

    refresh();
}

StemsPanel::~StemsPanel() = default;

int StemsPanel::sessionIndexOf (const Lane& lane) const
{
    return session.getSeparation().names.indexOf (lane.name);
}

void StemsPanel::refresh()
{
    const auto& sep = session.getSeparation();
    const auto& state = session.getState();
    const auto hasTrack = state.overview != nullptr;
    const auto running = sep.isRunning();
    const auto hasStems = sep.hasStems();

    separateButton.setEnabled (hasTrack && ! running);
    processorBox.setEnabled (! running);
    if (! running)
    {
        // Another Q Stem (or a crash check) may have changed the shared setting.
        processorBox.setSelectedId (idForProcessor (SeparationSafety::getProcessor()), juce::dontSendNotification);
        crashNotice = SeparationSafety::getCrashNotice();
    }
    separateButton.setButtonText (hasStems ? "Separate again" : "Separate stems");
    cancelButton.setVisible (running);
    folderButton.setVisible (hasStems);
    dragAll.setVisible (hasStems);
    dragAll.files = hasStems ? sep.files : juce::Array<juce::File>();

    for (auto& lane : lanes)
    {
        const auto index = sessionIndexOf (lane);
        const auto available = hasStems && index >= 0 && index < sep.files.size()
                               && index < (int) sep.overviews.size();

        lane.mute.setEnabled (available);
        lane.solo.setEnabled (available);
        lane.mute.setToggleState (available && session.isStemMuted (index), juce::dontSendNotification);
        lane.solo.setToggleState (available && session.isStemSoloed (index), juce::dontSendNotification);

        lane.handle->setEnabled (available);
        lane.handle->files.clear();
        if (available)
            lane.handle->files.add (sep.files[index]);

        lane.wave.setVisible (available);
        if (available)
            lane.wave.setOverview (sep.overviews[(size_t) index], state.lengthSeconds);
    }

    // What you hear: with any stem soloed, unsoloed stems are dimmed;
    // otherwise muted ones are.
    bool anySolo = false;
    for (auto& lane : lanes)
        anySolo = anySolo || lane.solo.getToggleState();
    for (auto& lane : lanes)
        lane.wave.setDimmed (anySolo ? ! lane.solo.getToggleState() : lane.mute.getToggleState());

    // Full details on hover (the status line may be cut short).
    juce::String tip;
    if (crashNotice.isNotEmpty())
        tip << crashNotice << "\n";
    if (sep.gpuNote.isNotEmpty())
        tip << "GPU unavailable: " << sep.gpuNote << "\n";
    if (hasStems)
        tip << "Stems saved in " << sep.folder.getFullPathName()
            << (sep.savedAsFloat ? "\n32-bit float WAV, because a stem peaks above 0 dBFS (nothing is clipped)."
                                 : "\n24-bit WAV, same sample rate and length as the original.");
    setTooltip (tip.trim());

    resized();
    repaint();
}

void StemsPanel::setPlayheadSeconds (double seconds)
{
    for (auto& lane : lanes)
        if (lane.wave.isVisible())
            lane.wave.setPlayheadSeconds (seconds);
}

juce::String StemsPanel::statusText() const
{
    const auto& sep = session.getSeparation();
    const auto& state = session.getState();

    switch (sep.stage)
    {
        case SepStage::loadingModel:
            return "Loading the separation model" + juce::String (sep.device.isNotEmpty() ? " on " + sep.device : juce::String()) + "...";
        case SepStage::separating:
        {
            auto text = "Separating on " + sep.device + (sep.gpuNote.isNotEmpty() ? " (GPU unavailable)" : "")
                        + "...  " + juce::String (juce::roundToInt (sep.progress * 100.0f)) + "%";

            // Time left, once there's enough to go on (a few segments in).
            if (sep.progress >= 0.05f && sep.startedMs > 0.0)
            {
                const auto elapsed = (juce::Time::getMillisecondCounterHiRes() - sep.startedMs) / 1000.0;
                const auto left = juce::roundToInt (elapsed * (1.0 - sep.progress) / sep.progress);
                text << "  ·  about " << (left >= 60 ? juce::String (left / 60) + ":" + juce::String (left % 60).paddedLeft ('0', 2)
                                                     : juce::String (juce::jmax (1, left)) + " s")
                     << " left";
            }
            return text;
        }
        case SepStage::saving:
            return "Saving stems...";
        case SepStage::done:
        {
            auto text = "Done in " + juce::String (sep.seconds, 1) + " s on " + sep.device
                        + (sep.gpuNote.isNotEmpty() ? " (GPU unavailable)" : "") + ".  Saved in "
                        + sep.folder.getParentDirectory().getFileName() + juce::File::getSeparatorString()
                        + sep.folder.getFileName();
            if (sep.savedAsFloat)
                text << " as 32-bit float";
            return text;
        }
        case SepStage::failed:    return sep.error;
        case SepStage::cancelled: return "Separation cancelled.";
        case SepStage::none:      break;
    }

    if (crashNotice.isNotEmpty())
        return crashNotice;

    return state.overview != nullptr ? juce::String ("Split this track into vocals, drums, bass and other.")
                                     : juce::String ("Load a track to separate it into stems.");
}

//==============================================================================
void StemsPanel::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (bounds, cornerRadius);
    g.setColour (border);
    g.drawRoundedRectangle (bounds.reduced (0.5f), cornerRadius, 1.0f);

    // Header: title + status
    {
        auto area = headerArea;
        g.setColour (textPrimary);
        g.setFont (font (16.0f, true));
        g.drawText ("Stems", area.removeFromLeft (70), juce::Justification::centredLeft);

        const auto& sep = session.getSeparation();
        g.setFont (font (13.5f));
        const auto showingNotice = crashNotice.isNotEmpty() && (sep.stage == SepStage::none || sep.stage == SepStage::failed
                                                                || sep.stage == SepStage::cancelled);
        g.setColour (sep.stage == SepStage::failed ? clip
                     : showingNotice ? warn
                     : (sep.stage == SepStage::done ? textPrimary : textSecondary));
        g.drawText (statusText(), statusArea, juce::Justification::centredLeft, true);

        if (sep.isRunning())
        {
            const auto bar = progressArea.toFloat();
            g.setColour (panelRaised);
            g.fillRoundedRectangle (bar, 2.0f);
            g.setColour (accent);
            const auto fraction = sep.stage == SepStage::separating ? sep.progress : (sep.stage == SepStage::saving ? 1.0f : 0.0f);
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, fraction)), 2.0f);
        }
    }

    // Lane labels, plus an empty lane background before separation
    for (const auto& lane : lanes)
    {
        auto label = lane.labelArea;
        g.setColour (lane.colour);
        g.fillRoundedRectangle (label.removeFromLeft (4).toFloat(), 2.0f);
        label.removeFromLeft (8);
        g.setColour (lane.wave.isVisible() ? textPrimary : textSecondary);
        g.setFont (font (14.0f, true));
        g.drawText (lane.title, label, juce::Justification::centredLeft);

        if (! lane.wave.isVisible())
        {
            g.setColour (panelRaised.withAlpha (0.6f));
            g.fillRoundedRectangle (lane.wave.getBounds().toFloat(), 4.0f);
        }
    }
}

void StemsPanel::resized()
{
    auto area = getLocalBounds().reduced (14, 8);
    headerArea = area.removeFromTop (headerHeight);

    auto header = headerArea.reduced (0, 6);
    separateButton.setBounds (header.removeFromRight (150));
    header.removeFromRight (8);
    processorBox.setBounds (header.removeFromRight (124));
    header.removeFromRight (8);
    if (cancelButton.isVisible())
    {
        cancelButton.setBounds (header.removeFromRight (80));
        header.removeFromRight (8);
    }
    logButton.setBounds (header.removeFromRight (52));
    header.removeFromRight (8);
    if (folderButton.isVisible())
    {
        folderButton.setBounds (header.removeFromRight (110));
        header.removeFromRight (8);
    }
    if (dragAll.isVisible())
    {
        dragAll.setBounds (header.removeFromRight (handleWidth));
        header.removeFromRight (12);
    }

    header.removeFromLeft (70);
    statusArea = header.withTrimmedBottom (6);
    progressArea = header.removeFromBottom (4).withTrimmedRight (12);

    area.removeFromTop (4);
    const auto laneHeight = (area.getHeight() - laneGap * ((int) lanes.size() - 1)) / (int) lanes.size();

    for (auto& lane : lanes)
    {
        auto row = area.removeFromTop (laneHeight);
        area.removeFromTop (laneGap);

        lane.labelArea = row.removeFromLeft (labelWidth);
        const auto buttonSize = juce::jmin (28, row.getHeight());
        lane.mute.setBounds (row.removeFromLeft (buttonSize).withSizeKeepingCentre (buttonSize, buttonSize));
        row.removeFromLeft (4);
        lane.solo.setBounds (row.removeFromLeft (buttonSize).withSizeKeepingCentre (buttonSize, buttonSize));
        row.removeFromLeft (10);
        lane.handle->setBounds (row.removeFromRight (handleWidth + 20).withSizeKeepingCentre (handleWidth + 20, juce::jmin (30, row.getHeight())));
        row.removeFromRight (10);
        lane.wave.setBounds (row);
    }
}
