#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <cmath>
#include <vector>

/**
    Synthetic test material with a known BPM and key: a four-on-the-floor
    drum loop plus a chord progression with bass. Deterministic (fixed random
    seed) so test results never flake.
*/
namespace TestSignals
{
    constexpr double pi = juce::MathConstants<double>::pi;

    inline double midiToHz (double midi, double a4 = 440.0)
    {
        return a4 * std::pow (2.0, (midi - 69.0) / 12.0);
    }

    /** Kick on every beat, clap on 2 and 4, closed hat on the off-beats. */
    inline void addDrumLoop (juce::AudioBuffer<float>& buffer, double sampleRate, double bpm, float gain = 1.0f)
    {
        juce::Random random (1234);
        const auto beatSamples = 60.0 * sampleRate / bpm;
        const auto numSamples = buffer.getNumSamples();
        auto* out = buffer.getWritePointer (0);

        for (int beat = 0; ; ++beat)
        {
            const auto start = (int) std::llround (beat * beatSamples);
            if (start >= numSamples)
                break;

            // Kick: pitch drops 120 -> 50 Hz, ~250 ms decay.
            double phase = 0.0;
            for (int i = 0; i < (int) (0.3 * sampleRate) && start + i < numSamples; ++i)
            {
                const auto t = i / sampleRate;
                const auto freq = 50.0 + 70.0 * std::exp (-t / 0.03);
                phase += 2.0 * pi * freq / sampleRate;
                out[start + i] += gain * 0.9f * (float) (std::sin (phase) * std::exp (-t / 0.09));
            }

            // Clap on beats 2 and 4 (index 1 and 3).
            if (beat % 2 == 1)
            {
                for (int i = 0; i < (int) (0.15 * sampleRate) && start + i < numSamples; ++i)
                {
                    const auto t = i / sampleRate;
                    out[start + i] += gain * 0.35f * (random.nextFloat() * 2.0f - 1.0f) * (float) std::exp (-t / 0.04);
                }
            }

            // Off-beat hat: short high-passed noise burst.
            const auto hatStart = (int) std::llround ((beat + 0.5) * beatSamples);
            float previous = 0.0f;
            for (int i = 0; i < (int) (0.05 * sampleRate) && hatStart + i < numSamples; ++i)
            {
                const auto t = i / sampleRate;
                const auto noise = random.nextFloat() * 2.0f - 1.0f;
                out[hatStart + i] += gain * 0.2f * (noise - previous) * (float) std::exp (-t / 0.012);
                previous = noise;
            }
        }
    }

    /** A harmonic-rich tone (like a saw with softened top end). */
    inline void addTone (float* out, int numSamples, double sampleRate, int start, int length,
                         double frequency, float gain)
    {
        const auto attack  = (int) (0.01 * sampleRate);
        const auto release = (int) (0.05 * sampleRate);

        int numHarmonics = 0;
        while (numHarmonics < 8 && frequency * (numHarmonics + 1) < sampleRate * 0.45)
            ++numHarmonics;

        for (int i = 0; i < length && start + i < numSamples; ++i)
        {
            // sin(h*theta) via the Chebyshev recurrence: one sin/cos per sample.
            const auto theta = 2.0 * pi * frequency * i / sampleRate;
            const auto twoCos = 2.0 * std::cos (theta);
            double prev = 0.0, current = std::sin (theta), sample = 0.0;

            for (int h = 1; h <= numHarmonics; ++h)
            {
                sample += current / h;
                const auto next = twoCos * current - prev;
                prev = current;
                current = next;
            }

            float env = 1.0f;
            if (i < attack)                env = (float) i / (float) attack;
            else if (i > length - release) env = (float) (length - i) / (float) release;

            out[start + i] += gain * env * (float) sample;
        }
    }

    /** Chord progression styles. Each is four chords, one per 'chordSeconds'.
          major A: I-IV-V-I        major B: I-V-vi-IV (pop)
          minor A: i-VI-VII-i      minor B: i-iv-v-i  (both natural minor, common in EDM) */
    enum class Style { a, b };

