// A tiny DAW for testing: it feeds the plugin audio with a moving playhead.
//
//   raiseri-test-host quick             everything that can be checked without ears
//   raiseri-test-host <group>           one part of that, see "groups" below
//   raiseri-test-host stress            edits and plays at the same time, for the sanitizers
//   raiseri-test-host snapshots <dir>   pictures of the interface
//   raiseri-test-host audio <dir>       risers to listen to, each followed by its sound
//   raiseri-test-host project <file>    a saved project, for the Audio Unit test
#include <JuceHeader.h>
#include <iostream>
#include "../src/PluginEditor.h"
#include "../src/PluginProcessor.h"

namespace
{
using Processor = RaiseriProcessor;
using Stage = Processor::Stage;
using Buffer = juce::AudioBuffer<float>;
using raiseri::Settings;

int failures = 0;

void check(bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
    failures += ok ? 0 : 1;
}

class Daw final : private juce::AudioPlayHead
{
public:
    explicit Daw(double sampleRate = 48000.0, int blockSize = 512, int ins = 2, int outs = 2)
        : rate(sampleRate), block(blockSize), inputs(ins), outputs(outs)
    {
        plugin.setPlayHead(this);
        prepare();
    }

    ~Daw() override { plugin.setPlayHead(nullptr); }

    void prepare()
    {
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add(juce::AudioChannelSet::canonicalChannelSet(inputs));
        layout.outputBuses.add(juce::AudioChannelSet::canonicalChannelSet(outputs));
        check(plugin.setBusesLayout(layout) || outputs < inputs, "layout");
        plugin.setRateAndBufferSizeDetails(rate, block);
        plugin.prepareToPlay(rate, block);
    }

    double samplesPerBeat() const { return rate * 60.0 / bpm; }
    int samplesFor(double beats) const { return juce::roundToInt(beats * samplesPerBeat()); }

    // Plays audio from a place in the song and returns what comes out.
    Buffer play(const Buffer& audio, double fromBeat)
    {
        Buffer result(outputs, audio.getNumSamples());
        for (int done = 0; done < audio.getNumSamples(); done += block)
        {
            const auto count = juce::jmin(block, audio.getNumSamples() - done);
            Buffer part(juce::jmax(inputs, outputs), count);
            part.clear();
            for (int channel = 0; channel < inputs; ++channel)
                part.copyFrom(channel, 0, audio, channel, done, count);
            playing = true;
            beat = fromBeat + done / samplesPerBeat();
            plugin.processBlock(part, midi);
            for (int channel = 0; channel < outputs; ++channel)
                result.copyFrom(channel, done, part, channel, 0, count);
            if (betweenBlocks != nullptr)
                betweenBlocks();
        }
        return result;
    }

    Buffer playSilence(double fromBeat, double beats)
    {
        Buffer silence(2, samplesFor(beats));
        silence.clear();
        return play(silence, fromBeat);
    }

    Buffer stop(int blocks = 4, const Buffer* input = nullptr)
    {
        Buffer result(outputs, blocks * block);
        playing = false;
        for (int i = 0; i < blocks; ++i)
        {
            Buffer part(juce::jmax(inputs, outputs), block);
            part.clear();
            if (input != nullptr && (i + 1) * block <= input->getNumSamples())
                for (int channel = 0; channel < inputs; ++channel)
                    part.copyFrom(channel, 0, *input, channel, i * block, block);
            plugin.processBlock(part, midi);
            for (int channel = 0; channel < outputs; ++channel)
                result.copyFrom(channel, i * block, part, channel, 0, block);
        }
        return result;
    }

    // Waits for the worker: no capture to finish, and nothing to render.
    bool settle()
    {
        for (int i = 0; i < 1000; ++i)
        {
            juce::Thread::sleep(10);
            const auto risers = plugin.getRisers();
            const auto fresh = std::all_of(risers.begin(), risers.end(), [this] (const auto& r)
            {
                return r.audio != nullptr && r.audio->settings.soundsLike(r.settings) && std::abs(r.audio->bpm - r.bpm) < 1.0e-6
                    && std::abs(r.audio->sampleRate - rate) < 0.01;
            });
            if (fresh && plugin.getStage() != Stage::capturing)
                return true;
        }
        return false;
    }

    // Captures a sound that starts at the given beat.
    void capture(const Buffer& sound, double atBeat, double lead = 2.0)
    {
        plugin.toggleCapture();
        Buffer song(2, samplesFor(lead) + sound.getNumSamples());
        song.clear();
        for (int channel = 0; channel < 2; ++channel)
            song.copyFrom(channel, samplesFor(lead), sound, channel, 0, sound.getNumSamples());
        play(song, atBeat - lead);
        stop();
        settle();
    }

    Processor plugin;
    double rate, bpm = 120.0;
    int block, inputs, outputs;
    int numerator = 4, denominator = 4;
    std::function<void()> betweenBlocks;

private:
    juce::Optional<PositionInfo> getPosition() const override
    {
        const auto perBar = 4.0 * numerator / denominator;
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setBpm(bpm);
        info.setTimeSignature(TimeSignature { numerator, denominator });
        info.setPpqPosition(beat);
        info.setPpqPositionOfLastBarStart(std::floor(beat / perBar + 1.0e-9) * perBar);
        return info;
    }

    bool playing = false;
    double beat = 0.0;
    juce::MidiBuffer midi;
};

// A plucked chord with a bit of pick noise.
Buffer pluck(double rate, double seconds = 2.5, float level = 0.5f)
{
    Buffer audio(2, static_cast<int>(rate * seconds));
    juce::Random random(7);
    const std::array<double, 4> notes { 220.0, 277.18, 329.63, 440.0 };
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto t = i / rate;
        auto value = 0.0;
        for (size_t n = 0; n < notes.size(); ++n)
            for (int harmonic = 1; harmonic <= 8; ++harmonic)
                value += std::cos(t * notes[n] * harmonic * juce::MathConstants<double>::twoPi + static_cast<double>(n))
                         * std::exp(-t * (1.5 + harmonic)) / harmonic * 0.18;
        value += (random.nextDouble() - 0.5) * std::exp(-t * 200.0);
        audio.setSample(0, i, static_cast<float>(value) * level);
        audio.setSample(1, i, static_cast<float>(value) * level * 0.8f);
    }
    return audio;
}

