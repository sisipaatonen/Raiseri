#include "Riser.h"
#include <cmath>

namespace raiseri
{
namespace
{
constexpr double kLongestRiser = 40.0;      // seconds, in case of a very slow tempo

juce::AudioBuffer<float> resample(const juce::AudioBuffer<float>& in, double from, double to)
{
    if (std::abs(from - to) < 0.01)
        return in;

    const auto ratio = from / to;
    const auto length = static_cast<int>(in.getNumSamples() / ratio);
    juce::AudioBuffer<float> out(in.getNumChannels(), length);
    std::vector<float> padded(static_cast<size_t>(in.getNumSamples()) + 16, 0.0f);
    for (int channel = 0; channel < in.getNumChannels(); ++channel)
    {
        std::copy_n(in.getReadPointer(channel), in.getNumSamples(), padded.begin());
        juce::LagrangeInterpolator().process(ratio, padded.data(), out.getWritePointer(channel), length);
    }
    return out;
}

// The loudest stretch of the given length.
float loudestRms(const juce::AudioBuffer<float>& audio, int window)
{
    window = juce::jlimit(1, juce::jmax(1, audio.getNumSamples()), window);
    double sum = 0.0, loudest = 0.0;
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        {
            const double in = audio.getSample(channel, i);
            const double out = i >= window ? audio.getSample(channel, i - window) : 0.0;
            sum += in * in - out * out;
        }
        loudest = juce::jmax(loudest, sum);
    }
    return static_cast<float>(std::sqrt(loudest / (window * juce::jmax(1, audio.getNumChannels()))));
}

// The reverb: two channels of noise that fade away, high frequencies first. It is
// built frame by frame from random phases, so every frequency can have its own
// decay, and there is no metallic ringing because there are no delay lines.
//
// The riser plays this backwards, so "later" here means "earlier in the riser".
std::array<std::vector<float>, 2> makeReverb(int length, double riserSeconds, const Settings& settings, double sampleRate)
{
    const auto order = sampleRate > 100000.0 ? 13 : (sampleRate > 50000.0 ? 12 : 11);
    juce::dsp::FFT fft(order);
    const auto size = fft.getSize();
    const auto hop = size / 2;
    const auto bins = size / 2 + 1;

    std::vector<float> window(static_cast<size_t>(size));
    for (int i = 0; i < size; ++i)
        window[static_cast<size_t>(i)] = std::sin(juce::MathConstants<float>::pi * (static_cast<float>(i) + 0.5f) / static_cast<float>(size));

    // The same noise every time, so that turning a knob changes only what the knob is for.
    juce::Random random(20270101);
    std::array<std::complex<float>, 4096> phases;
    for (auto& phase : phases)
        phase = std::polar(1.0f, random.nextFloat() * juce::MathConstants<float>::twoPi);

    const double space = settings.space;
    const auto decaySeconds = riserSeconds * 0.7 * std::pow(20.0, space);    // for 60 dB
    const auto width = static_cast<float>(0.35 + 0.65 * std::sqrt(space));
    constexpr auto damping = 12000.0;       // Hz, where the decay halves
    constexpr auto lowCut = 100.0;          // keeps rumble out of the mix
    constexpr auto tilt = 0.2;              // a little air, because the filter ends wide open

    std::vector<float> decay(static_cast<size_t>(bins)), gain(static_cast<size_t>(bins));
    for (int bin = 0; bin < bins; ++bin)
    {
        const auto f = juce::jmax(1.0, bin * sampleRate / size);
        const auto low = f / lowCut;
        decay[static_cast<size_t>(bin)] = static_cast<float>(6.9078 / decaySeconds * (1.0 + f / damping));
        gain[static_cast<size_t>(bin)] = static_cast<float>(low * low / (1.0 + low * low) * std::pow(juce::jlimit(0.1, 12.0, f / 1000.0), tilt));
    }

    std::array<std::vector<float>, 2> result;
    for (auto& channel : result)
        channel.assign(static_cast<size_t>(length), 0.0f);

    std::array<std::vector<float>, 2> frame;
    for (auto& channel : frame)
        channel.resize(static_cast<size_t>(size) * 2);

    juce::uint32 seed = 1;
    const auto nextPhase = [&seed, &phases]
    {
        seed = seed * 1664525u + 1013904223u;
        return phases[seed >> 20];
    };

    for (int start = -hop; start < length; start += hop)
    {
        const auto seconds = static_cast<float>((start + hop) / sampleRate);
        for (int bin = 0; bin < bins; ++bin)
        {
            const auto i = static_cast<size_t>(bin);
            const auto magnitude = gain[i] * std::exp(-decay[i] * seconds);
            const auto centre = nextPhase(), side = nextPhase();
            for (size_t channel = 0; channel < 2; ++channel)
            {
                const auto value = magnitude * (centre * std::sqrt(1.0f - 0.5f * width)
                                                + side * ((channel == 0 ? 1.0f : -1.0f) * std::sqrt(0.5f * width)));
                frame[channel][i * 2] = value.real();
                frame[channel][i * 2 + 1] = bin == 0 || bin == bins - 1 ? 0.0f : value.imag();
            }
        }

        for (size_t channel = 0; channel < 2; ++channel)
        {
            fft.performRealOnlyInverseTransform(frame[channel].data());
            for (int i = juce::jmax(0, -start); i < size && start + i < length; ++i)
                result[channel][static_cast<size_t>(start + i)] += frame[channel][static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
        }
    }
    return result;
}

// Overwrites the signal with signal * reverb.
void convolve(juce::AudioBuffer<float>& signal, std::array<std::vector<float>, 2>& reverb, int length)
{
    const auto needed = signal.getNumSamples() + static_cast<int>(reverb[0].size());
    juce::dsp::FFT fft(juce::roundToInt(std::log2(juce::nextPowerOfTwo(needed))));
    const auto size = static_cast<size_t>(fft.getSize());

    juce::AudioBuffer<float> result(2, length);
    std::vector<float> a(size * 2), b(size * 2);
    for (int channel = 0; channel < 2; ++channel)
    {
        const auto& noise = reverb[static_cast<size_t>(channel)];
        std::fill(a.begin(), a.end(), 0.0f);
        std::fill(b.begin(), b.end(), 0.0f);
        std::copy_n(signal.getReadPointer(channel), signal.getNumSamples(), a.begin());
        std::copy(noise.begin(), noise.end(), b.begin());
        fft.performRealOnlyForwardTransform(a.data(), true);
        fft.performRealOnlyForwardTransform(b.data(), true);
        for (size_t i = 0; i <= size; i += 2)
        {
            const auto product = std::complex<float>(a[i], a[i + 1]) * std::complex<float>(b[i], b[i + 1]);
            a[i] = product.real();
            a[i + 1] = product.imag();
        }
        fft.performRealOnlyInverseTransform(a.data());
        result.copyFrom(channel, 0, a.data(), juce::jmin(length, static_cast<int>(size)));
    }
    signal = std::move(result);
}

// Where the reverb is loudest. The riser lands there, so it never sags before the beat.
int findPeak(const juce::AudioBuffer<float>& wet, int range, double sampleRate)
{
    const auto window = juce::jmax(1, static_cast<int>(sampleRate * 0.02));
    double sum = 0.0, loudest = -1.0;
    int peak = 0;
    for (int i = 0; i < juce::jmin(range + window, wet.getNumSamples()); ++i)
    {
        for (int channel = 0; channel < 2; ++channel)
        {
            const double in = wet.getSample(channel, i), out = i >= window ? wet.getSample(channel, i - window) : 0.0;
            sum += in * in - out * out;
        }
        if (i >= window && sum > loudest)
        {
            loudest = sum;
            peak = i - window;      // the riser ends with this window
        }
    }
    return peak;
}
// A reverb of only a few partials swells and dips by itself. Most of that is taken
// out here, so that the rise is steady: the level follows a smooth line through what
// was measured.
void steady(juce::AudioBuffer<float>& audio, double sampleRate)
{
    const auto step = juce::jmax(1, static_cast<int>(sampleRate * 0.06));
    const auto count = audio.getNumSamples() / step;
    if (count < 8)
        return;

    std::vector<double> level(static_cast<size_t>(count)), smooth(level.size()), correction(level.size());
    for (int i = 0; i < count; ++i)
        level[static_cast<size_t>(i)] = std::log(1.0e-9 + 0.5 * (audio.getRMSLevel(0, i * step, step) + audio.getRMSLevel(1, i * step, step)));
    for (int i = 0; i < count; ++i)
    {
        const auto at = [&] (int k) { return level[static_cast<size_t>(juce::jlimit(0, count - 1, k))]; };
        smooth[static_cast<size_t>(i)] = (at(i - 1) + 2.0 * at(i) + at(i + 1)) / 4.0;
    }

    // Least squares for a + b x + c x^2, with polynomials that are orthogonal on -1 to 1.
    double sums[3] {}, norms[3] {};
    const auto basis = [count] (int i, int k)
    {
        const auto x = 2.0 * (i + 0.5) / count - 1.0;
        return k == 0 ? 1.0 : (k == 1 ? x : x * x - (1.0 - 1.0 / (static_cast<double>(count) * count)) / 3.0);
    };
    for (int i = 0; i < count; ++i)
        for (int k = 0; k < 3; ++k)
        {
            sums[k] += smooth[static_cast<size_t>(i)] * basis(i, k);
            norms[k] += basis(i, k) * basis(i, k);
        }
    for (int i = 0; i < count; ++i)
    {
        auto line = 0.0;
        for (int k = 0; k < 3; ++k)
            line += sums[k] / norms[k] * basis(i, k);
        correction[static_cast<size_t>(i)] = juce::jlimit(-1.2, 1.2, 0.8 * (line - smooth[static_cast<size_t>(i)]));
    }

    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto position = juce::jlimit(0.0, count - 1.0, (i + 0.5) / step - 0.5);
        const auto from = static_cast<size_t>(position);
        const auto to = juce::jmin(from + 1, correction.size() - 1);
        const auto part = position - static_cast<double>(from);
        audio.applyGain(i, 1, static_cast<float>(std::exp(correction[from] * (1.0 - part) + correction[to] * part)));
    }
}
// The filter sweep: a 24 dB low-pass that starts at the Tone knob and is open at the
// landing. "power" bends the way there, and 1 is a straight line.
void sweep(juce::AudioBuffer<float>& audio, double startCutoff, float power, double sampleRate)
{
    struct Stage { float first = 0.0f, second = 0.0f; };
    constexpr std::array<float, 2> damping { 1.8478f, 0.7654f };    // together a Butterworth filter
    std::array<std::array<Stage, 2>, 2> stages;
    constexpr int step = 16;
    const auto length = audio.getNumSamples();
    const auto octaves = std::log2(Settings::kOpenCutoff / startCutoff);

    for (int from = 0; from < length; from += step)
    {
        const auto way = std::pow(static_cast<double>(from) / length, static_cast<double>(power));
        const auto cutoff = juce::jmin(startCutoff * std::exp2(octaves * way), sampleRate * 0.49);
        const auto g = static_cast<float>(std::tan(juce::MathConstants<double>::pi * cutoff / sampleRate));
        for (size_t channel = 0; channel < 2; ++channel)
        {
            auto* samples = audio.getWritePointer(static_cast<int>(channel));
            for (size_t k = 0; k < damping.size(); ++k)
            {
                auto& stage = stages[channel][k];
                const auto scale = 1.0f / (1.0f + g * (g + damping[k]));
                for (int i = from; i < juce::jmin(length, from + step); ++i)
                {
                    const auto band = scale * (stage.first + g * (samples[i] - stage.second));
                    const auto low = stage.second + g * band;
                    stage.first = 2.0f * band - stage.first;
                    stage.second = 2.0f * low - stage.second;
                    samples[i] = low;
                }
            }
        }
    }
}
} // namespace

