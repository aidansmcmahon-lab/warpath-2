#pragma once
// Warpath DSP engine. Plain C++17, no JUCE dependency, so it can be unit tested on its own.
//
// Idea: input is continuously recorded into a circular buffer. A "curve" describes where a virtual
// playhead sits inside the current loop cycle (0 = start of cycle, 1 = end). The diagonal y = x is
// normal playback. Anything else bends time: flat = freeze/stutter, falling = reverse,
// shallow slope = slow-down, steep slope = speed-up.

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

//==============================================================================
// Curve: 256 points, x in [0,1] maps to index/255, values in [0,1].
// Stored as atomics so the UI thread can draw while the audio thread reads.
struct Curve
{
    std::array<std::atomic<float>, kCurveSize> v;

    Curve() { reset(); }

    void reset()
    {
        for (int i = 0; i < kCurveSize; ++i)
            v[(size_t) i].store((float) i / (float) (kCurveSize - 1), std::memory_order_relaxed);
    }

    float at(int i) const { return v[(size_t) std::clamp(i, 0, kCurveSize - 1)].load(std::memory_order_relaxed); }

    // phase in [0,1]
    float get(double phase) const
    {
        const double p = std::clamp(phase, 0.0, 1.0) * (kCurveSize - 1);
        const int i0 = (int) p;
        const float f = (float) (p - i0);
        const float a = at(i0), b = at(i0 + 1);
        // A big step between neighbouring points is a deliberate jump (stutter edge, wrapped ramp).
        // Hold the value instead of interpolating, so the jump is one clean event, not a fast scrub.
        if (std::abs(b - a) > 0.06f) return a;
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

    // Play the pattern n times per cycle. The diagonal stays the diagonal.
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
            const float y = s[(size_t) i0] + (s[(size_t) i0 + 1] - s[(size_t) i0]) * fr;
            out[(size_t) i] = ((float) k + y) / (float) n;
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
    // causal. y = x - d, wrapped into [0,1) (the engine treats y and y+1 the same).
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
                    case 4: d = A * (S - u); break;                      // starts late, speeds up to catch the beat
                    default: d = 0.12 * A * S * (1.0 - std::cos(2.0 * pi * u / S)); break; // smooth vibrato
                }
            }

            double y = x;
            if (d > 1e-9)
            {
                y = x - d;
                y -= std::floor(y);
            }
            out[(size_t) i] = (float) std::clamp(y, 0.0, 1.0);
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
            double y = x;
            switch (preset)
            {
                case 0: y = x; break;
                case 1: y = 1.0 - x; break;
                case 2: y = 0.5 * x; break;
                case 3: y = x - 0.5 * x * x; break;
                case 4: y = 0.25 * (i == kCurveSize - 1 ? 1.0 : frac(4.0 * x)); break;
                case 5: y = 0.125 * (i == kCurveSize - 1 ? 1.0 : frac(8.0 * x)); break;
                case 6: y = (1.0 / 3.0) * (i == kCurveSize - 1 ? 1.0 : frac(3.0 * x)); break;
                case 7: y = x - 0.1 * (1.0 - std::cos(8.0 * pi * x)); break;
                case 8: y = x < 0.5 ? x : 1.0 - x; break;
                default: break;
            }
            out[(size_t) i] = (float) std::clamp(y, 0.0, 1.0);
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
        dCur = dOld = 0.0;
        fading = false;
        fade = 0.0f;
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
        const double jumpThreshold = 24.0; // samples of delay change per sample treated as a discontinuity
        constexpr double pi = 3.14159265358979323846;

        for (int i = 0; i < n; ++i)
        {
            const float inL = l[i], inR = r[i];
            const size_t wi = (size_t) (t & mask);
            bufL[wi] = inL;
            bufR[wi] = inR;

            double ph = phase + phaseInc * i;
            ph -= std::floor(ph);

            // Playhead position in the cycle is y, real time is ph. Delay = how far behind real time.
            const double y = (double) curve.get(ph);
            double raw = Ls * (ph - y);
            // Tiny offsets are float rounding in the curve table, so snap them to exact passthrough.
            // A playhead clearly "in the future" reads the previous cycle instead.
            if (raw < -0.05) raw += Ls;
            else if (raw < 0.05) raw = 0.0;
            double d = std::clamp(raw * (double) p.depth, 0.0, Ls);

            if (std::abs(d - dCur) > jumpThreshold)
            {
                dOld = dCur;
                fade = 0.0f;
                fading = true;
            }
            dCur = d;

            float wl = read(bufL, dCur);
            float wr = read(bufR, dCur);
            if (fading)
            {
                const float g = 0.5f - 0.5f * (float) std::cos(pi * (double) fade);
                wl = read(bufL, dOld) * (1.0f - g) + wl * g;
                wr = read(bufR, dOld) * (1.0f - g) + wr * g;
                fade += fadeInc;
                if (fade >= 1.0f) fading = false;
            }

            l[i] = inL * (1.0f - p.mix) + wl * p.mix;
            r[i] = inR * (1.0f - p.mix) + wr * p.mix;
            ++t;
        }
    }

private:
    float read(const std::vector<float>& b, double delay) const
    {
        const double pos = (double) t - delay;
        const int64_t i0 = (int64_t) std::floor(pos);
        const float f = (float) (pos - (double) i0);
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
    double dCur = 0.0, dOld = 0.0;
    bool fading = false;
    float fade = 0.0f;
};
} // namespace warp