Buffer tone(double rate, double seconds, float level = 0.3f)
{
    Buffer audio(2, static_cast<int>(rate * seconds));
    for (int i = 0; i < audio.getNumSamples(); ++i)
        for (int channel = 0; channel < 2; ++channel)
            audio.setSample(channel, i, level * static_cast<float>(std::sin(i * juce::MathConstants<double>::twoPi * 220.0 / rate)));
    return audio;
}

float rms(const Buffer& audio, int from, int count)
{
    return count > 0 ? audio.getRMSLevel(0, from, count) : 0.0f;
}

float largestStep(const Buffer& audio)
{
    auto largest = 0.0f;
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int i = 1; i < audio.getNumSamples(); ++i)
            largest = juce::jmax(largest, std::abs(audio.getSample(channel, i) - audio.getSample(channel, i - 1)));
    return largest;
}

float largestDifference(const Buffer& a, const Buffer& b)
{
    auto largest = 0.0f;
    for (int channel = 0; channel < juce::jmin(a.getNumChannels(), b.getNumChannels()); ++channel)
        for (int i = 0; i < juce::jmin(a.getNumSamples(), b.getNumSamples()); ++i)
            largest = juce::jmax(largest, std::abs(a.getSample(channel, i) - b.getSample(channel, i)));
    return largest;
}

int firstLoud(const Buffer& audio, float threshold = 1.0e-7f)
{
    for (int i = 0; i < audio.getNumSamples(); ++i)
        if (std::abs(audio.getSample(0, i)) > threshold)
            return i;
    return -1;
}

int lastLoud(const Buffer& audio, float threshold = 1.0e-7f)
{
    for (int i = audio.getNumSamples(); --i >= 0;)
        if (std::abs(audio.getSample(0, i)) > threshold)
            return i;
    return -1;
}

// The cutoff at one place in a riser, in Hz. "open" is the same riser without a sweep,
// so the difference between the two is the filter and nothing else.
double cutoffAt(const Buffer& swept, const Buffer& open, double place, double rate)
{
    juce::dsp::FFT fft(13);
    const auto size = fft.getSize();
    const auto start = juce::jlimit(0, open.getNumSamples() - size, static_cast<int>(place * open.getNumSamples()) - size / 2);
    const auto spectrum = [&] (const Buffer& audio)
    {
        std::vector<float> data(static_cast<size_t>(size) * 2, 0.0f);
        for (int i = 0; i < size; ++i)
            data[static_cast<size_t>(i)] = audio.getSample(0, start + i) * (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * static_cast<float>(i) / static_cast<float>(size)));
        fft.performFrequencyOnlyForwardTransform(data.data());
        return data;
    };
    const auto a = spectrum(swept), b = spectrum(open);

    // Both risers are evened out to the same loudness, so compare with the lowest band.
    const auto band = [&] (double hertz)
    {
        const auto from = static_cast<size_t>(hertz / 1.06 * size / rate), to = static_cast<size_t>(hertz * 1.06 * size / rate) + 1;
        auto above = 0.0, below = 1.0e-20;
        for (auto i = from; i <= to; ++i)
        {
            above += a[i] * a[i];
            below += b[i] * b[i];
        }
        return std::sqrt(above / below);
    };
    const auto reference = band(50.0);
    for (auto hertz = 60.0; hertz < 20000.0; hertz *= 1.03)
        if (band(hertz) < reference * 0.7071)
            return hertz;
    return 20000.0;
}

// When half of the energy has been heard, from 0 to 1.
double balance(const Buffer& audio)
{
    auto total = 0.0, sum = 0.0;
    for (int i = 0; i < audio.getNumSamples(); ++i)
        total += audio.getSample(0, i) * audio.getSample(0, i);
    for (int i = 0; i < audio.getNumSamples(); ++i)
        if ((sum += audio.getSample(0, i) * audio.getSample(0, i)) >= total * 0.5)
            return static_cast<double>(i) / audio.getNumSamples();
    return 1.0;
}

double landingOf(const Daw& daw, size_t index = 0)
{
    const auto risers = daw.plugin.getRisers();
    return index < risers.size() ? risers[index].landing : -1.0;
}

