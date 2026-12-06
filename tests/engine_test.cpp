// Standalone tests for the Warpath engine. Build: g++ -std=c++17 -O2 -I Source tests/engine_test.cpp
#include "WarpEngine.h"
#include <cstdio>
#include <cstdlib>

static int failures = 0;
#define CHECK(cond, msg)                                                                  \
    do { if (!(cond)) { std::printf("FAIL: %s\n", msg); ++failures; } else std::printf("ok:   %s\n", msg); } while (0)

static std::vector<float> sine(int n, double sr, double hz)
{
    std::vector<float> s((size_t) n);
    for (int i = 0; i < n; ++i) s[(size_t) i] = (float) (0.5 * std::sin(2.0 * 3.14159265358979 * hz * i / sr));
    return s;
}

// Run the engine over a whole signal in blocks of 256 and return the output.
static std::vector<float> run(const std::vector<float>& in, warp::Curve& c, warp::EngineParams p, double cycle)
{
    warp::WarpEngine e;
    e.prepare(44100.0, 10.0);
    p.cycleSamples = cycle;
    std::vector<float> out = in;
    double phase = 0.0;
    const int blk = 256;
    for (size_t pos = 0; pos < out.size(); pos += blk)
    {
        const int n = (int) std::min<size_t>(blk, out.size() - pos);
        std::vector<float> r(out.begin() + (long) pos, out.begin() + (long) pos + n);
        e.process(out.data() + pos, r.data(), n, phase, 1.0 / cycle, c, p);
        phase += n / cycle;
        phase -= std::floor(phase);
    }
    return out;
}

static double maxDiff(const std::vector<float>& a, const std::vector<float>& b, size_t from, size_t to)
{
    double m = 0;
    for (size_t i = from; i < to; ++i) m = std::max(m, (double) std::abs(a[i] - b[i]));
    return m;
}

