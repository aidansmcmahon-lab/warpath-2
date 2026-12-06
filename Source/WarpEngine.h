#pragma once
// Warpath DSP engine. Plain C++17, no JUCE dependency, so it can be unit tested on its own.
//
// Idea: input is continuously recorded into a circular buffer. A "curve" says how far back in time
// the output reads, as a fraction of the loop cycle (bottom = 0 = live, top = one whole cycle back).
//   flat line      -> constant delay: the audio plays normally (the bottom line is "no effect")
//   step upwards   -> jump back in time: that bit repeats (stutter, scatter)
//   rising slope   -> the read point falls behind: slow-down (slope 1 would freeze it)
//   falling slope  -> the read point catches up: speed-up
//   slope of 2     -> plays backwards
//
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace warp
{
constexpr int kCurveSize = 256;
constexpr float kJumpStep = 0.015f; // table step treated as a jump (speed = 255 * step)

//==============================================================================
// Curve: 256 points, x in [0,1] maps to index/255, values in [0,1] = delay as a fraction of the cycle.
// Stored as atomics so the UI thread can draw while the audio thread reads.
struct Curve
{
    std::array<std::atomic<float>, kCurveSize> v;

    Curve() { reset(); }

    void reset()
    {
        for (int i = 0; i < kCurveSize; ++i)
            v[(size_t) i].store(0.0f, std::memory_order_relaxed);
    }

    float at(int i) const { return v[(size_t) std::clamp(i, 0, kCurveSize - 1)].load(std::memory_order_relaxed); }

    // phase in [0,1]
    float get(double phase) const
    {
        const double p = std::clamp(phase, 0.0, 1.0) * (kCurveSize - 1);
        const int i0 = (int) p;
        const float f = (float) (p - i0);
        const float a = at(i0), b = at(i0 + 1);
        // A step bigger than ~4x playback speed per table cell is a deliberate jump (stutter edge,
        // wrapped ramp). Do not interpolate across it, so the jump is one clean event and not a
        // fast zipping scrub.
        if (std::abs(b - a) > kJumpStep)
        {
            // keep moving at the previous slope until the jump, so the read point does not stall
            float slope = i0 > 0 ? a - at(i0 - 1) : 0.0f;
            if (std::abs(slope) > kJumpStep) slope = 0.0f;
            return a + slope * f;
        }
        return a + (b - a) * f;
    }

    std::array<float, kCurveSize> snapshot() const
    {
        std::array<float, kCurveSize> s {};
        for (int i = 0; i < kCurveSize; ++i) s[(size_t) i] = at(i);
        return s;
    }

    void set(const std::array<float, kCurveSize>& s)
    {
        for (int i = 0; i < kCurveSize; ++i)
            v[(size_t) i].store(std::clamp(s[(size_t) i], 0.0f, 1.0f), std::memory_order_relaxed);
    }

    // Light smoothing of hand-drawn lines. Leaves jumps alone so stutter edges stay sharp.
    void smoothRange(int lo, int hi, int passes = 2)
    {
        lo = std::clamp(lo, 1, kCurveSize - 2);
        hi = std::clamp(hi, 1, kCurveSize - 2);
        for (int p = 0; p < passes; ++p)
        {
            auto s = snapshot();
            for (int i = lo; i <= hi; ++i)
            {
                const float a = s[(size_t) i - 1], b = s[(size_t) i], c = s[(size_t) i + 1];
                if (std::abs(b - a) < kJumpStep && std::abs(c - b) < kJumpStep)
                    v[(size_t) i].store(0.25f * a + 0.5f * b + 0.25f * c, std::memory_order_relaxed);
            }
        }
    }

    // y -> 1 - y
    void flipV()
    {
        auto s = snapshot();
        for (auto& x : s) x = 1.0f - x;
        set(s);
    }

    // mirror in time: y(x) -> y(1 - x)
    void flipH()
    {
        auto s = snapshot();
        std::reverse(s.begin(), s.end());
        set(s);
    }

    // Play the pattern n times per cycle (each repeat is n times shorter, so its delays shrink too).
    void repeat(int n)
    {
        if (n < 2) return;
        const auto s = snapshot();
        std::array<float, kCurveSize> out {};
        for (int i = 0; i < kCurveSize; ++i)
        {
            const double u = ((double) i / (kCurveSize - 1)) * n;
            const int k = std::min(n - 1, (int) u);
            const double f = u - k;
            const double p = f * (kCurveSize - 1);
            const int i0 = std::min((int) p, kCurveSize - 2);
            const float fr = (float) (p - i0);
            const float d = s[(size_t) i0] + (s[(size_t) i0 + 1] - s[(size_t) i0]) * fr;
            out[(size_t) i] = d / (float) n;
        }
        set(out);
    }

    // Fill the table with a step pattern of `cols` columns, values snapped to k/cols.
    void setSteps(const std::vector<float>& stepValues)
    {
        const int n = (int) stepValues.size();
        if (n < 1) return;
        std::array<float, kCurveSize> out {};
        for (int i = 0; i < kCurveSize; ++i)
        {
            const int c = std::min(n - 1, (int) (((double) i / (kCurveSize - 1)) * n));
            out[(size_t) i] = stepValues[(size_t) c];
        }
        set(out);
    }

    void randomise(int cols, unsigned seed)
    {
        std::mt19937 rng(seed);
        std::uniform_int_distribution<int> d(0, cols);
        std::vector<float> steps((size_t) cols);
        for (auto& s : steps) s = (float) d(rng) / (float) cols;
        setSteps(steps);
    }

    // ---- Generator ---------------------------------------------------------------------------
    // Builds a curve from a shape, a number of repeats per cycle and an amount (0 = no effect).
    // Shapes are described by the delay d(x) behind real time inside each segment, which keeps them
    // causal. The delay is stored directly. Anything over one whole cycle wraps round.
    static const char* shapeName(int i)
    {
        static const char* names[] = { "Stutter (keeps pitch)", "Scatter (keeps pitch)", "Reverse chunks",
                                       "Slow down", "Catch up", "Wobble" };
        return names[std::clamp(i, 0, numShapes() - 1)];
    }
    static int numShapes() { return 6; }

    void generate(int shape, int repeats, float amount, unsigned seed = 1)
    {
        constexpr double pi = 3.14159265358979323846;
        const double A = std::clamp((double) amount, 0.0, 1.0);
        const int R = std::clamp(repeats, 1, 16);
        const int segs = (shape == 1) ? std::max(R, 2) : R; // scatter needs at least two segments
        const double S = 1.0 / segs;

        // scatter: how many segments back each segment repeats from
        std::vector<int> back((size_t) segs, 0);
        if (shape == 1)
        {
            std::mt19937 rng(seed);
            const int maxBack = std::max(1, (int) std::lround(A * segs));
            std::uniform_int_distribution<int> dist(0, maxBack);
            for (auto& b : back) b = dist(rng);
        }

        std::array<float, kCurveSize> out {};
        for (int i = 0; i < kCurveSize; ++i)
        {
            const double x = (double) i / (kCurveSize - 1);
            const int k = std::min(segs - 1, (int) (x * segs));
            const double u = x - k * S; // position inside the segment, 0..S
            double d = 0.0;

            if (A > 1e-6)
            {
                switch (shape)
                {
                    case 0: { // repeat the start of each segment, normal speed
                        const double slice = (1.0 - 0.9 * A) * S;
                        d = slice * std::floor(u / slice + 1e-9);
                        break;
                    }
                    case 1: d = back[(size_t) k] * S; break;
                    case 2: d = 2.0 * A * u; break;                      // A = 0.5 freezes, A = 1 is a full reverse
                    case 3: d = 0.85 * A * u; break;                     // slows to as little as 15% speed
                    case 4: { const double r = 1.0 - u / S; d = A * S * r * r; break; } // starts late, eases up to the beat
                    default: d = 0.12 * A * S * (1.0 - std::cos(2.0 * pi * u / S)); break; // smooth vibrato
                }
            }

            if (d > 1.0) d -= std::floor(d);
            out[(size_t) i] = (float) std::clamp(d, 0.0, 1.0);
        }
        set(out);
    }

    static const char* presetName(int i)
    {
        static const char* names[] = { "Normal", "Reverse", "Half-time", "Tape stop", "Stutter 1/4",
                                       "Stutter 1/8", "Stutter 1/3", "Scratch", "Backspin", "Random steps" };
        return names[std::clamp(i, 0, numPresets() - 1)];
    }
    static int numPresets() { return 10; }

    void applyPreset(int preset, unsigned seed = 1)
    {
        constexpr double pi = 3.14159265358979323846;
        auto frac = [](double x) { return x - std::floor(x); };

        if (preset == 9) { randomise(8, seed); return; }

        std::array<float, kCurveSize> out {};
        for (int i = 0; i < kCurveSize; ++i)
        {
            const double x = (double) i / (kCurveSize - 1);
            double d = 0.0; // delay behind real time, as a fraction of the cycle
            switch (preset)
            {
                case 0: d = 0.0; break;
                case 1: d = frac(2.0 * x) + (i == kCurveSize - 1 ? 1.0 : 0.0); break; // reverse in half-cycle chunks
                case 2: d = 0.5 * x; break;
                case 3: d = 0.5 * x * x; break;
                case 4: d = 0.25 * std::floor(4.0 * x + 1e-9); break;
                case 5: d = 0.125 * std::floor(8.0 * x + 1e-9); break;
                case 6: d = (1.0 / 3.0) * std::floor(3.0 * x + 1e-9); break;
                case 7: d = 0.1 * (1.0 - std::cos(8.0 * pi * x)); break;
                case 8: d = x < 0.5 ? 0.0 : 2.0 * x - 1.0; break;
                default: break;
            }
            out[(size_t) i] = (float) std::clamp(d, 0.0, 1.0);
        }
        set(out);
    }
};

//==============================================================================
struct EngineParams
{
    double cycleSamples = 44100.0; // length of one loop cycle in samples
    float depth = 1.0f;            // 0 = no time bending, 1 = full
    float mix = 1.0f;              // dry/wet
    float smoothMs = 5.0f;         // crossfade time used when the playhead jumps
};

class WarpEngine
{
public:
    void prepare(double sampleRate, double maxSeconds = 30.0)
    {
        sr = sampleRate;
        int64_t n = 1024;
        while ((double) n < sampleRate * maxSeconds) n <<= 1;
        size = n;
        mask = n - 1;
        bufL.assign((size_t) n, 0.0f);
        bufR.assign((size_t) n, 0.0f);
        reset();
    }

    void reset()
    {
        std::fill(bufL.begin(), bufL.end(), 0.0f);
        std::fill(bufR.begin(), bufR.end(), 0.0f);
        t = 0;
        initialised = false;
        for (auto& h : heads) { h.active = false; h.w = 0.0f; h.delay = 0.0; h.vel = 0.0; }
        cur = 0;
        pos = vel = 0.0;
        prevTarget = 0.0;
    }

    // Longest cycle the buffer can hold, in samples.
    double maxCycleSamples() const { return (double) (size - 16); }

    // In-place. `phase` is the cycle phase (0..1) at the first sample, `phaseInc` per sample.
    // l and r may point to the same memory (mono).
    void process(float* l, float* r, int n, double phase, double phaseInc, const Curve& curve, const EngineParams& p)
    {
        if (size == 0) return;
        const double Ls = std::min(std::max(p.cycleSamples, 64.0), maxCycleSamples());
        const int fadeLen = std::max(32, (int) (p.smoothMs * 0.001 * sr));
        const float fadeInc = 1.0f / (float) fadeLen;
        constexpr double pi = 3.14159265358979323846;

        // Tracking filter for the read position. It follows ramps with no lag but turns sudden
        // changes of speed (hand-drawn wobble, live edits) into smooth glides instead of clicks.
        const double tauSamples = std::clamp(p.smoothMs * 0.3, 0.5, 6.0) * 0.001 * sr;
        const double alpha = 1.0 - std::exp(-2.0 / tauSamples);
        const double beta = alpha * alpha / (2.0 - alpha);
        const double jumpThreshold = 12.0; // samples of target change in one sample treated as a jump

        for (int i = 0; i < n; ++i)
        {
            const float inL = l[i], inR = r[i];
            const size_t wi = (size_t) (t & mask);
            bufL[wi] = inL;
            bufR[wi] = inR;

            double ph = phase + phaseInc * i;
            ph -= std::floor(ph);

            // The curve is the delay behind real time, as a fraction of the cycle.
            const double target = std::clamp(Ls * (double) curve.get(ph) * (double) p.depth, 0.0, Ls);

            if (! initialised)
            {
                initialised = true;
                heads[0] = { target, 0.0, 1.0f, true };
                cur = 0;
                pos = target;
                vel = 0.0;
            }
            else if (std::abs(target - prevTarget) > jumpThreshold)
            {
                // Discontinuity: start a new read head at the new position and fade the others out.
                heads[cur].vel = vel; // the head that fades out keeps moving at its own speed
                int slot = -1;
                for (int k = 0; k < kHeads; ++k) if (! heads[k].active) { slot = k; break; }
                if (slot < 0)
                {
                    float best = 2.0f;
                    for (int k = 0; k < kHeads; ++k) if (k != cur && heads[k].w < best) { best = heads[k].w; slot = k; }
                }
                heads[slot] = { target, 0.0, 0.0f, true };
                cur = slot;
                pos = target; // keep the slope estimate, the curve usually continues the same way
            }
            else
            {
                const double pred = pos + vel;
                const double err = target - pred;
                pos = pred + alpha * err;
                vel += beta * err;
            }
            prevTarget = target;
            heads[cur].delay = std::clamp(pos, 0.0, Ls);

            // fade weights and mix the heads
            float sumW = 0.0f, accL = 0.0f, accR = 0.0f;
            for (int k = 0; k < kHeads; ++k)
            {
                auto& h = heads[k];
                if (! h.active) continue;
                if (k == cur) h.w = std::min(1.0f, h.w + fadeInc);
                else
                {
                    h.w -= fadeInc;
                    if (h.w <= 0.0f) { h.active = false; continue; }
                    h.delay = std::clamp(h.delay + h.vel, 0.0, Ls);
                }
                const float g = 0.5f - 0.5f * (float) std::cos(pi * (double) h.w);
                if (g <= 0.0f && k != cur) continue;
                sumW += g;
                accL += g * read(bufL, h.delay);
                accR += g * read(bufR, h.delay);
            }
            float wl, wr;
            if (sumW > 1e-6f) { wl = accL / sumW; wr = accR / sumW; }
            else { wl = read(bufL, heads[cur].delay); wr = read(bufR, heads[cur].delay); }

            l[i] = inL * (1.0f - p.mix) + wl * p.mix;
            r[i] = inR * (1.0f - p.mix) + wr * p.mix;
            ++t;
        }
    }

private:
    static constexpr int kHeads = 4;
    struct Head { double delay; double vel; float w; bool active; };

    float read(const std::vector<float>& b, double delay) const
    {
        const double rp = (double) t - delay;
        const int64_t i0 = (int64_t) std::floor(rp);
        const float f = (float) (rp - (double) i0);
        auto at = [&](int64_t i) { return b[(size_t) (std::min(i, t) & mask)]; };
        const float xm1 = at(i0 - 1), x0 = at(i0), x1 = at(i0 + 1), x2 = at(i0 + 2);
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }

    double sr = 44100.0;
    int64_t size = 0, mask = 0, t = 0;
    std::vector<float> bufL, bufR;
    Head heads[kHeads] {};
    int cur = 0;
    bool initialised = false;
    double pos = 0.0, vel = 0.0, prevTarget = 0.0;
};
} // namespace warp
