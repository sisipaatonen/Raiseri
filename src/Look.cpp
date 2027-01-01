#include "Look.h"
#include "BinaryData.h"
#include <cmath>
#include <map>

namespace raiseri::ui
{
namespace
{
juce::Font font(const char* data, int size, float height)
{
    // Typefaces are cached by JUCE, so asking again is cheap.
    return juce::Font(juce::FontOptions(juce::Typeface::createSystemTypefaceFor(data, static_cast<size_t>(size)))
                          .withPointHeight(height));
}

juce::Path icon(const juce::String& name)
{
    static std::map<juce::String, juce::Path> cache;    // message thread only
    if (const auto found = cache.find(name); found != cache.end())
        return found->second;

    juce::Path path;
    for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
    {
        if (name + ".svg" != BinaryData::originalFilenames[i])
            continue;
        int size = 0;
        const auto* data = BinaryData::getNamedResource(BinaryData::namedResourceList[i], size);
        if (const auto svg = juce::parseXML(juce::String::fromUTF8(data, size)))
            for (const auto* element : svg->getChildWithTagNameIterator("path"))
                path.addPath(juce::Drawable::parseSVGPath(element->getStringAttribute("d")));
    }
    jassert(! path.isEmpty());
    return cache[name] = path;
}

juce::TextLayout layOutTip(const juce::String& text)
{
    juce::AttributedString string;
    string.append(text, sans(13.0f), colour::glow);
    juce::TextLayout layout;
    layout.createLayout(string, 260.0f);
    return layout;
}
} // namespace

juce::Font sans(float height, bool bold)
{
    return bold ? font(BinaryData::GeistBold_ttf, BinaryData::GeistBold_ttfSize, height)
                : font(BinaryData::GeistMedium_ttf, BinaryData::GeistMedium_ttfSize, height);
}

juce::Font mono(float height, bool bold)
{
    return bold ? font(BinaryData::GeistMonoSemiBold_ttf, BinaryData::GeistMonoSemiBold_ttfSize, height)
                : font(BinaryData::GeistMonoMedium_ttf, BinaryData::GeistMonoMedium_ttfSize, height);
}

void drawIcon(juce::Graphics& g, const juce::String& name, juce::Rectangle<float> area, juce::Colour colour)
{
    g.setColour(colour);
    g.fillPath(icon(name), juce::RectanglePlacement().getTransformToFit({ 0.0f, 0.0f, 256.0f, 256.0f }, area));
}

void drawBody(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    g.fillAll(colour::body);
    g.setColour(juce::Colours::white.withAlpha(0.45f));
    g.fillRect(bounds.withHeight(1));
    g.setColour(colour::bodyLine);
    g.fillRect(bounds.withTop(bounds.getBottom() - 1));
}

void drawScreen(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    g.setColour(juce::Colours::white.withAlpha(0.5f));
    g.fillRoundedRectangle(bounds.translated(0.0f, 1.0f), corner);
    g.setColour(colour::screen);
    g.fillRoundedRectangle(bounds, corner);
}

//==============================================================================
Key::Key(const juce::String& iconName, const juce::String& label, bool isMain)
    : Button(label), icon(iconName), main(isMain)
{
    setTitle(label);
}

void Key::setFace(const juce::String& iconName, const juce::String& label)
{
    if (icon == iconName && getButtonText() == label)
        return;
    icon = iconName;
    setButtonText(label);
    setTitle(label);
    repaint();
}

void Key::paintButton(juce::Graphics& g, bool isOver, bool isDown)
{
    const auto face = main ? colour::accent : colour::key;
    constexpr auto travel = 4.0f;
    const auto area = getLocalBounds().toFloat().reduced(1.0f, 0.0f);
    const auto cap = area.withTrimmedBottom(travel).translated(0.0f, isDown ? travel * 0.7f : 0.0f);

    // Side of the key, visible below the cap until it is pressed.
    g.setColour(main ? colour::accent.darker(0.55f) : colour::bodyLine.darker(0.18f));
    g.fillRoundedRectangle(area.withTrimmedTop(travel), corner);
    g.setColour(isEnabled() ? (isOver && ! isDown ? face.brighter(0.08f) : face) : face.interpolatedWith(colour::body, 0.55f));
    g.fillRoundedRectangle(cap, corner);
    if (hasKeyboardFocus(true))
    {
        g.setColour(colour::ink);
        g.drawRoundedRectangle(cap.reduced(3.0f), corner - 3.0f, 1.5f);
    }

    const auto shade = isEnabled() ? colour::ink : colour::inkSoft.withAlpha(0.75f);
    const auto size = main ? 34.0f : 22.0f;
    auto row = cap.reduced(main ? 20.0f : 16.0f, 0.0f);
    drawIcon(g, icon, row.removeFromLeft(size).withSizeKeepingCentre(size, size), shade);
    g.setFont(sans(main ? 21.0f : 16.0f, true));
    g.drawText(getButtonText(), row.withTrimmedLeft(main ? 12.0f : 9.0f), juce::Justification::centredLeft, false);
}

//==============================================================================
LinkKey::LinkKey(const juce::String& title, const juce::String& tip) : Button(title)
{
    setTitle(title);
    setTooltip(tip);
    setClickingTogglesState(true);
}

void LinkKey::paintButton(juce::Graphics& g, bool isOver, bool isDown)
{
    const auto on = getToggleState();
    const auto area = getLocalBounds().toFloat();
    constexpr auto travel = 3.0f;

    g.setColour(on ? colour::ink : colour::inkSoft.withAlpha(0.45f));
    g.fillRect(area.withSizeKeepingCentre(area.getWidth(), on ? 2.0f : 1.0f));

    const auto key = area.withSizeKeepingCentre(30.0f, 30.0f + travel);
    const auto cap = key.withTrimmedBottom(travel).translated(0.0f, on || isDown ? travel * 0.7f : 0.0f);
    const auto face = on ? colour::ink : colour::key;
    g.setColour(colour::body);
    g.fillRect(key.expanded(4.0f, 0.0f));
    g.setColour(on ? colour::ink.darker(0.6f) : colour::bodyLine.darker(0.18f));
    g.fillRoundedRectangle(key.withTrimmedTop(travel), corner);
    g.setColour(isOver && ! isDown ? face.brighter(0.08f) : face);
    g.fillRoundedRectangle(cap, corner);
    if (hasKeyboardFocus(true))
    {
        g.setColour(on ? colour::glow : colour::ink);
        g.drawRoundedRectangle(cap.reduced(3.0f), corner - 3.0f, 1.5f);
    }
    drawIcon(g, "link", cap.withSizeKeepingCentre(16.0f, 16.0f), on ? colour::glow : colour::ink);
}

//==============================================================================
ScreenButton::ScreenButton(const juce::String& iconName, const juce::String& title, bool showsTitle)
    : Button(title), icon(iconName), titled(showsTitle)
{
    setTitle(title);
    if (! showsTitle)
        setTooltip(title);
}

int ScreenButton::getIdealWidth() const
{
    return titled ? juce::roundToInt(juce::GlyphArrangement::getStringWidth(sans(13.0f), getButtonText())) + 45 : 36;
}

void ScreenButton::paintButton(juce::Graphics& g, bool isOver, bool isDown)
{
    auto area = getLocalBounds().toFloat();
    const auto shade = colour::glow.withAlpha(isEnabled() ? 1.0f : 0.35f);
    g.setColour(colour::screenLow.brighter(isDown || ! isEnabled() ? 0.0f : (isOver ? 0.25f : 0.1f)));
    g.fillRoundedRectangle(area, corner);
    if (hasKeyboardFocus(true))
    {
        g.setColour(colour::glow);
        g.drawRoundedRectangle(area.reduced(1.0f), corner - 1.0f, 1.5f);
    }

    if (! titled)
    {
        drawIcon(g, icon, area.withSizeKeepingCentre(15.0f, 15.0f), shade);
        return;
    }
    area.reduce(11.0f, 0.0f);
    drawIcon(g, icon, area.removeFromLeft(15.0f).withSizeKeepingCentre(15.0f, 15.0f), shade);
    g.setFont(sans(13.0f));
    g.drawText(getButtonText(), area.withTrimmedLeft(7.0f), juce::Justification::centredLeft, false);
}

//==============================================================================
Knob::Knob(const juce::String& name, const juce::String& tip, double low, double high, double interval, double normal)
    : Slider(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox), normalValue(normal)
{
    setName(name);
    setTitle(name);
    setTooltip(tip);
    setRange(low, high, interval);
    setDoubleClickReturnValue(true, normal);
    setRotaryParameters(juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    // A step takes a clear movement, a smooth knob a bit more than its own height.
    setMouseDragSensitivity(interval >= 1.0 ? juce::roundToInt((high - low) * 26.0) : 170);
    setWantsKeyboardFocus(true);
}

void Knob::paint(juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    const auto value = area.removeFromBottom(17.0f);
    const auto label = area.removeFromBottom(17.0f);
    const auto dial = area.withSizeKeepingCentre(74.0f, 74.0f);
    const auto centre = dial.getCentre();
    const auto range = getRotaryParameters();
    const auto angleAt = [&] (double v)
    {
        return range.startAngleRadians + static_cast<float>(valueToProportionOfLength(v)) * (range.endAngleRadians - range.startAngleRadians);
    };

    // Printed on the body: a dot for every step, or for the ends and the normal setting.
    std::vector<double> marks { getMinimum(), normalValue, getMaximum() };
    if (getInterval() >= 1.0)
    {
        marks.clear();
        for (auto v = getMinimum(); v <= getMaximum(); v += getInterval())
            marks.push_back(v);
    }
    for (const auto mark : marks)
    {
        const auto here = std::abs(mark - getValue()) < 1.0e-4;
        g.setColour(here ? colour::ink : colour::inkSoft.withAlpha(0.45f));
        g.fillEllipse(juce::Rectangle<float>(4.0f, 4.0f).withCentre(centre.getPointOnCircumference(34.0f, angleAt(mark))));
    }

    // The cap stands on the body like the keys do.
    const auto cap = juce::Rectangle<float>(54.0f, 54.0f).withCentre(centre);
    g.setColour(colour::bodyLine.darker(0.18f));
    g.fillEllipse(cap.translated(0.0f, 3.5f));
    g.setColour(isMouseOverOrDragging() ? colour::key.brighter(0.3f) : colour::key);
    g.fillEllipse(cap);
    g.setColour(hasKeyboardFocus(false) ? colour::ink : colour::bodyLine.withAlpha(0.7f));
    g.drawEllipse(cap.reduced(hasKeyboardFocus(false) ? 4.0f : 6.0f), hasKeyboardFocus(false) ? 1.5f : 1.0f);

    const auto angle = angleAt(getValue());
    g.setColour(colour::ink);
    g.drawLine({ centre.getPointOnCircumference(11.0f, angle), centre.getPointOnCircumference(24.0f, angle) }, 3.5f);

    g.setColour(colour::inkSoft);
    g.setFont(sans(12.5f));
    g.drawText(getName(), label, juce::Justification::centred, false);
    g.setColour(colour::ink);
    g.setFont(mono(13.0f, true));
    g.drawText(getTextFromValue(getValue()), value, juce::Justification::centred, false);
}

//==============================================================================
LookAndFeel::LookAndFeel()
{
    setDefaultSansSerifTypeface(sans(14.0f).getTypefacePtr());
}

juce::Rectangle<int> LookAndFeel::getTooltipBounds(const juce::String& text, juce::Point<int> mouse, juce::Rectangle<int> parent)
{
    const auto layout = layOutTip(text);
    const auto width = static_cast<int>(layout.getWidth()) + 24, height = static_cast<int>(layout.getHeight()) + 16;
    return juce::Rectangle<int>(mouse.x - width / 2, mouse.y - height - 14, width, height).constrainedWithin(parent);
}

void LookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height)
{
    g.fillAll(colour::ink);
    layOutTip(text).draw(g, juce::Rectangle<int>(width, height).toFloat().reduced(12.0f, 8.0f));
}
} // namespace raiseri::ui
