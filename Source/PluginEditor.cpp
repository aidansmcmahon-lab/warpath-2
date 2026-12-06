#include "PluginEditor.h"

namespace
{
const juce::Colour bg { 0xff15171b };
const juce::Colour panel { 0xff1d2026 };
}

WarpathEditor::WarpathEditor(WarpathProcessor& p)
    : AudioProcessorEditor(&p), proc(p), curveEd(p)
{
    const auto accent = CurveEditor::accent;
    lnf.setColour(juce::Slider::rotarySliderFillColourId, accent);
    lnf.setColour(juce::Slider::rotarySliderOutlineColourId, juce::Colour(0xff2c313a));
    lnf.setColour(juce::Slider::thumbColourId, juce::Colours::white);
    lnf.setColour(juce::Slider::trackColourId, accent);
    lnf.setColour(juce::Slider::backgroundColourId, juce::Colour(0xff2c313a));
    lnf.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
    lnf.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    lnf.setColour(juce::ComboBox::backgroundColourId, panel);
    lnf.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff2c313a));
    lnf.setColour(juce::PopupMenu::backgroundColourId, panel);
    lnf.setColour(juce::PopupMenu::highlightedBackgroundColourId, accent);
    lnf.setColour(juce::TextButton::buttonColourId, panel);
    lnf.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    setLookAndFeel(&lnf);

    addAndMakeVisible(curveEd);

    // presets
    for (int i = 0; i < warp::Curve::numPresets(); ++i)
        presetBox.addItem(warp::Curve::presetName(i), i + 1);
    presetBox.setTextWhenNothingSelected("Presets");
    presetBox.onChange = [this]
    {
        const int idx = presetBox.getSelectedId() - 1;
        if (idx >= 0)
        {
            proc.curve.applyPreset(idx, ++randomSeed);
            // stepped presets look best on a matching grid, but keep the user's grid choice otherwise
            if (idx == 9) { gridBox.setSelectedId(4, juce::sendNotification); proc.curve.applyPreset(idx, randomSeed); }
            curveEd.repaint();
        }
    };
    addAndMakeVisible(presetBox);

    // grid
    gridBox.addItem("Free draw", 1);
    gridBox.addItem("4 steps", 2);
    gridBox.addItem("8 steps", 3);
    gridBox.addItem("16 steps", 4);
    gridBox.addItem("32 steps", 5);
    gridBox.setSelectedId(4, juce::dontSendNotification);
    gridBox.onChange = [this]
    {
        static const int cols[] = { 0, 4, 8, 16, 32 };
        curveEd.setGrid(cols[juce::jlimit(0, 4, gridBox.getSelectedId() - 1)]);
    };
    curveEd.setGrid(16);
    addAndMakeVisible(gridBox);

    flipV.onClick = [this] { proc.curve.flipV(); curveEd.repaint(); };
    flipH.onClick = [this] { proc.curve.flipH(); curveEd.repaint(); };
    x2.onClick = [this] { proc.curve.repeat(2); curveEd.repaint(); };
    x3.onClick = [this] { proc.curve.repeat(3); curveEd.repaint(); };
    randomBtn.onClick = [this]
    {
        if (shapeBox.getSelectedId() == 2) { ++genSeed; regenerate(); return; } // re-roll scatter
        proc.curve.randomise(8, ++randomSeed);
        presetBox.setSelectedId(0, juce::dontSendNotification);
        curveEd.repaint();
    };
    resetBtn.onClick = [this] { proc.curve.reset(); presetBox.setSelectedId(0, juce::dontSendNotification); curveEd.repaint(); };
    for (auto* b : { &flipV, &flipH, &x2, &x3, &randomBtn, &resetBtn })
        addAndMakeVisible(*b);

    // generator: shape + repeats + amount rebuild the curve live
    for (int i = 0; i < warp::Curve::numShapes(); ++i)
        shapeBox.addItem(warp::Curve::shapeName(i), i + 1);
    shapeBox.setTextWhenNothingSelected("Pick a shape");
    shapeBox.onChange = [this] { regenerate(); };
    addAndMakeVisible(shapeBox);

    for (auto* sl : { &repeatsSlider, &amountSlider })
    {
        sl->setSliderStyle(juce::Slider::LinearHorizontal);
        sl->setTextBoxStyle(juce::Slider::TextBoxRight, false, 46, 20);
        sl->onValueChange = [this] { regenerate(); };
        addAndMakeVisible(*sl);
    }
    repeatsSlider.setRange(1.0, 16.0, 1.0);
    repeatsSlider.setValue(4.0, juce::dontSendNotification);
    amountSlider.setRange(0.0, 1.0, 0.01);
    amountSlider.setValue(0.5, juce::dontSendNotification);
    amountSlider.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v * 100.0)) + " %"; };
    amountSlider.updateText();

    // length (host-synced loop length)
    lengthBox.addItemList(WarpathProcessor::lengthNames(), 1);
    addAndMakeVisible(lengthBox);
    lengthAtt = std::make_unique<ComboAtt>(proc.apvts, "length", lengthBox);

    setupKnob(depth, depthL, "Depth");
    setupKnob(smooth, smoothL, "Smooth");
    setupKnob(mix, mixL, "Mix");
    depthAtt = std::make_unique<SliderAtt>(proc.apvts, "depth", depth);
    smoothAtt = std::make_unique<SliderAtt>(proc.apvts, "smooth", smooth);
    mixAtt = std::make_unique<SliderAtt>(proc.apvts, "mix", mix);

    for (auto* l : { &lengthL, &presetL, &gridL, &shapeL, &repeatsL, &amountL })
    {
        l->setJustificationType(juce::Justification::centredLeft);
        l->setColour(juce::Label::textColourId, juce::Colours::white.withAlpha(0.6f));
        l->setFont(juce::FontOptions(12.0f));
        addAndMakeVisible(*l);
    }
    lengthL.setText("LENGTH", juce::dontSendNotification);
    presetL.setText("PRESET", juce::dontSendNotification);
    gridL.setText("GRID", juce::dontSendNotification);
    shapeL.setText("SHAPE", juce::dontSendNotification);
    repeatsL.setText("REPEATS", juce::dontSendNotification);
    amountL.setText("AMOUNT", juce::dontSendNotification);

    setResizeLimits(660, 440, 1400, 900);
    setResizable(true, true);
    setSize(780, 520);
}

