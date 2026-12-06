#include "PluginProcessor.h"
#include "PluginEditor.h"

const juce::StringArray& WarpathProcessor::lengthNames()
{
    static const juce::StringArray names { "1/32", "1/16", "1/8", "1/4", "1/2", "1 bar", "2 bars", "4 bars" };
    return names;
}

juce::AudioProcessorValueTreeState::ParameterLayout WarpathProcessor::createLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;

    auto percent = [](float v, int) { return String(roundToInt(v * 100.0f)) + " %"; };
    auto ms = [](float v, int) { return String(v, 1) + " ms"; };

    p.push_back(std::make_unique<AudioParameterChoice>(ParameterID { "length", 1 }, "Length", lengthNames(), 5));
    p.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "depth", 1 }, "Depth",
                                                      NormalisableRange<float>(0.0f, 1.0f, 0.001f), 1.0f,
                                                      AudioParameterFloatAttributes().withStringFromValueFunction(percent)));
    p.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "smooth", 1 }, "Smooth",
                                                      NormalisableRange<float>(0.0f, 50.0f, 0.1f, 0.5f), 8.0f,
                                                      AudioParameterFloatAttributes().withStringFromValueFunction(ms)));
    p.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "mix", 1 }, "Mix",
                                                      NormalisableRange<float>(0.0f, 1.0f, 0.001f), 1.0f,
                                                      AudioParameterFloatAttributes().withStringFromValueFunction(percent)));
    return { p.begin(), p.end() };
}

WarpathProcessor::WarpathProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "STATE", createLayout())
{
    pLength = apvts.getRawParameterValue("length");
    pDepth = apvts.getRawParameterValue("depth");
    pSmooth = apvts.getRawParameterValue("smooth");
    pMix = apvts.getRawParameterValue("mix");
}

bool WarpathProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void WarpathProcessor::prepareToPlay(double sampleRate, int)
{
    sampleRateHz = sampleRate;
    engine.prepare(sampleRate, 30.0);
    freePhase = 0.0;
}

double WarpathProcessor::beatsForLength(int choice, int sigNum, int sigDen) const
{
    const double bar = (double) juce::jmax(1, sigNum) * 4.0 / (double) juce::jmax(1, sigDen);
    switch (choice)
    {
        case 0: return 0.125;
        case 1: return 0.25;
        case 2: return 0.5;
        case 3: return 1.0;
        case 4: return 2.0;
        case 5: return bar;
        case 6: return bar * 2.0;
        default: return bar * 4.0;
    }
}

void WarpathProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int numCh = buffer.getNumChannels();
    if (numCh < 1 || n < 1) return;

    float* l = buffer.getWritePointer(0);
    float* r = numCh > 1 ? buffer.getWritePointer(1) : l;

    double bpm = 120.0, ppq = 0.0;
    int sigNum = 4, sigDen = 4;
    bool havePpq = false;
    if (auto* head = getPlayHead())
    {
        if (auto pos = head->getPosition())
        {
            if (auto b = pos->getBpm()) bpm = *b;
            if (auto sig = pos->getTimeSignature()) { sigNum = sig->numerator; sigDen = sig->denominator; }
            if (pos->getIsPlaying())
                if (auto q = pos->getPpqPosition()) { ppq = *q; havePpq = true; }
        }
    }
    bpm = juce::jmax(bpm, 20.0);

    const double beats = beatsForLength((int) pLength->load(), sigNum, sigDen);
    const double cycleSamples = beats * 60.0 / bpm * sampleRateHz;
    const double inc = 1.0 / cycleSamples;

    double phase = freePhase;
    if (havePpq)
    {
        phase = std::fmod(ppq / beats, 1.0);
        if (phase < 0.0) phase += 1.0;
    }

    warp::EngineParams params;
    params.cycleSamples = cycleSamples;
    params.depth = pDepth->load();
    params.mix = pMix->load();
    params.smoothMs = pSmooth->load();

    engine.process(l, r, n, phase, inc, curve, params);

    double endPhase = std::fmod(phase + inc * n, 1.0);
    if (endPhase < 0.0) endPhase += 1.0;
    freePhase = endPhase; // used when the transport is stopped
    uiPhase.store((float) endPhase, std::memory_order_relaxed);
}

//==============================================================================
juce::AudioProcessorEditor* WarpathProcessor::createEditor() { return new WarpathEditor(*this); }

void WarpathProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    juce::StringArray pts;
    for (int i = 0; i < warp::kCurveSize; ++i)
        pts.add(juce::String(curve.at(i), 4));
    xml->setAttribute("curve2", pts.joinIntoString(",")); // curve2 = delay-based curve
    copyXmlToBinary(*xml, dest);
}

void WarpathProcessor::setStateInformation(const void* data, int size)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, size));
    if (xml == nullptr || ! xml->hasTagName(apvts.state.getType())) return;

    if (xml->hasAttribute("curve2"))
    {
        juce::StringArray pts;
        pts.addTokens(xml->getStringAttribute("curve2"), ",", "");
        if (pts.size() == warp::kCurveSize)
        {
            std::array<float, warp::kCurveSize> s {};
            for (int i = 0; i < warp::kCurveSize; ++i) s[(size_t) i] = pts[i].getFloatValue();
            curve.set(s);
        }
    }
    apvts.replaceState(juce::ValueTree::fromXml(*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new WarpathProcessor(); }
