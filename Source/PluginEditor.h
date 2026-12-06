#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "CurveEditor.h"

class WarpathEditor : public juce::AudioProcessorEditor
{
public:
    explicit WarpathEditor(WarpathProcessor&);
    ~WarpathEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void setupKnob(juce::Slider&, juce::Label&, const juce::String& name);
    void regenerate();

    juce::LookAndFeel_V4 lnf; // declared first so it outlives the child components
    WarpathProcessor& proc;
    CurveEditor curveEd;

    juce::ComboBox presetBox, gridBox, lengthBox, shapeBox;
    juce::TextButton flipV { "Flip V" }, flipH { "Flip H" }, x2 { "x2" }, x3 { "x3" }, randomBtn { "Random" }, resetBtn { "Reset" };
    juce::Slider depth, smooth, mix, repeatsSlider, amountSlider;
    juce::Label depthL, smoothL, mixL, lengthL, presetL, gridL, shapeL, repeatsL, amountL;
    unsigned randomSeed = 1;
    unsigned genSeed = 1;

    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ComboAtt = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    std::unique_ptr<SliderAtt> depthAtt, smoothAtt, mixAtt;
    std::unique_ptr<ComboAtt> lengthAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WarpathEditor)
};