//==============================================================================
void captureAndPlay()
{
    std::cout << "capture and play" << std::endl;
    Daw daw;
    const auto sound = pluck(daw.rate);
    check(largestDifference(daw.play(sound, 0.0), sound) <= 0.0f, "the track passes untouched");
    daw.stop();

    daw.plugin.toggleCapture();
    check(daw.plugin.getStage() == Stage::armed, "arms");
    daw.playSilence(14.0, 1.0);
    check(daw.plugin.getStage() == Stage::armed, "waits while the track is silent");
    daw.plugin.toggleCapture();
    check(daw.plugin.getStage() == Stage::idle, "cancels");

    daw.capture(sound, 16.0);
    check(daw.plugin.getStage() == Stage::idle && daw.plugin.getRisers().size() == 1, "makes one riser");
    check(std::abs(landingOf(daw) - 16.0) < 1.0e-9, "lands exactly on the bar");

    const auto out = daw.playSilence(10.0, 8.0);
    const auto start = daw.samplesFor(2.0), landing = daw.samplesFor(6.0), bar = landing - start;
    check(firstLoud(out) >= start && lastLoud(out) < landing, "plays only in the bar before the landing");
    check(landing - lastLoud(out, 1.0e-4f) < daw.samplesFor(0.02), "reaches all the way to the landing");

    const auto first = rms(out, start, bar / 4), second = rms(out, start + bar / 4, bar / 4);
    const auto third = rms(out, start + bar / 2, bar / 4), fourth = rms(out, start + bar * 3 / 4, bar / 4);
    std::cout << "        quarters: " << first << " " << second << " " << third << " " << fourth << std::endl;
    check(first < second && second < third && third < fourth, "gets louder all the way");
    check(fourth > first * 6.0f, "by a lot");
    check(largestStep(out) < 0.35f, "no clicks (" + juce::String(largestStep(out), 3) + ")");

    Buffer mixed(2, daw.samplesFor(8.0));
    mixed.clear();
    for (int channel = 0; channel < 2; ++channel)
        mixed.copyFrom(channel, landing, sound, channel, 0, daw.samplesFor(2.0));
    const auto both = daw.play(mixed, 10.0);
    Buffer after(2, daw.samplesFor(2.0)), dry(2, daw.samplesFor(2.0));
    for (int channel = 0; channel < 2; ++channel)
    {
        after.copyFrom(channel, 0, both, channel, landing, after.getNumSamples());
        dry.copyFrom(channel, 0, sound, channel, 0, dry.getNumSamples());
    }
    check(largestDifference(after, dry) <= 0.0f, "the sound itself stays untouched");
    const auto loud = rms(both, landing - daw.samplesFor(0.2), daw.samplesFor(0.2)), target = rms(dry, 0, daw.samplesFor(0.2));
    check(loud > target * 0.25f && loud < target * 1.3f, "as loud as the sound it leads to, roughly (" + juce::String(loud / target, 2) + ")");
}

void placing()
{
    std::cout << "placing" << std::endl;
    {
        Daw daw;
        daw.capture(pluck(daw.rate), 18.0 + 0.02);
        check(std::abs(landingOf(daw) - 18.0) < 1.0e-9, "a sound 10 ms late snaps to the beat");
        daw.capture(pluck(daw.rate), 24.0 + 1.0 / 3.0 - 0.21);
        check(std::abs(landingOf(daw, 1) - (24.0 + 1.0 / 3.0 - 0.21)) < 0.01, "a sound between the grid lines keeps its place");
    }
    {
        Daw daw;
        daw.plugin.toggleCapture();
        daw.play(tone(daw.rate, 2.5), 17.0);
        daw.stop();
        daw.settle();
        check(std::abs(landingOf(daw) - 17.0) < 0.01, "a sound right where playback starts counts");
    }
    {
        Daw daw;
        const auto busy = tone(daw.rate, 6.0);
        auto blocks = 0;
        daw.betweenBlocks = [&] { if (++blocks == 20) daw.plugin.toggleCapture(); };
        daw.play(busy, 17.0);
        daw.betweenBlocks = nullptr;
        daw.stop();
        daw.settle();
        check(std::abs(landingOf(daw) - 20.0) < 1.0e-9, "on a busy track the capture waits for the next bar");
    }
    {
        Daw daw;
        daw.numerator = 6;
        daw.denominator = 8;
        daw.capture(pluck(daw.rate), 12.0);
        const auto out = daw.playSilence(6.0, 7.0);
        check(std::abs(landingOf(daw) - 12.0) < 1.0e-9 && std::abs(firstLoud(out, 1.0e-5f) - daw.samplesFor(3.0)) < daw.samplesFor(0.2), "a bar is three beats in 6/8");
    }
    {
        Daw daw;
        daw.stop(8);
        daw.plugin.toggleCapture();
        const auto sound = pluck(daw.rate);
        daw.stop(sound.getNumSamples() / daw.block, &sound);
        daw.settle();
        check(std::abs(landingOf(daw) - 4.0) < 1.0e-9, "without playback it lands on the first bar with room");
    }
    {
        Daw daw;
        daw.plugin.toggleCapture();
        daw.play(pluck(daw.rate, 0.5), 8.0);        // and then no more calls at all
        daw.settle();
        juce::Thread::sleep(700);
        daw.settle();
        check(daw.plugin.getRisers().size() == 1, "a DAW that goes quiet still ends the capture");
    }
    {
        Daw daw;
        daw.capture(pluck(daw.rate), 16.0);
        daw.capture(pluck(daw.rate), 16.0);
        check(daw.plugin.getRisers().size() == 1, "a second try replaces the first");
        daw.plugin.undo();
        daw.plugin.undo();
        check(daw.plugin.getRisers().empty(), "undo takes back both");
    }
}

