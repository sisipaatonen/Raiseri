#pragma once

#include <JuceHeader.h>

// The hardware look, shared with VOICER: a grey metal body, square keys, a dark
// display, and one accent colour for the main action and the playhead.
namespace raiseri::ui
{
namespace colour
{
const juce::Colour body      { 0xffd3d7d9 };
const juce::Colour bodyLine  { 0xffb4babd };
const juce::Colour key       { 0xfff1f3f3 };
const juce::Colour ink       { 0xff1b1f21 };
const juce::Colour inkSoft   { 0xff4a5154 };
const juce::Colour screen    { 0xff15191b };
const juce::Colour screenLow { 0xff2c3336 };
const juce::Colour glow      { 0xffe9eded };
const juce::Colour glowSoft  { 0xff98a2a6 };
const juce::Colour accent    { 0xffe4632f };
} // namespace colour

constexpr float corner = 9.0f;

juce::Font sans(float height, bool bold = false);
juce::Font mono(float height, bool bold = false);

// Phosphor icons, filled set. Name is the file name in resources/icons.
void drawIcon(juce::Graphics&, const juce::String& name, juce::Rectangle<float> area, juce::Colour);
void drawBody(juce::Graphics&, juce::Rectangle<int> bounds);
void drawScreen(juce::Graphics&, juce::Rectangle<float> bounds);

// A big key with an icon and a label beside it.
class Key : public juce::Button
{
public:
    Key(const juce::String& iconName, const juce::String& label, bool isMain = false);
    void setFace(const juce::String& iconName, const juce::String& label);
    void paintButton(juce::Graphics&, bool isOver, bool isDown) override;

private:
    juce::String icon;
    bool main;
};

// A small key between two knobs that ties them together while it is down. Lines
// printed on the body lead from it to both knobs.
class LinkKey final : public juce::Button
{
public:
    LinkKey(const juce::String& title, const juce::String& tip);
    void paintButton(juce::Graphics&, bool isOver, bool isDown) override;
};

// A small button on the display. Without a label it is a square.
class ScreenButton final : public juce::Button
{
public:
    ScreenButton(const juce::String& iconName, const juce::String& title, bool showsTitle);
    int getIdealWidth() const;
    void paintButton(juce::Graphics&, bool isOver, bool isDown) override;

private:
    juce::String icon;
    bool titled;
};

// A knob with its name and value below it.
class Knob final : public juce::Slider
{
public:
    Knob(const juce::String& name, const juce::String& tip, double low, double high, double interval, double normal);
    void paint(juce::Graphics&) override;

private:
    double normalValue;
};

class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();
    juce::Font getPopupMenuFont() override { return sans(14.0f); }
    juce::Rectangle<int> getTooltipBounds(const juce::String&, juce::Point<int>, juce::Rectangle<int>) override;
    void drawTooltip(juce::Graphics&, const juce::String&, int width, int height) override;
};
} // namespace raiseri::ui
