#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "WarpEngine.h"

class WarpathProcessor : public juce::AudioProcessor
{
public:
    WarpathProcessor();
    ~WarpathProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "WarpathV2"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    static const juce::StringArray& lengthNames();

    juce::AudioProcessorValueTreeState apvts;
    warp::Curve curve;                // shared with the editor
    std::atomic<float> uiPhase { 0.0f };

private:
    double beatsForLength(int choice, int sigNum, int sigDen) const;

    warp::WarpEngine engine;
    double sampleRateHz = 44100.0;
    double freePhase = 0.0;

    std::atomic<float>* pLength = nullptr;
    std::atomic<float>* pDepth = nullptr;
    std::atomic<float>* pSmooth = nullptr;
    std::atomic<float>* pMix = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WarpathProcessor)
};