//==============================================================================
bool Settings::soundsLike(const Settings& other) const
{
    return length == other.length && grab == other.grab && juce::exactlyEqual(space, other.space)
        && juce::exactlyEqual(tone, other.tone) && juce::exactlyEqual(curve, other.curve) && link == other.link;
}

bool Settings::operator== (const Settings& other) const
{
    return soundsLike(other) && juce::exactlyEqual(level, other.level);
}

double Settings::beats(double beatsPerBar) const
{
    const auto& step = kLengths[static_cast<size_t>(length)];
    return step.beats + step.bars * beatsPerBar;
}

//==============================================================================
std::shared_ptr<const Capture> Capture::make(juce::AudioBuffer<float> audio, double sampleRate, int onset)
{
    auto capture = std::make_shared<Capture>();
    capture->sampleRate = sampleRate;
    capture->onset = juce::jlimit(0, juce::jmax(0, audio.getNumSamples() - 1), onset);

    // FLAC cannot hold anything above 0 dB, and it is more exact when the audio fills it.
    const auto peak = audio.getMagnitude(0, audio.getNumSamples());
    capture->flacGain = peak > 0.0f ? peak : 1.0f;
    auto scaled = audio;
    scaled.applyGain(0.99f / capture->flacGain);
    capture->flacGain /= 0.99f;

    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream>(capture->flac, false);
    if (auto writer = juce::FlacAudioFormat().createWriterFor(stream, juce::AudioFormatWriterOptions()
                                                                          .withSampleRate(sampleRate)
                                                                          .withNumChannels(audio.getNumChannels())
                                                                          .withBitsPerSample(24)))
        writer->writeFromAudioSampleBuffer(scaled, 0, scaled.getNumSamples());

    capture->audio = std::move(audio);
    return capture;
}

