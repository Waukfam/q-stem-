#include <juce_core/juce_core.h>
#include "Analysis/KeyDetector.h"

/**
    The library-fitted key templates were chosen offline (Python, numpy) on
    Darel's 1,687 tagged tracks, using the chroma Q Stem itself exported in a
    Compare-folder report. These cases are 25 of those chroma vectors with the
    key the offline evaluation picked, so the C++ classifier is proven to make
    exactly the same decisions the 60.7% cross-validated score was measured on.
    (Only chroma numbers and keys; no track names.)
*/
class KeyTemplateParityTests final : public juce::UnitTest
{
public:
    KeyTemplateParityTests() : juce::UnitTest ("Key template parity", "Q Stem") {}

    void runTest() override
    {
        struct Case { std::array<float, 12> chroma; int pitchClass; bool minor; };

        const Case cases[] =
        {
        { { 0.3510f, 0.1482f, 0.2761f, 0.1415f, 0.7127f, 0.3600f, 0.2099f, 0.2760f, 0.3471f, 1.0000f, 0.3270f, 0.5455f }, 9, true },
        { { 0.4587f, 0.1461f, 0.5429f, 0.2249f, 0.2540f, 0.6168f, 0.1763f, 1.0000f, 0.2413f, 0.6287f, 0.9117f, 0.4296f }, 7, true },
        { { 0.3062f, 0.1519f, 0.3106f, 0.3754f, 0.2051f, 0.1477f, 0.5441f, 1.0000f, 0.4008f, 0.3295f, 0.3452f, 0.2860f }, 7, true },
        { { 0.5614f, 0.8909f, 0.2051f, 0.6060f, 0.2731f, 0.3260f, 0.6930f, 0.3340f, 1.0000f, 0.3725f, 0.5442f, 0.6801f }, 8, true },
        { { 0.8159f, 0.5550f, 0.3823f, 0.4536f, 0.6110f, 0.8013f, 0.5970f, 0.7792f, 0.9798f, 0.6730f, 0.4559f, 1.0000f }, 5, true },
        { { 0.4132f, 0.9055f, 0.1193f, 0.1138f, 0.6480f, 0.2254f, 0.8172f, 0.5602f, 1.0000f, 0.4613f, 0.3182f, 0.6218f }, 1, true },
        { { 0.2564f, 0.1458f, 0.1868f, 0.1362f, 1.0000f, 0.1182f, 0.4087f, 0.4684f, 0.5222f, 0.3055f, 0.1239f, 0.6297f }, 4, true },
        { { 0.5027f, 0.0738f, 0.0689f, 0.3296f, 0.1863f, 1.0000f, 0.1980f, 0.5365f, 0.7157f, 0.0919f, 0.5327f, 0.2748f }, 5, true },
        { { 0.4247f, 1.0000f, 0.4256f, 0.2498f, 0.6295f, 0.4108f, 0.2267f, 0.5560f, 0.9860f, 0.4418f, 0.3810f, 0.7482f }, 1, true },
        { { 0.3542f, 0.4928f, 0.5227f, 0.3137f, 0.2168f, 0.1615f, 0.2475f, 1.0000f, 0.3795f, 0.4192f, 0.6181f, 0.5295f }, 7, true },
        { { 0.6455f, 0.3774f, 0.2150f, 0.3599f, 0.4247f, 0.6903f, 1.0000f, 0.3094f, 0.6868f, 0.7703f, 0.5415f, 0.7665f }, 6, true },
        { { 0.2528f, 0.1197f, 0.4591f, 0.3978f, 0.2858f, 0.1434f, 0.3895f, 1.0000f, 0.5775f, 0.2941f, 0.5316f, 0.7060f }, 7, true },
        { { 0.1581f, 0.1338f, 0.3018f, 0.1237f, 0.2142f, 0.1713f, 1.0000f, 0.4287f, 0.2898f, 0.5308f, 0.4005f, 0.9036f }, 11, true },
        { { 0.4421f, 0.2056f, 0.3318f, 0.4112f, 0.2724f, 0.1535f, 0.3974f, 1.0000f, 0.4047f, 0.4216f, 0.8326f, 0.7368f }, 7, true },
        { { 0.8722f, 0.3648f, 0.6519f, 0.5636f, 0.6260f, 0.5318f, 0.9776f, 0.8916f, 0.8081f, 0.9913f, 0.7812f, 1.0000f }, 4, true },
        { { 0.7103f, 0.3167f, 0.2275f, 0.9546f, 0.1352f, 0.5821f, 0.7109f, 0.8910f, 0.6358f, 0.4996f, 0.8093f, 1.0000f }, 3, true },
        { { 0.5668f, 0.1250f, 0.9326f, 0.2818f, 0.1013f, 0.4019f, 0.1943f, 0.8397f, 0.3236f, 0.9197f, 1.0000f, 0.4288f }, 7, true },
        { { 0.2787f, 0.2169f, 0.3390f, 0.2394f, 0.5910f, 0.0717f, 0.8846f, 1.0000f, 0.1822f, 0.5659f, 0.1381f, 0.8560f }, 4, true },
        { { 0.3112f, 0.2023f, 0.1580f, 0.2365f, 0.2222f, 0.1185f, 0.2748f, 0.4850f, 0.8509f, 0.6439f, 0.9542f, 1.0000f }, 8, true },
        { { 0.2993f, 0.0916f, 0.2621f, 0.3464f, 0.2219f, 0.4105f, 0.7395f, 0.5958f, 1.0000f, 0.9636f, 0.6220f, 0.7016f }, 8, true },
        { { 0.9583f, 0.7718f, 0.1481f, 0.6556f, 0.1474f, 0.5313f, 0.8313f, 0.5423f, 0.9442f, 0.2933f, 1.0000f, 0.3877f }, 10, true },
        { { 0.3882f, 0.3174f, 0.3373f, 0.1303f, 0.3196f, 0.1062f, 0.5697f, 0.4989f, 0.2575f, 0.3512f, 0.6741f, 1.0000f }, 11, true },
        { { 0.0449f, 0.2801f, 0.0359f, 0.7385f, 0.1515f, 0.0430f, 0.8972f, 0.2054f, 1.0000f, 0.2508f, 0.7078f, 0.9903f }, 8, true },
        { { 1.0000f, 0.2456f, 0.3415f, 0.1223f, 0.0821f, 0.2809f, 0.2042f, 0.4124f, 0.3873f, 0.2463f, 0.5598f, 0.6572f }, 0, true },
        { { 0.8215f, 0.4952f, 0.8328f, 0.7218f, 1.0000f, 0.5765f, 0.7400f, 0.6418f, 0.3538f, 0.2137f, 0.6032f, 0.9344f }, 4, true },
        };

        beginTest ("C++ classifier matches the offline evaluation");

        int matches = 0;
        for (const auto& c : cases)
        {
            const auto result = KeyDetector::classifyChroma (c.chroma);
            const MusicalKey expected (c.pitchClass, c.minor ? MusicalKey::Mode::minor : MusicalKey::Mode::major);
            matches += result.key == expected ? 1 : 0;
            expect (result.key == expected, "expected " + expected.shortName() + ", got " + result.key.shortName());
        }

        logMessage ("  " + juce::String (matches) + "/" + juce::String ((int) std::size (cases)) + " identical");
    }
};

static KeyTemplateParityTests keyTemplateParityTests;