WarpathEditor::~WarpathEditor() { setLookAndFeel(nullptr); }

void WarpathEditor::regenerate()
{
    const int shape = shapeBox.getSelectedId() - 1;
    if (shape < 0) return;
    proc.curve.generate(shape, (int) repeatsSlider.getValue(), (float) amountSlider.getValue(), genSeed);
    presetBox.setSelectedId(0, juce::dontSendNotification);
    curveEd.repaint();
}

void WarpathEditor::setupKnob(juce::Slider& s, juce::Label& l, const juce::String& name)
{
    s.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 70, 18);
    s.setDoubleClickReturnValue(true, s.getValue());
    addAndMakeVisible(s);
    l.setText(name.toUpperCase(), juce::dontSendNotification);
    l.setJustificationType(juce::Justification::centred);
    l.setColour(juce::Label::textColourId, juce::Colours::white.withAlpha(0.6f));
    l.setFont(juce::FontOptions(12.0f));
    addAndMakeVisible(l);
}

void WarpathEditor::paint(juce::Graphics& g)
{
    g.fillAll(bg);
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(22.0f, juce::Font::bold));
    g.drawText("WARPATH V2", 16, 10, 220, 30, juce::Justification::centredLeft);
    g.setColour(juce::Colours::white.withAlpha(0.45f));
    g.setFont(juce::FontOptions(12.0f));
    g.drawText("flat at the bottom = normal.  raise the line to repeat / go back in time.  double-click to reset.",
               16, 36, 460, 16, juce::Justification::centredLeft);
    g.setColour(juce::Colours::white.withAlpha(0.3f));
    g.drawText(juce::String("build ") + __DATE__ + " " + __TIME__, getWidth() - 236, 14, 220, 16, juce::Justification::centredRight);
}

void WarpathEditor::resized()
{
    auto r = getLocalBounds().reduced(16);
    r.removeFromTop(48); // title

    // top control strip
    auto strip = r.removeFromTop(28);
    presetL.setBounds(strip.removeFromLeft(50));
    presetBox.setBounds(strip.removeFromLeft(130));
    strip.removeFromLeft(14);
    gridL.setBounds(strip.removeFromLeft(36));
    gridBox.setBounds(strip.removeFromLeft(100));
    strip.removeFromLeft(14);
    for (auto* b : { &flipV, &flipH, &x2, &x3, &randomBtn, &resetBtn })
    {
        b->setBounds(strip.removeFromLeft(b == &randomBtn || b == &resetBtn ? 64 : 52).reduced(2, 0));
    }
    r.removeFromTop(6);

    // generator strip
    auto gen = r.removeFromTop(28);
    shapeL.setBounds(gen.removeFromLeft(50));
    shapeBox.setBounds(gen.removeFromLeft(170));
    gen.removeFromLeft(14);
    repeatsL.setBounds(gen.removeFromLeft(62));
    repeatsSlider.setBounds(gen.removeFromLeft(170));
    gen.removeFromLeft(14);
    amountL.setBounds(gen.removeFromLeft(58));
    amountSlider.setBounds(gen.removeFromLeft(180));
    r.removeFromTop(8);

    // bottom knobs
    auto bottom = r.removeFromBottom(110);
    r.removeFromBottom(8);
    curveEd.setBounds(r);

    auto lengthArea = bottom.removeFromLeft(150);
    lengthL.setBounds(lengthArea.removeFromTop(18));
    lengthBox.setBounds(lengthArea.removeFromTop(28).reduced(0, 0));

    const int w = bottom.getWidth() / 3;
    for (auto [s, l] : { std::pair<juce::Slider*, juce::Label*> { &depth, &depthL },
                         { &smooth, &smoothL }, { &mix, &mixL } })
    {
        auto cell = bottom.removeFromLeft(w);
        l->setBounds(cell.removeFromTop(16));
        s->setBounds(cell);
    }
}
