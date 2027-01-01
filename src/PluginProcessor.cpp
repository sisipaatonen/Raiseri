#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>

using namespace raiseri;

namespace
{
constexpr double kLeadInSeconds = 0.005;
constexpr double kQuietSeconds = 0.03;          // this much silence has to come before a sound
constexpr double kShortestCapture = 0.05;       // seconds
constexpr double kGridSeconds = 0.035;          // sounds this close to a 1/16 note snap to it
constexpr float kFadeSeconds = 0.01f;
constexpr size_t kUndoSteps = 50;
constexpr int kStateVersion = 2;        // 1 had a fixed tone instead of the filter sweep
const juce::Identifier kState("RAISERI"), kRiser("RISER"), kCapture("CAPTURE");

bool isStale(const RaiseriProcessor::Riser& riser, double sampleRate)
{
    const auto& audio = riser.audio;
    return audio == nullptr || ! audio->settings.soundsLike(riser.settings)
        || std::abs(audio->bpm - riser.bpm) > 1.0e-6 || std::abs(audio->beatsPerBar - riser.beatsPerBar) > 1.0e-6
        || std::abs(audio->sampleRate - sampleRate) > 0.01;
}
} // namespace

RaiseriProcessor::RaiseriProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                      .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      Thread("Raiseri")
{
    startThread();
}

RaiseriProcessor::~RaiseriProcessor()
{
    stopThread(10000);
}

bool RaiseriProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    const auto mono = juce::AudioChannelSet::mono(), stereo = juce::AudioChannelSet::stereo();
    return (in == mono || in == stereo) && (out == in || out == stereo);
}

void RaiseriProcessor::prepareToPlay(double sampleRate, int)
{
    const juce::SpinLock::ScopedLockType lock(captureLock);
    if (stage.load() == Stage::capturing)
        stage = Stage::idle;

    captureBuffer.setSize(2, static_cast<int>((kLongestCapture + kLeadInSeconds) * sampleRate) + 1);
    leadIn.setSize(2, juce::jmax(1, static_cast<int>(kLeadInSeconds * sampleRate)));
    leadIn.clear();
    captured = leadInPosition = 0;
    quietSamples = static_cast<int>(sampleRate);
    captureDone = false;

    for (auto& voice : voices)
        voice.audio = nullptr;
    wasPlaying = false;
    measuredSlot = -1;
    currentSampleRate = sampleRate;     // the worker renders again if this is a new rate
}

//==============================================================================
// Audio thread

void RaiseriProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    const juce::ScopedNoDenormals noDenormals;
    const auto samples = buffer.getNumSamples();
    const auto inputs = juce::jmin(2, getTotalNumInputChannels());
    for (int channel = inputs; channel < buffer.getNumChannels(); ++channel)
    {
        if (channel == 1 && inputs == 1)
            buffer.copyFrom(1, 0, buffer, 0, 0, samples);
        else
            buffer.clear(channel, 0, samples);
    }
    if (samples == 0 || inputs == 0)
        return;

    const auto rate = currentSampleRate.load();
    auto playing = false;
    auto bpm = hostBpm.load();
    auto beat = freeBeat;
    auto beatsPerBar = hostBeatsPerBar.load();
    std::optional<double> barStart;

    if (auto* transport = getPlayHead())
    {
        if (const auto info = transport->getPosition())
        {
            playing = info->getIsPlaying();
            if (const auto tempo = info->getBpm(); tempo.hasValue() && *tempo > 1.0)
                bpm = *tempo;
            if (const auto signature = info->getTimeSignature(); signature.hasValue() && signature->numerator > 0 && signature->denominator > 0)
                beatsPerBar = 4.0 * signature->numerator / signature->denominator;
            if (const auto ppq = info->getPpqPosition())
                beat = *ppq;
            else if (const auto seconds = info->getTimeInSeconds())
                beat = *seconds * bpm / 60.0;
            if (const auto start = info->getPpqPositionOfLastBarStart())
                barStart = *start;
        }
    }

    const auto samplesPerBeat = rate * 60.0 / bpm;
    const auto beatsPerSample = 1.0 / samplesPerBeat;
    const auto now = juce::Time::getMillisecondCounter();
    if (std::abs(bpm - hostBpm.load()) > 1.0e-6)
        tempoChangedAt = now;

    const auto jumped = playing && (! wasPlaying || std::abs(beat - expectedBeat) > 0.02);
    hostBpm = bpm;
    hostBeatsPerBar = beatsPerBar;
    hostBarStart = barStart.value_or(std::floor(beat / beatsPerBar) * beatsPerBar);
    playhead = beat;
    hostPlaying = playing;
    lastBlockTime = now;

    // A bounce runs faster than the worker, so get everything ready right here.
    if (isNonRealtime())
    {
        followTempo(true);
        while (renderNext()) {}
    }

    processCapture(buffer, inputs, playing, jumped, beat, beatsPerSample);
    if (playing)
        measureTrack(buffer, inputs, beat, beatsPerSample);

    if (const juce::SpinLock::ScopedTryLockType lock(playlistLock); lock.isLocked())
        current = playlist;
    if (current != nullptr)
    {
        processRisers(buffer, playing, beat, samplesPerBeat);
        processListening(buffer);
    }

    wasPlaying = playing;
    expectedBeat = beat + samples * beatsPerSample;
    freeBeat = playing ? expectedBeat : beat;
}

