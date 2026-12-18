/*
    Q Stem's standalone application: JUCE's standard standalone app, except
    that only ONE Q Stem window can run at a time.

    Launching Q Stem again (Start menu, taskbar, desktop shortcut, or "Open
    with" on an audio file) doesn't start a second copy: the running window
    is brought to the front instead, and any audio file passed along is loaded
    into it. Separation is heavy work, and several copies running at once
    would fight over the CPU, the graphics card and the stem files.

    Built only into the standalone target (JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP).
*/

#include <juce_core/system/juce_TargetPlatform.h>
#include <juce_audio_plugin_client/detail/juce_CheckSettingMacros.h>
#include <juce_audio_plugin_client/detail/juce_IncludeModuleHeaders.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#include "PluginProcessor.h"
#include "IO/AudioFileLoader.h"

namespace
{
    /** The first supported audio file named on a command line, if any. */
    juce::File audioFileFrom (const juce::String& commandLine)
    {
        for (auto token : juce::StringArray::fromTokens (commandLine, true))
        {
            token = token.unquoted().trim();
            if (token.isEmpty() || ! juce::File::isAbsolutePath (token))
                continue;
            const juce::File file (token);
            if (file.existsAsFile() && AudioFileLoader::isSupportedFile (file))
                return file;
        }
        return {};
    }
}

class QStemStandaloneApp final : public juce::JUCEApplication
{
public:
    QStemStandaloneApp()
    {
        juce::PropertiesFile::Options options;
        options.applicationName     = juce::CharPointer_UTF8 (JucePlugin_Name);
        options.filenameSuffix      = ".settings";
        options.osxLibrarySubFolder = "Application Support";
       #if JUCE_LINUX || JUCE_BSD
        options.folderName          = "~/.config";
       #else
        options.folderName          = "";
       #endif
        appProperties.setStorageParameters (options);
    }

    const juce::String getApplicationName() override     { return juce::CharPointer_UTF8 (JucePlugin_Name); }
    const juce::String getApplicationVersion() override  { return JucePlugin_VersionString; }

    /** One Q Stem at a time: a second launch hands over to this one. */
    bool moreThanOneInstanceAllowed() override            { return false; }

    void anotherInstanceStarted (const juce::String& commandLine) override
    {
        if (mainWindow == nullptr)
            return;

        if (mainWindow->isMinimised())
            mainWindow->setMinimised (false);
        mainWindow->setVisible (true);
        mainWindow->toFront (true);

        openFile (audioFileFrom (commandLine));
    }

    void initialise (const juce::String& commandLine) override
    {
        if (juce::Desktop::getInstance().getDisplays().displays.isEmpty())
            return;

        mainWindow = std::make_unique<juce::StandaloneFilterWindow> (
            getApplicationName(),
            juce::LookAndFeel::getDefaultLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId),
            std::make_unique<juce::StandalonePluginHolder> (appProperties.getUserSettings(), false, juce::String{}, nullptr,
                                                            juce::Array<juce::StandalonePluginHolder::PluginInOuts>{}, false));
        // Minimise, maximise / restore down, close (JUCE's default has no maximise).
        // Double-clicking the title bar does the same as the maximise button.
        mainWindow->setTitleBarButtonsRequired (juce::DocumentWindow::allButtons, false);
        mainWindow->setVisible (true);

        openFile (audioFileFrom (commandLine));
    }

    void shutdown() override
    {
        mainWindow = nullptr;
        appProperties.saveIfNeeded();
    }

    void systemRequestedQuit() override
    {
        if (mainWindow != nullptr)
            mainWindow->pluginHolder->savePluginState();

        if (juce::ModalComponentManager::getInstance()->cancelAllModalComponents())
        {
            juce::Timer::callAfterDelay (100, []
            {
                if (auto* app = juce::JUCEApplicationBase::getInstance())
                    app->systemRequestedQuit();
            });
        }
        else
        {
            quit();
        }
    }

private:
    void openFile (const juce::File& file)
    {
        if (file == juce::File() || mainWindow == nullptr)
            return;
        if (auto* processor = dynamic_cast<QStemProcessor*> (mainWindow->getAudioProcessor()))
            processor->getSession().loadFile (file);
    }

    juce::ApplicationProperties appProperties;
    std::unique_ptr<juce::StandaloneFilterWindow> mainWindow;
};

juce::JUCEApplicationBase* juce_CreateApplication();
juce::JUCEApplicationBase* juce_CreateApplication() { return new QStemStandaloneApp(); }