    inline void addProgression (juce::AudioBuffer<float>& buffer, double sampleRate,
                                int tonicPitchClass, bool minor, double chordSeconds = 2.0,
                                double a4 = 440.0, float gain = 0.12f, Style style = Style::a)
    {
        // Chord roots in semitones above the tonic, and whether the triad is minor.
        struct Chord { int root; bool minorTriad; };
        const std::vector<Chord> majorA { { 0, false }, { 5, false }, { 7, false }, { 0, false } };
        const std::vector<Chord> majorB { { 0, false }, { 7, false }, { 9, true  }, { 5, false } };
        const std::vector<Chord> minorA { { 0, true  }, { 8, false }, { 10, false }, { 0, true } };
        const std::vector<Chord> minorB { { 0, true  }, { 5, true  }, { 7, true  }, { 0, true } };

        const auto& prog = minor ? (style == Style::a ? minorA : minorB)
                                 : (style == Style::a ? majorA : majorB);

        const auto chordLength = (int) (chordSeconds * sampleRate);
        const auto numSamples = buffer.getNumSamples();
        auto* out = buffer.getWritePointer (0);

        for (int index = 0; index * chordLength < numSamples; ++index)
        {
            const auto& chord = prog[(size_t) index % prog.size()];
            const auto start = index * chordLength;
            const auto rootPc = (tonicPitchClass + chord.root) % 12;

            // Bass: octave 2 (MIDI 36..47)
            addTone (out, numSamples, sampleRate, start, chordLength, midiToHz (36 + rootPc, a4), gain * 1.6f);

            // Triad: root position from octave 4 (MIDI 60..71)
            const auto root = 60 + rootPc;
            for (auto interval : { 0, chord.minorTriad ? 3 : 4, 7 })
                addTone (out, numSamples, sampleRate, start, chordLength, midiToHz (root + interval, a4), gain);
        }
    }

    //==========================================================================
    // A more realistic tech-house arrangement: a loud kick tuned to its own
    // note (producers often don't tune kicks to the key), an off-beat saw
    // bass rich in harmonics, sparse chord stabs and hats. This is the kind
    // of material where whole-track key detection goes wrong in practice.

    /** Kick with a fast pitch drop onto 'kickHz' and a long, tonal tail. */
    inline void addTunedKick (juce::AudioBuffer<float>& buffer, double sampleRate, double bpm,
                              double kickHz, float gain = 1.0f)
    {
        const auto beatSamples = 60.0 * sampleRate / bpm;
        const auto length = (int) (0.45 * sampleRate);
        std::vector<float> kick ((size_t) length);

        double phase = 0.0;
        for (int i = 0; i < length; ++i)
        {
            const auto t = i / sampleRate;
            const auto freq = kickHz * (1.0 + 2.5 * std::exp (-t / 0.012));
            phase += 2.0 * pi * freq / sampleRate;
            kick[(size_t) i] = (float) (std::sin (phase) * std::exp (-t / 0.16));
        }

        auto* out = buffer.getWritePointer (0);
        for (int beat = 0; ; ++beat)
        {
            const auto start = (int) std::llround (beat * beatSamples);
            if (start >= buffer.getNumSamples())
                break;
            for (int i = 0; i < length && start + i < buffer.getNumSamples(); ++i)
                out[start + i] += gain * kick[(size_t) i];
        }
    }

    /** Low-passed saw: harmonic h has amplitude (1/h) * lowpass(h * f). */
    inline void addSaw (float* out, int numSamples, double sampleRate, int start, int length,
                        double frequency, float gain, double cutoffHz)
    {
        const auto attack = (int) (0.004 * sampleRate);
        const auto release = (int) (0.03 * sampleRate);

        std::vector<double> amps;
        for (int h = 1; h <= 24 && frequency * h < sampleRate * 0.45; ++h)
        {
            const auto ratio = frequency * h / cutoffHz;
            amps.push_back (1.0 / h / std::sqrt (1.0 + ratio * ratio * ratio * ratio));
        }

        for (int i = 0; i < length && start + i < numSamples; ++i)
        {
            const auto theta = 2.0 * pi * frequency * i / sampleRate;
            const auto twoCos = 2.0 * std::cos (theta);
            double prev = 0.0, current = std::sin (theta), sample = 0.0;

            for (auto a : amps)
            {
                sample += current * a;
                const auto next = twoCos * current - prev;
                prev = current;
                current = next;
            }

            float env = 1.0f;
            if (i < attack)                env = (float) i / (float) attack;
            else if (i > length - release) env = (float) (length - i) / (float) release;

            out[start + i] += gain * env * (float) sample;
        }
    }