void RaiseriProcessor::processCapture(const juce::AudioBuffer<float>& buffer, int channels, bool playing, bool jumped,
                                      double beat, double beatsPerSample)
{
    const juce::SpinLock::ScopedTryLockType lock(captureLock);
    if (! lock.isLocked() || captureDone.load())
        return;

    const auto rate = currentSampleRate.load();
    const auto needsQuiet = static_cast<int>(rate * kQuietSeconds);
    const auto leadSize = leadIn.getNumSamples();

    // A take ends when playback stops or jumps. Very short ones are not worth keeping.
    if (stage.load() == Stage::capturing && captureWasPlaying && (jumped || ! playing))
    {
        if (captured > leadSize + static_cast<int>(rate * kShortestCapture))
        {
            captureDone = true;
            return;
        }
        stage = Stage::armed;
    }

    // A sound that is there when playback starts counts as a new sound.
    if (jumped)
        quietSamples = needsQuiet;

    const auto beatsPerBar = hostBeatsPerBar.load();
    const auto toNextBar = [&] (double position)
    {
        const auto bars = (position - hostBarStart.load()) / beatsPerBar;
        return (std::ceil(bars - 1.0e-9) - bars) * beatsPerBar;
    };

    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        const auto left = buffer.getSample(0, i), right = buffer.getSample(channels - 1, i);
        const auto loud = juce::jmax(std::abs(left), std::abs(right)) >= kThreshold;

        if (stage.load() == Stage::armed)
        {
            const auto position = beat + i * beatsPerSample;
            const auto busy = loud && quietSamples < needsQuiet;
            if (busy)
                waitingForBar = playing;
            const auto onBar = busy && playing && toNextBar(position) < beatsPerSample;

            if ((loud && quietSamples >= needsQuiet) || onBar)
            {
                for (int k = 0; k < leadSize; ++k)
                    for (int channel = 0; channel < 2; ++channel)
                        captureBuffer.setSample(channel, k, leadIn.getSample(channel, (leadInPosition + k) % leadSize));
                captured = leadSize;
                captureGoal = juce::jmin(captureBuffer.getNumSamples(), leadSize + static_cast<int>(beatsPerBar / beatsPerSample));
                captureWasPlaying = playing;
                captureRate = rate;
                captureBeat = position;
                stage = Stage::capturing;
            }
        }

        quietSamples = loud ? 0 : juce::jmin(quietSamples + 1, static_cast<int>(rate));
        leadIn.setSample(0, leadInPosition, left);
        leadIn.setSample(1, leadInPosition, right);
        leadInPosition = (leadInPosition + 1) % leadSize;

        if (stage.load() == Stage::capturing)
        {
            captureBuffer.setSample(0, captured, left);
            captureBuffer.setSample(1, captured, right);
            if (++captured >= captureGoal)
            {
                captureDone = true;
                return;
            }
        }
    }
}