void differentHosts()
{
    std::cout << "sample rates, block sizes and channels" << std::endl;
    for (const auto rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (const auto block : { 64, 333, 4096 })
        {
            Daw daw(rate, block);
            daw.bpm = 97.3;
            daw.capture(pluck(rate), 16.0);
            const auto out = daw.playSilence(11.0, 6.0);
            const auto start = daw.samplesFor(1.0), landing = daw.samplesFor(5.0);
            check(std::abs(landingOf(daw) - 16.0) < 1.0e-9 && firstLoud(out) >= start - 1 && lastLoud(out) <= landing
                      && landing - lastLoud(out, 1.0e-4f) < static_cast<int>(rate * 0.01),
                  juce::String(rate / 1000.0, 1) + " kHz, blocks of " + juce::String(block));
        }

    Daw mono(48000.0, 512, 1, 1), wide(48000.0, 512, 1, 2);
    for (auto* daw : { &mono, &wide })
    {
        daw->capture(pluck(48000.0), 16.0);
        const auto out = daw->playSilence(12.0, 4.0);
        check(out.getMagnitude(0, out.getNumSamples()) > 0.05f, daw->outputs == 1 ? "mono" : "mono to stereo");
    }
    const auto out = wide.playSilence(12.0, 4.0);
    Buffer left(1, out.getNumSamples()), right(1, out.getNumSamples());
    left.copyFrom(0, 0, out, 0, 0, out.getNumSamples());
    right.copyFrom(0, 0, out, 1, 0, out.getNumSamples());
    check(largestDifference(left, right) > 0.02f, "a riser is wide even when the sound is mono");
}

void knobs()
{
    std::cout << "knobs" << std::endl;
    const auto sound = pluck(48000.0);
    const auto capture = raiseri::Capture::make(sound, 48000.0, 0);
    const auto with = [&capture] (auto change)
    {
        Settings settings;
        change(settings);
        return raiseri::render(*capture, settings, 120.0, 4.0, 48000.0)->audio;
    };
    const auto normal = with([] (Settings&) {});

    for (int i = 0; i < static_cast<int>(raiseri::kLengths.size()); ++i)
    {
        const auto audio = with([i] (Settings& s) { s.length = i; });
        const auto& step = raiseri::kLengths[static_cast<size_t>(i)];
        check(audio.getNumSamples() == juce::roundToInt((step.beats + step.bars * 4.0) * 24000.0), juce::String("length ") + step.name);
    }

    const auto smallSpace = balance(with([] (Settings& s) { s.space = 0.0f; })), largeSpace = balance(with([] (Settings& s) { s.space = 1.0f; }));
    check(smallSpace > largeSpace + 0.05, "space fills the riser (" + juce::String(smallSpace, 2) + " to " + juce::String(largeSpace, 2) + ")");
    const auto early = balance(with([] (Settings& s) { s.curve = 0.0f; })), late = balance(with([] (Settings& s) { s.curve = 1.0f; }));
    check(late > early + 0.05, "curve makes it rise later (" + juce::String(early, 2) + " to " + juce::String(late, 2) + ")");
    for (int i = 0; i < static_cast<int>(raiseri::kGrabs.size()); ++i)
        if (i != Settings().grab)
            check(largestDifference(with([i] (Settings& s) { s.grab = i; }), normal) > 0.01f, juce::String("grab ") + raiseri::kGrabs[static_cast<size_t>(i)].name);

    auto worst = 0.0f;
    for (const auto space : { 0.0f, 1.0f })
        for (const auto value : { 0.0f, 1.0f })
            for (const auto curve : { 0.0f, 1.0f })
                for (const auto grab : { 0, 4 })
                    for (const auto length : { 0, 6 })
                    {
                        const auto audio = with([&] (Settings& s) { s = { length, grab, space, value, curve, 0.0f }; });
                        const auto peak = audio.getMagnitude(0, audio.getNumSamples());
                        worst = juce::jmax(worst, std::isfinite(peak) && peak > 0.02f ? peak : 99.0f);
                    }
    check(worst <= 0.96f, "every extreme makes sound and none is too loud (" + juce::String(worst, 2) + ")");

    Daw daw;
    daw.capture(sound, 16.0);
    const auto before = daw.playSilence(12.0, 4.0);
    auto settings = daw.plugin.getSettings();
    settings.level = -6.0f;
    daw.plugin.setSettings(settings);
    daw.stop();
    auto expected = before;
    expected.applyGain(juce::Decibels::decibelsToGain(-6.0f));
    check(largestDifference(daw.playSilence(12.0, 4.0), expected) < 1.0e-5f, "level is exact");

    Buffer silence(2, 48000);
    silence.clear();
    const auto nothing = raiseri::render(*raiseri::Capture::make(silence, 48000.0, 0), {}, 120.0, 4.0, 48000.0);
    check(nothing->audio.getMagnitude(0, nothing->audio.getNumSamples()) <= 0.0f, "silence makes silence");

    const auto began = juce::Time::getMillisecondCounterHiRes();
    for (int i = 0; i < 5; ++i)
        with([] (Settings&) {});
    std::cout << "        one bar takes " << (juce::Time::getMillisecondCounterHiRes() - began) / 5.0 << " ms to render" << std::endl;
}

void filter()
{
    std::cout << "filter sweep" << std::endl;
    Buffer noise(2, 96000);
    juce::Random random(11);
    for (int channel = 0; channel < 2; ++channel)
        for (int i = 0; i < noise.getNumSamples(); ++i)
            noise.setSample(channel, i, random.nextFloat() * 0.6f - 0.3f);
    const auto capture = raiseri::Capture::make(noise, 48000.0, 0);
    const auto with = [&capture] (float start, float curve, bool link)
    {
        Settings settings;
        settings.length = 5;        // 4 bars, so that the filter stands almost still while it is measured
        settings.space = 1.0f;
        settings.tone = start;
        settings.curve = curve;
        settings.link = link;
        return raiseri::render(*capture, settings, 120.0, 4.0, 48000.0)->audio;
    };

    // Expected: start * (20 kHz / start) ^ way, where way is the place in the riser, bent by the curve.
    for (const auto& [start, curve, link] : std::initializer_list<std::tuple<float, float, bool>> {
             { 0.15f, 0.5f, false }, { 0.15f, 1.0f, false }, { 0.15f, 1.0f, true }, { 0.15f, 0.2f, true }, { 0.5f, 0.75f, true } })
    {
        const auto swept = with(start, curve, link), open = with(1.0f, curve, link);
        auto line = juce::String();
        auto good = true;
        for (const auto place : { 0.25, 0.5, 0.75 })
        {
            const auto way = link ? std::pow(place, 0.25 * std::pow(16.0, curve)) : place;
            const auto from = Settings::toneToCutoff(start);
            const auto expected = from * std::pow(20000.0 / from, way), measured = cutoffAt(swept, open, place, 48000.0);
            line << " " << juce::roundToInt(measured) << " (" << juce::roundToInt(expected) << ")";
            good = good && (std::abs(std::log2(measured / expected)) < 0.3 || (expected > 12000.0 && measured > 10000.0));
        }
        check(good, "from " + juce::String(juce::roundToInt(Settings::toneToCutoff(start))) + " Hz, curve " + juce::String(juce::roundToInt(curve * 100.0f)) + " %, "
                        + (link ? "linked:" : "straight:") + line);

        // The very end is the same as without a filter.
        const auto last = swept.getNumSamples() - 2400;
        check(std::abs(swept.getRMSLevel(0, last, 2000) / open.getRMSLevel(0, last, 2000) - 1.0f) < 0.1f, "and open at the landing");
    }
    check(largestDifference(with(0.15f, 0.5f, true), with(0.15f, 0.5f, false)) < 1.0e-5f, "at 50 % the curve is a straight line, so the link changes nothing");

    // A project from 1.0.0 has no filter start and no link in it.
    Daw daw;
    daw.capture(pluck(daw.rate), 16.0);
    juce::MemoryBlock project;
    daw.plugin.getStateInformation(project);
    auto state = juce::ValueTree::readFromData(project.getData(), project.getSize());
    state.setProperty("version", 1, nullptr);
    for (auto child : state)
    {
        child.removeProperty("link", nullptr);
        if (child.hasProperty("tone"))
            child.setProperty("tone", 0.65f, nullptr);
    }
    juce::MemoryOutputStream old;
    state.writeToStream(old);
    Daw reopened;
    reopened.plugin.setStateInformation(old.getData(), static_cast<int>(old.getDataSize()));
    const auto settings = reopened.plugin.getSettings();
    check(! settings.link && std::abs(settings.startCutoff() - 1115.0) < 20.0, "a project from 1.0.0 starts about as dark as before");
}

void moving()
{
    std::cout << "tempo, jumps and bounces" << std::endl;
    Daw daw;
    daw.capture(pluck(daw.rate), 16.0);
    const auto normal = daw.playSilence(8.0, 10.0);
    daw.stop();

    // The cycle starts in the middle of the riser.
    daw.playSilence(13.0, 2.0);
    const auto jump = daw.playSilence(14.5, 2.0);
    check(largestStep(jump) < 0.35f && lastLoud(jump) < daw.samplesFor(1.5), "a jump into the riser still lands right");
    const auto stopped = daw.stop(8);
    check(lastLoud(stopped) < 0, "silent after it has landed");
    daw.playSilence(13.0, 2.5);
    const auto cut = daw.stop(8);
    check(lastLoud(cut) < static_cast<int>(daw.rate * 0.011) && largestStep(cut) < 0.35f, "fades out when playback stops");

    // Turn knobs while it plays.
    auto blocks = 0;
    daw.betweenBlocks = [&]
    {
        auto settings = daw.plugin.getSettings();
        settings.space = static_cast<float>(0.5 + 0.4 * std::sin(blocks * 0.1));
        settings.level = static_cast<float>(-3.0 * std::sin(blocks * 0.07));
        daw.plugin.setSettings(settings);
        if (++blocks % 10 == 0)
            juce::Thread::sleep(5);
    };
    check(largestStep(daw.playSilence(12.0, 4.5)) < 0.45f, "no clicks while the knobs turn");
    daw.betweenBlocks = nullptr;
    daw.stop();
    daw.plugin.setSettings({});
    daw.settle();

    // A slower song: same bar, longer riser.
    daw.bpm = 90.0;
    daw.playSilence(8.0, 1.0);
    for (int i = 0; i < 500 && std::abs(daw.plugin.getRisers()[0].bpm - 90.0) > 1.0e-6; ++i)
        juce::Thread::sleep(10);
    daw.settle();
    const auto slow = daw.playSilence(8.0, 10.0);
    check(firstLoud(slow) >= daw.samplesFor(4.0) && std::abs(firstLoud(slow, 1.0e-5f) - daw.samplesFor(4.0)) < daw.samplesFor(0.3)
              && lastLoud(slow) < daw.samplesFor(8.0) && daw.samplesFor(8.0) - lastLoud(slow, 1.0e-4f) < 600, "follows a new tempo");
    daw.stop();

    // A bounce at yet another tempo, straight after opening the project.
    juce::MemoryBlock project;
    daw.plugin.getStateInformation(project);
    Daw bounce;
    bounce.plugin.setStateInformation(project.getData(), static_cast<int>(project.getSize()));
    bounce.plugin.setNonRealtime(true);
    const auto bounced = bounce.playSilence(8.0, 10.0);
    check(std::abs(firstLoud(bounced, 1.0e-5f) - daw.rate * 2.0) < daw.rate * 0.2 && largestDifference(bounced, normal) < 1.0e-4f, "a bounce has the riser at once, at its own tempo");
    bounce.plugin.setNonRealtime(false);

    // Accelerating from 90 to 130.
    Daw ramp;
    ramp.bpm = 90.0;
    ramp.capture(pluck(ramp.rate), 16.0);
    Buffer part(2, ramp.block);
    auto beat = 10.0;
    auto loudest = 0.0f, tail = 0.0f;
    while (beat < 18.0)
    {
        part.clear();
        ramp.bpm = 90.0 + 5.0 * (beat - 10.0);
        const auto out = ramp.play(part, beat);
        if (beat >= 16.0)
            tail = juce::jmax(tail, out.getMagnitude(0, out.getNumSamples()));
        loudest = juce::jmax(loudest, largestStep(out));
        beat += ramp.block / ramp.samplesPerBeat();
    }
    check(loudest < 0.35f && tail <= 0.0f, "lands right while the tempo changes");
}

void editing()
{
    std::cout << "editing" << std::endl;
    Daw daw;
    auto& plugin = daw.plugin;
    plugin.duplicate();
    plugin.remove();
    plugin.listen();
    check(! plugin.canUndo() && ! plugin.isListening(), "nothing to edit, nothing happens");

    daw.capture(pluck(daw.rate), 16.0);
    daw.capture(pluck(daw.rate), 32.0);
    check(plugin.getRisers().size() == 2 && std::abs(plugin.getSelected()->landing - 32.0) < 1.0e-9, "the new riser is selected");

    auto settings = plugin.getSettings();
    settings.length = 0;
    plugin.rememberForUndo();
    plugin.setSettings(settings);
    plugin.select(plugin.getRisers()[0].id);
    check(plugin.getSettings().length == Settings().length, "each riser has its own knobs");

    plugin.duplicate();
    check(plugin.getRisers().size() == 3 && std::abs(plugin.getSelected()->landing - 20.0) < 1.0e-9, "duplicate goes one bar later");
    plugin.rememberForUndo();
    plugin.move(plugin.getSelected()->id, 40.0);
    check(std::abs(landingOf(daw, 2) - 40.0) < 1.0e-9, "move keeps the risers in order");
    daw.settle();
    const auto out = daw.playSilence(35.0, 6.0);
    check(firstLoud(out) >= daw.samplesFor(1.0) && lastLoud(out) < daw.samplesFor(5.0) && lastLoud(out, 1.0e-4f) > daw.samplesFor(4.9), "and it plays there");
    daw.stop();

    plugin.undo();
    check(std::abs(landingOf(daw, 1) - 20.0) < 1.0e-9, "undo the move");
    plugin.undo();
    check(plugin.getRisers().size() == 2, "undo the copy");
    plugin.undo();
    check(plugin.getRisers()[1].settings.length == Settings().length, "undo the knob");
    plugin.redo();
    plugin.redo();
    plugin.redo();
    check(std::abs(landingOf(daw, 2) - 40.0) < 1.0e-9 && ! plugin.canRedo(), "redo all of it");
    plugin.remove();
    check(plugin.getRisers().size() == 2 && plugin.getSelected().has_value(), "remove selects a neighbour");
    daw.settle();

    // Listening works while the DAW is stopped.
    plugin.select(plugin.getRisers()[0].id);
    plugin.listen();
    check(plugin.isListening(), "listens");
    const auto length = daw.samplesFor(4.0);
    const auto heard = daw.stop(length / daw.block + 20);
    check(rms(heard, 0, length / 4) < rms(heard, length * 3 / 4, length / 4) && heard.getMagnitude(length, 4000) > 0.05f, "the riser, and then the sound");
    plugin.stopListening();
    const auto quiet = daw.stop(10);
    check(! plugin.isListening() && lastLoud(quiet) < static_cast<int>(daw.rate * 0.011), "stops listening");
    plugin.listen();
    daw.stop(juce::roundToInt(daw.rate * 7.0) / daw.block);
    check(! plugin.isListening(), "listening ends by itself");

    juce::String error;
    const auto file = plugin.exportSelected(error);
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    check(reader != nullptr && reader->lengthInSamples == length && reader->numChannels == 2 && juce::exactlyEqual(reader->sampleRate, daw.rate),
          "exports " + file.getFileName());
    if (reader != nullptr)
    {
        Buffer read(2, length);
        reader->read(&read, 0, length, 0, true, true);
        check(largestDifference(read, daw.playSilence(12.0, 4.0)) < 1.0e-5f, "the file is what the plugin plays");
        check(plugin.exportSelected(error) == file, "dragging again uses the same file");
    }
    file.deleteFile();
}

void projects()
{
    std::cout << "project file" << std::endl;
    Daw daw;
    daw.capture(pluck(daw.rate), 16.0);
    daw.plugin.duplicate();
    auto settings = daw.plugin.getSettings();
    settings.tone = 0.2f;
    settings.link = true;
    settings.level = -4.0f;
    daw.plugin.setSettings(settings);
    daw.plugin.select(daw.plugin.getRisers()[1].id);
    daw.settle();
    const auto before = daw.playSilence(11.0, 10.0);
    juce::MemoryBlock project;
    daw.plugin.getStateInformation(project);
    std::cout << "        " << project.getSize() / 1024 << " kB with one sound and two risers" << std::endl;
    check(project.getSize() < 700 * 1024, "small, because copies share their sound");

    Daw other;
    other.plugin.setStateInformation(project.getData(), static_cast<int>(project.getSize()));
    other.settle();
    check(other.plugin.getRisers().size() == 2 && other.plugin.getSettings() == settings, "risers, knobs and selection come back");
    check(largestDifference(other.playSilence(11.0, 10.0), before) < 1.0e-4f, "and sound the same");

    Daw fast(96000.0);
    fast.plugin.setStateInformation(project.getData(), static_cast<int>(project.getSize()));
    fast.settle();
    const auto at96 = fast.playSilence(11.0, 10.0);
    check(firstLoud(at96) >= fast.samplesFor(1.0) && lastLoud(at96) < fast.samplesFor(9.0)
              && std::abs(rms(at96, 0, at96.getNumSamples()) / rms(before, 0, before.getNumSamples()) - 1.0f) < 0.15f, "also at 96 kHz");

    // Damaged files must not crash or change anything that matters.
    juce::Random random(3);
    for (int i = 0; i < 200; ++i)
    {
        auto damaged = project;
        for (int k = 0; k < 1 + i % 20; ++k)
            damaged[random.nextInt(static_cast<int>(i % 2 == 0 ? damaged.getSize() : 400))] = static_cast<char>(random.nextInt(256));
        if (i % 5 == 0)
            damaged.setSize(static_cast<size_t>(random.nextInt(static_cast<int>(damaged.getSize()))));
        other.plugin.setStateInformation(damaged.getData(), static_cast<int>(damaged.getSize()));
    }
    other.plugin.setStateInformation("x", 1);
    other.plugin.setStateInformation(nullptr, 0);
    check(other.settle(), "damaged project files do no harm");
    const auto out = other.playSilence(0.0, 40.0);
    check(std::isfinite(out.getMagnitude(0, out.getNumSamples())), "and the sound stays sane");
}

void window()
{
    std::cout << "window" << std::endl;
    Daw daw;
    daw.capture(pluck(daw.rate), 16.0);
    RaiseriEditor editor(daw.plugin);
    for (int i = 0; i < 60; ++i)
        editor.refresh();

    auto& timeline = editor.getTimeline();
    const auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto event = [&] (juce::Point<float> at, juce::Point<float> down, int modifiers)
    {
        return juce::MouseEvent(source, at, juce::ModifierKeys(modifiers), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &timeline, &timeline,
                                juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, at != down);
    };
    const auto from = timeline.getLandingPoint(16.0);
    const auto perBeat = (timeline.getLandingPoint(17.0) - from).x;
    const auto drag = [&] (float beats, int modifiers)
    {
        const auto start = timeline.getLandingPoint(landingOf(daw));
        timeline.mouseDown(event(start, start, modifiers));
        timeline.mouseDrag(event(start.translated(beats * perBeat, 0.0f), start, modifiers));
        timeline.mouseUp(event(start.translated(beats * perBeat, 0.0f), start, modifiers));
    };
    const int left = juce::ModifierKeys::leftButtonModifier;
    drag(0.05f, left);
    check(std::abs(landingOf(daw) - 16.0) < 1.0e-9 && daw.plugin.canUndo(), "a click does not move it");
    drag(3.4f, left);
    check(std::abs(landingOf(daw) - 20.0) < 1.0e-9, "dragging snaps to bars");
    drag(1.2f, left | juce::ModifierKeys::shiftModifier);
    check(std::abs(landingOf(daw) - 21.0) < 1.0e-9, "with Shift to beats");
    daw.plugin.undo();
    check(std::abs(landingOf(daw) - 20.0) < 1.0e-9, "one drag is one undo");
    timeline.keyPressed(juce::KeyPress(juce::KeyPress::leftKey));
    check(std::abs(landingOf(daw) - 16.0) < 1.0e-9, "arrow keys move it by a bar");
    check(! timeline.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)), "the space bar belongs to the DAW");

    const auto& parts = editor.getChildren();
    const auto found = std::find_if(parts.begin(), parts.end(), [] (auto* part) { return part->getName() == "Space"; });
    auto* space = found != parts.end() ? dynamic_cast<juce::Slider*>(*found) : nullptr;
    check(space != nullptr, "has a Space knob");
    const auto before = daw.plugin.getSettings();
    for (int i = 0; i < 20; ++i)
    {
        space->mouseWheelMove(event({ 5.0f, 5.0f }, { 5.0f, 5.0f }, 0), { 0.0f, 0.1f, false, false, false });
        juce::Thread::sleep(2);
    }
    check(daw.plugin.getSettings().space > before.space + 0.05f, "the wheel turns a knob");
    daw.plugin.undo();
    check(daw.plugin.getSettings() == before && std::abs(landingOf(daw) - 16.0) < 1.0e-9, "a turn of the wheel is one undo");

    const auto key = std::find_if(parts.begin(), parts.end(), [] (auto* part) { return part->getTitle() == "Link Tone to Curve"; });
    auto* link = key != parts.end() ? dynamic_cast<juce::Button*>(*key) : nullptr;
    check(link != nullptr, "has a link key");
    link->setToggleState(true, juce::sendNotificationSync);
    editor.refresh();
    check(daw.plugin.getSettings().link && link->getToggleState(), "the link key links");
    daw.plugin.undo();
    editor.refresh();
    check(daw.plugin.getSettings() == before && ! link->getToggleState(), "and that is one undo");

    check(! editor.keyPressed(juce::KeyPress(juce::KeyPress::leftKey)), "arrow keys need a click on the timeline");
    check(editor.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)) && daw.plugin.getRisers().empty(), "Delete removes the riser");
    check(! editor.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)), "and belongs to the DAW when there is none");
}

