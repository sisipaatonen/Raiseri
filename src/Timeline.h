#pragma once

#include <JuceHeader.h>
#include "Look.h"
#include "PluginProcessor.h"

namespace raiseri::ui
{
// The dark display: the song, the risers in it, and the playhead. Risers can be
// dragged. Below is the whole song in one narrow strip.
class Timeline final : public juce::Component
{
public:
    struct Message
    {
        juce::String headline, detail;
        bool important = false;
    };

    explicit Timeline(RaiseriProcessor&);

    void refresh();
    void setMessage(const Message& newMessage) { message = newMessage; }

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify(const juce::MouseEvent&, float scale) override;
    bool keyPressed(const juce::KeyPress&) override;
    void focusGained(FocusChangeType) override { repaint(); }
    void focusLost(FocusChangeType) override { repaint(); }

    juce::Point<float> getLandingPoint(double landing) const;   // for the tests

private:
    using Riser = RaiseriProcessor::Riser;
    using Stage = RaiseriProcessor::Stage;

    float xOf(double beat) const        { return wave.getX() + static_cast<float>((beat - viewStart) * pixelsPerBeat); }
    double beatAt(float x) const        { return viewStart + (x - wave.getX()) / pixelsPerBeat; }
    double beatsInView() const          { return wave.getWidth() / pixelsPerBeat; }
    double songBeats() const;
    const Riser* riserAt(juce::Point<float>) const;
    void lookAt(const Riser&);
    void zoom(double factor, float aroundX);
    void layOutButtons();

    void drawRuler(juce::Graphics&) const;
    void drawWave(juce::Graphics&) const;
    void drawStrip(juce::Graphics&) const;

    RaiseriProcessor& audio;
    Message message;
    std::vector<Riser> risers;
    juce::int64 selectedId = 0;
    RaiseriProcessor::Musical musical;

    juce::Rectangle<float> ruler, wave, strip, text;
    double pixelsPerBeat = 21.0;
    double viewStart = 0.0, viewTarget = 0.0;
    bool followsPlayhead = true;
    double lastPlayhead = 0.0, furthest = 0.0;

    juce::int64 draggedId = 0;
    double dragOffset = 0.0;
    bool hasMoved = false;
    double panStart = 0.0;

    ScreenButton undoButton { "arrow-counter-clockwise", "Undo", false };
    ScreenButton redoButton { "arrow-clockwise", "Redo", false };
    ScreenButton duplicateButton { "copy", "Duplicate", true };
    ScreenButton removeButton { "trash", "Remove", true };
    ScreenButton zoomOutButton { "minus", "Zoom out", false };
    ScreenButton zoomInButton { "plus", "Zoom in", false };
};
} // namespace raiseri::ui
