#include "StemsPanel.h"
#include "QStemLookAndFeel.h"
#include "Theme.h"
#include "Separation/SeparationSafety.h"
#include "Separation/StemSeparator.h"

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
        lane.wave.setBounds (row);
    }
}

//==============================================================================
void StemsPanel::showOptionsMenu()
{
    using namespace SeparationSafety;

    juce::PopupMenu menu;
    const auto quality = getQuality();
    menu.addSectionHeader ("Separation quality");
    menu.addItem (101, "Quick: less overlap, ~15% faster, a little rougher", true, quality == 0);
    menu.addItem (102, "Standard: Demucs default", true, quality == 1);
    menu.addItem (103, "High: 2 passes averaged, smoother, ~2x the time", true, quality == 2);
    menu.addItem (104, "Fine-tuned: 4 specialist models, cleanest vocals/music, ~4x the time",
                  StemSeparator::fineTunedModelsInstalled(), quality == 3);

    const auto bits = getExportBits();
    menu.addSectionHeader ("Stem files (WAV)");
    menu.addItem (216, "16-bit", true, bits == 16);
    menu.addItem (224, "24-bit", true, bits == 24);
    menu.addItem (232, "32-bit float", true, bits == 32);

    const auto dither = getDither();
    menu.addSectionHeader ("Dither (16/24-bit)");
    menu.addItem (300, "Off", bits != 32, dither == 0);
    menu.addItem (301, "TPDF (standard)", bits != 32, dither == 1);
    menu.addItem (302, "TPDF + noise shaping", bits != 32, dither == 2);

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
        if (id >= 101 && id <= 104)       setQuality (id - 101);
        else if (id >= 216 && id <= 232) { setExportBits (id - 200); exportChanged = true; }
        else if (id >= 300 && id <= 302) { setDither (id - 300); exportChanged = true; }
        else if (id >= 400 && id <= 402)  setSetting ("gentleLevel", juce::String (id - 400));

        // Stems already saved: save them again in the new format.
        if (exportChanged)
            safe->session.resaveStems();
        safe->refresh();
    });
}