// The groups do not depend on each other, so they can run at the same time.
const std::vector<std::pair<juce::String, void (*)()>> groups {
    { "capture", captureAndPlay }, { "placing", placing }, { "hosts", differentHosts }, { "knobs", knobs }, { "filter", filter },
    { "moving", moving }, { "editing", editing }, { "projects", projects }, { "window", window }
};

//==============================================================================
// One thread plays and another one edits, as fast as they can.
void stress()
{
    Daw daw;
    daw.capture(pluck(daw.rate), 16.0);
    std::atomic<bool> done { false };
    std::thread dawThread([&]
    {
        for (int round = 0; ! done; ++round)
        {
            daw.play(pluck(daw.rate), round % 3 * 5.0);
            daw.stop();
        }
    });
    juce::Random random(5);
    const auto end = juce::Time::getMillisecondCounter() + 6000;
    auto& plugin = daw.plugin;
    while (juce::Time::getMillisecondCounter() < end)
    {
        auto settings = plugin.getSettings();
        switch (random.nextInt(12))
        {
            case 0: plugin.toggleCapture(); break;
            case 1: plugin.duplicate(); break;
            case 2: plugin.remove(); break;
            case 3: plugin.undo(); break;
            case 4: plugin.redo(); break;
            case 5: plugin.listen(); break;
            case 6: plugin.stopListening(); break;
            case 7: if (const auto r = plugin.getSelected()) plugin.move(r->id, random.nextInt(40)); break;
            case 8: { juce::MemoryBlock state; plugin.getStateInformation(state); plugin.setStateInformation(state.getData(), static_cast<int>(state.getSize())); break; }
            default:
                settings.space = random.nextFloat();
                settings.level = -random.nextFloat() * 20.0f;
                settings.length = random.nextInt(4);
                plugin.setSettings(settings);
                break;
        }
        while (plugin.getRisers().size() > 6)
            plugin.remove();
        juce::Thread::sleep(random.nextInt(15));
    }
    done = true;
    dawThread.join();
    check(true, "survived");
}

