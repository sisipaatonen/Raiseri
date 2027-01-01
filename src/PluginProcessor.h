#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>
#include "Riser.h"

// Records the first moment of a sound, makes a riser from it on a background
// thread, and plays that riser so that it ends exactly where the sound starts.
//
// The list of risers belongs to the message thread and the worker, behind a mutex.
// The audio thread only ever sees a finished Playlist.
class RaiseriProcessor final : public juce::AudioProcessor,
                               private juce::Thread
{
public:
    enum class Stage
    {
        idle,
        armed,      // waits for a sound
        capturing
    };

    struct Riser
    {
        juce::int64 id = 0;
        std::shared_ptr<const raiseri::Capture> capture;
        raiseri::Settings settings;
        double landing = 0.0;       // beats from the start of the song
        double bpm = 120.0;         // around the landing
        double beatsPerBar = 4.0;
        std::shared_ptr<const raiseri::Rendered> audio;     // can be behind the settings for a moment

        double beats() const { return settings.beats(beatsPerBar); }
        double start() const { return landing - beats(); }
    };

    struct Musical      // what the DAW said last
    {
        double beatsPerBar = 4.0;
        double barStart = 0.0;      // beats
        double bpm = 120.0;
    };

    // The display divides the song into slots of a 1/32 note.
    static constexpr int kSlotsPerBeat = 8;
    static constexpr float kThreshold = 0.0056f;            // -45 dB
    static constexpr double kLongestCapture = 4.0;          // seconds

    RaiseriProcessor();
    ~RaiseriProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }

    // A riser plays before its sound, when the track is still silent. Some DAWs stop
    // calling a plugin on a silent track once its tail is over, so this one has no end.
    double getTailLengthSeconds() const override { return std::numeric_limits<double>::infinity(); }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    //==============================================================================
    // Everything below is called from the message thread.

    void toggleCapture();       // arm, cancel, or finish early
    Stage getStage() const { return stage.load(); }
    bool isWaitingForBar() const { return waitingForBar.load(); }   // armed while the track already sounds
    double getCaptureStart() const { return captureBeat.load(); }

    std::vector<Riser> getRisers() const;       // in the order of the song
    std::optional<Riser> getSelected() const;
    void select(juce::int64 id);

    // The knobs. They belong to the selected riser, or to the next one when there is none.
    raiseri::Settings getSettings() const;
    void setSettings(const raiseri::Settings&);

    void move(juce::int64 id, double landing);
    void duplicate();
    void remove();

    // Call this before a change, once per drag.
    void rememberForUndo();
    bool canUndo() const;
    bool canRedo() const;
    void undo();
    void redo();

    // Plays the selected riser and its sound, without the DAW.
    void listen();
    void stopListening();
    bool isListening() const;

    juce::File exportSelected(juce::String& error);

    Musical getMusical() const;
    bool isPlaying() const;
    bool isHostSilent() const;      // the DAW has stopped asking for audio
    double getPlayhead() const { return playhead.load(); }          // beats
    float getTrackLevel(juce::int64 slot) const;

private:
    struct Playlist
    {
        struct Item
        {
            juce::int64 id;
            double landing;
            float gain;
            std::shared_ptr<const raiseri::Rendered> audio;
        };
        std::vector<Item> items;
        std::shared_ptr<const juce::AudioBuffer<float>> listening;
        int listenNumber = 0;
    };

    struct Voice        // one riser while it sounds
    {
        juce::int64 id = 0;
        const juce::AudioBuffer<float>* audio = nullptr;
        std::shared_ptr<const void> keepAlive;
        juce::int64 position = 0;       // negative while it has not started
        float gain = 1.0f, fade = 1.0f;
        bool stopping = false;
    };

    struct Snapshot
    {
        std::vector<Riser> risers;
        juce::int64 selected = 0;
    };

    void run() override;
    void finishCapture();
    void followTempo(bool offline);
    bool renderNext();
    void publish();                                 // with modelLock held
    void tidyUp();
    Snapshot snapshot() const;
    void addUndoStep();                             // with modelLock held
    void restore(const Snapshot&);
    Riser* find(juce::int64 id);
    void edited();

    void processCapture(const juce::AudioBuffer<float>&, int channels, bool playing, bool jumped, double beat, double beatsPerSample);
    void processRisers(juce::AudioBuffer<float>&, bool playing, double beat, double samplesPerBeat);
    void processListening(juce::AudioBuffer<float>&);
    void startVoice(juce::int64 id, const juce::AudioBuffer<float>&, std::shared_ptr<const void>, juce::int64 position, float gain);
    void playVoice(Voice&, juce::AudioBuffer<float>&, float targetGain);
    void measureTrack(const juce::AudioBuffer<float>&, int channels, double beat, double beatsPerSample);

    std::atomic<double> currentSampleRate { 44100.0 };

    // The risers
    mutable std::mutex modelLock;
    std::vector<Riser> risers;
    juce::int64 selectedId = 0, lastId = 0;
    raiseri::Settings nextSettings;
    std::vector<Snapshot> undoSteps, redoSteps;
    std::atomic<juce::uint32> editedAt { 0 };
    std::mutex renderLock;      // one render at a time; taken before modelLock
    std::shared_ptr<const juce::AudioBuffer<float>> listening;
    int listenNumber = 0;

    // Capturing. The audio thread owns the buffer until the stage leaves "capturing".
    std::atomic<Stage> stage { Stage::idle };
    juce::SpinLock captureLock;
    juce::AudioBuffer<float> captureBuffer, leadIn;
    int captured = 0, captureGoal = 0, leadInPosition = 0, quietSamples = 0;
    bool captureWasPlaying = false;
    std::atomic<bool> captureDone { false }, waitingForBar { false };
    std::atomic<double> captureBeat { 0.0 };
    double captureRate = 44100.0;

    // Playback
    juce::SpinLock playlistLock;
    std::shared_ptr<const Playlist> playlist = std::make_shared<const Playlist>();
    std::shared_ptr<const Playlist> current;        // audio thread
    std::array<Voice, 24> voices;                   // audio thread
    int listenSeen = 0;                             // audio thread
    std::atomic<int> listenFinished { 0 };

    // Everything the audio thread may hold. The worker frees it once nobody else does.
    std::vector<std::shared_ptr<const void>> shared;

    // What the DAW says
    std::atomic<bool> hostPlaying { false };
    std::atomic<double> playhead { 0.0 }, hostBpm { 120.0 }, hostBeatsPerBar { 4.0 }, hostBarStart { 0.0 };
    std::atomic<juce::uint32> lastBlockTime { 0 }, tempoChangedAt { 0 };
    bool wasPlaying = false;
    double expectedBeat = 0.0, freeBeat = 0.0;

    static constexpr int kTrackSlots = 1600 * 4 * kSlotsPerBeat;
    std::vector<std::atomic<float>> trackLevels = std::vector<std::atomic<float>>(static_cast<size_t>(kTrackSlots));
    juce::int64 measuredSlot = -1;

    std::shared_ptr<const raiseri::Rendered> exported;
    float exportedGain = 0.0f;
    juce::File exportedFile;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RaiseriProcessor)
};
