#pragma once

#include <JuceHeader.h>
#include <array>
#include "Look.h"
#include "PluginProcessor.h"
#include "Timeline.h"

class RaiseriEditor final : public juce::AudioProcessorEditor,
                            public juce::DragAndDropContainer,
                            private juce::Timer
{
public:
    explicit RaiseriEditor(RaiseriProcessor&);
    ~RaiseriEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;

    void refresh();     // also called by the tests
    raiseri::ui::Timeline& getTimeline() { return timeline; }

private:
    // Press it and drag the riser out as an audio file.
    class DragKey final : public raiseri::ui::Key
    {
    public:
        using Key::Key;
        std::function<void()> onDrag;
        void mouseDrag(const juce::MouseEvent&) override;
        void mouseUp(const juce::MouseEvent&) override;

    private:
        bool dragging = false;
    };

    void timerCallback() override;
    void dragOut();
    void readKnobs();
    void showNotice(const juce::String&);
    raiseri::ui::Timeline::Message getMessage() const;

    RaiseriProcessor& audio;
    raiseri::ui::LookAndFeel lookAndFeel;
    raiseri::ui::Timeline timeline;
    raiseri::ui::Knob length, space, tone, curve, grab, level;
    std::array<raiseri::ui::Knob*, 6> knobs { &length, &space, &tone, &curve, &grab, &level };
    raiseri::ui::LinkKey linkKey { "Link Tone to Curve", "On: the filter opens along Curve. Off: in a straight line." };
    raiseri::ui::Key captureKey { "record", "Capture", true };
    raiseri::ui::Key listenKey { "play", "Listen" };
    DragKey dragKey { "dots-six-vertical", "Drag to track" };
    juce::TooltipWindow tooltips { this, 900 };

    bool turning = false, turnNeedsUndo = false;
    juce::uint32 lastTurn = 0;
    juce::String notice;
    juce::uint32 noticeUntil = 0;
    juce::uint32 listenedAt = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RaiseriEditor)
};