//==============================================================================
void snapshots(const juce::File& folder)
{
    folder.createDirectory();
    const auto save = [&folder] (RaiseriEditor& editor, const juce::String& name)
    {
        for (int i = 0; i < 40; ++i)
            editor.refresh();
        const auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 2.0f);
        const auto file = folder.getChildFile(name + ".png");
        file.deleteFile();
        juce::FileOutputStream stream(file);
        juce::PNGImageFormat().writeImageToStream(image, stream);
        std::cout << "  " << file.getFullPathName() << std::endl;
    };

    // Chords on most bars, with a break before bar 9 and bar 17.
    Daw daw;
    const auto chord = pluck(daw.rate, 1.9, 0.9f);
    Buffer song(2, daw.samplesFor(96.0));
    song.clear();
    for (const auto& [beat, gain] : std::initializer_list<std::pair<double, float>> {
             { 0, .4f }, { 4, .5f }, { 8, .4f }, { 12, .5f }, { 16, .4f }, { 20, .5f }, { 32, 1.0f }, { 36, .8f }, { 39, .5f }, { 40, .9f },
             { 44, .8f }, { 48, 1.0f }, { 52, .8f }, { 64, 1.0f }, { 68, .8f }, { 72, .9f }, { 76, .8f }, { 80, 1.0f }, { 84, .8f } })
        for (int channel = 0; channel < 2; ++channel)
            song.addFrom(channel, daw.samplesFor(beat), chord, channel, 0, juce::jmin(chord.getNumSamples(), song.getNumSamples() - daw.samplesFor(beat)), gain);
    const auto part = [&] (double from, double beats)
    {
        Buffer result(2, daw.samplesFor(beats));
        for (int channel = 0; channel < 2; ++channel)
            result.copyFrom(channel, 0, song, channel, daw.samplesFor(from), result.getNumSamples());
        return result;
    };

    RaiseriEditor editor(daw.plugin);
    save(editor, "1-ready");
    daw.play(song, 0.0);
    daw.stop();
    daw.plugin.toggleCapture();
    daw.play(part(28.0, 2.0), 28.0);
    save(editor, "2-armed");
    daw.play(part(30.0, 4.5), 30.0);
    save(editor, "3-capturing");
    daw.play(part(34.5, 3.0), 34.5);
    daw.stop();
    daw.settle();
    auto settings = daw.plugin.getSettings();
    settings.length = 3;
    daw.plugin.setSettings(settings);
    daw.settle();
    save(editor, "4-one-riser");

    daw.plugin.toggleCapture();
    daw.play(part(60.0, 9.0), 60.0);
    daw.stop();
    daw.settle();
    settings = { 3, 1, 0.82f, 0.15f, 0.7f, -3.0f, true };
    daw.plugin.setSettings(settings);
    daw.settle();
    save(editor, "5-two-risers");
    daw.plugin.select(daw.plugin.getRisers()[0].id);
    daw.play(part(24.0, 5.3), 24.0);
    save(editor, "6-playing");
    daw.stop();
}