int main()
{
    const int N = 44100 * 4;
    const double cycle = 44100.0; // 1 second cycles
    const auto in = sine(N, 44100.0, 441.0);

    {
        warp::Curve c;
        warp::EngineParams p;
        auto out = run(in, c, p, cycle);
        CHECK(maxDiff(in, out, 0, in.size()) < 1e-6, "Normal (diagonal) curve is transparent");
    }
    {
        warp::Curve c;
        c.applyPreset(4);
        warp::EngineParams p;
        p.depth = 0.0f;
        auto out = run(in, c, p, cycle);
        CHECK(maxDiff(in, out, 0, in.size()) < 1e-6, "Depth 0 is transparent even with a stutter curve");
    }
    {
        warp::Curve c;
        c.applyPreset(4);
        warp::EngineParams p;
        p.mix = 0.0f;
        auto out = run(in, c, p, cycle);
        CHECK(maxDiff(in, out, 0, in.size()) < 1e-6, "Mix 0 is fully dry");
    }
    {
        // Stutter 1/4: from 0.5 of the cycle onward the output repeats the first quarter, i.e. delay = cycle/2
        warp::Curve c;
        c.applyPreset(4);
        warp::EngineParams p;
        p.smoothMs = 2.0f;
        auto out = run(in, c, p, cycle);
        const size_t cyc = (size_t) cycle;
        // third quarter of the 2nd cycle, away from the crossfade at the quarter boundary
        const size_t a = cyc + (size_t) (0.55 * cycle), b = cyc + (size_t) (0.70 * cycle);
        double m = 0;
        for (size_t i = a; i < b; ++i) m = std::max(m, (double) std::abs(out[i] - in[i - (size_t) (0.5 * cycle)]));
        CHECK(m < 5e-3, "Stutter 1/4 repeats the first quarter of the cycle");
    }
    {
        // Reverse: output should be time-reversed audio of the recent past, so a sine is mirrored
        warp::Curve c;
        c.applyPreset(1);
        warp::EngineParams p;
        auto out = run(in, c, p, cycle);
        // delay at phase ph (ph < 0.5) = cycle * 2 * ph  ->  out[t] ~ in[t - 2*ph*cycle]
        const size_t cyc = (size_t) cycle;
        const size_t i = cyc + (size_t) (0.25 * cycle);
        const double d = cycle * 2.0 * 0.25;
        const double expect = 0.5 * std::sin(2.0 * 3.14159265358979 * 441.0 * ((double) i - d) / 44100.0);
        CHECK(std::abs(out[i] - expect) < 5e-3, "Reverse reads backwards through the recent past");
    }
    {
        // Robustness: every preset and a random curve stays finite and bounded
        bool ok = true;
        for (int pr = 0; pr < warp::Curve::numPresets(); ++pr)
        {
            warp::Curve c;
            c.applyPreset(pr, 7);
            warp::EngineParams p;
            auto out = run(in, c, p, cycle);
            for (float s : out) if (!std::isfinite(s) || std::abs(s) > 1.5f) ok = false;
        }
        CHECK(ok, "All presets stay finite and bounded");
    }
    {
        // In-place mono (l and r the same pointer) must not blow up
        warp::WarpEngine e;
        e.prepare(44100.0, 5.0);
        warp::Curve c;
        c.applyPreset(5);
        warp::EngineParams p;
        p.cycleSamples = cycle;
        auto x = sine(4096, 44100.0, 300.0);
        e.process(x.data(), x.data(), 4096, 0.0, 1.0 / cycle, c, p);
        bool ok = true;
        for (float s : x) if (!std::isfinite(s)) ok = false;
        CHECK(ok, "Mono in-place processing is safe");
    }
    {
        warp::Curve c;
        c.repeat(2); // diagonal stays diagonal
        CHECK(std::abs(c.get(0.3) - 0.3) < 0.005 && std::abs(c.get(0.5) - 0.5) < 0.005 && std::abs(c.get(1.0) - 1.0) < 0.005,
              "repeat(2) keeps the diagonal on the diagonal");
        c.applyPreset(1);
        c.repeat(2); // reverse twice per cycle: y(0.25) = (0 + y_rev(0.5))/2 = 0.25
        CHECK(std::abs(c.get(0.25) - 0.25) < 0.01 && std::abs(c.get(0.0) - 0.5) < 0.01, "repeat(2) on reverse gives two half-length reverses");
    }

    {
        // Every generator shape with amount 0 must be transparent
        bool ok = true;
        for (int sh = 0; sh < warp::Curve::numShapes(); ++sh)
        {
            warp::Curve c;
            c.generate(sh, 4, 0.0f);
            warp::EngineParams p;
            auto out = run(in, c, p, cycle);
            if (maxDiff(in, out, 0, in.size()) > 1e-5) ok = false;
        }
        CHECK(ok, "Generator shapes are transparent at amount 0");
    }
    {
        // Every shape at several settings stays finite and bounded
        bool ok = true;
        for (int sh = 0; sh < warp::Curve::numShapes(); ++sh)
            for (int rep : { 1, 3, 8, 16 })
                for (float amt : { 0.3f, 0.7f, 1.0f })
                {
                    warp::Curve c;
                    c.generate(sh, rep, amt, 3);
                    warp::EngineParams p;
                    auto out = run(in, c, p, cycle);
                    for (float v : out) if (!std::isfinite(v) || std::abs(v) > 1.5f) ok = false;
                }
        CHECK(ok, "All generator shapes stay finite and bounded");
    }
    {
        // Generator stutter with a 0.25 slice matches the Stutter 1/4 preset (ignoring the last point)
        warp::Curve a, b;
        a.applyPreset(4);
        b.generate(0, 1, 0.75f / 0.9f);
        double m = 0;
        for (int i = 0; i < warp::kCurveSize - 1; ++i) m = std::max(m, (double) std::abs(a.at(i) - b.at(i)));
        CHECK(m < 0.01, "Generator Stutter matches the Stutter 1/4 preset");
    }
    {
        // Generator stutter keeps pitch: R=4 segments, slice = 0.55 of a segment.
        // At phase 0.3 (u=0.05, inside the first slice) delay is 0. At phase 0.4 (u=0.15) delay is one slice.
        warp::Curve c;
        c.generate(0, 4, 0.5f);
        warp::EngineParams p;
        p.smoothMs = 2.0f;
        auto out = run(in, c, p, cycle);
        const size_t cyc = (size_t) cycle;
        const size_t t0 = cyc + (size_t) (0.30 * cycle);
        const size_t t1 = cyc + (size_t) (0.40 * cycle);
        const double slice = 0.55 * 0.25;
        const double e0 = 0.0;
        const double e1 = slice * cycle;
        const double ref0 = 0.5 * std::sin(2.0 * 3.14159265358979 * 441.0 * ((double) t0 - e0) / 44100.0);
        const double ref1 = 0.5 * std::sin(2.0 * 3.14159265358979 * 441.0 * ((double) t1 - e1) / 44100.0);
        CHECK(std::abs(out[t0] - ref0) < 5e-3 && std::abs(out[t1] - ref1) < 5e-3, "Generator Stutter repeats at the original pitch");
    }
    {
        // Crisp jumps: get() holds across a big step instead of interpolating
        warp::Curve c;
        c.applyPreset(4);
        // table index 63->64 is the first jump (value falls from ~0.25 back to 0)
        const double x = (63.5) / (warp::kCurveSize - 1);
        const float y = c.get(x);
        CHECK(std::abs(y - c.at(63)) < 1e-6f, "Curve holds its value across a jump");
    }

    std::printf(failures ? "\n%d test(s) FAILED\n" : "\nAll tests passed\n", failures);
    return failures ? 1 : 0;
}