void RaiseriProcessor::processRisers(juce::AudioBuffer<float>& buffer, bool playing, double beat, double samplesPerBeat)
{
    const auto samples = buffer.getNumSamples();
    const auto rate = currentSampleRate.load();
    const auto tolerance = static_cast<juce::int64>(rate * 0.001);

    std::array<float, 24> gains;
    for (size_t i = 0; i < voices.size(); ++i)
    {
        gains[i] = voices[i].gain;
        if (voices[i].id > 0)
            voices[i].stopping = true;      // unless it turns out below that it belongs here
    }

    if (playing)
    {
        for (const auto& item : current->items)
        {
            if (std::abs(item.audio->sampleRate - rate) > 0.01)
                continue;

            // Counted back from the landing, so the end is right even if the tempo has changed.
            const juce::int64 length = item.audio->audio.getNumSamples();
            const auto position = length - std::llround((item.landing - beat) * samplesPerBeat);
            if (position >= length || position + samples <= 0)
                continue;

            auto found = false;
            for (size_t i = 0; i < voices.size() && ! found; ++i)
            {
                auto& voice = voices[i];
                if (voice.id == item.id && voice.audio == &item.audio->audio && voice.stopping && voice.fade > 0.0f
                    && std::abs(voice.position - position) <= tolerance)
                {
                    voice.stopping = false;
                    gains[i] = item.gain;
                    found = true;
                }
            }
            if (! found)
            {
                startVoice(item.id, item.audio->audio, item.audio, position, item.gain);
                for (size_t i = 0; i < voices.size(); ++i)
                    if (voices[i].id == item.id && ! voices[i].stopping)
                        gains[i] = item.gain;
            }
        }
    }

    for (size_t i = 0; i < voices.size(); ++i)
        if (voices[i].audio != nullptr && voices[i].id > 0)
            playVoice(voices[i], buffer, gains[i]);
}

// Listening is a voice with the id -1. It runs on its own clock.
void RaiseriProcessor::processListening(juce::AudioBuffer<float>& buffer)
{
    if (current->listenNumber != listenSeen)
    {
        listenSeen = current->listenNumber;
        for (auto& voice : voices)
            if (voice.id < 0)
                voice.stopping = true;
        if (current->listening != nullptr)
            startVoice(-1, *current->listening, current->listening, 0, 1.0f);
    }

    auto active = false;
    for (auto& voice : voices)
    {
        if (voice.audio == nullptr || voice.id >= 0)
            continue;
        playVoice(voice, buffer, 1.0f);
        active = active || (voice.audio != nullptr && ! voice.stopping);
    }
    if (! active)
        listenFinished = listenSeen;
}

void RaiseriProcessor::startVoice(juce::int64 id, const juce::AudioBuffer<float>& audio, std::shared_ptr<const void> keepAlive,
                                  juce::int64 position, float gain)
{
    for (auto& voice : voices)
    {
        if (voice.audio != nullptr)
            continue;
        voice.id = id;
        voice.audio = &audio;
        voice.keepAlive = std::move(keepAlive);
        voice.position = position;
        voice.gain = gain;
        voice.fade = position <= 0 ? 1.0f : 0.0f;   // the start of a riser is silent anyway
        voice.stopping = false;
        return;
    }
}

void RaiseriProcessor::playVoice(Voice& voice, juce::AudioBuffer<float>& buffer, float targetGain)
{
    const auto samples = buffer.getNumSamples();
    const auto channels = juce::jmin(2, buffer.getNumChannels());
    const auto fadeStep = (voice.stopping ? -1.0f : 1.0f) / (kFadeSeconds * static_cast<float>(currentSampleRate.load()));
    const auto gainStep = (targetGain - voice.gain) / static_cast<float>(samples);
    const auto length = voice.audio->getNumSamples();

    for (int i = 0; i < samples; ++i, ++voice.position)
    {
        voice.gain += gainStep;
        if (voice.position < 0)
            continue;
        voice.fade = juce::jlimit(0.0f, 1.0f, voice.fade + fadeStep);
        if (voice.position >= length || (voice.stopping && voice.fade <= 0.0f))
        {
            voice.audio = nullptr;
            voice.keepAlive.reset();    // never the last owner, see "shared"
            return;
        }
        for (int channel = 0; channel < channels; ++channel)
            buffer.addSample(channel, i, voice.audio->getSample(channel, static_cast<int>(voice.position)) * voice.gain * voice.fade);
    }
    voice.gain = targetGain;
    if (voice.stopping && voice.position < 0)
    {
        voice.audio = nullptr;
        voice.keepAlive.reset();
    }
}

