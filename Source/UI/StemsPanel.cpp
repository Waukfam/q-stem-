#include "StemsPanel.h"
#include "QStemLookAndFeel.h"
#include "Theme.h"
#include "Separation/SeparationSafety.h"
#include "Separation/StemSeparator.h"
#include "Separation/RoformerSeparator.h"
#include "IO/StemExporter.h"

using namespace QStemTheme;
using SepStage = TrackSession::Separation::Stage;

namespace
{
    int idForProcessor (SeparationSafety::Processor p)
    {
        switch (p)
        {
            case SeparationSafety::Processor::cpuFull:  return 1;
            case SeparationSafety::Processor::cpuLight:  return 2;
            case SeparationSafety::Processor::gpuGentle: return 3;
            case SeparationSafety::Processor::gpu:       return 4;
        }
        return 1;
    }

    SeparationSafety::Processor processorForId (int id)
    {
        return id == 4 ? SeparationSafety::Processor::gpu
             : id == 3 ? SeparationSafety::Processor::gpuGentle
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
    processorBox.addItem ("GPU (gentle)", idForProcessor (SeparationSafety::Processor::gpuGentle));
    processorBox.addItem ("GPU (fast)",  idForProcessor (SeparationSafety::Processor::gpu));
    processorBox.setTooltip ("CPU (full): all your processor cores.\n"
                             "CPU (light): half the cores, so a DAW playing at the same time stays smooth.\n"
                             "GPU (gentle): the graphics card with its clocks and power limit turned right down "
                             "while separating (AMD cards), for power supplies that can't run it flat out. "
                             "Your card's settings are put back afterwards.\n"
                             "GPU (fast): the graphics card at full power.\n"
                             "If a GPU run ever stops your PC, Q Stem switches back to CPU by itself.");
    processorBox.setSelectedId (idForProcessor (SeparationSafety::getProcessor()), juce::dontSendNotification);
    processorBox.onChange = [this]
    {
        const auto chosen = processorForId (processorBox.getSelectedId());

        if (SeparationSafety::usesGpu (chosen) && SeparationSafety::gpuHasFailedBefore())
        {
            // The GPU has restarted this PC before: make that a deliberate choice.
            const auto gentle = chosen == SeparationSafety::Processor::gpuGentle;
            auto options = juce::MessageBoxOptions()
                               .withIconType (juce::MessageBoxIconType::WarningIcon)
                               .withTitle (gentle ? "Try GPU (gentle)?" : "Use the graphics card at full power?")
                               .withMessage (gentle
                                   ? juce::String ("A GPU run has restarted this PC before (most likely the power supply "
                                                   "couldn't handle the graphics card at full load).\n\n"
                                                   "GPU (gentle) turns the card's clocks, voltage and power limit right down "
                                                   "while it separates, and rests it between chunks. That should keep it within "
                                                   "what the power supply can give, but if even that is too much the PC may "
                                                   "restart once more (Q Stem then goes back to CPU by itself).\n\n"
                                                   "Save your work in other programs first.")
                                   : juce::String ("A GPU run has restarted this PC before (most likely the power supply "
                                                   "couldn't handle the graphics card at full load).\n\n"
                                                   "Only use GPU (fast) if the power supply has been upgraded; otherwise "
                                                   "try GPU (gentle). Save your work in other programs first."))
                               .withButton (gentle ? "Try GPU (gentle)" : "Use GPU (fast)", 1)
                               .withButton ("Stay on CPU", 0)
                               .withAssociatedComponent (this);

            juce::AlertWindow::showAsync (options, [safe = juce::Component::SafePointer<StemsPanel> (this), chosen] (int button)
            {
                if (safe == nullptr)
                    return;
                if (button == 1)
                {
                    SeparationSafety::setProcessor (chosen);
                    SeparationSafety::clearCrashNotice();
                }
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

    optionsButton.setTooltip ("Quality, stem file format (bit depth, dither) and GPU (gentle) strength");
    optionsButton.onClick = [this] { showOptionsMenu(); };
    addAndMakeVisible (optionsButton);

    clipButton.setTooltip ("Send stems to the clip: choose what the clip on your DAW's timeline plays "
                           "(e.g. vocals only, or no vocals). Saved with the song.");
    clipButton.onClick = [this] { showClipMenu(); };
    addChildComponent (clipButton);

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

        // Volume: preview only (the saved files never change). -60 dB = silent.
        lane.volume.setRange (TrackSession::minStemDb, TrackSession::maxStemDb, 0.1);
        lane.volume.setSkewFactorFromMidPoint (-12.0);
        lane.volume.setValue (0.0, juce::dontSendNotification);
        lane.volume.setDoubleClickReturnValue (true, 0.0);
        lane.volume.setColour (juce::Slider::trackColourId, lane.colour.withAlpha (0.8f));
        lane.volume.setTitle (lane.title + " volume");
        lane.volume.setTooltip (lane.title + " volume in the preview (-inf to +6 dB). Double-click: back to 0 dB. "
                                "The saved stem files are not changed.");
        lane.volume.textFromValueFunction = [] (double db)
        {
            return db <= TrackSession::minStemDb ? juce::String ("-inf dB")
                                                 : (db > 0.05 ? "+" : "") + juce::String (db, 1) + " dB";
        };
        lane.volume.onValueChange = [this, &lane]
        {
            if (const auto index = sessionIndexOf (lane); index >= 0)
                session.setStemGainDb (index, lane.volume.getValue());
            repaint (lane.volumeTextArea);
        };
        lane.meter.setCompact (true);
        lane.meter.setTitle (lane.title + " level");

        addAndMakeVisible (lane.mute);
        addAndMakeVisible (lane.solo);
        addAndMakeVisible (lane.volume);
        addAndMakeVisible (lane.meter);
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
    clipButton.setVisible (onClipChoice != nullptr);
    clipButton.setEnabled (hasStems && ! running && state.isClip);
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
        lane.volume.setEnabled (available);
        lane.volume.setValue (available ? session.getStemGainDb (index) : 0.0, juce::dontSendNotification);
        lane.meter.setEnabled (available);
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
        tip << "Stems saved in " << sep.folder.getFullPathName() << " (" << sep.format << ")"
            << (sep.savedAsFloat ? "\nSaved as 32-bit float because a stem peaks above 0 dBFS (nothing is clipped)."
                                 : "\nSame sample rate and length as the original.");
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
            // Short: the folder and details are in the tooltip and the Folder button.
            return "Done in " + juce::String (sep.seconds, 1) + " s on " + sep.device
                   + (sep.gpuNote.isNotEmpty() ? " (no GPU)" : "") + juce::String::fromUTF8 ("  \xc2\xb7  ") + sep.format;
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

        // Volume readout next to the fader
        const auto db = lane.volume.getValue();
        g.setColour (! lane.volume.isEnabled() ? textSecondary.withAlpha (0.5f)
                     : std::abs (db) > 0.05 ? textPrimary : textSecondary);
        g.setFont (font (13.0f, false));
        g.drawText (lane.volume.textFromValueFunction (db), lane.volumeTextArea, juce::Justification::centred);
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
    optionsButton.setBounds (header.removeFromRight (76));
    header.removeFromRight (8);
    if (clipButton.isVisible())
    {
        clipButton.setBounds (header.removeFromRight (juce::jlimit (150, 230, clipButton.getBestWidthForHeight (28) + 16)));
        header.removeFromRight (8);
    }
    logButton.setBounds (header.removeFromRight (52));
    header.removeFromRight (8);
    if (folderButton.isVisible())
    {
        folderButton.setBounds (header.removeFromRight (72));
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
        // Volume strip: fader, dB readout, level meter
        lane.meter.setBounds (row.removeFromRight (70).withSizeKeepingCentre (70, juce::jmin (10, row.getHeight())));
        row.removeFromRight (6);
        lane.volumeTextArea = row.removeFromRight (54);
        lane.volume.setBounds (row.removeFromRight (112).withSizeKeepingCentre (112, juce::jmin (24, row.getHeight())));
        row.removeFromRight (10);
        lane.wave.setBounds (row);
    }
}

//==============================================================================
void StemsPanel::setClipLabel (const juce::String& whatTheClipPlays)
{
    const auto text = "Clip plays: " + whatTheClipPlays + juce::String::fromUTF8 (" \xe2\x96\xbe");
    if (text == clipButton.getButtonText())
        return;
    clipButton.setButtonText (text);
    resized();
}

void StemsPanel::showClipMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("What the clip plays on the timeline");
    menu.addItem (1, "Original audio");
    menu.addSeparator();
    menu.addItem (2, "Vocals only (acapella)");
    menu.addItem (6, "No vocals (instrumental)");
    menu.addItem (3, "Drums only");
    menu.addItem (4, "Bass only");
    menu.addItem (5, "Other only (music)");
    menu.addSeparator();
    menu.addItem (7, "What you hear now (your mute / solo / volumes)");

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&clipButton),
                        [safe = juce::Component::SafePointer<StemsPanel> (this)] (int id)
    {
        if (safe == nullptr || id == 0 || safe->onClipChoice == nullptr)
            return;
        static constexpr ClipChoice choices[] = { ClipChoice::original, ClipChoice::vocals, ClipChoice::drums, ClipChoice::bass,
                                                  ClipChoice::other, ClipChoice::instrumental, ClipChoice::currentMix };
        safe->onClipChoice (choices[id - 1]);
    });
}

void StemsPanel::setViewMode (WaveformView::Mode mode)
{
    for (auto& lane : lanes)
        lane.wave.setMode (mode);
}

void StemsPanel::updateMeters()
{
    for (auto& lane : lanes)
    {
        const auto index = sessionIndexOf (lane);
        lane.meter.setLevel (index >= 0 ? session.takeStemPeak (index) : 0.0f);
    }
}

void StemsPanel::showOptionsMenu()
{
    using namespace SeparationSafety;

    juce::PopupMenu menu;
    const auto quality = getQuality();
    menu.addSectionHeader ("Separation quality");
    menu.addItem (105, "Best: RoFormer vocals + fine-tuned drums/bass/other, cleanest vocals (slowest; in GPU gentle the vocals run on the CPU)",
                  StemSeparator::fineTunedModelsInstalled() && RoformerSeparator::modelInstalled(), quality == 4);
    menu.addItem (104, "Fine-tuned: 4 specialist models, cleanest stems (default), ~4x the time",
                  StemSeparator::fineTunedModelsInstalled(), quality == 3);
    menu.addItem (102, "Standard: one model, fastest good result", true, quality == 1);
    menu.addItem (103, "High: standard model, 2 passes averaged, ~2x the time", true, quality == 2);
    menu.addItem (101, "Quick: less overlap, ~15% faster, a little rougher", true, quality == 0);

    // ---- Stem files
    const auto format = TrackSession::getExportFormat();
    const auto isMp3 = format == (int) StemExporter::Format::mp3;
    const auto bits = getExportBits();
    menu.addSectionHeader ("Stem files");

    juce::PopupMenu formatMenu;
    formatMenu.addItem (500, "WAV", true, format == 0);
    formatMenu.addItem (501, "AIFF", true, format == 1);
    formatMenu.addItem (502, "FLAC (lossless, about half the size)", true, format == 2);
    formatMenu.addItem (503, StemExporter::hasMp3() ? "MP3 320 kbps" : "MP3 (not in this build)", StemExporter::hasMp3(), isMp3);
    menu.addSubMenu ("Format: " + StemExporter::formatName ((StemExporter::Format) format), formatMenu);

    juce::PopupMenu bitsMenu;
    bitsMenu.addItem (216, "16-bit", ! isMp3, bits == 16);
    bitsMenu.addItem (224, "24-bit", ! isMp3, bits == 24);
    bitsMenu.addItem (232, "32-bit float (WAV only)", format == 0, bits == 32);
    menu.addSubMenu ("Bit depth: " + (isMp3 ? juce::String ("n/a (MP3)") : bits == 32 && format == 0 ? juce::String ("32-bit float")
                                                                         : juce::String (juce::jmin (bits, format == 0 ? 32 : 24)) + "-bit"),
                     bitsMenu);

    const auto dither = getDither();
    juce::PopupMenu ditherMenu;
    ditherMenu.addItem (300, "Off", true, dither == 0);
    ditherMenu.addItem (301, "TPDF (standard)", true, dither == 1);
    ditherMenu.addItem (302, "TPDF + noise shaping", true, dither == 2);
    menu.addSubMenu ("Dither (16/24-bit)", ditherMenu, ! isMp3 && ! (bits == 32 && format == 0));

    const auto lowerAll = getSetting ("whenClipping", "1") == "1";
    juce::PopupMenu clipMenu;
    clipMenu.addItem (601, "Turn all stems down equally, keep the chosen format (default)", true, lowerAll);
    clipMenu.addItem (600, "Switch to 32-bit float WAV (levels untouched)", true, ! lowerAll);
    menu.addSubMenu ("If stems would clip", clipMenu);

    const auto where = TrackSession::getStemsLocation();
    const auto custom = TrackSession::getCustomStemsFolder();
    juce::PopupMenu whereMenu;
    whereMenu.addItem (700, "Desktop \\ Q Stem", true, where == 0);
    whereMenu.addItem (701, "Next to the original track (\"<track> - Stems\")", true, where == 1);
    whereMenu.addItem (702, custom.isDirectory() ? "Chosen folder: " + custom.getFullPathName() : juce::String ("Chosen folder (none yet)"),
                       custom.isDirectory(), where == 2 && custom.isDirectory());
    whereMenu.addItem (703, "Choose a folder...");
    menu.addSubMenu (juce::String ("Save stems to: ") + (where == 1 ? "next to the track" : where == 2 && custom.isDirectory() ? custom.getFileName()
                                                                                          : "Desktop \\ Q Stem"),
                     whereMenu);

    menu.addItem (800, "Add BPM and key to stem file names", true, TrackSession::getBpmKeyInNames());

    const auto level = juce::jlimit (0, 2, getSetting ("gentleLevel", "0").getIntValue());
    menu.addSectionHeader ("GPU (gentle) power");
    menu.addItem (400, "Lowest (safest)", true, level == 0);
    menu.addItem (401, "Medium", true, level == 1);
    menu.addItem (402, "Higher (faster)", true, level == 2);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&optionsButton),
                        [safe = juce::Component::SafePointer<StemsPanel> (this)] (int id)
    {
        if (safe == nullptr || id == 0)
            return;

        auto exportChanged = false;
        if (id >= 101 && id <= 105)       setQuality (id - 101);
        else if (id >= 216 && id <= 232) { setExportBits (id - 200); exportChanged = true; }
        else if (id >= 300 && id <= 302) { setDither (id - 300); exportChanged = true; }
        else if (id >= 400 && id <= 402)  setSetting ("gentleLevel", juce::String (id - 400));
        else if (id >= 500 && id <= 503)  { TrackSession::setExportFormat (id - 500); exportChanged = true; }
        else if (id == 600 || id == 601)  { setSetting ("whenClipping", id == 601 ? "1" : "0"); exportChanged = true; }
        else if (id == 700 || id == 701)  TrackSession::setStemsLocation (id - 700);
        else if (id == 702)               TrackSession::setStemsLocation (2);
        else if (id == 703)               { safe->chooseStemsFolder(); return; }
        else if (id == 800)
        {
            TrackSession::setBpmKeyInNames (! TrackSession::getBpmKeyInNames());
            safe->session.refreshStemNames();
        }

        // Stems already saved: save them again in the new format.
        if (exportChanged)
            safe->session.resaveStems();
        safe->refresh();
    });
}

void StemsPanel::chooseStemsFolder()
{
    auto start = TrackSession::getCustomStemsFolder();
    if (! start.isDirectory())
        start = juce::File::getSpecialLocation (juce::File::userMusicDirectory);

    folderChooser = std::make_unique<juce::FileChooser> ("Choose where Q Stem saves stems", start);
    folderChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                [safe = juce::Component::SafePointer<StemsPanel> (this)] (const juce::FileChooser& chooser)
    {
        const auto folder = chooser.getResult();
        if (safe == nullptr || ! folder.isDirectory())
            return;
        TrackSession::setCustomStemsFolder (folder);
        TrackSession::setStemsLocation (2);
        safe->refresh();
    });
}
