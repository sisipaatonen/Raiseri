// Loads the installed Audio Unit the way a DAW does, opens a project that has one
// riser landing on beat 16, and checks that the riser comes out in the right place.
//
//   raiseri-au-host <Raiseri.component> <project from raiseri-test-host>
#import <Foundation/Foundation.h>   // has to come before JUCE
#include <JuceHeader.h>
#include <iostream>

namespace
{
constexpr double kRate = 48000.0, kSamplesPerBeat = 24000.0;
constexpr int kBlock = 512;

struct Transport final : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setBpm(120.0);
        info.setTimeSignature(TimeSignature { 4, 4 });
        info.setTimeInSamples(static_cast<juce::int64>(beat * kSamplesPerBeat));
        info.setPpqPosition(beat);
        info.setPpqPositionOfLastBarStart(std::floor(beat / 4.0 + 1.0e-9) * 4.0);
        return info;
    }
    bool playing = false;
    double beat = 0.0;
};

// An Audio Unit keeps its state in a property list. JUCE plugins put theirs under this key.
juce::MemoryBlock wrap(const juce::MemoryBlock& unitState, const juce::MemoryBlock& project)
{
    NSData* data = [NSData dataWithBytes: unitState.getData() length: unitState.getSize()];
    NSMutableDictionary* list = [NSPropertyListSerialization propertyListWithData: data
                                                                          options: NSPropertyListMutableContainers
                                                                           format: nil
                                                                            error: nil];
    list[@"jucePluginState"] = [NSData dataWithBytes: project.getData() length: project.getSize()];
    NSData* result = [NSPropertyListSerialization dataWithPropertyList: list format: NSPropertyListBinaryFormat_v1_0 options: 0 error: nil];
    return { result.bytes, result.length };
}
} // namespace

int main(int argc, char* argv[])
{
    const juce::ScopedJuceInitialiser_GUI juceIsRunning;
    if (argc != 3)
        return 2;

    auto failures = 0;
    const auto check = [&failures] (bool ok, const juce::String& what)
    {
        std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
        failures += ok ? 0 : 1;
    };

    juce::AudioUnitPluginFormat format;
    juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile(found, juce::String(argv[1]));
    if (found.isEmpty())
    {
        std::cout << "  FAIL  no Audio Unit in " << argv[1] << std::endl;
        return 1;
    }
    juce::String error;
    const auto plugin = format.createInstanceFromDescription(*found[0], kRate, kBlock, error);
    check(plugin != nullptr, "loads " + found[0]->name + " " + found[0]->version + " " + error);
    if (plugin == nullptr)
        return 1;

    Transport transport;
    plugin->setPlayHead(&transport);
    plugin->enableAllBuses();
    plugin->prepareToPlay(kRate, kBlock);

    juce::MemoryBlock state, project;
    plugin->getStateInformation(state);
    juce::File(juce::String(argv[2])).loadFileAsData(project);
    const auto wrapped = wrap(state, project);
    plugin->setStateInformation(wrapped.getData(), static_cast<int>(wrapped.getSize()));
    juce::MemoryBlock saved;
    plugin->getStateInformation(saved);
    check(saved.getSize() > project.getSize() / 2, "opens and saves the project");
    juce::Thread::sleep(1000);

    juce::MidiBuffer midi;
    juce::AudioBuffer<float> block(juce::jmax(2, plugin->getTotalNumOutputChannels()), kBlock);
    juce::AudioBuffer<float> out(1, static_cast<int>(8.0 * kSamplesPerBeat / kBlock) * kBlock);
    transport.playing = true;
    for (int done = 0; done < out.getNumSamples(); done += kBlock)
    {
        block.clear();
        transport.beat = 10.0 + done / kSamplesPerBeat;
        plugin->processBlock(block, midi);
        out.copyFrom(0, done, block, 0, 0, kBlock);
    }

    auto first = -1, last = -1;
    for (int i = 0; i < out.getNumSamples(); ++i)
        if (std::abs(out.getSample(0, i)) > 1.0e-7f)
        {
            first = first < 0 ? i : first;
            last = i;
        }
    std::cout << "        sounds from beat " << 10.0 + first / kSamplesPerBeat << " to " << 10.0 + last / kSamplesPerBeat << std::endl;
    check(first >= 48000 && first < 52000, "the riser starts one bar before its landing");
    check(last < 144000 && last > 144000 - 500, "and ends exactly there");
    check(out.getRMSLevel(0, 120000, 24000) > 6.0f * out.getRMSLevel(0, 48000, 24000), "and rises on the way");
    check(plugin->hasEditor(), "has a window");
    if (const std::unique_ptr<juce::AudioProcessorEditor> editor(plugin->createEditorIfNeeded()); editor != nullptr)
    {
        editor->setVisible(true);
        editor->addToDesktop(0);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(1500);
        std::cout << "        " << editor->getWidth() << " x " << editor->getHeight() << std::endl;
        check(editor->getWidth() == 760, "the window opens");
    }
    plugin->releaseResources();
    std::cout << (failures == 0 ? "all passed" : "failed") << std::endl;
    return failures == 0 ? 0 : 1;
}