void RaiseriProcessor::measureTrack(const juce::AudioBuffer<float>& buffer, int channels, double beat, double beatsPerSample)
{
    constexpr int step = 128;
    for (int from = 0; from < buffer.getNumSamples(); from += step)
    {
        const auto slot = static_cast<juce::int64>(std::floor((beat + from * beatsPerSample) * kSlotsPerBeat));
        if (slot < 0 || slot >= kTrackSlots)
            continue;

        auto level = 0.0f;
        for (int channel = 0; channel < channels; ++channel)
            level = juce::jmax(level, buffer.getMagnitude(channel, from, juce::jmin(step, buffer.getNumSamples() - from)));

        auto& stored = trackLevels[static_cast<size_t>(slot)];
        stored = slot == measuredSlot ? juce::jmax(stored.load(), level) : level;
        measuredSlot = slot;
    }
}

//==============================================================================
// Worker

void RaiseriProcessor::run()
{
    while (! threadShouldExit())
    {
        // Some DAWs stop calling as soon as playback stops.
        if (stage.load() == Stage::capturing && isHostSilent())
        {
            const juce::SpinLock::ScopedLockType lock(captureLock);
            if (captured > leadIn.getNumSamples() + static_cast<int>(captureRate * kShortestCapture))
                captureDone = true;
            else
                stage = Stage::armed;
        }

        if (captureDone.load())
            finishCapture();
        followTempo(false);
        while (! threadShouldExit() && renderNext()) {}
        tidyUp();

        // Lets the DAW know that there is something to save, once an edit is over.
        // JUCE's Audio Unit wrapper only passes this on together with a program change.
        if (const auto when = editedAt.load(); when != 0 && juce::Time::getMillisecondCounter() - when > 300)
        {
            editedAt = 0;
            updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true).withProgramChanged(true));
        }
        wait(20);
    }
}

void RaiseriProcessor::finishCapture()
{
    juce::AudioBuffer<float> audio;
    int onset = 0;
    {
        // While captureDone is set, the audio thread leaves the buffer alone.
        const juce::SpinLock::ScopedLockType lock(captureLock);
        if (stage.load() != Stage::capturing)
        {
            captureDone = false;
            return;
        }
        onset = leadIn.getNumSamples();
        audio.setSize(2, captured);
        for (int channel = 0; channel < 2; ++channel)
            audio.copyFrom(channel, 0, captureBuffer, channel, 0, captured);
    }

    Riser riser;
    riser.capture = Capture::make(std::move(audio), captureRate, onset);
    riser.bpm = hostBpm.load();
    riser.beatsPerBar = hostBeatsPerBar.load();

    const auto barStart = hostBarStart.load();
    const auto heard = captureBeat.load();
    const std::lock_guard lock(modelLock);
    riser.settings = nextSettings;
    if (const auto* selected = find(selectedId))
        riser.settings = selected->settings;

    if (captureWasPlaying)
    {
        // Exactly on the grid when the sound is close to it, otherwise exactly on the sound.
        const auto grid = barStart + std::round((heard - barStart) * 4.0) / 4.0;
        riser.landing = std::abs(grid - heard) * 60.0 / riser.bpm <= kGridSeconds ? grid : heard;
    }
    else
    {
        // Nobody knows where this belongs, so put it where there is room for it.
        const auto earliest = juce::jmax(heard, riser.beats());
        riser.landing = barStart + std::ceil((earliest - barStart) / riser.beatsPerBar - 1.0e-6) * riser.beatsPerBar;
    }

    addUndoStep();

    // A second try at the same place replaces the first.
    std::erase_if(risers, [&riser] (const Riser& other) { return std::abs(other.landing - riser.landing) < 0.05; });
    riser.id = ++lastId;
    selectedId = riser.id;
    risers.push_back(std::move(riser));
    std::sort(risers.begin(), risers.end(), [] (const Riser& a, const Riser& b) { return a.landing < b.landing; });
    publish();

    stage = Stage::idle;
    captureDone = false;
    edited();
}

// Gives the next riser the tempo of the song. Ones that have passed keep theirs,
// because a song can have many tempos.
void RaiseriProcessor::followTempo(bool offline)
{
    const auto bpm = hostBpm.load(), beatsPerBar = hostBeatsPerBar.load(), beat = playhead.load();
    if (lastBlockTime.load() == 0 || (! offline && juce::Time::getMillisecondCounter() - tempoChangedAt.load() < 150))
        return;

    const std::lock_guard lock(modelLock);
    const auto next = std::find_if(risers.begin(), risers.end(), [beat] (const Riser& riser) { return riser.landing > beat; });
    if (next == risers.end() || next->start() - beat > 4.0 * beatsPerBar || std::abs(next->bpm - bpm) < 1.0e-6)
        return;
    if (offline && next->start() < beat && next->audio != nullptr)
        return;     // already sounding
    next->bpm = bpm;
}

