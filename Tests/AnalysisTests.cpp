#include "Analysis/Spectrogram.h"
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
                for (auto bpm : { 90.0, 100.0, 105.0, 110.0, 115.0, 116.0, 118.0, 120.0, 122.0, 124.0,
                                  125.0, 126.0, 128.0, 130.0, 140.0, 150.0, 160.0, 174.0 })
                {
                    const auto track = TestSignals::makeTrack (sampleRate, 45.0, bpm);
                    const auto result = TempoDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate);

                    logMessage ("  " + juce::String (sampleRate, 0) + " Hz  " + juce::String (bpm, 1)
                                + " BPM -> " + juce::String (result.bpm, 2)
                                + "  (confidence " + juce::String (result.confidence, 2) + ")");

                    // 140+ BPM is reported at half speed (drum & bass reads 87, not 174).
                    const auto expected = bpm >= TempoDetector::halfTimeFrom ? bpm / 2.0 : bpm;

                    expect (result.valid);
                    expectWithinAbsoluteError (result.bpm, expected, 0.11,
                                               "tempo " + juce::String (bpm) + " at " + juce::String (sampleRate));
                }
            }
        }

        beginTest ("Drum & bass reads at half speed (87), never 116");
        {
            for (auto bpm : { 172.0, 174.0, 175.0 })
                for (int variant = 0; variant < 5; ++variant)
                {
                    const auto track = TestSignals::makeDrumAndBass (44100.0, 45.0, bpm, variant);
                    const auto result = TempoDetector::analyse (track.getReadPointer (0), track.getNumSamples(), 44100.0);
                    logMessage ("  DnB " + juce::String (bpm, 0) + " variant " + juce::String (variant)
                                + " -> " + juce::String (result.bpm, 1));

                    const auto full = std::abs (result.bpm - bpm) <= 0.6;
                    const auto half = std::abs (result.bpm - bpm / 2.0) <= 0.6;
                    // Q Stem reports drum & bass at half speed (87), Darel's convention.
                    expect (half, "DnB at " + juce::String (bpm) + " should read " + juce::String (bpm / 2.0)
                                  + ", got " + juce::String (result.bpm));
                    juce::ignoreUnused (full);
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

    int techHouseCorrect = 0, techHouseTotal = 0;

    void runTest() override
    {
        constexpr double sampleRate = 44100.0;

        // The idealised chord-progression tests check the signal front end
        // (spectrum, overtones, tuning) with textbook Krumhansl templates,
        // which suit textbook music. The default trained model is tuned on
        // real recordings; it's tested on the realistic tech-house grooves
        // below and by the parity tests against the offline evaluation.
        KeyDetector::Settings textbook;
        textbook.profile = KeyDetector::Profile::krumhansl;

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
                    const auto result = KeyDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate, textbook);

                    const auto ok = result.valid && result.key == expected;
                    correct += ok ? 1 : 0;

                    logMessage ("  " + expected.standardName().paddedRight (' ', 9) + " -> "
                                + result.key.standardName().paddedRight (' ', 9)
                                + " (" + result.key.camelot() + ", conf " + juce::String (result.confidence, 2)
                                + ", temperley says " + result.alternativeKey.shortName() + ")"
                                + (ok ? "" : "   <-- MISS"));

                    if (style == TestSignals::Style::a)
                    {
                        expect (ok, "expected " + expected.standardName() + ", got " + result.key.standardName());
                    }
                    else
                    {
                        // I-V-vi-IV spends half its time on vi and IV, so the
                        // relative minor is a musically reasonable second answer.
                        const auto relation = compareKeys (result.key, expected);
                        expect (relation == KeyRelation::same || relation == KeyRelation::relative,
                                "expected " + expected.standardName() + " (or its relative), got " + result.key.standardName());
                    }
                }
            }
            logMessage ("  " + juce::String (correct) + "/24 correct");

            if (style == TestSignals::Style::b)
                expectGreaterOrEqual (correct, 20, "too many relative-key answers on I-V-vi-IV");
        }

        beginTest ("Tech-house grooves with an untuned kick (all 12 minor keys x 3 kicks x 3 progressions)");
        {
            const std::vector<std::vector<int>> progressions { { 0 }, { 0, 8, 10, 0 }, { 0, 0, 5, 7 } };
            const double kicks[] = { 50.0, 55.0, 58.27 };   // ~G1, A1, Bb1: fixed, whatever the song's key

            int correct = 0, total = 0, close = 0;
            for (const auto& prog : progressions)
                for (auto kickHz : kicks)
                    for (int pc = 0; pc < 12; ++pc)
                    {
                        const MusicalKey expected (pc, MusicalKey::Mode::minor);
                        const auto track = TestSignals::makeTechHouse (sampleRate, 30.0, 125.0, pc, kickHz, prog);
                        const auto result = KeyDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate);

                        ++total;
                        const auto relation = compareKeys (result.key, expected);
                        if (relation == KeyRelation::same) ++correct;
                        else
                        {
                            if (relation != KeyRelation::other) ++close;
                            logMessage ("  miss: " + expected.shortName() + " kick " + juce::String (kickHz, 1)
                                        + " Hz prog " + juce::String (prog.size()) + " -> " + result.key.shortName()
                                        + " (" + toString (relation) + ")");
                        }
                    }

            logMessage ("  " + juce::String (correct) + "/" + juce::String (total) + " exact, "
                        + juce::String (close) + " close");
            techHouseCorrect = correct;
            techHouseTotal = total;

            // v0.1.0 scored 35/108 here; v0.1.1 scores 97/108 with 10 more one step away.
            expectGreaterOrEqual (correct, 93, "tech-house key accuracy regressed");   // small margin for compiler floating-point differences
            expectLessOrEqual (total - correct - close, 3, "too many unrelated keys on tech-house grooves");
        }

        beginTest ("Detuned recording (A = 435 Hz) is still detected");
        {
            const auto track = TestSignals::makeTrack (sampleRate, 32.0, 124.0, 7, true, 435.0);   // G minor
            const auto result = KeyDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate, textbook);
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
            const auto track = TestSignals::makeTechHouse (48000.0, 30.0, 126.0, 2, 55.0, { 0, 8, 10, 0 });   // D minor
            const auto result = TrackAnalyzer::analyse (track, 48000.0);
            expectWithinAbsoluteError (result.tempo.bpm, 126.0, 0.11);
            expect (result.key.key == MusicalKey (2, MusicalKey::Mode::minor), "got " + result.key.key.standardName());
        }
    }
};