std::shared_ptr<const Capture> Capture::fromFlac(const juce::MemoryBlock& flac, float gain, int onset)
{
    const std::unique_ptr<juce::AudioFormatReader> reader(
        juce::FlacAudioFormat().createReaderFor(new juce::MemoryInputStream(flac, false), true));
    if (reader == nullptr || reader->numChannels != 2 || reader->sampleRate < 8000.0
        || reader->lengthInSamples < 1 || reader->lengthInSamples > static_cast<juce::int64>(reader->sampleRate * 10.0))
        return nullptr;

    auto capture = std::make_shared<Capture>();
    capture->sampleRate = reader->sampleRate;
    capture->audio.setSize(2, static_cast<int>(reader->lengthInSamples));
    reader->read(&capture->audio, 0, capture->audio.getNumSamples(), 0, true, true);
    capture->audio.applyGain(gain);
    capture->onset = juce::jlimit(0, capture->audio.getNumSamples() - 1, onset);
    capture->flac = flac;
    capture->flacGain = gain;
    return capture;
}

juce::AudioBuffer<float> soundAt(const Capture& capture, double sampleRate)
{
    juce::AudioBuffer<float> sound(2, capture.audio.getNumSamples() - capture.onset);
    for (int channel = 0; channel < 2; ++channel)
        sound.copyFrom(channel, 0, capture.audio, channel, capture.onset, sound.getNumSamples());
    return resample(sound, capture.sampleRate, sampleRate);
}