bool RaiseriProcessor::renderNext()
{
    const std::lock_guard oneAtATime(renderLock);
    const auto rate = currentSampleRate.load();
    Riser job;
    {
        const std::lock_guard lock(modelLock);
        // What the user is working on comes first.
        const auto* selected = find(selectedId);
        if (selected != nullptr && isStale(*selected, rate))
            job = *selected;
        else if (const auto stale = std::find_if(risers.begin(), risers.end(), [rate] (const Riser& r) { return isStale(r, rate); });
                 stale != risers.end())
            job = *stale;
    }
    if (job.id == 0)
        return false;

    const auto audio = render(*job.capture, job.settings, job.bpm, job.beatsPerBar, rate);

    const std::lock_guard lock(modelLock);
    shared.push_back(audio);
    if (auto* riser = find(job.id); riser != nullptr && riser->capture == job.capture)
        riser->audio = audio;
    publish();
    return true;
}

void RaiseriProcessor::publish()
{
    auto next = std::make_shared<Playlist>();
    for (const auto& riser : risers)
        if (riser.audio != nullptr)
            next->items.push_back({ riser.id, riser.landing, riser.settings.gain(), riser.audio });
    next->listening = listening;
    next->listenNumber = listenNumber;

    std::shared_ptr<const Playlist> ready = std::move(next);
    shared.push_back(ready);
    const juce::SpinLock::ScopedLockType lock(playlistLock);
    std::swap(playlist, ready);
}

void RaiseriProcessor::tidyUp()
{
    std::vector<std::shared_ptr<const void>> finished;
    const std::lock_guard lock(modelLock);
    for (auto& item : shared)
        if (item.use_count() == 1)
            finished.push_back(std::move(item));
    std::erase(shared, nullptr);
}

//==============================================================================
// Editing

RaiseriProcessor::Riser* RaiseriProcessor::find(juce::int64 id)
{
    const auto found = std::find_if(risers.begin(), risers.end(), [id] (const Riser& riser) { return riser.id == id; });
    return id != 0 && found != risers.end() ? &*found : nullptr;
}

void RaiseriProcessor::edited()
{
    editedAt = juce::jmax(juce::uint32(1), juce::Time::getMillisecondCounter());
}

void RaiseriProcessor::toggleCapture()
{
    auto expected = Stage::idle;
    if (stage.compare_exchange_strong(expected, Stage::armed))
    {
        waitingForBar = false;
        return;
    }

    const juce::SpinLock::ScopedLockType lock(captureLock);
    if (stage.load() == Stage::capturing && captured > leadIn.getNumSamples() + static_cast<int>(captureRate * kShortestCapture))
        captureDone = true;
    else if (! captureDone.load())
        stage = Stage::idle;
}

std::vector<RaiseriProcessor::Riser> RaiseriProcessor::getRisers() const
{
    const std::lock_guard lock(modelLock);
    return risers;
}

std::optional<RaiseriProcessor::Riser> RaiseriProcessor::getSelected() const
{
    const std::lock_guard lock(modelLock);
    for (const auto& riser : risers)
        if (riser.id == selectedId)
            return riser;
    return {};
}

void RaiseriProcessor::select(juce::int64 id)
{
    const std::lock_guard lock(modelLock);
    if (find(id) != nullptr)
        selectedId = id;
}

Settings RaiseriProcessor::getSettings() const
{
    const auto selected = getSelected();
    const std::lock_guard lock(modelLock);
    return selected ? selected->settings : nextSettings;
}

void RaiseriProcessor::setSettings(const Settings& settings)
{
    {
        const std::lock_guard lock(modelLock);
        nextSettings = settings;
        if (auto* riser = find(selectedId))
        {
            riser->settings = settings;
            publish();      // the level changes at once, the rest after rendering
        }
    }
    notify();
    edited();
}

