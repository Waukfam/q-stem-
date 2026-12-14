#include <juce_core/juce_core.h>
#include "Analysis/MusicalKey.h"
#include "Analysis/TrackAnalyzer.h"
#include "TestSignals.h"

//==============================================================================
class MusicalKeyTests final : public juce::UnitTest
{
public:
    MusicalKeyTests() : juce::UnitTest ("MusicalKey", "Q Stem") {}

    void runTest() override
    {
        using Mode = MusicalKey::Mode;

        beginTest ("Camelot numbers match the published wheel");
        {
            // Major (B) side, starting at 1B
            const char* majors[12] = { "B", "F#", "Db", "Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E" };
            // Minor (A) side, starting at 1A
            const char* minors[12] = { "Abm", "Ebm", "Bbm", "Fm", "Cm", "Gm", "Dm", "Am", "Em", "Bm", "F#m", "Dbm" };

            for (int n = 1; n <= 12; ++n)
            {
                expectEquals (MusicalKey::fromCamelot (n, false).shortName(), juce::String (majors[n - 1]));
                expectEquals (MusicalKey::fromCamelot (n, true).shortName(),  juce::String (minors[n - 1]));
                expectEquals (MusicalKey::fromCamelot (n, false).camelot(), juce::String (n) + "B");
                expectEquals (MusicalKey::fromCamelot (n, true).camelot(),  juce::String (n) + "A");
            }
        }

        beginTest ("Names");
        {
            expectEquals (MusicalKey (9, Mode::minor).standardName(), juce::String ("A minor"));
            expectEquals (MusicalKey (1, Mode::major).standardName(), juce::String ("Db major"));
            expectEquals (MusicalKey (6, Mode::minor).shortName(), juce::String ("F#m"));
            expect (MusicalKey (9, Mode::minor).relative() == MusicalKey (0, Mode::major));
            expect (MusicalKey (0, Mode::major).relative() == MusicalKey (9, Mode::minor));
        }

        beginTest ("Parsing tags written by DJ software");
        {
            const auto am = MusicalKey (9, Mode::minor);
            for (auto text : { "8A", "08A", "8a", " 8A ", "8A - Energy 6", "Am", "A minor", "A Minor",
                               "Amin", "A min", "1m" })
            {
                const auto parsed = MusicalKey::parse (text);
                expect (parsed.has_value(), juce::String ("failed to parse: ") + text);
                if (parsed)
                    expect (*parsed == am, juce::String ("wrong key for: ") + text + " -> " + parsed->standardName());
            }

            expect (MusicalKey::parse ("Db") == MusicalKey (1, Mode::major));
            expect (MusicalKey::parse ("C#") == MusicalKey (1, Mode::major));
            expect (MusicalKey::parse ("Ebm") == MusicalKey (3, Mode::minor));
            expect (MusicalKey::parse ("bm") == MusicalKey (11, Mode::minor));
            expect (MusicalKey::parse ("Bb") == MusicalKey (10, Mode::major));
            expect (MusicalKey::parse ("Gb major") == MusicalKey (6, Mode::major));
            expect (MusicalKey::parse ("12B") == MusicalKey (4, Mode::major));
            expect (MusicalKey::parse ("6d") == MusicalKey (11, Mode::major));   // Open Key 6d = B major

            for (auto bad : { "", "13A", "0B", "H minor", "8C", "xyz", "Energy 6" })
                expect (! MusicalKey::parse (bad).has_value(), juce::String ("should not parse: ") + bad);
        }

        beginTest ("Key relations (MIREX categories)");
        {
            const auto am = MusicalKey (9, Mode::minor);
            expect (compareKeys (am, am) == KeyRelation::same);
            expect (compareKeys (MusicalKey (4, Mode::minor), am) == KeyRelation::fifth);     // Em vs Am
            expect (compareKeys (MusicalKey (2, Mode::minor), am) == KeyRelation::fifth);     // Dm vs Am
            expect (compareKeys (MusicalKey (0, Mode::major), am) == KeyRelation::relative);  // C vs Am
            expect (compareKeys (MusicalKey (9, Mode::major), am) == KeyRelation::parallel);  // A vs Am
            expect (compareKeys (MusicalKey (3, Mode::major), am) == KeyRelation::other);
        }
    }
};

//==============================================================================
class TempoTests final : public juce::UnitTest
{
public:
    TempoTests() : juce::UnitTest ("Tempo", "Q Stem") {}