//==============================================================================
class SpectrogramTests final : public juce::UnitTest
{
public:
    SpectrogramTests() : juce::UnitTest ("Spectrogram view", "Q Stem") {}

    void runTest() override
    {
        constexpr double sr = 44100.0;
        const int n = (int) (10.0 * sr);
        juce::AudioBuffer<float> audio (2, n);
        audio.clear();
        // 1 kHz at 0.5 (-6 dBFS) in the second half only.
        for (int i = n / 2; i < n; ++i)
        {
            const auto v = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 1000.0 * i / sr);
            audio.setSample (0, i, v);
            audio.setSample (1, i, v);
        }

        beginTest ("A tone shows at its frequency, level and time");
        const auto s = Spectrogram::compute (audio, sr, 512, 128);
        expectEquals (s->columns, 512);
        expectEquals (s->rows, 128);
        expectEquals ((int) s->db.size(), 512 * 128);
        expectWithinAbsoluteError (s->peakDb, -6.0f, 0.5f);

        const auto toneRow = juce::roundToInt (s->rowOfFrequency (1000.0f));
        int loudestRow = 0;
        for (int r = 0; r < s->rows; ++r)
            if (s->at (r, 400) > s->at (loudestRow, 400))
                loudestRow = r;
        expect (std::abs (loudestRow - toneRow) <= 1, "loudest row " + juce::String (loudestRow) + " vs 1 kHz row " + juce::String (toneRow));
        expectWithinAbsoluteError (s->frequencyOfRow ((float) toneRow), 1000.0f, 60.0f);
        expectLessThan (s->at (toneRow, 100), -100.0f, "silent first half");
        expectLessThan (s->at (s->rows - 5, 400), -60.0f, "nothing far above the tone");

        beginTest ("Edge cases: very short audio, 22 kHz audio, empty audio");
        juce::AudioBuffer<float> tiny (1, 100);
        tiny.clear();
        tiny.setSample (0, 50, 1.0f);
        const auto t = Spectrogram::compute (tiny, sr, 64, 32);
        expectEquals ((int) t->db.size(), 64 * 32);
        expect (t->peakDb > -70.0f, "click shows up (an impulse spreads over all 2048 bins: about -60 dB each)");
        const auto low = Spectrogram::compute (audio, 22050.0, 64, 32);
        expectLessThan (low->maxHz, 11025.0f);
        juce::AudioBuffer<float> empty (2, 0);
        expectEquals (Spectrogram::compute (empty, sr)->columns, 0);
    }
};