void RaiseriProcessor::move(juce::int64 id, double landing)
{
    {
        const std::lock_guard lock(modelLock);
        auto* riser = find(id);
        if (riser == nullptr)
            return;
        riser->landing = juce::jmax(0.0, landing);
        std::sort(risers.begin(), risers.end(), [] (const Riser& a, const Riser& b) { return a.landing < b.landing; });
        publish();
    }
    edited();
}

void RaiseriProcessor::duplicate()
{
    {
        const std::lock_guard lock(modelLock);
        if (find(selectedId) == nullptr)
            return;

        // The first bar after it where no other riser lands.
        addUndoStep();
        auto copy = *find(selectedId);
        do
            copy.landing += copy.beatsPerBar;
        while (std::any_of(risers.begin(), risers.end(), [&copy] (const Riser& r) { return std::abs(r.landing - copy.landing) < 0.05; }));
        copy.id = ++lastId;
        selectedId = copy.id;
        risers.push_back(std::move(copy));
        std::sort(risers.begin(), risers.end(), [] (const Riser& a, const Riser& b) { return a.landing < b.landing; });
        publish();
    }
    edited();
}

void RaiseriProcessor::remove()
{
    {
        const std::lock_guard lock(modelLock);
        const auto* riser = find(selectedId);
        if (riser == nullptr)
            return;

        addUndoStep();
        nextSettings = riser->settings;
        const auto index = static_cast<size_t>(riser - risers.data());
        risers.erase(risers.begin() + static_cast<std::ptrdiff_t>(index));
        selectedId = risers.empty() ? 0 : risers[juce::jmin(index, risers.size() - 1)].id;
        publish();
    }
    edited();
}

//==============================================================================
// Undo

RaiseriProcessor::Snapshot RaiseriProcessor::snapshot() const
{
    // Without the finished audio, which is large and quick to make again.
    Snapshot result { risers, selectedId };
    for (auto& riser : result.risers)
        riser.audio = nullptr;
    return result;
}

void RaiseriProcessor::restore(const Snapshot& step)
{
    auto restored = step.risers;
    for (auto& riser : restored)
        if (const auto* now = find(riser.id); now != nullptr && now->capture == riser.capture)
            riser.audio = now->audio;       // plays until the new one is ready
    risers = std::move(restored);
    selectedId = step.selected;
    if (const auto* selected = find(selectedId))
        nextSettings = selected->settings;
    publish();
}

void RaiseriProcessor::rememberForUndo()
{
    const std::lock_guard lock(modelLock);
    addUndoStep();
}

void RaiseriProcessor::addUndoStep()
{
    undoSteps.push_back(snapshot());
    if (undoSteps.size() > kUndoSteps)
        undoSteps.erase(undoSteps.begin());
    redoSteps.clear();
}

bool RaiseriProcessor::canUndo() const
{
    const std::lock_guard lock(modelLock);
    return ! undoSteps.empty();
}

bool RaiseriProcessor::canRedo() const
{
    const std::lock_guard lock(modelLock);
    return ! redoSteps.empty();
}

void RaiseriProcessor::undo()
{
    {
        const std::lock_guard lock(modelLock);
        if (undoSteps.empty())
            return;
        redoSteps.push_back(snapshot());
        restore(undoSteps.back());
        undoSteps.pop_back();
    }
    notify();
    edited();
}

void RaiseriProcessor::redo()
{
    {
        const std::lock_guard lock(modelLock);
        if (redoSteps.empty())
            return;
        undoSteps.push_back(snapshot());
        restore(redoSteps.back());
        redoSteps.pop_back();
    }
    notify();
    edited();
}

//==============================================================================
// Listening and exporting

void RaiseriProcessor::listen()
{
    const auto riser = getSelected();
    if (! riser || riser->audio == nullptr)
        return;

    // The riser, and then the sound it leads to.
    const auto& swell = riser->audio->audio;
    const auto sound = soundAt(*riser->capture, riser->audio->sampleRate);
    auto both = std::make_shared<juce::AudioBuffer<float>>(2, swell.getNumSamples() + sound.getNumSamples());
    for (int channel = 0; channel < 2; ++channel)
    {
        both->copyFrom(channel, 0, swell.getReadPointer(channel), swell.getNumSamples(), riser->settings.gain());
        both->copyFrom(channel, swell.getNumSamples(), sound, channel, 0, sound.getNumSamples());
    }
    const auto fade = juce::jmin(sound.getNumSamples(), static_cast<int>(riser->audio->sampleRate * 0.25));
    both->applyGainRamp(both->getNumSamples() - fade, fade, 1.0f, 0.0f);

    const std::lock_guard lock(modelLock);
    listening = both;
    shared.push_back(listening);
    ++listenNumber;
    publish();
}