    /** Minor-key tech-house groove. 'chordRoots' are semitones above the
        tonic, one per bar, cycling (e.g. {0} = one-chord groove, {0, 8, 10, 0}). */
    inline juce::AudioBuffer<float> makeTechHouse (double sampleRate, double seconds, double bpm,
                                                   int tonicPitchClass, double kickHz,
                                                   const std::vector<int>& chordRoots,
                                                   bool withStabs = true)
    {
        juce::AudioBuffer<float> buffer (1, (int) (seconds * sampleRate));
        buffer.clear();
        auto* out = buffer.getWritePointer (0);
        const auto numSamples = buffer.getNumSamples();
        const auto beatSamples = 60.0 * sampleRate / bpm;

        addTunedKick (buffer, sampleRate, bpm, kickHz, 0.9f);

        // Hats and claps from the simple loop, quieter.
        juce::AudioBuffer<float> drums (1, numSamples);
        drums.clear();
        addDrumLoop (drums, sampleRate, bpm, 0.0f);   // gain 0: kick off; we add hats below
        juce::Random random (99);
        for (int beat = 0; ; ++beat)
        {
            const auto hatStart = (int) std::llround ((beat + 0.5) * beatSamples);
            if (hatStart >= numSamples)
                break;
            float previous = 0.0f;
            for (int i = 0; i < (int) (0.06 * sampleRate) && hatStart + i < numSamples; ++i)
            {
                const auto noise = random.nextFloat() * 2.0f - 1.0f;
                out[hatStart + i] += 0.25f * (noise - previous) * (float) std::exp (-(i / sampleRate) / 0.015);
                previous = noise;
            }
        }

        const auto barSamples = 4.0 * beatSamples;
        for (int bar = 0; bar * barSamples < numSamples; ++bar)
        {
            const auto rootOffset = chordRoots[(size_t) bar % chordRoots.size()];
            const auto rootPc = (tonicPitchClass + rootOffset) % 12;

            // Is this chord minor in natural minor? i, iv, v are minor; III, VI, VII major.
            const auto minorChord = rootOffset == 0 || rootOffset == 5 || rootOffset == 7;

            // Bass: off-beat 8ths, octave 1 (MIDI 29..40, i.e. F1..E2), bright-ish saw.
            const auto bassMidi = 29 + ((rootPc - 5 + 12) % 12);
            for (int q = 0; q < 4; ++q)
            {
                const auto start = (int) (bar * barSamples + (q + 0.5) * beatSamples);
                addSaw (out, numSamples, sampleRate, start, (int) (0.4 * beatSamples),
                        midiToHz (bassMidi), 0.35f, 900.0);
            }

            // Stabs: short chord on the "and" of 2 and 4, octave 4.
            if (withStabs)
            {
                for (auto beatPos : { 1.5, 3.5 })
                {
                    const auto start = (int) (bar * barSamples + beatPos * beatSamples);
                    for (auto interval : { 0, minorChord ? 3 : 4, 7 })
                        addSaw (out, numSamples, sampleRate, start, (int) (0.3 * beatSamples),
                                midiToHz (60 + rootPc + interval), 0.07f, 2500.0);
                }
            }
        }

        return buffer;
    }