//==============================================================================
std::shared_ptr<const Rendered> render(const Capture& capture, const Settings& settings, double bpm,
                                       double beatsPerBar, double sampleRate)
{
    auto result = std::make_shared<Rendered>();
    result->settings = settings;
    result->bpm = bpm;
    result->beatsPerBar = beatsPerBar;
    result->sampleRate = sampleRate;

    const auto perBeat = sampleRate * 60.0 / bpm;
    const auto length = juce::jmax(64, juce::roundToInt(juce::jmin(settings.beats(beatsPerBar) * perBeat, kLongestRiser * sampleRate)));
    const auto ms = [sampleRate] (double milliseconds) { return juce::jmax(1, static_cast<int>(sampleRate * milliseconds / 1000.0)); };

    // Take the grab and let it go softly.
    auto wet = resample(capture.audio, capture.sampleRate, sampleRate);
    const auto lead = static_cast<int>(capture.onset * sampleRate / capture.sampleRate);
    const auto grab = juce::jlimit(1, wet.getNumSamples(), lead + juce::roundToInt(kGrabs[static_cast<size_t>(settings.grab)].beats * perBeat));
    wet.setSize(2, grab, true);
    const auto letGo = juce::jmin(grab / 4, ms(30.0));
    wet.applyGainRamp(grab - letGo, letGo, 1.0f, 0.0f);
    const auto soundRms = loudestRms(wet, ms(50.0));
    const auto soundPeak = wet.getMagnitude(0, grab);

    const auto reach = grab + ms(30.0);      // the landing is somewhere in here
    auto reverb = makeReverb(length + reach, length / sampleRate, settings, sampleRate);
    convolve(wet, reverb, length + reach + ms(20.0));
    const auto landing = findPeak(wet, reach, sampleRate);

    // Backwards, and along the curve.
    auto& audio = result->audio;
    audio.setSize(2, length);
    for (int channel = 0; channel < 2; ++channel)
        audio.copyFrom(channel, 0, wet, channel, landing, length);
    audio.reverse(0, length);
    steady(audio, sampleRate);
    const auto power = 0.25f * std::pow(16.0f, settings.curve);
    for (int i = 0; i < length; ++i)
        audio.applyGain(i, 1, std::pow(static_cast<float>(i + 1) / static_cast<float>(length), power));
    sweep(audio, settings.startCutoff(), settings.link ? power : 1.0f, sampleRate);

    // Short fades against clicks. The sound itself covers the one at the landing.
    const auto fade = juce::jmin(length / 4, ms(6.0));
    audio.applyGainRamp(0, fade, 0.0f, 1.0f);
    for (int i = 0; i < fade; ++i)
        audio.applyGain(length - fade + i, 1, 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * static_cast<float>(i + 1) / static_cast<float>(fade)));

    // A little quieter than the sound it leads to, at any setting of the knobs.
    const auto rms = loudestRms(audio, ms(100.0));
    const auto peak = audio.getMagnitude(0, length);
    if (rms > 1.0e-9f && peak > 1.0e-9f)
        audio.applyGain(juce::jmin(soundRms * 0.707f / rms, juce::jmin(0.95f, soundPeak * 1.5f) / peak));
    else
        audio.clear();

    result->overview.resize(Rendered::kOverviewSize);
    for (int i = 0; i < Rendered::kOverviewSize; ++i)
    {
        const auto from = static_cast<int>(static_cast<juce::int64>(length) * i / Rendered::kOverviewSize);
        const auto to = static_cast<int>(static_cast<juce::int64>(length) * (i + 1) / Rendered::kOverviewSize);
        result->overview[static_cast<size_t>(i)] = audio.getMagnitude(from, juce::jmax(1, to - from));
    }
    return result;
}
} // namespace raiseri
