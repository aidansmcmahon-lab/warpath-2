#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

// Drawable curve: x = position in the loop cycle, y = how far BEHIND live the sound is.
// The bottom edge is normal (nothing happens). Higher = delayed further back in time.
class CurveEditor : public juce::Component, private juce::Timer
{
public:
    static inline const juce::Colour accent { 0xffff3d9a };

    explicit CurveEditor(WarpathProcessor& p) : proc(p) { startTimerHz(30); }

    // 0 = free draw, otherwise number of step columns (values snap to k/cols)
    void setGrid(int cols) { gridCols = cols; repaint(); }

    void paint(juce::Graphics& g) override
    {
        auto area = plot();
        g.setColour(juce::Colour(0xff0e1013));
        g.fillRoundedRectangle(area.expanded(4.0f), 6.0f);

        // grid
        const int cols = gridCols > 0 ? gridCols : 16;
        g.setColour(juce::Colours::white.withAlpha(0.06f));
        for (int i = 0; i <= cols; ++i)
        {
            const float x = area.getX() + area.getWidth() * (float) i / (float) cols;
            g.drawVerticalLine((int) x, area.getY(), area.getBottom());
        }
        const int rows = gridCols > 0 ? gridCols : 8;
        for (int i = 0; i <= rows; ++i)
        {
            const float y = area.getY() + area.getHeight() * (float) i / (float) rows;
            g.drawHorizontalLine((int) y, area.getX(), area.getRight());
        }
        g.setColour(juce::Colours::white.withAlpha(0.16f));
        g.drawVerticalLine((int) (area.getCentreX()), area.getY(), area.getBottom());
        g.drawHorizontalLine((int) (area.getCentreY()), area.getX(), area.getRight());

        // baseline = normal playback
        g.setColour(juce::Colours::white.withAlpha(0.45f));
        g.drawHorizontalLine((int) area.getBottom() - 1, area.getX(), area.getRight());
        g.setFont(juce::FontOptions(11.0f));
        g.setColour(juce::Colours::white.withAlpha(0.4f));
        g.drawText("normal", (int) area.getX() + 6, (int) area.getBottom() - 18, 60, 14, juce::Justification::centredLeft);
        g.drawText("further back in time", (int) area.getX() + 6, (int) area.getY() + 4, 140, 14, juce::Justification::centredLeft);

        // curve
        juce::Path line;
        const int pts = 256;
        for (int i = 0; i < pts; ++i)
        {
            const float x = area.getX() + area.getWidth() * (float) i / (float) (pts - 1);
            const float y = area.getBottom() - area.getHeight() * proc.curve.at(i);
            if (i == 0) line.startNewSubPath(x, y); else line.lineTo(x, y);
        }
        juce::Path fill(line);
        fill.lineTo(area.getRight(), area.getBottom());
        fill.lineTo(area.getX(), area.getBottom());
        fill.closeSubPath();
        g.setGradientFill(juce::ColourGradient(accent.withAlpha(0.30f), 0.0f, area.getY(),
                                               accent.withAlpha(0.02f), 0.0f, area.getBottom(), false));
        g.fillPath(fill);
        g.setColour(accent);
        g.strokePath(line, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved));

        // playhead
        const float ph = proc.uiPhase.load(std::memory_order_relaxed);
        const float px = area.getX() + area.getWidth() * ph;
        const float py = area.getBottom() - area.getHeight() * proc.curve.get(ph);
        g.setColour(juce::Colours::white.withAlpha(0.55f));
        g.drawVerticalLine((int) px, area.getY(), area.getBottom());
        g.setColour(juce::Colours::white);
        g.fillEllipse(px - 4.0f, py - 4.0f, 8.0f, 8.0f);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        lastCol = -1;
        lastIdx = -1;
        applyAt(e.position);
    }
    void mouseDrag(const juce::MouseEvent& e) override { applyAt(e.position); }
    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        proc.curve.reset();
        repaint();
    }

private:
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().reduced(8.0f); }

    void applyAt(juce::Point<float> pos)
    {
        auto area = plot();
        const float x = juce::jlimit(0.0f, 1.0f, (pos.x - area.getX()) / area.getWidth());
        const float v = juce::jlimit(0.0f, 1.0f, 1.0f - (pos.y - area.getY()) / area.getHeight());

        if (gridCols > 0)
        {
            const int n = gridCols;
            const int col = juce::jmin(n - 1, (int) (x * (float) n));
            const int from = lastCol < 0 ? col : lastCol;
            const float vFrom = lastCol < 0 ? v : lastVal;
            const int step = col >= from ? 1 : -1;
            for (int c = from;; c += step)
            {
                const float t = col == from ? 1.0f : (float) (c - from) / (float) (col - from);
                setColumn(c, vFrom + (v - vFrom) * t);
                if (c == col) break;
            }
            lastCol = col;
            lastVal = v;
        }
        else
        {
            const int idx = juce::roundToInt(x * (float) (warp::kCurveSize - 1));
            const int from = lastIdx < 0 ? idx : lastIdx;
            const float vFrom = lastIdx < 0 ? v : lastVal;
            const int step = idx >= from ? 1 : -1;
            for (int i = from;; i += step)
            {
                const float t = idx == from ? 1.0f : (float) (i - from) / (float) (idx - from);
                proc.curve.v[(size_t) i].store(vFrom + (v - vFrom) * t, std::memory_order_relaxed);
                if (i == idx) break;
            }
            // light smoothing so a shaky hand does not turn into clicks (jumps are left alone)
            proc.curve.smoothRange(std::min(from, idx) - 3, std::max(from, idx) + 3, 2);
            lastIdx = idx;
            lastVal = v;
        }
        repaint();
    }

    void setColumn(int c, float value)
    {
        const int n = gridCols;
        const float snapped = std::round(juce::jlimit(0.0f, 1.0f, value) * (float) n) / (float) n;
        const int i0 = c == 0 ? 0 : (int) std::ceil((double) c * (warp::kCurveSize - 1) / n);
        const int i1 = c == n - 1 ? warp::kCurveSize - 1 : (int) std::ceil((double) (c + 1) * (warp::kCurveSize - 1) / n) - 1;
        for (int i = i0; i <= i1; ++i)
            proc.curve.v[(size_t) i].store(snapped, std::memory_order_relaxed);
    }

    void timerCallback() override { repaint(); }

    WarpathProcessor& proc;
    int gridCols = 16;
    int lastCol = -1, lastIdx = -1;
    float lastVal = 0.0f;
};