    //==========================================================================
    /** Drum & bass "two-step": kick on 1 and the "and" of 3, snare on 2 and 4,
        hats on 8ths, plus a ghost kick on the "and" of 4 every other bar
        (variant 1) or a rolling kick on beat 4 (variant 2). */
    inline juce::AudioBuffer<float> makeDrumAndBass (double sampleRate, double seconds, double bpm, int variant = 0)
    {
        juce::AudioBuffer<float> buffer (1, (int) (seconds * sampleRate));
        buffer.clear();
        auto* out = buffer.getWritePointer (0);
        const auto numSamples = buffer.getNumSamples();
        const auto beat = 60.0 * sampleRate / bpm;
        juce::Random random (2024);

        auto kickAt = [&] (double beatPos, float gain)
        {
            const auto start = (int) std::llround (beatPos * beat);
            double phase = 0.0;
            for (int i = 0; i < (int) (0.2 * sampleRate) && start + i < numSamples; ++i)
            {
                const auto t = i / sampleRate;
                phase += 2.0 * pi * (55.0 + 90.0 * std::exp (-t / 0.02)) / sampleRate;
                out[start + i] += gain * (float) (std::sin (phase) * std::exp (-t / 0.07));
            }
        };

        auto noiseAt = [&] (double beatPos, float gain, double decay, bool highPass)
        {
            const auto start = (int) std::llround (beatPos * beat);
            float previous = 0.0f;
            for (int i = 0; i < (int) (decay * 6.0 * sampleRate) && start + i < numSamples; ++i)
            {
                const auto noise = random.nextFloat() * 2.0f - 1.0f;
                const auto v = highPass ? noise - previous : noise;
                previous = noise;
                out[start + i] += gain * v * (float) std::exp (-(i / sampleRate) / decay);
            }
        };

        // Variant 4: the 2:3 trap. Heavy kick + bass accents every 1.5 beats
        // (dotted quarters), only light hats on the beat: the strongest
        // repetition is at 2/3 of the real tempo.
        if (variant == 4)
        {
            for (int i = 0; i * 1.5 * beat < numSamples; ++i)
            {
                kickAt (i * 1.5, 0.9f);
                const auto start = (int) std::llround (i * 1.5 * beat);
                addSaw (out, numSamples, sampleRate, start, (int) (1.2 * beat), midiToHz (31), 0.5f, 600.0);
            }
            for (int i = 0; i * beat < numSamples; ++i)
            {
                noiseAt (i, 0.25f, 0.012, true);
                if (i % 2 == 1)
                    noiseAt (i, 0.3f, 0.05, false);   // light snare on 2 and 4
            }
            return buffer;
        }

        for (int bar = 0; bar * 4.0 * beat < numSamples; ++bar)
        {
            const auto b = bar * 4.0;
            kickAt (b + 0.0, 0.9f);
            kickAt (b + 2.5, 0.8f);
            if (variant == 1 && bar % 2 == 1) kickAt (b + 3.5, 0.6f);
            if (variant == 2)                 kickAt (b + 3.0, 0.5f);

            // Variant 3: dotted-quarter reese bass stabs (0, 1.5, 3), common in
            // DnB, which make a strong 1.5-beat pulse (174 x 2/3 = 116 BPM).
            if (variant == 3)
                for (auto pos : { 0.0, 1.5, 3.0 })
                {
                    const auto start = (int) std::llround ((b + pos) * beat);
                    addSaw (out, numSamples, sampleRate, start, (int) (0.9 * beat), midiToHz (31), 0.5f, 600.0);
                }

            noiseAt (b + 1.0, 0.6f, 0.06, false);   // snare
            noiseAt (b + 3.0, 0.6f, 0.06, false);

            for (int e = 0; e < 8; ++e)
                noiseAt (b + e * 0.5, 0.18f, 0.012, true);   // hats
        }

        return buffer;
    }

    inline juce::AudioBuffer<float> makeTrack (double sampleRate, double seconds, double bpm,
                                               int tonicPitchClass = -1, bool minor = false,
                                               double a4 = 440.0, Style style = Style::a)
    {
        juce::AudioBuffer<float> buffer (1, (int) (seconds * sampleRate));
        buffer.clear();

        if (bpm > 0.0)
            addDrumLoop (buffer, sampleRate, bpm);

        if (tonicPitchClass >= 0)
            addProgression (buffer, sampleRate, tonicPitchClass, minor, 2.0, a4, 0.12f, style);

        // Light noise floor, like a real mix.
        juce::Random random (42);
        auto* out = buffer.getWritePointer (0);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            out[i] += 0.003f * (random.nextFloat() * 2.0f - 1.0f);

        return buffer;
    }
}