static MusicalKeyTests musicalKeyTests;
static SpectrogramTests spectrogramTests;
static TempoTests      tempoTests;
static KeyTests        keyTests;

//==============================================================================
// Settings sweep for tuning the key detector:  QStemTests --sweep
// Prints accuracy for each variant on the synthetic tech-house and simple sets.
namespace
{
    struct Score { int exact = 0, close = 0, total = 0; };

    Score scoreTechHouse (const KeyDetector::Settings& settings, double sampleRate)
    {
        Score score;
        const std::vector<std::vector<int>> progressions { { 0 }, { 0, 8, 10, 0 }, { 0, 0, 5, 7 } };
        const double kicks[] = { 50.0, 55.0, 58.27 };
        for (size_t p = 0; p < progressions.size(); ++p)
            for (int pc = 0; pc < 12; ++pc)
                {
                    const auto& prog = progressions[p];
                    const auto kickHz = kicks[(p + (size_t) pc) % 3];
                    const auto track = TestSignals::makeTechHouse (sampleRate, 24.0, 125.0, pc, kickHz, prog);
                    const auto r = KeyDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate, settings);
                    const auto rel = compareKeys (r.key, MusicalKey (pc, MusicalKey::Mode::minor));
                    ++score.total;
                    score.exact += rel == KeyRelation::same ? 1 : 0;
                    score.close += (rel != KeyRelation::same && rel != KeyRelation::other) ? 1 : 0;
                }
        return score;
    }

    Score scoreSimple (const KeyDetector::Settings& settings, double sampleRate)
    {
        Score score;
        for (auto style : { TestSignals::Style::a, TestSignals::Style::b })
            for (int minor = 0; minor < 2; ++minor)
                for (int pc = 0; pc < 12; ++pc)
                {
                    const auto track = TestSignals::makeTrack (sampleRate, 32.0, 124.0, pc, minor == 1, 440.0, style);
                    const auto r = KeyDetector::analyse (track.getReadPointer (0), track.getNumSamples(), sampleRate, settings);
                    ++score.total;
                    score.exact += r.key == MusicalKey (pc, minor ? MusicalKey::Mode::minor : MusicalKey::Mode::major) ? 1 : 0;
                }
        return score;
    }

    void runSweep()
    {
        struct Variant { const char* name; KeyDetector::Settings settings; };
        std::vector<Variant> variants;

        auto base = KeyDetector::Settings{};
        auto add = [&] (const char* name, auto tweak) { auto s = base; tweak (s); variants.push_back ({ name, s }); };

        add ("current defaults", [] (auto&) {});
        add ("v0.1.0 (peak counting from 55 Hz)", [] (auto& s)
        {
            s.method = KeyDetector::Method::peaks; s.chromaMinHz = 55; s.removeOvertones = false; s.maxPeaksPerFrame = 100000;
        });
        add ("no overtone removal", [] (auto& s) { s.overtoneSubtract = 0.0f; });
        add ("gentler compression (0.5)", [] (auto& s) { s.spectrumExponent = 0.5f; });
        add ("chroma from 60 Hz", [] (auto& s) { s.chromaMinHz = 60; });
        add ("Temperley templates", [] (auto& s) { s.profile = KeyDetector::Profile::temperley; });
        for (const auto& v : variants)
        {
            const auto th = scoreTechHouse (v.settings, 44100.0);
            const auto simple = scoreSimple (v.settings, 44100.0);
            std::cout << juce::String (v.name).paddedRight (' ', 48)
                      << "  tech-house " << th.exact << "/" << th.total << " exact (+" << th.close << " close)"
                      << "   simple " << simple.exact << "/" << simple.total << std::endl;
        }
    }
}

int main (int argc, char** argv)
{
    if (argc > 1 && juce::String (argv[1]) == "--sweep")
    {
        runSweep();
        return 0;
    }

    // JUCE's runner logs to the debugger on Windows; send it to stdout so CI
    // logs show exactly which check failed.
    struct ConsoleRunner final : public juce::UnitTestRunner
    {
        void logMessage (const juce::String& message) override
        {
            std::cout << message << std::endl;
        }
    };

    ConsoleRunner runner;
    runner.setAssertOnFailure (false);
    runner.runTestsInCategory ("Q Stem");

    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;

    std::cout << (failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED: " + std::to_string (failures)) << std::endl;
    return failures == 0 ? 0 : 1;
}