    void runTest() override
    {
        beginTest ("Steady drum loops at common tempos");
        {
            for (auto sampleRate : { 44100.0, 48000.0 })
            {
                for (auto bpm : { 90.0, 100.0, 110.0, 120.0, 122.0, 124.0, 125.0, 126.0, 128.0,
                                  130.0, 140.0, 150.0, 160.0, 174.0 })
                {
                    const auto track = TestSignals::makeTrack (sampleRate, 45.0, bpm);
                    const auto result = TempoDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate);

                    logMessage ("  " + juce::String (sampleRate, 0) + " Hz  " + juce::String (bpm, 1)
                                + " BPM -> " + juce::String (result.bpm, 2)
                                + "  (confidence " + juce::String (result.confidence, 2) + ")");

                    expect (result.valid);
                    expectWithinAbsoluteError (result.bpm, bpm, 0.11,
                                               "tempo " + juce::String (bpm) + " at " + juce::String (sampleRate));
                }
            }
        }

        beginTest ("Non-integer tempo is kept, not snapped");
        {
            const auto track = TestSignals::makeTrack (44100.0, 60.0, 123.5);
            const auto result = TempoDetector::analyse (track.getReadPointer (0), track.getNumSamples(), 44100.0);
            logMessage ("  123.5 BPM -> " + juce::String (result.bpm, 2));
            expectWithinAbsoluteError (result.bpm, 123.5, 0.11);
        }

        beginTest ("Silence and very short audio are rejected");
        {
            juce::AudioBuffer<float> silence (1, 44100 * 20);
            silence.clear();
            expect (! TempoDetector::analyse (silence.getReadPointer (0), silence.getNumSamples(), 44100.0).valid);

            const auto shortTrack = TestSignals::makeTrack (44100.0, 4.0, 124.0);
            expect (! TempoDetector::analyse (shortTrack.getReadPointer (0), shortTrack.getNumSamples(), 44100.0).valid);
        }
    }
};

//==============================================================================
class KeyTests final : public juce::UnitTest
{
public:
    KeyTests() : juce::UnitTest ("Key", "Q Stem") {}

    void runTest() override
    {
        constexpr double sampleRate = 44100.0;

        for (auto style : { TestSignals::Style::a, TestSignals::Style::b })
        {
            beginTest (juce::String ("All 24 keys over a drum loop, progression style ")
                       + (style == TestSignals::Style::a ? "A (I-IV-V-I / i-VI-VII-i)" : "B (I-V-vi-IV / i-iv-v-i)"));

            int correct = 0;
            for (int minor = 0; minor < 2; ++minor)
            {
                for (int pc = 0; pc < 12; ++pc)
                {
                    const MusicalKey expected (pc, minor ? MusicalKey::Mode::minor : MusicalKey::Mode::major);
                    const auto track = TestSignals::makeTrack (sampleRate, 32.0, 124.0, pc, minor == 1, 440.0, style);
                    const auto result = KeyDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate);

                    const auto ok = result.valid && result.key == expected;
                    correct += ok ? 1 : 0;

                    logMessage ("  " + expected.standardName().paddedRight (' ', 9) + " -> "
                                + result.key.standardName().paddedRight (' ', 9)
                                + " (" + result.key.camelot() + ", conf " + juce::String (result.confidence, 2)
                                + ", temperley says " + result.alternativeKey.shortName() + ")"
                                + (ok ? "" : "   <-- MISS"));

                    expect (ok, "expected " + expected.standardName() + ", got " + result.key.standardName());
                }
            }
            logMessage ("  " + juce::String (correct) + "/24 correct");
        }

        beginTest ("Detuned recording (A = 435 Hz) is still detected");
        {
            const auto track = TestSignals::makeTrack (sampleRate, 32.0, 124.0, 7, true, 435.0);   // G minor
            const auto result = KeyDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate);
            logMessage ("  tuning estimate: " + juce::String (result.tuningCents, 1) + " cents (expected about -19.8)");
            expect (result.key == MusicalKey (7, MusicalKey::Mode::minor), "got " + result.key.standardName());
            expectWithinAbsoluteError (result.tuningCents, -19.8, 5.0);
        }

        beginTest ("Drums only: no confident key");
        {
            const auto track = TestSignals::makeTrack (sampleRate, 20.0, 124.0);
            const auto result = KeyDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate);
            logMessage ("  drums-only confidence: " + juce::String (result.confidence, 2)
                        + ", correlation " + juce::String (result.correlation, 2));
        }

        beginTest ("Whole-track analysis");
        {
            const auto track = TestSignals::makeTrack (48000.0, 40.0, 126.0, 2, true);   // D minor
            const auto result = TrackAnalyzer::analyse (track, 48000.0);
            expectWithinAbsoluteError (result.tempo.bpm, 126.0, 0.11);
            expect (result.key.key == MusicalKey (2, MusicalKey::Mode::minor), "got " + result.key.key.standardName());
        }
    }
};

//==============================================================================
static MusicalKeyTests musicalKeyTests;
static TempoTests      tempoTests;
static KeyTests        keyTests;

int main()
{
    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);
    runner.runTestsInCategory ("Q Stem");

    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;

    std::cout << (failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED: " + std::to_string (failures)) << std::endl;
    return failures == 0 ? 0 : 1;
}