void writeAudio(const juce::File& folder)
{
    folder.createDirectory();
    const auto capture = raiseri::Capture::make(pluck(48000.0), 48000.0, 0);
    const auto write = [&] (const juce::String& name, const Settings& settings)
    {
        const auto riser = raiseri::render(*capture, settings, 120.0, 4.0, 48000.0);
        const auto sound = raiseri::soundAt(*capture, 48000.0);
        Buffer both(2, riser->audio.getNumSamples() + sound.getNumSamples());
        for (int channel = 0; channel < 2; ++channel)
        {
            both.copyFrom(channel, 0, riser->audio, channel, 0, riser->audio.getNumSamples());
            both.copyFrom(channel, riser->audio.getNumSamples(), sound, channel, 0, sound.getNumSamples());
        }
        const auto file = folder.getChildFile(name + ".wav");
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (auto writer = juce::WavAudioFormat().createWriterFor(stream, juce::AudioFormatWriterOptions().withSampleRate(48000.0).withNumChannels(2).withBitsPerSample(24)))
            writer->writeFromAudioSampleBuffer(both, 0, both.getNumSamples());
    };
    write("normal", {});
    write("2-bars-from-150-straight", { 3, 2, 0.95f, 0.08f, 0.75f, 0.0f, false });
    write("2-bars-from-150-linked", { 3, 2, 0.95f, 0.08f, 0.75f, 0.0f, true });
    write("2-bars-no-filter", { 3, 2, 0.95f, 1.0f, 0.75f, 0.0f });
}