void RaiseriProcessor::stopListening()
{
    const std::lock_guard lock(modelLock);
    listening = nullptr;
    ++listenNumber;
    publish();
}

bool RaiseriProcessor::isListening() const
{
    const std::lock_guard lock(modelLock);
    return listening != nullptr && listenFinished.load() != listenNumber;
}

juce::File RaiseriProcessor::exportSelected(juce::String& error)
{
    const auto riser = getSelected();
    if (! riser || riser->audio == nullptr)
    {
        error = "There is no riser to drag yet.";
        return {};
    }

    const auto gain = riser->settings.gain();
    if (riser->audio == exported && juce::exactlyEqual(gain, exportedGain) && exportedFile.existsAsFile())
        return exportedFile;

    auto audio = riser->audio->audio;
    audio.applyGain(juce::jmin(gain, 1.0f / juce::jmax(1.0e-6f, audio.getMagnitude(0, audio.getNumSamples()))));

    // Sandboxed DAWs, such as GarageBand, may not write to the Music folder.
    const auto musical = getMusical();
    const auto bar = juce::roundToInt(std::floor((riser->landing + 1.0e-6) / musical.beatsPerBar)) + 1;
    const auto name = juce::String("Raiseri ") + kLengths[static_cast<size_t>(riser->settings.length)].name + " to bar " + juce::String(bar);
    for (const auto place : { juce::File::userMusicDirectory, juce::File::tempDirectory })
    {
        const auto folder = juce::File::getSpecialLocation(place).getChildFile("Raiseri");
        if (folder.createDirectory().failed())
            continue;

        const auto file = folder.getNonexistentChildFile(name, ".wav", false);
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (stream == nullptr)
            continue;
        auto writer = juce::WavAudioFormat().createWriterFor(stream, juce::AudioFormatWriterOptions()
                                                                         .withSampleRate(riser->audio->sampleRate)
                                                                         .withNumChannels(2)
                                                                         .withBitsPerSample(24));
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()))
            continue;
        writer.reset();

        exported = riser->audio;
        exportedGain = gain;
        exportedFile = file;
        return file;
    }
    error = "Could not write the audio file. Check that the disk has room.";
    return {};
}

//==============================================================================
// For the display

RaiseriProcessor::Musical RaiseriProcessor::getMusical() const
{
    return { hostBeatsPerBar.load(), hostBarStart.load(), hostBpm.load() };
}

bool RaiseriProcessor::isHostSilent() const
{
    return lastBlockTime.load() == 0 || juce::Time::getMillisecondCounter() - lastBlockTime.load() > 400;
}

bool RaiseriProcessor::isPlaying() const
{
    return hostPlaying.load() && ! isHostSilent();
}

float RaiseriProcessor::getTrackLevel(juce::int64 slot) const
{
    return slot >= 0 && slot < kTrackSlots ? trackLevels[static_cast<size_t>(slot)].load() : 0.0f;
}

//==============================================================================
// Project file

void RaiseriProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::ValueTree state(kState);
    state.setProperty("version", kStateVersion, nullptr);

    const auto write = [] (juce::ValueTree& tree, const Settings& s)
    {
        tree.setProperty("length", s.length, nullptr);
        tree.setProperty("grab", s.grab, nullptr);
        tree.setProperty("space", s.space, nullptr);
        tree.setProperty("tone", s.tone, nullptr);
        tree.setProperty("curve", s.curve, nullptr);
        tree.setProperty("level", s.level, nullptr);
        tree.setProperty("link", s.link, nullptr);
    };

    {
        const std::lock_guard lock(modelLock);
        write(state, nextSettings);
        std::vector<const Capture*> captures;       // copies of a riser share one
        for (const auto& riser : risers)
        {
            auto index = std::find(captures.begin(), captures.end(), riser.capture.get()) - captures.begin();
            if (index == static_cast<std::ptrdiff_t>(captures.size()))
            {
                captures.push_back(riser.capture.get());
                juce::ValueTree tree(kCapture);
                tree.setProperty("flac", riser.capture->flac, nullptr);
                tree.setProperty("gain", riser.capture->flacGain, nullptr);
                tree.setProperty("onset", riser.capture->onset, nullptr);
                state.appendChild(tree, nullptr);
            }
            juce::ValueTree tree(kRiser);
            write(tree, riser.settings);
            tree.setProperty("capture", static_cast<int>(index), nullptr);
            tree.setProperty("landing", riser.landing, nullptr);
            tree.setProperty("bpm", riser.bpm, nullptr);
            tree.setProperty("beatsPerBar", riser.beatsPerBar, nullptr);
            tree.setProperty("selected", riser.id == selectedId, nullptr);
            state.appendChild(tree, nullptr);
        }
    }

    juce::MemoryOutputStream stream(destination, false);
    state.writeToStream(stream);
}

