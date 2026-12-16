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

        beginTest ("v0.1.3 library templates match the offline evaluation");

        int matches = 0;
        for (const auto& c : cases)
        {
            KeyDetector::Settings libraryTemplates;
            libraryTemplates.profile = KeyDetector::Profile::library;
            libraryTemplates.minorBias = 0.15;

            const auto result = KeyDetector::classifyChroma (c.chroma, libraryTemplates);
            const MusicalKey expected (c.pitchClass, c.minor ? MusicalKey::Mode::minor : MusicalKey::Mode::major);
            matches += result.key == expected ? 1 : 0;
            expect (result.key == expected, "expected " + expected.shortName() + ", got " + result.key.shortName());
        }

        logMessage ("  " + juce::String (matches) + "/" + juce::String ((int) std::size (cases)) + " identical");

        // Trained model (v0.1.4, default): 30 chroma vectors from the full-library
        // report with the key the offline (numpy) model chose.
        const Case trainedCases[] =
        {
        { { 0.2672f, 0.1212f, 0.0605f, 0.1153f, 0.1107f, 0.0489f, 0.1227f, 0.2146f, 1.0000f, 0.2287f, 0.3428f, 0.4356f }, 8, true },
        { { 0.2722f, 0.8686f, 0.2823f, 0.1852f, 0.2392f, 0.4086f, 0.6620f, 0.3190f, 1.0000f, 0.5273f, 0.3790f, 0.9292f }, 1, true },
        { { 0.1460f, 0.2763f, 0.0387f, 0.5249f, 0.2256f, 0.0843f, 0.4186f, 0.1470f, 1.0000f, 0.3202f, 0.5797f, 0.6294f }, 8, true },
        { { 0.3538f, 0.0208f, 0.3528f, 0.0261f, 0.1131f, 0.1689f, 0.0971f, 1.0000f, 0.0753f, 0.6375f, 0.6090f, 0.1695f }, 7, true },
        { { 0.6884f, 0.2050f, 0.4744f, 0.8250f, 0.6062f, 0.3789f, 0.2964f, 0.8746f, 1.0000f, 0.5494f, 0.5322f, 0.7287f }, 0, true },
        { { 0.5714f, 0.3435f, 0.3014f, 0.3772f, 0.2325f, 0.4198f, 0.4881f, 0.8194f, 1.0000f, 0.4937f, 0.8568f, 0.9165f }, 8, true },
        { { 0.5167f, 0.4104f, 0.4022f, 0.2263f, 0.9488f, 0.5972f, 0.7362f, 0.7162f, 0.5379f, 0.4809f, 0.6324f, 1.0000f }, 4, true },
        { { 0.4266f, 0.3858f, 0.3042f, 0.6585f, 0.4943f, 0.7680f, 1.0000f, 0.3147f, 0.3080f, 0.4273f, 0.4139f, 0.4637f }, 3, true },
        { { 0.6352f, 0.4751f, 0.2541f, 0.1419f, 0.7437f, 0.8692f, 1.0000f, 0.4628f, 0.7482f, 0.4211f, 0.6108f, 0.4519f }, 5, true },
        { { 0.2532f, 0.2540f, 0.4304f, 0.0297f, 0.4241f, 0.1023f, 0.4354f, 0.3289f, 0.2113f, 0.3517f, 0.4490f, 1.0000f }, 11, true },
        { { 0.4867f, 0.4538f, 0.4628f, 0.4709f, 0.0530f, 0.2839f, 0.1754f, 0.3574f, 0.7761f, 0.2357f, 1.0000f, 0.5632f }, 10, true },
        { { 0.2675f, 0.2190f, 0.2323f, 0.0686f, 0.1172f, 0.0759f, 0.4188f, 1.0000f, 0.3726f, 0.2213f, 0.3052f, 0.2950f }, 7, true },
        { { 0.5418f, 0.2372f, 0.5558f, 0.4807f, 0.4293f, 0.5786f, 0.9150f, 0.6598f, 0.8524f, 0.6788f, 0.4315f, 1.0000f }, 11, true },
        { { 0.6020f, 0.3709f, 0.2663f, 0.3508f, 0.3251f, 1.0000f, 0.2636f, 0.6246f, 0.7078f, 0.3898f, 0.6674f, 0.6316f }, 5, true },
        { { 0.3503f, 0.4869f, 0.7241f, 0.2592f, 0.1381f, 0.1581f, 0.3628f, 0.4637f, 0.6052f, 1.0000f, 0.8419f, 0.6248f }, 2, true },
        { { 0.6314f, 0.3503f, 0.6766f, 0.5308f, 0.8265f, 0.3996f, 0.8586f, 0.5004f, 0.5944f, 0.6237f, 1.0000f, 0.9795f }, 4, true },
        { { 0.4389f, 0.2449f, 0.4483f, 0.2945f, 0.4846f, 0.5318f, 0.8206f, 0.7958f, 0.9139f, 1.0000f, 0.8084f, 0.6906f }, 9, true },
        { { 0.4136f, 0.3094f, 0.7045f, 0.8548f, 0.8380f, 0.4814f, 0.3703f, 0.4210f, 0.3707f, 0.5812f, 0.9227f, 1.0000f }, 4, true },
        { { 0.3959f, 0.5061f, 0.2844f, 0.1415f, 0.1513f, 0.8601f, 1.0000f, 0.5159f, 0.3269f, 0.2704f, 0.4396f, 0.3571f }, 10, true },
        { { 1.0000f, 0.2414f, 0.1659f, 0.1534f, 0.0452f, 0.4906f, 0.0699f, 0.4737f, 0.4917f, 0.2473f, 0.7690f, 0.5288f }, 5, true },
        { { 0.7882f, 0.3563f, 0.0889f, 0.1802f, 0.1154f, 0.1721f, 0.3549f, 1.0000f, 0.7024f, 0.4639f, 0.7307f, 0.5243f }, 0, true },
        { { 0.5512f, 0.3345f, 0.4393f, 0.4245f, 0.6238f, 0.5887f, 0.5034f, 0.5176f, 0.9701f, 1.0000f, 0.3746f, 0.5228f }, 9, true },
        { { 1.0000f, 0.0230f, 0.0460f, 0.1910f, 0.0551f, 0.1142f, 0.0369f, 0.1244f, 0.0493f, 0.0858f, 0.1002f, 0.1036f }, 0, true },
        { { 1.0000f, 0.1717f, 0.3261f, 0.2351f, 0.3404f, 0.6602f, 0.5957f, 0.6889f, 0.6717f, 0.5319f, 0.5985f, 0.5894f }, 5, true },
        { { 1.0000f, 0.2009f, 0.0641f, 0.2027f, 0.0820f, 0.7184f, 0.1524f, 0.3754f, 0.6685f, 0.0694f, 0.5565f, 0.2333f }, 5, true },
        { { 0.5287f, 0.6308f, 0.6004f, 0.5351f, 0.3620f, 0.4318f, 0.3824f, 0.6072f, 1.0000f, 0.6882f, 0.7001f, 0.7799f }, 8, true },
        { { 1.0000f, 0.1437f, 0.1610f, 0.2117f, 0.1814f, 0.3417f, 0.1661f, 0.3239f, 0.4768f, 0.3430f, 0.2620f, 0.6140f }, 0, true },
        { { 0.6381f, 0.1819f, 0.6328f, 0.0548f, 0.1544f, 0.4954f, 0.3908f, 1.0000f, 0.2722f, 0.7177f, 0.6554f, 0.4608f }, 7, true },
        { { 0.5680f, 0.4175f, 0.5084f, 0.6261f, 0.5393f, 0.3492f, 0.7388f, 1.0000f, 0.4560f, 0.5914f, 0.6501f, 0.6936f }, 7, false },
        { { 0.3278f, 0.2646f, 0.1655f, 0.3057f, 0.1536f, 0.2606f, 0.2435f, 0.4010f, 0.4908f, 0.4227f, 1.0000f, 0.7526f }, 3, true },
        };

        beginTest ("v0.1.4 trained model matches the offline evaluation");

        matches = 0;
        for (const auto& c : trainedCases)
        {
            const auto result = KeyDetector::classifyChroma (c.chroma);
            const MusicalKey expected (c.pitchClass, c.minor ? MusicalKey::Mode::minor : MusicalKey::Mode::major);
            matches += result.key == expected ? 1 : 0;
            expect (result.key == expected, "expected " + expected.shortName() + ", got " + result.key.shortName());
        }

        logMessage ("  " + juce::String (matches) + "/" + juce::String ((int) std::size (trainedCases)) + " identical");
    }
};

static KeyTemplateParityTests keyTemplateParityTests;
