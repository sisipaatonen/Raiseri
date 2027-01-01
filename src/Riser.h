#pragma once

#include <JuceHeader.h>
#include <array>
#include <memory>
#include <vector>

// What a riser is made of and how it sounds. Nothing here knows about the DAW.
//
// Positions and lengths are in beats (quarter notes), so a riser stays on its bar
// when the tempo changes.
namespace raiseri
{
struct Step
{
    const char* name;
    double beats;
    double bars;
};

inline constexpr std::array<Step, 7> kLengths { { { "1 beat", 1.0, 0.0 }, { "2 beats", 2.0, 0.0 }, { "1 bar", 0.0, 1.0 },
                                                  { "2 bars", 0.0, 2.0 }, { "3 bars", 0.0, 3.0 }, { "4 bars", 0.0, 4.0 },
                                                  { "8 bars", 0.0, 8.0 } } };
inline constexpr std::array<Step, 5> kGrabs { { { "1/32", 0.125, 0.0 }, { "1/16", 0.25, 0.0 }, { "1/8", 0.5, 0.0 },
                                                { "1/4", 1.0, 0.0 }, { "1/2", 2.0, 0.0 } } };

// The knobs of one riser.
struct Settings
{
    int length = 2;         // index into kLengths
    int grab = 2;           // index into kGrabs
    float space = 0.60f;
    float tone = 0.30f;     // where the filter starts, see startCutoff()
    float curve = 0.50f;
    float level = 0.0f;     // dB
    bool link = false;      // the filter opens along the curve instead of in a straight line

    static constexpr float kLowestLevel = -24.0f, kHighestLevel = 6.0f;

    bool operator== (const Settings&) const;
    bool soundsLike(const Settings& other) const;   // the same apart from the level
    double beats(double beatsPerBar) const;

    // The low-pass filter opens from the one to the other. Halfway along a straight
    // line it has opened half of the octaves, like a knob that is turned evenly.
    static constexpr double kLowestCutoff = 100.0, kOpenCutoff = 20000.0;
    double startCutoff() const { return toneToCutoff(tone); }
    static double toneToCutoff(double tone) { return kLowestCutoff * std::pow(kOpenCutoff / kLowestCutoff, tone); }
    static double cutoffToTone(double hertz) { return std::log(hertz / kLowestCutoff) / std::log(kOpenCutoff / kLowestCutoff); }
    float gain() const { return juce::Decibels::decibelsToGain(level); }
};

// The first moment of a sound. Never changes once it is made.
struct Capture
{
    juce::AudioBuffer<float> audio;     // stereo
    double sampleRate = 44100.0;
    int onset = 0;                      // the sound starts here, after a few ms of lead-in
    juce::MemoryBlock flac;             // the same audio, for the project file
    float flacGain = 1.0f;

    static std::shared_ptr<const Capture> make(juce::AudioBuffer<float> audio, double sampleRate, int onset);
    static std::shared_ptr<const Capture> fromFlac(const juce::MemoryBlock& flac, float gain, int onset);
};

// A finished riser. Its last sample is the one before the landing.
struct Rendered
{
    static constexpr int kOverviewSize = 1024;

    juce::AudioBuffer<float> audio;     // stereo, without the level knob
    std::vector<float> overview;        // peaks for the display

    // What it was made from
    Settings settings;
    double bpm = 120.0;
    double beatsPerBar = 4.0;
    double sampleRate = 44100.0;
};

std::shared_ptr<const Rendered> render(const Capture&, const Settings&, double bpm, double beatsPerBar, double sampleRate);

// The captured sound at another sample rate, from its onset.
juce::AudioBuffer<float> soundAt(const Capture&, double sampleRate);
} // namespace raiseri