void writeProject(const juce::File& file)
{
    Daw daw;
    daw.capture(pluck(daw.rate), 16.0);
    juce::MemoryBlock project;
    daw.plugin.getStateInformation(project);
    check(file.replaceWithData(project.getData(), project.getSize()), "writes " + file.getFullPathName());
}
} // namespace

int main(int argc, char* argv[])
{
    const juce::ScopedJuceInitialiser_GUI juceIsRunning;
    const juce::StringArray args(argv + 1, argc - 1);
    const auto file = [&args] { return juce::File::getCurrentWorkingDirectory().getChildFile(args[1]); };

    const auto group = std::find_if(groups.begin(), groups.end(), [&args] (const auto& g) { return g.first == args[0]; });
    if (args[0] == "quick")
        for (const auto& [name, run] : groups)
            run();
    else if (group != groups.end())
        group->second();
    else if (args[0] == "stress")
        stress();
    else if (args[0] == "snapshots" && args.size() == 2)
        snapshots(file());
    else if (args[0] == "audio" && args.size() == 2)
        writeAudio(file());
    else if (args[0] == "project" && args.size() == 2)
        writeProject(file());
    else
    {
        std::cerr << "usage: raiseri-test-host quick | <group> | stress | snapshots <dir> | audio <dir> | project <file>" << std::endl;
        return 2;
    }

    std::cout << (failures == 0 ? "all passed" : juce::String(failures) + " failed") << std::endl;
    return failures == 0 ? 0 : 1;
}
