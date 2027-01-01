#include "Timeline.h"
#include <algorithm>
#include <cmath>

namespace raiseri::ui
{
namespace
{
constexpr float kPitch = 4.5f;                  // from one bar of the waveform to the next
constexpr double kPlayheadShare = 1.0 / 3.0;    // where the playhead stays while the song scrolls
constexpr double kClosest = 90.0, kFurthest = 2.6;  // pixels per beat

// Quiet sounds should still be visible.
void drawLevel(juce::Graphics& g, float centreX, juce::Rectangle<float> area, float level)
{
    const auto height = juce::jmax(2.0f, std::sqrt(juce::jlimit(0.0f, 1.0f, level)) * area.getHeight());
    g.fillRect(juce::Rectangle<float>(2.5f, height).withCentre({ centreX, area.getCentreY() }));
}

float riserLevel(const RaiseriProcessor::Riser& riser, double from, double to)
{
    if (riser.audio == nullptr)
        return 0.0f;
    const auto& overview = riser.audio->overview;
    const auto slot = [&] (double beat) { return static_cast<int>((beat - riser.start()) / riser.beats() * static_cast<double>(overview.size())); };
    auto level = 0.0f;
    for (auto i = juce::jmax(0, slot(from)); i <= juce::jmin(static_cast<int>(overview.size()) - 1, slot(to)); ++i)
        level = juce::jmax(level, overview[static_cast<size_t>(i)]);
    return level * riser.settings.gain();
}
} // namespace

Timeline::Timeline(RaiseriProcessor& owner) : audio(owner)
{
    setTitle("Timeline");
    setWantsKeyboardFocus(true);
    for (auto* button : { &undoButton, &redoButton, &duplicateButton, &removeButton, &zoomOutButton, &zoomInButton })
    {
        addChildComponent(button);
        button->setMouseClickGrabsKeyboardFocus(false);
    }
    zoomOutButton.setVisible(true);
    zoomInButton.setVisible(true);

    undoButton.onClick = [this] { audio.undo(); };
    redoButton.onClick = [this] { audio.redo(); };
    duplicateButton.onClick = [this] { audio.duplicate(); };
    removeButton.onClick = [this] { audio.remove(); };
    zoomOutButton.onClick = [this] { zoom(1.0 / 1.5, wave.getCentreX()); };
    zoomInButton.onClick = [this] { zoom(1.5, wave.getCentreX()); };

    lastPlayhead = audio.getPlayhead();
    if (const auto selected = audio.getSelected())
        followsPlayhead = false;
}

void Timeline::resized()
{
    auto area = getLocalBounds().toFloat().reduced(18.0f, 13.0f);
    ruler = area.removeFromTop(17.0f);
    text = area.removeFromBottom(40.0f);
    area.removeFromBottom(11.0f);
    auto low = area.removeFromBottom(24.0f);
    zoomInButton.setBounds(low.removeFromRight(28.0f).toNearestInt());
    low.removeFromRight(6.0f);
    zoomOutButton.setBounds(low.removeFromRight(28.0f).toNearestInt());
    low.removeFromRight(14.0f);
    strip = low.withSizeKeepingCentre(low.getWidth(), 10.0f);
    area.removeFromBottom(7.0f);
    wave = area;
    layOutButtons();
}

void Timeline::layOutButtons()
{
    auto area = text.toNearestInt();
    for (auto* button : { &removeButton, &duplicateButton, &redoButton, &undoButton })
    {
        if (! button->isVisible())
            continue;
        button->setBounds(area.removeFromRight(button->getIdealWidth()).withSizeKeepingCentre(button->getIdealWidth(), 32));
        area.removeFromRight(8);
    }
}

void Timeline::refresh()
{
    const auto previousId = selectedId;
    risers = audio.getRisers();
    const auto selected = audio.getSelected();
    selectedId = selected ? selected->id : 0;
    musical = audio.getMusical();

    const auto playing = audio.isPlaying();
    const auto playhead = audio.getPlayhead();
    if (playing || std::abs(playhead - lastPlayhead) > 0.001)
        followsPlayhead = true;
    lastPlayhead = playhead;
    furthest = juce::jmax(furthest, playhead);

    if (draggedId == 0)
    {
        // A new riser is the next thing to look at.
        if (selected && selectedId != previousId && ! playing
            && (selected->landing > viewStart + beatsInView() * 0.95 || selected->start() < viewStart))
            lookAt(*selected);
        if (followsPlayhead)
            viewTarget = juce::jmax(0.0, playhead - beatsInView() * kPlayheadShare);
    }

    // Jumps glide, playback does not lag behind.
    const auto distance = viewTarget - viewStart;
    viewStart = std::abs(distance) * pixelsPerBeat < 8.0 ? viewTarget : viewStart + distance * 0.35;

    const auto idle = audio.getStage() == Stage::idle;
    undoButton.setVisible(idle && (audio.canUndo() || audio.canRedo()));
    redoButton.setVisible(undoButton.isVisible());
    undoButton.setEnabled(audio.canUndo());
    redoButton.setEnabled(audio.canRedo());
    duplicateButton.setVisible(idle && selected.has_value());
    removeButton.setVisible(idle && selected.has_value());
    layOutButtons();
    repaint();
}

//==============================================================================
// Moving around

double Timeline::songBeats() const
{
    auto end = juce::jmax(32.0 * musical.beatsPerBar, furthest);
    for (const auto& riser : risers)
        end = juce::jmax(end, riser.landing + musical.beatsPerBar);
    return end;
}

const RaiseriProcessor::Riser* Timeline::riserAt(juce::Point<float> point) const
{
    if (! wave.getUnion(ruler).contains(point))
        return nullptr;
    const auto beat = beatAt(point.x);
    const auto reach = 6.0 / pixelsPerBeat;     // the landing itself is easy to grab
    const Riser* hit = nullptr;
    for (const auto& riser : risers)
        if (beat >= riser.start() && beat <= riser.landing + reach && (hit == nullptr || riser.id == selectedId))
            hit = &riser;
    return hit;
}

void Timeline::lookAt(const Riser& riser)
{
    // The landing matters most, so it goes right of the middle.
    followsPlayhead = false;
    viewTarget = juce::jmax(0.0, riser.landing - beatsInView() * 0.62);
}

void Timeline::zoom(double factor, float aroundX)
{
    const auto beat = beatAt(aroundX);
    pixelsPerBeat = juce::jlimit(kFurthest, kClosest, pixelsPerBeat * factor);
    viewStart = viewTarget = juce::jmax(0.0, beat - (aroundX - wave.getX()) / pixelsPerBeat);
}

void Timeline::mouseMove(const juce::MouseEvent& event)
{
    setMouseCursor(riserAt(event.position) != nullptr ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
}

void Timeline::mouseDown(const juce::MouseEvent& event)
{
    grabKeyboardFocus();
    draggedId = 0;
    hasMoved = false;
    panStart = viewStart;

    if (const auto* riser = riserAt(event.position))
    {
        draggedId = riser->id;
        dragOffset = riser->landing - beatAt(event.position.x);
        audio.select(riser->id);
    }
    else if (strip.expanded(0.0f, 8.0f).contains(event.position) && ! audio.isPlaying())
    {
        followsPlayhead = false;
        viewTarget = panStart = juce::jmax(0.0, (event.position.x - strip.getX()) / strip.getWidth() * songBeats() - beatsInView() * 0.5);
    }
    refresh();
}

void Timeline::mouseDrag(const juce::MouseEvent& event)
{
    if (draggedId == 0)
    {
        if (wave.contains(event.mouseDownPosition) && ! audio.isPlaying())
        {
            followsPlayhead = false;
            viewStart = viewTarget = juce::jmax(0.0, panStart - event.getDistanceFromDragStartX() / pixelsPerBeat);
        }
        return;
    }

    if (! hasMoved && std::abs(event.getDistanceFromDragStartX()) < 4)
        return;

    // Bars, or beats with Shift, or 1/16 notes with Command.
    const auto grid = event.mods.isCommandDown() ? 0.25 : (event.mods.isShiftDown() ? 1.0 : musical.beatsPerBar);
    const auto wanted = beatAt(event.position.x) + dragOffset;
    const auto landing = juce::jmax(0.0, musical.barStart + std::round((wanted - musical.barStart) / grid) * grid);
    const auto current = std::find_if(risers.begin(), risers.end(), [this] (const Riser& r) { return r.id == draggedId; });
    if (current == risers.end() || std::abs(current->landing - landing) < 1.0e-6)
        return;

    if (! hasMoved)
        audio.rememberForUndo();
    hasMoved = true;
    audio.move(draggedId, landing);
    refresh();
}

void Timeline::mouseUp(const juce::MouseEvent&)
{
    draggedId = 0;
}

void Timeline::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (event.mods.isCommandDown())
    {
        zoom(std::exp(wheel.deltaY * 1.5), event.position.x);
        return;
    }
    if (audio.isPlaying())
        return;
    const auto movement = std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? wheel.deltaX : wheel.deltaY;
    followsPlayhead = false;
    viewTarget = juce::jlimit(0.0, juce::jmax(0.0, songBeats() - beatsInView() * 0.5), viewTarget - movement * beatsInView() * 0.5);
}

void Timeline::mouseMagnify(const juce::MouseEvent& event, float scale)
{
    zoom(scale, event.position.x);
}

// Only while the timeline has the focus, so the DAW keeps its own shortcuts otherwise.
bool Timeline::keyPressed(const juce::KeyPress& key)
{
    const auto selected = audio.getSelected();
    if (! selected)
        return false;

    const auto nudge = [&] (double direction)
    {
        const auto step = key.getModifiers().isShiftDown() ? 1.0 : selected->beatsPerBar;
        audio.rememberForUndo();
        audio.move(selected->id, selected->landing + direction * step);
    };

    if (key.isKeyCode(juce::KeyPress::deleteKey) || key.isKeyCode(juce::KeyPress::backspaceKey))
    {
        if (audio.getStage() == Stage::idle)
            audio.remove();
    }
    else if (key.isKeyCode(juce::KeyPress::leftKey))
        nudge(-1.0);
    else if (key.isKeyCode(juce::KeyPress::rightKey))
        nudge(1.0);
    else
        return false;
    refresh();
    return true;
}

juce::Point<float> Timeline::getLandingPoint(double landing) const
{
    return { xOf(landing) - 3.0f, wave.getCentreY() };
}

//==============================================================================
// Drawing

void Timeline::paint(juce::Graphics& g)
{
    drawScreen(g, getLocalBounds().toFloat());
    drawWave(g);
    drawRuler(g);
    drawStrip(g);

    auto area = text;
    for (const auto* button : { &undoButton, &redoButton, &duplicateButton, &removeButton })
        if (button->isVisible())
            area = area.withRight(juce::jmin(area.getRight(), static_cast<float>(button->getX()) - 14.0f));

    g.setColour(message.important ? colour::accent : colour::glow);
    g.setFont(mono(16.0f, true));
    g.drawText(message.headline, area.removeFromTop(20.0f), juce::Justification::centredLeft, true);
    g.setColour(colour::glowSoft.brighter(0.2f));
    g.setFont(sans(13.0f));
    g.drawText(message.detail, area, juce::Justification::centredLeft, true);
}

void Timeline::drawRuler(juce::Graphics& g) const
{
    const juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(ruler.getUnion(wave).toNearestInt());
    g.setFont(mono(11.0f));

    // Every bar has a number, or every 2nd, 4th... when there is no room.
    const auto barWidth = musical.beatsPerBar * pixelsPerBeat;
    auto every = 1;
    while (every * barWidth < 34.0)
        every *= 2;

    const auto first = static_cast<int>(std::floor((viewStart - musical.barStart) / musical.beatsPerBar)) - 1;
    for (auto bar = first;; ++bar)
    {
        const auto start = musical.barStart + bar * musical.beatsPerBar;
        if (start > viewStart + beatsInView())
            break;
        const auto number = juce::roundToInt(start / musical.beatsPerBar) + 1;
        if (number < 1)
            continue;

        const auto x = xOf(start);
        const auto numbered = (number - 1) % every == 0;
        g.setColour(colour::screenLow.brighter(0.3f));
        g.fillRect(x, ruler.getY() + 1.0f, 1.0f, numbered ? 12.0f : 4.0f);
        const auto label = numbered ? juce::String(number) : juce::String();
        const auto labelEnd = x + 9.0f + juce::GlyphArrangement::getStringWidth(mono(11.0f), label);
        if (barWidth > 34.0)
            for (auto beat = 1.0; beat < musical.beatsPerBar - 0.01; beat += 1.0)
                if (xOf(start + beat) > labelEnd)
                    g.fillRect(xOf(start + beat), ruler.getY() + 1.0f, 1.0f, 4.0f);
        if (labelEnd <= ruler.getRight() + 4.0f)
        {
            g.setColour(colour::glowSoft);
            g.drawText(label, juce::Rectangle<float>(x + 5.0f, ruler.getY(), 60.0f, 13.0f), juce::Justification::centredLeft, false);
        }
    }

    g.setColour(colour::accent);
    g.fillRect(xOf(audio.getPlayhead()) - 1.0f, ruler.getY(), 2.0f, wave.getBottom() - ruler.getY());
}

void Timeline::drawWave(juce::Graphics& g) const
{
    const juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(wave.expanded(2.0f, 1.0f).toNearestInt());

    // The selected riser lies on top of the others.
    std::vector<const Riser*> order;
    for (const auto& riser : risers)
        if (riser.id != selectedId)
            order.push_back(&riser);
    for (const auto& riser : risers)
        if (riser.id == selectedId)
            order.push_back(&riser);

    for (const auto* riser : order)
    {
        const auto chosen = riser->id == selectedId;
        const auto panel = wave.withX(xOf(riser->start())).withRight(xOf(riser->landing));
        g.setColour(chosen ? colour::screenLow.brighter(0.12f) : colour::screenLow.withAlpha(0.75f));
        g.fillRoundedRectangle(panel, 5.0f);
    }

    // The bars belong to the song, so they scroll with it.
    const auto perBar = kPitch / pixelsPerBeat;
    const auto area = wave.reduced(0.0f, 8.0f);
    const auto capturing = audio.getStage() == Stage::capturing;
    const auto firstBar = static_cast<juce::int64>(std::floor(viewStart / perBar));
    for (auto i = firstBar; i * perBar < viewStart + beatsInView(); ++i)
    {
        const auto from = static_cast<double>(i) * perBar, to = from + perBar, middle = from + perBar * 0.5;
        if (from < 0.0)
            continue;
        const auto x = xOf(middle);

        const Riser* top = nullptr;
        for (const auto* riser : order)
            if (middle >= riser->start() && middle < riser->landing)
                top = riser;

        if (top != nullptr)
        {
            g.setColour(top->id == selectedId ? colour::glow : colour::glowSoft);
            drawLevel(g, x, area, riserLevel(*top, from, to));
            continue;
        }

        auto level = 0.0f;
        for (auto slot = static_cast<juce::int64>(from * RaiseriProcessor::kSlotsPerBeat);
             slot <= static_cast<juce::int64>(to * RaiseriProcessor::kSlotsPerBeat); ++slot)
            level = juce::jmax(level, audio.getTrackLevel(slot));
        const auto fresh = capturing && from >= audio.getCaptureStart() - perBar && from <= audio.getPlayhead();
        g.setColour(fresh ? colour::accent : (level > 0.0f ? colour::glowSoft.withAlpha(0.5f) : colour::screenLow.brighter(0.15f)));
        drawLevel(g, x, area, level);
    }

    // The landing: a line with a flag, so it is clear which end matters.
    for (const auto* riser : order)
    {
        const auto x = xOf(riser->landing);
        g.setColour(riser->id == selectedId ? colour::glow : colour::glowSoft);
        g.fillRect(x - 1.0f, wave.getY(), 2.0f, wave.getHeight());
        juce::Path flag;
        flag.addTriangle(x + 1.0f, wave.getY(), x + 11.0f, wave.getY() + 5.5f, x + 1.0f, wave.getY() + 11.0f);
        g.fillPath(flag);
    }

    if (hasKeyboardFocus(false) && selectedId != 0)
        for (const auto& riser : risers)
            if (riser.id == selectedId)
            {
                g.setColour(colour::glowSoft);
                g.drawRoundedRectangle(wave.withX(xOf(riser.start())).withRight(xOf(riser.landing)).reduced(0.5f), 5.0f, 1.0f);
            }
}

void Timeline::drawStrip(juce::Graphics& g) const
{
    const auto total = songBeats();
    const auto part = [this, total] (double from, double to, float narrowest)
    {
        const auto x = strip.getX() + strip.getWidth() * static_cast<float>(juce::jlimit(0.0, 1.0, from / total));
        const auto right = strip.getX() + strip.getWidth() * static_cast<float>(juce::jlimit(0.0, 1.0, to / total));
        return strip.withX(x).withRight(juce::jmax(x + narrowest, right));
    };

    g.setColour(colour::screenLow.withAlpha(0.7f));
    g.fillRoundedRectangle(strip, 3.0f);
    g.setColour(colour::screenLow.brighter(0.22f));
    g.fillRoundedRectangle(part(viewStart, viewStart + beatsInView(), 4.0f), 3.0f);
    for (const auto& riser : risers)
    {
        g.setColour(riser.id == selectedId ? colour::glow : colour::glowSoft);
        g.fillRoundedRectangle(part(riser.start(), riser.landing, 3.0f).reduced(0.0f, 2.0f), 1.5f);
    }
    g.setColour(colour::accent);
    g.fillRect(part(audio.getPlayhead(), audio.getPlayhead(), 2.0f).withWidth(2.0f).expanded(0.0f, 2.0f));
}
} // namespace raiseri::ui