void RaiseriProcessor::setStateInformation(const void* data, int size)
{
    const auto state = juce::ValueTree::readFromData(data, static_cast<size_t>(juce::jmax(0, size)));
    if (! state.hasType(kState))
        return;

    const auto number = [] (const juce::ValueTree& tree, const char* name, double low, double high, double fallback)
    {
        const auto value = static_cast<double>(tree.getProperty(name, fallback));
        return std::isfinite(value) ? juce::jlimit(low, high, value) : fallback;
    };
    const auto isOld = number(state, "version", 1, 1000, 1) < 2;
    const auto read = [&number, isOld] (const juce::ValueTree& tree)
    {
        Settings s;
        s.length = static_cast<int>(number(tree, "length", 0, static_cast<double>(kLengths.size() - 1), s.length));
        s.grab = static_cast<int>(number(tree, "grab", 0, static_cast<double>(kGrabs.size() - 1), s.grab));
        s.space = static_cast<float>(number(tree, "space", 0, 1, s.space));
        s.tone = static_cast<float>(number(tree, "tone", 0, 1, s.tone));
        s.curve = static_cast<float>(number(tree, "curve", 0, 1, s.curve));
        s.level = static_cast<float>(number(tree, "level", Settings::kLowestLevel, Settings::kHighestLevel, s.level));
        s.link = tree.getProperty("link", false);
        if (isOld)      // start about as dark as the riser used to
            s.tone = static_cast<float>(Settings::cutoffToTone(159.0 * std::pow(20.0, s.tone)));
        return s;
    };

    std::vector<std::shared_ptr<const Capture>> captures;
    std::vector<Riser> loaded;
    std::vector<bool> isSelected;
    for (const auto& tree : state)
    {
        if (tree.hasType(kCapture))
        {
            const auto* flac = tree.getProperty("flac").getBinaryData();
            captures.push_back(flac == nullptr ? nullptr : Capture::fromFlac(*flac, static_cast<float>(number(tree, "gain", 0.0, 100.0, 1.0)),
                                                                             static_cast<int>(number(tree, "onset", 0.0, 1.0e6, 0.0))));
        }
        else if (tree.hasType(kRiser))
        {
            const auto index = static_cast<size_t>(juce::jmax(0, static_cast<int>(tree.getProperty("capture"))));
            if (index >= captures.size() || captures[index] == nullptr)
                continue;
            Riser riser;
            riser.capture = captures[index];
            riser.settings = read(tree);
            riser.landing = number(tree, "landing", 0.0, 1.0e6, 0.0);
            riser.bpm = number(tree, "bpm", 5.0, 999.0, 120.0);
            riser.beatsPerBar = number(tree, "beatsPerBar", 0.25, 64.0, 4.0);
            loaded.push_back(riser);
            isSelected.push_back(tree.getProperty("selected"));
        }
    }

    {
        const std::lock_guard lock(modelLock);
        risers.clear();
        selectedId = 0;
        for (size_t i = 0; i < loaded.size(); ++i)
        {
            loaded[i].id = ++lastId;
            if (isSelected[i] || selectedId == 0)
                selectedId = lastId;
            risers.push_back(loaded[i]);
        }
        std::sort(risers.begin(), risers.end(), [] (const Riser& a, const Riser& b) { return a.landing < b.landing; });
        nextSettings = read(state);
        undoSteps.clear();
        redoSteps.clear();
        listening = nullptr;
        ++listenNumber;
        publish();
    }
    notify();
}

juce::AudioProcessorEditor* RaiseriProcessor::createEditor()
{
    return new RaiseriEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new RaiseriProcessor();
}
