#include "PluginEditor.h"
#include <cmath>

using namespace raiseri;
namespace colour = raiseri::ui::colour;
using Stage = RaiseriProcessor::Stage;

namespace
{
constexpr int kMargin = 20;
constexpr int kGap = 8;
constexpr int kWidth = 760;
constexpr int kTop = 50;
constexpr int kDisplayHeight = 244;
constexpr int kKnobsTop = kTop + kDisplayHeight + 12;
constexpr int kKnobHeight = 108;
constexpr int kKeysTop = kKnobsTop + kKnobHeight + 14;
constexpr int kKeyHeight = 76;
constexpr int kHeight = kKeysTop + kKeyHeight + kMargin - 2;
constexpr int kListenWidth = 132;
constexpr int kDragWidth = 184;

// "bar 25", "bar 25, beat 3" or "bar 25, beat 3.5"
juce::String placeOf(double beat, double beatsPerBar)
{
    const auto bar = std::floor((beat + 1.0e-6) / beatsPerBar);
    const auto rest = beat - bar * beatsPerBar;
    auto text = "bar " + juce::String(static_cast<int>(bar) + 1);
    if (rest > 0.005)
        text << ", beat " << juce::String(rest + 1.0, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    return text;
}
} // namespace

RaiseriEditor::RaiseriEditor(RaiseriProcessor& owner)
    : AudioProcessorEditor(owner), audio(owner), timeline(owner),
      length("Length", "How long the riser is.", 0, kLengths.size() - 1, 1, Settings().length),
      space("Space", "Size of the reverb. Small ones rush in at the end, large ones fill the whole riser.", 0, 1, 0, Settings().space),
      tone("Tone", "Where the filter starts. It opens all the way until the landing.", 0, 1, 0, Settings().tone),
      curve("Curve", "Early to the left, late and steep to the right.", 0, 1, 0, Settings().curve),
      grab("Grab", "How much of the captured sound goes into the reverb.", 0, kGrabs.size() - 1, 1, Settings().grab),
      level("Level", "Volume of the riser.", Settings::kLowestLevel, Settings::kHighestLevel, 0.1, Settings().level)
{
    setLookAndFeel(&lookAndFeel);
    addAndMakeVisible(timeline);
    for (auto* knob : knobs)
    {
        addAndMakeVisible(knob);
        knob->setMouseClickGrabsKeyboardFocus(false);
        knob->onDragStart = [this, knob] { turning = turnNeedsUndo = knob->isMouseButtonDown(); };
        knob->onDragEnd = [this] { turning = false; };
        knob->onValueChange = [this] { readKnobs(); };
    }
    length.textFromValueFunction = [] (double v) { return juce::String(kLengths[static_cast<size_t>(juce::roundToInt(v))].name); };
    grab.textFromValueFunction = [] (double v) { return juce::String(kGrabs[static_cast<size_t>(juce::roundToInt(v))].name); };
    level.textFromValueFunction = [] (double v) { return (v > 0.05 ? "+" : "") + juce::String(std::abs(v) < 0.05 ? 0.0 : v, 1) + " dB"; };
    tone.textFromValueFunction = [] (double v)
    {
        const auto hertz = Settings::toneToCutoff(v);
        return hertz < 995.0 ? juce::String(juce::roundToInt(hertz / 10.0) * 10) + " Hz" : juce::String(hertz / 1000.0, 1) + " kHz";
    };
    for (auto* knob : { &space, &curve })
        knob->textFromValueFunction = [] (double v) { return juce::String(juce::roundToInt(v * 100.0)) + " %"; };

    addAndMakeVisible(linkKey);
    linkKey.onClick = [this] { lastTurn = 0; readKnobs(); };
    addAndMakeVisible(captureKey);
    addAndMakeVisible(listenKey);
    addAndMakeVisible(dragKey);
    for (auto* key : std::initializer_list<juce::Button*> { &linkKey, &captureKey, &listenKey, &dragKey })
        key->setMouseClickGrabsKeyboardFocus(false);
    captureKey.onClick = [this] { audio.stopListening(); audio.toggleCapture(); refresh(); };
    listenKey.onClick = [this]
    {
        if (audio.isListening())
            audio.stopListening();
        else
            audio.listen();
        listenedAt = juce::Time::getMillisecondCounter();
        refresh();
    };
    dragKey.onClick = [this] { showNotice("Hold this key down and drag it onto a track in your DAW."); };
    dragKey.onDrag = [this] { dragOut(); };

    setWantsKeyboardFocus(true);
    addMouseListener(this, true);
    setSize(kWidth, kHeight);
    refresh();
    startTimerHz(30);
}

RaiseriEditor::~RaiseriEditor()
{
    stopTimer();
    setLookAndFeel(nullptr);
}

void RaiseriEditor::paint(juce::Graphics& g)
{
    ui::drawBody(g, getLocalBounds());
    g.setColour(colour::ink);
    g.setFont(ui::sans(21.0f, true));
    g.drawText("RAISERI", kMargin, 13, 160, 26, juce::Justification::centredLeft);
    g.setColour(colour::inkSoft);
    g.setFont(ui::sans(12.5f));
    g.drawText(RAISERI_VERSION, kWidth - kMargin - 120, 13, 120, 26, juce::Justification::centredRight);
}

void RaiseriEditor::resized()
{
    timeline.setBounds(kMargin, kTop, kWidth - 2 * kMargin, kDisplayHeight);

    const auto row = juce::Rectangle<int>(kMargin, kKnobsTop, kWidth - 2 * kMargin, kKnobHeight);
    const auto each = row.getWidth() / static_cast<int>(knobs.size());
    for (size_t i = 0; i < knobs.size(); ++i)
        knobs[i]->setBounds(row.withWidth(each).translated(static_cast<int>(i) * each, 0).reduced(8, 0));

    // Between the dials, which are above the names and values.
    const auto between = (tone.getBounds().getCentreX() + curve.getBounds().getCentreX()) / 2;
    linkKey.setBounds(juce::Rectangle<int>(58, 36).withCentre({ between, kKnobsTop + (kKnobHeight - 34) / 2 }));

    auto keys = juce::Rectangle<int>(kMargin, kKeysTop, kWidth - 2 * kMargin, kKeyHeight);
    dragKey.setBounds(keys.removeFromRight(kDragWidth));
    keys.removeFromRight(kGap);
    listenKey.setBounds(keys.removeFromRight(kListenWidth));
    captureKey.setBounds(keys.withTrimmedRight(kGap));
}

//==============================================================================
void RaiseriEditor::timerCallback()
{
    refresh();

    // Scrolling needs more frames than waiting does.
    const auto interval = audio.isPlaying() ? 1000 / 60 : 1000 / 30;
    if (getTimerInterval() != interval)
        startTimer(interval);
}

void RaiseriEditor::refresh()
{
    switch (audio.getStage())
    {
        case Stage::idle:      captureKey.setFace("record", "Capture"); break;
        case Stage::armed:     captureKey.setFace("x", "Cancel"); break;
        case Stage::capturing: captureKey.setFace("stop", "Stop"); break;
    }

    const auto selected = audio.getSelected();
    const auto ready = selected && selected->audio != nullptr;
    listenKey.setFace(audio.isListening() ? "stop" : "play", audio.isListening() ? "Stop" : "Listen");
    listenKey.setEnabled(ready && audio.getStage() == Stage::idle);
    dragKey.setEnabled(ready && audio.getStage() == Stage::idle);

    // The plugin gets no audio calls, so nobody would hear anything.
    if (audio.isListening() && audio.isHostSilent() && juce::Time::getMillisecondCounter() - listenedAt > 500)
    {
        audio.stopListening();
        showNotice("Your DAW sends no audio here now. Select this track, or press play.");
    }

    if (! turning)
    {
        const auto settings = audio.getSettings();
        const std::array<double, 6> values { static_cast<double>(settings.length), settings.space, settings.tone,
                                             settings.curve, static_cast<double>(settings.grab), settings.level };
        for (size_t i = 0; i < knobs.size(); ++i)
            knobs[i]->setValue(values[i], juce::dontSendNotification);
        linkKey.setToggleState(settings.link, juce::dontSendNotification);
    }

    timeline.setMessage(getMessage());
    timeline.refresh();
}

void RaiseriEditor::readKnobs()
{
    Settings settings;
    settings.length = juce::roundToInt(length.getValue());
    settings.grab = juce::roundToInt(grab.getValue());
    settings.space = static_cast<float>(space.getValue());
    settings.tone = static_cast<float>(tone.getValue());
    settings.curve = static_cast<float>(curve.getValue());
    settings.level = static_cast<float>(level.getValue());
    settings.link = linkKey.getToggleState();
    if (settings == audio.getSettings())
        return;

    // One undo step for a drag, and one for a burst of wheel or key movements.
    const auto now = juce::Time::getMillisecondCounter();
    if (turning ? turnNeedsUndo : (lastTurn == 0 || now - lastTurn > 1000))
        audio.rememberForUndo();
    turnNeedsUndo = false;
    lastTurn = turning ? 0 : now;
    audio.setSettings(settings);
}

// Once somebody has clicked in this window, Delete is meant for the riser. If it went
// on to the DAW, it could delete a region on the track instead.
void RaiseriEditor::mouseDown(const juce::MouseEvent& event)
{
    if (event.eventComponent != &timeline && isShowing())
        grabKeyboardFocus();
}

bool RaiseriEditor::keyPressed(const juce::KeyPress& key)
{
    return (key.isKeyCode(juce::KeyPress::deleteKey) || key.isKeyCode(juce::KeyPress::backspaceKey)) && timeline.keyPressed(key);
}

void RaiseriEditor::dragOut()
{
    juce::String error;
    const auto file = audio.exportSelected(error);
    if (file == juce::File())
        showNotice(error);
    else
        performExternalDragDropOfFiles({ file.getFullPathName() }, false, &dragKey);
}

void RaiseriEditor::showNotice(const juce::String& text)
{
    notice = text;
    noticeUntil = juce::Time::getMillisecondCounter() + 6000;
}

ui::Timeline::Message RaiseriEditor::getMessage() const
{
    switch (audio.getStage())
    {
        case Stage::armed:
            if (audio.isPlaying() && audio.isWaitingForBar())
                return { "Waiting for the next bar", "The track is already sounding, so the capture starts on the bar." };
            return { "Waiting for a sound", "Play the song from just before the sound that the riser should lead to." };
        case Stage::capturing:
            return { "Capturing", "Keep playing until this is done. It takes one bar.", true };
        case Stage::idle:
            break;
    }

    if (juce::Time::getMillisecondCounter() < noticeUntil)
        return { "Note", notice };

    const auto selected = audio.getSelected();
    if (! selected)
        return { "Ready", "Press Capture, then play the song from just before a sound." };

    const auto risers = audio.getRisers();
    const auto headline = "Lands on " + placeOf(selected->landing, audio.getMusical().beatsPerBar);
    if (selected->start() < -1.0e-6)
        return { headline, "It starts before the song does. Move it later or make it shorter." };
    if (risers.size() == 1)
        return { headline, "Drag it to another bar. Shift moves it by beats." };

    auto number = 1;
    for (const auto& riser : risers)
        number += riser.landing < selected->landing ? 1 : 0;
    return { headline, "Riser " + juce::String(number) + " of " + juce::String(static_cast<int>(risers.size())) + ". Each one has its own knob settings." };
}

//==============================================================================
void RaiseriEditor::DragKey::mouseDrag(const juce::MouseEvent& event)
{
    Key::mouseDrag(event);
    if (dragging || ! isEnabled() || event.getDistanceFromDragStart() < 6)
        return;
    dragging = true;
    setState(buttonNormal);
    if (onDrag != nullptr)
        onDrag();
}

void RaiseriEditor::DragKey::mouseUp(const juce::MouseEvent& event)
{
    if (! dragging)
        Key::mouseUp(event);
    else
        setState(buttonNormal);
    dragging = false;
}
