//==============================================================================
//  JasonPark Peak-01 - DSP numeric verification (pure C++, no JUCE dependency)
//
//  Build (Zig Clang / any C++20 compiler):
//    zig c++ -std=c++20 -O2 -Wall -Wextra -I Source tests/dsp_test.cpp -o Peak01DspTest
//  Run:
//    ./Peak01DspTest
//
//  Sections
//    1.  VU meter calibration (0 VU = -18 dBFS, 300 ms ballistics)
//    2.  Lookahead delay, total latency & lossless pass-through (bit-exact bypass)
//    3.  Manual THRESHOLD mode regression (spike ducking, 174 ms window)
//    4.  AUTO DETECT mode regression (background tracker, +5 dB rise, safety floor)
//    5.  Retrigger regression (two spikes)
//    6.  Mono operation regression
//    7.  64-bit double precision engine
//    8.  8x linear-phase half-band FIR design (257 taps, Kaiser beta 10.5)
//    9.  8x oversampling, internal rate & total reported latency (impulse peak)
//   10.  Discrete Class-A colour: H2..H6 dBc, THD %, harmonic taper, spike smoothing
//   11.  Aliasing suppression at 15 kHz input (>= 96 dB below fundamental)
//   12.  2.5 Hz DC blocker
//   13.  L/R component tolerance (+-0.02 dB) & bias spread
//   14.  ISO 226 weighting filter accuracy (29 bands, 20 Hz - 10 kHz)
//   15.  ISO 226 static equal-loudness deviation & duck-immune loudness servo
//==============================================================================

#include "PeakDsp.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

using jpeak::Parameters;
using jpeak::PeakDuckerDsp;
using jpeak::Iso226Weighting;

static constexpr double kPi = 3.14159265358979323846;

//==============================================================================
struct Signal
{
    double sampleRate = 48000.0;
    std::vector<float> left, right;

    int size() const { return (int) left.size(); }
    double duration() const { return (double) left.size() / sampleRate; }
};

static double dbToAmp (double db) { return std::pow (10.0, db / 20.0); }
static double ampToDb (double amp) { return 20.0 * std::log10 (std::max (amp, 1e-12)); }

/** Continuous 1 kHz sine whose amplitude envelope is piecewise-constant (peak-referenced dBFS). */
static Signal makeSpikeSignal (double sr, double totalSec, double freq,
                               const std::vector<std::tuple<double, double, double>>& segments)
{
    // segments: (start, end, peakDb)
    Signal s;
    s.sampleRate = sr;
    const int n = (int) std::llround (totalSec * sr);
    s.left.resize ((size_t) n);
    s.right.resize ((size_t) n);

    for (int i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        double amp = 0.0;
        for (const auto& seg : segments)
            if (t >= std::get<0> (seg) && t < std::get<1> (seg))
                amp = dbToAmp (std::get<2> (seg));

        const float v = (float) (amp * std::sin (2.0 * kPi * freq * t));
        s.left[(size_t) i] = v;
        s.right[(size_t) i] = v;
    }
    return s;
}

/** RMS-referenced sine (used for the VU calibration test). */
static Signal makeRmsTone (double sr, double seconds, double freq, double rmsDbfs, bool stereo)
{
    Signal s;
    s.sampleRate = sr;
    const int n = (int) std::llround (seconds * sr);
    s.left.resize ((size_t) n);
    s.right.resize ((size_t) n);
    const double amp = std::sqrt (2.0) * dbToAmp (rmsDbfs);

    for (int i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        const float v = (float) (amp * std::sin (2.0 * kPi * freq * t));
        s.left[(size_t) i] = v;
        s.right[(size_t) i] = stereo ? v : 0.0f;
    }
    return s;
}

/** Peak-referenced stereo sine (identical L and R). */
static Signal makeTone (double sr, double seconds, double freq, double peakAmp, bool stereo = true)
{
    Signal s;
    s.sampleRate = sr;
    const int n = (int) std::llround (seconds * sr);
    s.left.resize ((size_t) n);
    s.right.resize ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        const float v = (float) (peakAmp * std::sin (2.0 * kPi * freq * t));
        s.left[(size_t) i] = v;
        s.right[(size_t) i] = stereo ? v : 0.0f;
    }
    return s;
}

/** Runs the DSP over the signal in blocks; returns a copy of the processed signal. */
static Signal process (PeakDuckerDsp& dsp, const Signal& in, const Parameters& p, int blockSize = 512,
                       bool* triggeredAny = nullptr, float* maxReductionOut = nullptr, int numChannels = 2,
                       double* maxServoAbsDbOut = nullptr)
{
    Signal out;
    out.sampleRate = in.sampleRate;
    out.left = in.left;
    out.right = in.right;

    const int n = in.size();
    float maxRed = 0.0f;
    bool trig = false;
    double maxServo = 0.0;

    for (int start = 0; start < n; start += blockSize)
    {
        const int len = std::min (blockSize, n - start);
        float* ch[2] = { out.left.data() + start, out.right.data() + start };
        dsp.processBlock (ch, numChannels, len, p);
        if (dsp.isTriggered()) trig = true;
        if (dsp.getGainReductionDb() > maxRed) maxRed = dsp.getGainReductionDb();
        maxServo = std::max (maxServo, std::abs (dsp.getIsoServoGainDb()));
    }

    if (triggeredAny) *triggeredAny = trig;
    if (maxReductionOut) *maxReductionOut = maxRed;
    if (maxServoAbsDbOut) *maxServoAbsDbOut = maxServo;
    return out;
}

static double windowPeakDbfs (const std::vector<float>& v, double sr, double t0, double t1)
{
    const int a = std::max (0, (int) std::llround (t0 * sr));
    const int b = std::min ((int) v.size(), (int) std::llround (t1 * sr));
    double peak = 0.0;
    for (int i = a; i < b; ++i)
        peak = std::max (peak, (double) std::abs (v[(size_t) i]));
    return ampToDb (peak);
}

static double windowRmsDbfs (const std::vector<float>& v, double sr, double t0, double t1)
{
    const int a = std::max (0, (int) std::llround (t0 * sr));
    const int b = std::min ((int) v.size(), (int) std::llround (t1 * sr));
    double sum = 0.0;
    for (int i = a; i < b; ++i)
        sum += (double) v[(size_t) i] * (double) v[(size_t) i];
    const double ms = sum / std::max (1, b - a);
    return 10.0 * std::log10 (std::max (ms, 1e-20));
}

/** Max |out[n+D] - in[n]| over the whole signal (D = total latency in samples). */
static double maxDelayError (const Signal& in, const Signal& out, int delaySamples)
{
    double err = 0.0;
    for (int i = 0; i + delaySamples < in.size(); ++i)
    {
        err = std::max (err, (double) std::abs (out.left[(size_t) (i + delaySamples)] - in.left[(size_t) i]));
        err = std::max (err, (double) std::abs (out.right[(size_t) (i + delaySamples)] - in.right[(size_t) i]));
    }
    return err;
}

/** First and last input sample where the ducked output departs from the pure-delay
    reference (taken from the bit-exact bypass run). Compared in 1 ms RMS blocks so the
    tiny phase offset of the 2.5 Hz DC blocker near zero crossings is averaged out;
    a block counts as ducked when its RMS falls below (1 - ratio) of the reference. */
static bool duckSpanVsRef (const Signal& ref, const Signal& out, int delaySamples, int& first, int& last,
                           double ratio = 0.01)
{
    first = -1; last = -1;
    const int block = std::max (1, (int) std::llround (ref.sampleRate * 0.001));
    const int n = out.size();
    for (int b = 0; b * block + delaySamples < n; ++b)
    {
        const int i0 = b * block;
        const int i1 = std::min (n - delaySamples, i0 + block);
        double refSq = 0.0, outSq = 0.0;
        for (int i = i0; i < i1; ++i)
        {
            const int j = i + delaySamples;
            refSq += (double) ref.left[(size_t) j] * (double) ref.left[(size_t) j]
                   + (double) ref.right[(size_t) j] * (double) ref.right[(size_t) j];
            outSq += (double) out.left[(size_t) j] * (double) out.left[(size_t) j]
                   + (double) out.right[(size_t) j] * (double) out.right[(size_t) j];
        }
        if (refSq <= 1.0e-12) continue;
        const double r = std::sqrt (outSq / refSq);
        if (r < 1.0 - ratio)
        {
            if (first < 0) first = i0;
            last = i1 - 1;
        }
    }
    return first >= 0;
}

/** Blackman-windowed DFT amplitude of frequency f over [i0, i0+len). */
static double dftAmplitude (const std::vector<float>& y, int i0, int len, double f, double fs)
{
    const double wStep = 2.0 * kPi / (double) (len - 1);
    double re = 0.0, im = 0.0, wsum = 0.0;
    for (int i = 0; i < len; ++i)
    {
        const double w = 0.42 - 0.5 * std::cos (wStep * i) + 0.08 * std::cos (2.0 * wStep * i);
        const double ph = 2.0 * kPi * f * (double) i / fs;
        const double v = (double) y[(size_t) (i0 + i)] * w;
        re += v * std::cos (ph);
        im -= v * std::sin (ph);
        wsum += w;
    }
    return 2.0 * std::sqrt (re * re + im * im) / wsum;
}

struct Harmonics
{
    double f1 = 0.0;
    double h[10] {};      // h[k] = k-th harmonic in % of fundamental (k = 2..9)
    double dbc[10] {};    // h[k] in dBc
    double thd = 0.0;     // % (2..9)
};

static Harmonics analyseHarmonics (const std::vector<float>& y, double fs, double f0, int nCycles = 48)
{
    const int len = (int) std::llround ((double) nCycles * fs / f0);
    const int i0  = (int) y.size() - len - (int) (0.05 * fs);
    Harmonics h;
    h.f1 = dftAmplitude (y, i0, len, f0, fs);
    double sum = 0.0;
    for (int k = 2; k <= 9; ++k)
    {
        const double a = dftAmplitude (y, i0, len, (double) k * f0, fs);
        h.h[k] = 100.0 * a / std::max (1.0e-15, h.f1);
        h.dbc[k] = 20.0 * std::log10 (std::max (a, 1.0e-15) / std::max (1.0e-15, h.f1));
        sum += h.h[k] * h.h[k];
    }
    h.thd = std::sqrt (sum);
    return h;
}

static bool allFinite (const std::vector<float>& v)
{
    for (float x : v)
        if (! std::isfinite (x))
            return false;
    return true;
}

//==============================================================================
static int gFailures = 0;
static int gChecks = 0;

static void check (bool ok, const std::string& label, const std::string& detail)
{
    ++gChecks;
    if (! ok) gFailures++;
    std::printf ("  [%s] %-62s %s\n", ok ? "PASS" : "FAIL", label.c_str(), detail.c_str());
}

static std::string fmt (const char* f, ...)
{
    char buf[512];
    va_list args;
    va_start (args, f);
    std::vsnprintf (buf, sizeof (buf), f, args);
    va_end (args);
    return std::string (buf);
}

//==============================================================================
int main()
{
    const double sr = 48000.0;
    std::printf ("==============================================================================\n");
    std::printf (" JasonPark Peak-01 — DSP numeric verification (64-bit double engine)\n");
    std::printf (" host %.0f Hz · internal %.0f Hz (8x OS) · sample rate set %.0f Hz\n",
                 sr, sr * 8.0, sr);
    std::printf ("==============================================================================\n");

    // -------------------------------------------------------------------------
    std::printf ("\n1) VU meter calibration (0 VU = -18 dBFS, 300 ms ballistics)\n");
    // -------------------------------------------------------------------------
    {
        struct VuCase { const char* name; double dbfs; double expect; bool stereo; double freq; };
        const VuCase cases[] = {
            { "-18 dBFS stereo 1 kHz", -18.0,  0.0, true, 1000.0 },
            { "-15 dBFS stereo 1 kHz", -15.0,  3.0, true, 1000.0 },
            { "-38 dBFS stereo 1 kHz", -38.0, -20.0, true, 1000.0 },
            { "-18 dBFS mono   1 kHz", -18.0,  0.0, false, 1000.0 },
        };

        for (const auto& c : cases)
        {
            Signal in = makeRmsTone (sr, 4.0, c.freq, c.dbfs, c.stereo);
            PeakDuckerDsp dsp;
            dsp.prepare (sr);

            Parameters p;            // defaults: bypass off, auto off, threshold -9 dBFS, width 150 ms, down 6 dB
            process (dsp, in, p, 512, nullptr, nullptr, c.stereo ? 2 : 1);

            const float vu = dsp.getVuDb();
            const bool ok = std::fabs (vu - c.expect) <= 0.05;
            check (ok, c.name, fmt ("vuDb = %+8.3f (expect %+6.2f), tolerance ±0.05", vu, c.expect));
        }

        // VU must still follow the output while bypassed
        {
            Signal in = makeRmsTone (sr, 4.0, 1000.0, -18.0, true);
            PeakDuckerDsp dsp; dsp.prepare (sr);
            Parameters p; p.bypass = true;
            process (dsp, in, p);
            check (std::fabs (dsp.getVuDb()) <= 0.05, "VU in bypass (-18 dBFS stereo 1 kHz)",
                   fmt ("vuDb = %+8.3f", dsp.getVuDb()));
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n2) Lookahead delay, total latency & lossless pass-through (WIDTH = 0 / VOLUME DOWN = 0 / bypass)\n");
    // -------------------------------------------------------------------------
    const Signal spikeSig = makeSpikeSignal (sr, 0.90, 1000.0, {
        { 0.00, 0.40, -10.0 },     // normal background: peak level -10 dBFS
        { 0.40, 0.50,  -3.0 },     // +7 dB spike (100 ms)
        { 0.50, 0.90, -10.0 },     // back to normal background
    });

    const int expectedLookahead = (int) std::llround (0.012 * sr);   // 576 samples @ 48 kHz = 12 ms
    const int expectedOsLatency = 224;                               // 3 half-band stages (128 + 64 + 32)
    const int expectedLatency   = expectedLookahead + expectedOsLatency;   // 800 samples = 16.667 ms
    {
        PeakDuckerDsp dsp; dsp.prepare (sr);
        check (dsp.getLookaheadSamples() == expectedLookahead, "lookahead window = 12 ms",
               fmt ("lookaheadSamples = %.0f (expect 576 @ 48 kHz)", (double) dsp.getLookaheadSamples()));
        check (dsp.getOversamplingLatencySamples() == expectedOsLatency && dsp.getOversamplingFactor() == 8,
               "8x oversampling latency = 224 host samples (3 half-band stages)",
               fmt ("osLatency = %.0f samples, factor = %.0f", (double) dsp.getOversamplingLatencySamples(),
                    (double) dsp.getOversamplingFactor()));
        check (dsp.getLatencySamples() == expectedLatency, "total reported latency = lookahead + OS",
               fmt ("latencySamples = %.0f (expect 800 @ 48 kHz = %.3f ms)",
                    (double) dsp.getLatencySamples(), 1000.0 * expectedLatency / sr));

        Parameters p0; // threshold -9, width 150, down 6, auto off, bypass off

        // (a) WIDTH = 0 -> bypass
        {
            Parameters p = p0; p.widthMs = 0.0f;
            PeakDuckerDsp d; d.prepare (sr);
            float maxRed = 0.0f; bool trig = false;
            Signal out = process (d, spikeSig, p, 512, &trig, &maxRed);
            const double err = maxDelayError (spikeSig, out, d.getLatencySamples());
            check (err == 0.0 && maxRed == 0.0f && ! trig, "WIDTH = 0 ms -> pure delayed bypass (bit-exact)",
                   fmt ("max |out[n+D]-in[n]| = %.3e, maxReduction = %.3f dB", err, (double) maxRed));
        }

        // (b) VOLUME DOWN = 0 -> bypass
        {
            Parameters p = p0; p.volumeDownDb = 0.0f;
            PeakDuckerDsp d; d.prepare (sr);
            float maxRed = 0.0f;
            Signal out = process (d, spikeSig, p, 512, nullptr, &maxRed);
            const double err = maxDelayError (spikeSig, out, d.getLatencySamples());
            check (err == 0.0 && maxRed == 0.0f, "VOLUME DOWN = 0 dB -> pure delayed bypass (bit-exact)",
                   fmt ("max |out[n+D]-in[n]| = %.3e, maxReduction = %.3f dB", err, (double) maxRed));
        }

        // (c) bypass = true (IN switch OFF)
        {
            Parameters p = p0; p.bypass = true;
            PeakDuckerDsp d; d.prepare (sr);
            float maxRed = 0.0f;
            Signal out = process (d, spikeSig, p, 512, nullptr, &maxRed);
            const double err = maxDelayError (spikeSig, out, d.getLatencySamples());
            check (err == 0.0 && maxRed == 0.0f, "bypass = true -> pure delayed bypass (bit-exact)",
                   fmt ("max |out[n+D]-in[n]| = %.3e, maxReduction = %.3f dB", err, (double) maxRed));
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n3) Manual Threshold mode: THRESHOLD -9 dBFS, WIDTH 150 ms, VOLUME DOWN 6 dB\n");
    // -------------------------------------------------------------------------
    {
        Parameters p;
        p.autoDetect = false;
        p.thresholdDbfs = -9.0f;
        p.widthMs = 150.0f;
        p.volumeDownDb = 6.0f;

        // bit-exact delayed reference (same signal through the bypass path)
        Signal ref;
        {
            Parameters pb = p; pb.bypass = true;
            PeakDuckerDsp d; d.prepare (sr);
            ref = process (d, spikeSig, pb);
        }

        PeakDuckerDsp d; d.prepare (sr);
        float maxRed = 0.0f; bool trig = false;
        Signal out = process (d, spikeSig, p, 512, &trig, &maxRed);
        const int D = d.getLatencySamples();
        const double delaySec = (double) D / sr;

        const double prePeak  = windowPeakDbfs (out.left, sr, 0.05, 0.35);
        const double spikePk  = windowPeakDbfs (out.left, sr, 0.40 + delaySec + 0.015, 0.50 + delaySec - 0.005);
        const double spikeRms = windowRmsDbfs (out.left, sr, 0.40 + delaySec + 0.015, 0.50 + delaySec - 0.005);
        const double postPeak = windowPeakDbfs (out.left, sr, 0.65, 0.85);

        check (trig && maxRed >= 5.9f && maxRed <= 6.0f + 1e-3f, "triggered, max gain reduction = 6.00 dB",
               fmt ("triggered=%g maxReduction = %.3f dB", (double) trig, (double) maxRed));
        check (std::fabs (prePeak - (-10.0)) <= 0.05, "surrounding background (before spike) untouched at -10 dBFS",
               fmt ("pre-spike peak = %.3f dBFS (expect -10.00 ± 0.05)", prePeak));
        check (std::fabs (spikePk - (-9.0)) <= 0.20, "spike lowered to about -9 dBFS (-3 dBFS - 6 dB)",
               fmt ("ducked spike peak = %.3f dBFS (expect -9.00 ± 0.20)", spikePk));
        check (std::fabs (spikeRms - (-12.0)) <= 0.20, "ducked spike RMS (-6 dBFS RMS - 6 dB)",
               fmt ("ducked spike RMS = %.3f dBFS (expect -12.00 ± 0.20)", spikeRms));
        check (std::fabs (postPeak - (-10.0)) <= 0.05, "surrounding background (after spike) untouched at -10 dBFS",
               fmt ("post-spike peak = %.3f dBFS (expect -10.00 ± 0.05)", postPeak));

        int first = -1, last = -1;
        const bool any = duckSpanVsRef (ref, out, D, first, last, 0.01);
        const double firstMs = first >= 0 ? 1000.0 * (double) first / sr : -1.0;
        const double lastMs  = last  >= 0 ? 1000.0 * (double) last  / sr : -1.0;
        const double spanMs  = last >= first ? (double) (last - first + 1) * 1000.0 / sr : 0.0;
        const double expectSpanMs = 2.0 * 12.0 + 150.0;     // attack + width + release = 174 ms
        check (any && std::fabs (spanMs - expectSpanMs) <= 4.0, "duck window = 12 ms attack + 150 ms width + 12 ms release",
               fmt ("duck from %.1f ms to %.1f ms, span = %.1f ms (expect ~%.0f ms)", firstMs, lastMs, spanMs, expectSpanMs));
        check (d.getGainReductionDb() == 0.0f && ! d.isDucking(), "envelope returns to 0 dB / idle after the window",
               fmt ("tail reduction = %.3f dB, ducking = %g", (double) d.getGainReductionDb(), (double) d.isDucking()));
    }

    // -------------------------------------------------------------------------
    std::printf ("\n4) AUTO DETECT mode (background tracker 400 ms, rise >= +5 dB, threshold = safety floor)\n");
    // -------------------------------------------------------------------------
    {
        // (a) auto on, threshold -9 dBFS
        {
            Parameters p; p.autoDetect = true; p.thresholdDbfs = -9.0f;
            p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
            PeakDuckerDsp d; d.prepare (sr);
            float maxRed = 0.0f; bool trig = false;
            Signal out = process (d, spikeSig, p, 512, &trig, &maxRed);
            const int D = d.getLatencySamples();
            const double delaySec = (double) D / sr;
            const double prePeak  = windowPeakDbfs (out.left, sr, 0.05, 0.35);
            const double spikePk  = windowPeakDbfs (out.left, sr, 0.40 + delaySec + 0.015, 0.50 + delaySec - 0.005);
            const double postPeak = windowPeakDbfs (out.left, sr, 0.65, 0.85);
            check (trig && maxRed >= 5.9f, "AUTO ON, threshold -9: spike auto-detected",
                   fmt ("triggered=%g maxReduction = %.3f dB", (double) trig, (double) maxRed));
            check (std::fabs (prePeak + 10.0) <= 0.05 && std::fabs (postPeak + 10.0) <= 0.05,
                   "AUTO ON: surrounding -10 dBFS background untouched",
                   fmt ("pre = %.3f, post = %.3f dBFS", prePeak, postPeak));
            check (std::fabs (spikePk + 9.0) <= 0.20, "AUTO ON: spike lowered to about -9 dBFS",
                   fmt ("ducked spike peak = %.3f dBFS (expect -9.00 ± 0.20)", spikePk));
        }

        // (b) auto on, threshold -24 dBFS (low safety floor)
        {
            Parameters p; p.autoDetect = true; p.thresholdDbfs = -24.0f;
            p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
            PeakDuckerDsp d; d.prepare (sr);
            float maxRed = 0.0f; bool trig = false;
            Signal out = process (d, spikeSig, p, 512, &trig, &maxRed);
            const int D = d.getLatencySamples();
            const double delaySec = (double) D / sr;
            const double prePeak  = windowPeakDbfs (out.left, sr, 0.05, 0.35);
            const double spikePk  = windowPeakDbfs (out.left, sr, 0.40 + delaySec + 0.015, 0.50 + delaySec - 0.005);
            const double postPeak = windowPeakDbfs (out.left, sr, 0.65, 0.85);
            check (trig && maxRed >= 5.9f, "AUTO ON, threshold -24: spike auto-detected (threshold = floor only)",
                   fmt ("triggered=%g maxReduction = %.3f dB", (double) trig, (double) maxRed));
            check (std::fabs (prePeak + 10.0) <= 0.05 && std::fabs (postPeak + 10.0) <= 0.05
                   && std::fabs (spikePk + 9.0) <= 0.20,
                   "AUTO ON, threshold -24: -10 dB background kept, spike -> -9 dBFS",
                   fmt ("pre=%.3f, spike=%.3f, post=%.3f dBFS", prePeak, spikePk, postPeak));
        }

        // (c) auto on, threshold 0 dBFS -> safety floor blocks the -3 dBFS spike (no duck)
        {
            Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f;
            p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
            PeakDuckerDsp d; d.prepare (sr);
            float maxRed = 0.0f; bool trig = false;
            Signal out = process (d, spikeSig, p, 512, &trig, &maxRed);
            const double sp = windowPeakDbfs (out.left, sr, 0.40, 0.50);
            check (! trig && maxRed == 0.0f && std::fabs (sp - (-3.0)) <= 0.05,
                   "AUTO ON, threshold 0 dBFS: -3 dBFS spike stays below the safety floor (no duck)",
                   fmt ("triggered=%g maxRed = %.3f dB, spike peak = %.3f dBFS", (double) trig, (double) maxRed, sp));
        }

        // (d) slow +4 dB step (below the +5 dB auto rise) -> no trigger
        {
            Signal stepSig = makeSpikeSignal (sr, 0.90, 1000.0, {
                { 0.00, 0.40, -10.0 },
                { 0.40, 0.90,  -6.0 },
            });
            Parameters p; p.autoDetect = true; p.thresholdDbfs = -24.0f;
            p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
            PeakDuckerDsp d; d.prepare (sr);
            float maxRed = 0.0f; bool trig = false;
            Signal out = process (d, stepSig, p, 512, &trig, &maxRed);
            const double stepPk = windowPeakDbfs (out.left, sr, 0.45, 0.85);
            check (! trig && maxRed == 0.0f && std::fabs (stepPk - (-6.0)) <= 0.05,
                   "AUTO ON: +4 dB jump (below +5 dB rise) is not treated as a spike (no duck)",
                   fmt ("triggered=%g maxRed = %.3f dB, step peak = %.3f dBFS", (double) trig, (double) maxRed, stepPk));
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n5) Retrigger: two separate spikes inside one signal (WIDTH 100 ms, VOLUME DOWN 6 dB)\n");
    // -------------------------------------------------------------------------
    {
        Signal two = makeSpikeSignal (sr, 0.90, 1000.0, {
            { 0.00, 0.30, -10.0 },
            { 0.30, 0.34,  -3.0 },
            { 0.34, 0.60, -10.0 },
            { 0.60, 0.64,  -3.0 },
            { 0.64, 0.90, -10.0 },
        });
        Parameters p; p.thresholdDbfs = -9.0f; p.widthMs = 100.0f; p.volumeDownDb = 6.0f; p.autoDetect = false;
        PeakDuckerDsp d; d.prepare (sr);
        Signal out = process (d, two, p);
        const int D = d.getLatencySamples();
        const double delaySec = (double) D / sr;
        const double s1 = windowPeakDbfs (out.left, sr, 0.30 + delaySec + 0.004, 0.34 + delaySec - 0.002);
        const double s2 = windowPeakDbfs (out.left, sr, 0.60 + delaySec + 0.004, 0.64 + delaySec - 0.002);
        const double mid = windowPeakDbfs (out.left, sr, 0.44, 0.56);
        const double end = windowPeakDbfs (out.left, sr, 0.76, 0.86);
        check (std::fabs (s1 + 9.0) <= 0.2 && std::fabs (s2 + 9.0) <= 0.2,
               "both spikes ducked to about -9 dBFS",
               fmt ("spike1 = %.3f, spike2 = %.3f dBFS", s1, s2));
        check (std::fabs (mid + 10.0) <= 0.05 && std::fabs (end + 10.0) <= 0.05,
               "background between and after spikes untouched at -10 dBFS",
               fmt ("between = %.3f, after = %.3f dBFS", mid, end));
    }

    // -------------------------------------------------------------------------
    std::printf ("\n6) Mono operation\n");
    // -------------------------------------------------------------------------
    {
        Signal mono;
        mono.sampleRate = sr;
        mono.left = spikeSig.left;
        mono.right.assign (spikeSig.left.size(), 0.0f);
        Parameters p; p.thresholdDbfs = -9.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
        PeakDuckerDsp d; d.prepare (sr);
        const int n = (int) mono.left.size();
        for (int s = 0; s < n; s += 512)
        {
            const int len = std::min (512, n - s);
            float* ch[1] = { mono.left.data() + s };
            d.processBlock (ch, 1, len, p);
        }
        const int D = d.getLatencySamples();
        const double prePeak = windowPeakDbfs (mono.left, sr, 0.05, 0.35);
        const double spikePk = windowPeakDbfs (mono.left, sr, 0.40 + (double) D / sr + 0.015, 0.50 + (double) D / sr - 0.005);
        const double postPeak = windowPeakDbfs (mono.left, sr, 0.65, 0.85);
        check (std::fabs (prePeak + 10.0) <= 0.05 && std::fabs (spikePk + 9.0) <= 0.20 && std::fabs (postPeak + 10.0) <= 0.05,
               "mono: background kept, spike ducked to about -9 dBFS",
               fmt ("pre=%.3f, spike=%.3f, post=%.3f dBFS", prePeak, spikePk, postPeak));
    }

    // -------------------------------------------------------------------------
    std::printf ("\n7) 64-bit double precision internal engine\n");
    // -------------------------------------------------------------------------
    {
        static_assert (std::is_same<PeakDuckerDsp::Precision, double>::value,
                       "Peak-01 internal DSP precision must be 64-bit double");
        static_assert (PeakDuckerDsp::kPrecisionBits == 64, "internal precision is 64-bit");
        check (sizeof (PeakDuckerDsp::Precision) == 8 && PeakDuckerDsp::kPrecisionBits == 64,
               "internal arithmetic type = double (64-bit), float only at output",
               fmt ("sizeof(Precision) = %.0f bytes, %d-bit", (double) sizeof (PeakDuckerDsp::Precision),
                    PeakDuckerDsp::kPrecisionBits));

        // tiny -100 dBFS tone through the enabled 8x-OS Class-A path: survives intact
        {
            Signal tiny = makeTone (sr, 1.2, 1000.0, dbToAmp (-100.0));
            PeakDuckerDsp d; d.prepare (sr);
            Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
            Signal out = process (d, tiny, p);
            const int len = 24000;                         // 0.5 s = 500 cycles at 48 kHz
            const int i0 = out.size() - len - 2400;
            const double a = dftAmplitude (out.left, i0, len, 1000.0, sr);
            const double dev = ampToDb (a / dbToAmp (-100.0));
            check (allFinite (out.left) && std::fabs (dev - 0.02) <= 0.05,
                   "-100 dBFS tone passes the 64-bit colour path without truncation",
                   fmt ("output %+.3f dB vs input (expect +0.02 dB L tolerance), finite", dev));
        }

        // denormal-level input stays finite and does not poison the state
        {
            Signal dn = makeTone (sr, 0.2, 1000.0, 1.0e-30);
            PeakDuckerDsp d; d.prepare (sr);
            Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
            Signal out = process (d, dn, p);
            check (allFinite (out.left) && allFinite (out.right), "denormal-level input (1e-30) stays finite", "no NaN/Inf");
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n8) Half-band FIR design (257 taps, Kaiser beta = 10.5)\n");
    // -------------------------------------------------------------------------
    {
        double g[128];
        jpeak::designHalfBandTaps (g);

        std::vector<double> h (257, 0.0);
        h[128] = 0.5;
        double sum = 0.5;
        for (int k = 0; k < 128; ++k)
        {
            h[(size_t) (2 * k + 1)] = g[k];
            sum += g[k];                       // the 128 odd taps cover both sides
        }
        check (std::abs (sum - 1.0) < 1.0e-12, "DC gain = 1.0 (sum of taps)", fmt ("sum = %.12f", sum));

        double asym = 0.0;
        for (int j = 0; j < 257; ++j)
            asym = std::max (asym, std::abs (h[(size_t) j] - h[(size_t) (256 - j)]));
        check (asym < 1.0e-15, "symmetry h[j] == h[256-j] (Type-I linear phase)", fmt ("max asym = %.2e", asym));

        check (std::abs (h[128] - 0.5) < 1.0e-15, "centre tap = 0.5", fmt ("h[128] = %.15f", h[128]));

        auto magDb = [&] (double cyc)
        {
            double re = 0.0, im = 0.0;
            for (int j = 0; j < 257; ++j)
            {
                const double ph = 2.0 * kPi * cyc * (double) j;
                re += h[(size_t) j] * std::cos (ph);
                im -= h[(size_t) j] * std::sin (ph);
            }
            return 20.0 * std::log10 (std::max (1.0e-30, std::sqrt (re * re + im * im)));
        };

        double pbMax = 0.0;
        for (int i = 0; i <= 200; ++i)
            pbMax = std::max (pbMax, std::abs (magDb (0.227 * (double) i / 200.0)));
        check (pbMax < 0.01, "passband ripple 0 .. 0.227 cyc/sample <= 0.01 dB", fmt ("max dev %.5f dB", pbMax));

        const double atCut = magDb (0.25);
        check (std::abs (atCut - (-6.0206)) < 0.02, "half-band point 0.25 cyc = -6.02 dB", fmt ("%.4f dB", atCut));

        double sbMax = -300.0;
        for (int i = 0; i <= 454; ++i)
        {
            const double c = 0.273 + (0.5 - 0.273) * (double) i / 454.0;
            if (c < 0.4999)
                sbMax = std::max (sbMax, magDb (c));
        }
        check (sbMax <= -96.0, "stopband 0.273 .. 0.5 cyc/sample <= -96 dB", fmt ("worst %.1f dB", sbMax));
        std::printf ("     note: 0.227 cyc = %.4f dB, 0.273 cyc = %.1f dB, 0.5 cyc = %.1f dB\n",
                     magDb (0.227), magDb (0.273), magDb (0.5));
    }

    // -------------------------------------------------------------------------
    std::printf ("\n9) 8x oversampling & total reported latency (impulse peak index)\n");
    // -------------------------------------------------------------------------
    {
        struct Cfg { double fs; int factor; int osLatency; };
        const Cfg cfgs[] = {
            { 44100.0, 8, 224 }, { 48000.0, 8, 224 },
            { 88200.0, 4, 192 }, { 96000.0, 4, 192 },
            { 176400.0, 2, 128 }, { 192000.0, 2, 128 },
            { 352800.0, 1, 0 }, { 384000.0, 1, 0 }
        };

        for (const auto& c : cfgs)
        {
            PeakDuckerDsp dsp;
            dsp.prepare (c.fs);
            const int la = (int) std::llround (0.012 * c.fs);
            const int total = la + c.osLatency;

            check (dsp.getOversamplingFactor() == c.factor && dsp.getOversamplingLatencySamples() == c.osLatency,
                   fmt ("%.1f kHz: oversampling factor = %.0f, OS latency = %.0f host samples",
                        c.fs / 1000.0, (double) c.factor, (double) c.osLatency),
                   fmt ("got factor %.0f, internal %.1f kHz", (double) dsp.getOversamplingFactor(),
                        dsp.getInternalSampleRate() / 1000.0));
            check (dsp.getLatencySamples() == total,
                   fmt ("  total latency = %.0f + %.0f = %.0f samples (%.3f ms)",
                        (double) la, (double) c.osLatency, (double) total, 1000.0 * total / c.fs),
                   fmt ("reported %.0f samples", (double) dsp.getLatencySamples()));

            // impulse test through the enabled 8x / Class-A path: peak sits on the reported latency
            {
                PeakDuckerDsp d2; d2.prepare (c.fs);
                Signal s;
                s.sampleRate = c.fs;
                const int n = total + 1024;
                s.left.assign ((size_t) n, 0.0f);
                s.right.assign ((size_t) n, 0.0f);
                s.left[0] = 0.25f;
                s.right[0] = 0.25f;
                Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
                Signal out = process (d2, s, p, 127);

                int peakIdx = 0;
                double peak = 0.0;
                for (int i = 0; i < n; ++i)
                    if (std::abs ((double) out.left[(size_t) i]) > peak)
                    {
                        peak = std::abs ((double) out.left[(size_t) i]);
                        peakIdx = i;
                    }
                check (std::abs (peakIdx - total) <= 1,
                       "  impulse peak index == reported latency (8x OS + Class-A)",
                       fmt ("peak index %.0f (reported %.0f), amp %.5f", (double) peakIdx, (double) total, peak));
            }

            // 1 kHz unity-gain check through the complete enabled path at this host rate
            {
                PeakDuckerDsp d3; d3.prepare (c.fs);
                Signal t = makeTone (c.fs, 1.2, 1000.0, 0.1);
                Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
                Signal outTone = process (d3, t, p);
                const int len = (int) std::llround (0.4 * c.fs);
                const int i0  = (int) outTone.size() - len - (int) (0.05 * c.fs);
                const double outAmp = dftAmplitude (outTone.left, i0, len, 1000.0, c.fs);
                const double dev = ampToDb (outAmp / 0.1);
                check (std::abs (dev - 0.02) < 0.03,
                       "  enabled 8x OS + Class-A path unity gain (1 kHz, expect +0.02 dB L tolerance)",
                       fmt ("%+.3f dB", dev));
            }
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n10) Discrete Class-A colour: H2..H6 dBc & THD %% (1 kHz, 48 kHz host, 8x OS)\n");
    // -------------------------------------------------------------------------
    {
        // enabled path, safety floor 0 dBFS + auto-detect -> never ducks a steady tone
        Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;

        const double levels[] = { 0.0, -3.0, -6.0, -10.0 };
        double thdAt[4] {};
        for (int li = 0; li < 4; ++li)
        {
            Signal t = makeTone (sr, 1.6, 1000.0, dbToAmp (levels[li]));
            PeakDuckerDsp d; d.prepare (sr);
            Signal out = process (d, t, p);
            const Harmonics h = analyseHarmonics (out.left, sr, 1000.0, 48);
            thdAt[li] = h.thd;
            std::printf ("     %6.1f dBFS : THD %6.4f %%  H2 %7.2f  H3 %7.2f  H4 %7.2f  H5 %7.2f  H6 %7.2f dBc (H7 %7.2f, H8 %7.2f)\n",
                         levels[li], h.thd, h.dbc[2], h.dbc[3], h.dbc[4], h.dbc[5], h.dbc[6], h.dbc[7], h.dbc[8]);

            if (li == 0)
            {
                check (h.thd >= 0.05 && h.thd <= 0.25,
                       "0 dBFS (nominal): THD within 0.05 - 0.25 % (transparent Class-A)",
                       fmt ("THD %.4f %%", h.thd));
                const bool taper = h.dbc[2] > h.dbc[3] && h.dbc[3] > h.dbc[4] && h.dbc[4] > h.dbc[5]
                                   && h.dbc[5] > h.dbc[6] && h.dbc[6] > h.dbc[7];
                check (taper, "harmonic taper H2 > H3 > H4 > H5 > H6 > H7 (smooth decay)",
                       fmt ("%.2f > %.2f > %.2f > %.2f > %.2f > %.2f dBc",
                            h.dbc[2], h.dbc[3], h.dbc[4], h.dbc[5], h.dbc[6], h.dbc[7]));
                check (h.dbc[2] >= -68.0 && h.dbc[2] <= -50.0 && h.dbc[6] >= -95.0,
                       "2nd/3rd centred, 6th harmonic present and gently tapered",
                       fmt ("H2 = %.2f dBc (%.4f %%), H6 = %.2f dBc (%.4f %%)", h.dbc[2], h.h[2], h.dbc[6], h.h[6]));
                check (h.dbc[4] < h.dbc[2] && h.dbc[4] < h.dbc[3] && h.dbc[8] < h.dbc[6],
                       "harsh high-order components stay well below 2nd/3rd",
                       fmt ("H4 = %.2f dBc, H8 = %.2f dBc", h.dbc[4], h.dbc[8]));
            }
            if (li == 2)
                check (h.thd >= 0.03 && h.thd <= 0.25, "-6 dBFS: THD still inside 0.03 - 0.25 %",
                       fmt ("THD %.4f %%", h.thd));
            check (allFinite (out.left) && allFinite (out.right),
                   fmt ("%+.0f dBFS output finite (no NaN/Inf)", levels[li]), "ok");
        }

        check (thdAt[0] > thdAt[1] && thdAt[1] > thdAt[2] && thdAt[2] > thdAt[3],
               "THD falls smoothly with level (0 > -3 > -6 > -10 dBFS)",
               fmt ("%.4f > %.4f > %.4f > %.4f %%", thdAt[0], thdAt[1], thdAt[2], thdAt[3]));

        // C^2 continuity of the smooth-knee shaper: value, slope and curvature match at both ends
        {
            auto side = [] (double x, double t, double C)
            {
                return PeakDuckerDsp::softKneeSidePublic (x, t, C);
            };
            const double t = PeakDuckerDsp::kKneeStartPos, C = PeakDuckerDsp::kKneeCeilPos;
            const double w = 2.0 * (C - t);
            const double eps = 1.0e-4;
            const double y0 = side (t, t, C),        y1 = side (t + eps, t, C);
            const double yEnd = side (t + w - eps, t, C), yCeil = side (t + w, t, C);
            const double slopeL = (y1 - y0) / eps;
            const double slopeR = (yCeil - yEnd) / eps;
            const double curvL = (side (t + 2 * eps, t, C) - 2 * y1 + y0) / (eps * eps);
            const double curvR = (yCeil - 2 * yEnd + side (t + w - 2 * eps, t, C)) / (eps * eps);
            check (std::abs (slopeL - 1.0) < 0.005 && std::abs (slopeR) < 0.005 && std::abs (curvL) < 0.5
                   && std::abs (curvR) < 0.5,
                   "C^2 continuous smooth knee (slope & curvature match at both ends)",
                   fmt ("slope %.4f -> %.4f, curvature %.3f / %.3f", slopeL, slopeR, curvL, curvR));
        }

        // momentary spike (+6 dBFS for 60 ms inside a -10 dBFS carrier): the C^2 smooth knee
        // tidies the peak without hard clipping. volumeDown = 0.06 dB keeps the colour path
        // enabled with a negligible (0.06 dB) duck so the burst measures the Class-A stage.
        {
            Signal t = makeSpikeSignal (sr, 0.90, 1000.0, {
                { 0.00, 0.40, -10.0 },
                { 0.40, 0.46,  +6.0 },
                { 0.46, 0.90, -10.0 } });
            Parameters psp; psp.autoDetect = false; psp.thresholdDbfs = 0.0f;
            psp.widthMs = 150.0f; psp.volumeDownDb = 0.06f;
            PeakDuckerDsp d; d.prepare (sr);
            Signal out = process (d, t, psp);
            const int D = d.getLatencySamples();
            const double delaySec = (double) D / sr;
            double pkBurst = 0.0, pkAll = 0.0;
            for (int i = 0; i < out.size(); ++i)
            {
                const double a = std::fabs ((double) out.left[(size_t) i]);
                pkAll = std::max (pkAll, a);
                const double tt = (double) i / sr;
                if (tt >= 0.40 + delaySec + 0.012 && tt <= 0.46 + delaySec - 0.002)
                    pkBurst = std::max (pkBurst, a);
            }
            check (allFinite (out.left) && pkBurst > 1.2 && pkBurst < 1.80 && pkAll < 2.0,
                   "spike +6 dBFS burst: smooth-knee tidies the peak (~1.7, no hard clip)",
                   fmt ("burst peak %.3f (in 2.000), max %.3f, finite", pkBurst, pkAll));
        }

        // sustained +6 dBFS overload: ISO 226 servo restores the perceived loudness
        {
            Signal t = makeTone (sr, 2.0, 1000.0, 2.0);
            PeakDuckerDsp d; d.prepare (sr);
            Signal out = process (d, t, p);
            const int len = 24000;
            const int i0 = out.size() - len - 2400;
            const double a1 = dftAmplitude (out.left, i0, len, 1000.0, sr);
            const double devDb = ampToDb (a1 / 2.0);
            check (allFinite (out.left) && d.getIsoServoGainDb() > 0.3 && std::abs (devDb - 0.02) < 0.25,
                   "sustained +6 dBFS: ISO 226 servo restores the loudness of the knee compression",
                   fmt ("servo %+.2f dB -> fundamental %+.2f dB vs input (expect ~ +0.02)", d.getIsoServoGainDb(), devDb));
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n11) Aliasing suppression (15 kHz input, 0 dBFS, 48 kHz host, 8x OS)\n");
    // -------------------------------------------------------------------------
    {
        Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
        Signal t = makeTone (sr, 1.6, 15000.0, 1.0);
        PeakDuckerDsp d; d.prepare (sr);
        Signal out = process (d, t, p);

        const int len = (int) std::llround (0.2 * sr);            // 0.2 s -> 10 Hz bins, all fold products exact
        const int i0 = out.size() - len - (int) (0.05 * sr);
        const double f1 = dftAmplitude (out.left, i0, len, 15000.0, sr);

        // host-rate (48 kHz) aliases of H2..H6 if the shaper ran without oversampling:
        //   30k -> 18k, 45k -> 3k, 60k -> 12k, 75k -> 21k, 90k -> 6k
        const double aliasFreqs[] = { 3000.0, 6000.0, 9000.0, 12000.0, 18000.0, 21000.0 };
        double worst = -300.0, worstF = 0.0;
        for (double af : aliasFreqs)
        {
            const double a = dftAmplitude (out.left, i0, len, af, sr);
            const double dbc = 20.0 * std::log10 (std::max (a, 1.0e-15) / std::max (f1, 1.0e-15));
            if (dbc > worst) { worst = dbc; worstF = af; }
        }

        // reference: the same nonlinearity evaluated at host rate (no oversampling) -> folded H3 at 3 kHz
        double refAliasDb = -300.0;
        {
            Signal raw = makeTone (sr, 1.6, 15000.0, 1.0);
            // pre-emphasis + tanh + smooth knee + de-emphasis at 48 kHz (no OS)
            const double fs = sr;
            const double gLs = jpeak::dbToLin (jpeak::PeakDuckerDsp::kEmphLowShelfDb);
            const double wLs = 2.0 * kPi * jpeak::PeakDuckerDsp::kEmphLowShelfHz;
            jpeak::Biquad ls = jpeak::Biquad::fromAnalog1 (1.0, gLs * wLs, 1.0, wLs,
                                                           jpeak::PeakDuckerDsp::kEmphLowShelfHz, fs);
            const double gPk = jpeak::dbToLin (jpeak::PeakDuckerDsp::kEmphBellDb);
            const double wPk = 2.0 * kPi * jpeak::PeakDuckerDsp::kEmphBellHz;
            jpeak::Biquad pk = jpeak::Biquad::fromAnalog2 (1.0, wPk * gPk / jpeak::PeakDuckerDsp::kEmphBellQ,
                                                           wPk * wPk, 1.0, wPk / jpeak::PeakDuckerDsp::kEmphBellQ,
                                                           wPk * wPk, jpeak::PeakDuckerDsp::kEmphBellHz, fs);
            const double gHs = jpeak::dbToLin (jpeak::PeakDuckerDsp::kEmphHighShelfDb);
            const double wHs = 2.0 * kPi * jpeak::PeakDuckerDsp::kEmphHighShelfHz;
            jpeak::Biquad hs = jpeak::Biquad::fromAnalog1 (gHs, wHs, 1.0, wHs,
                                                           jpeak::PeakDuckerDsp::kEmphHighShelfHz, fs);
            jpeak::Biquad hsD = hs.inverse(), pkD = pk.inverse(), lsD = ls.inverse();
            for (int i = 0; i < raw.size(); ++i)
            {
                double x = ls.process ((double) raw.left[(size_t) i]);
                x = pk.process (x);
                x = hs.process (x);
                x = std::tanh (jpeak::PeakDuckerDsp::kClassAGain * x + jpeak::PeakDuckerDsp::kClassABias);
                if (x >= 0.0) x = PeakDuckerDsp::softKneeSidePublic (x, jpeak::PeakDuckerDsp::kKneeStartPos,
                                                                     jpeak::PeakDuckerDsp::kKneeCeilPos);
                else          x = -PeakDuckerDsp::softKneeSidePublic (-x, jpeak::PeakDuckerDsp::kKneeStartNeg,
                                                                      jpeak::PeakDuckerDsp::kKneeCeilNeg);
                x = hsD.process (x);
                x = pkD.process (x);
                x = lsD.process (x);
                raw.left[(size_t) i] = (float) x;
            }
            const double f1raw = dftAmplitude (raw.left, i0, len, 15000.0, sr);
            const double a3 = dftAmplitude (raw.left, i0, len, 3000.0, sr);
            refAliasDb = 20.0 * std::log10 (std::max (a3, 1.0e-15) / std::max (f1raw, 1.0e-15));
        }

        std::printf ("     fundamental 15 kHz: %.4f  |  worst alias %.2f dBc @ %.0f Hz  |  host-rate (no-OS) folded H3: %.2f dBc\n",
                     f1, worst, worstF, refAliasDb);
        check (worst <= -96.0, "15 kHz input: aliasing suppressed >= 96 dB below the fundamental",
               fmt ("worst alias %.2f dBc @ %.0f Hz (suppression %.1f dB)", worst, worstF, -worst));
        check (refAliasDb > -96.0 && (refAliasDb - worst) >= 40.0,
               "8x linear-phase oversampling suppresses the folded harmonics",
               fmt ("%.1f dBc with 8x OS vs %.1f dBc without OS (suppression %.1f dB)", worst, refAliasDb, refAliasDb - worst));
        check (allFinite (out.left), "15 kHz output finite", "ok");
    }

    // -------------------------------------------------------------------------
    std::printf ("\n12) 2.5 Hz DC blocker\n");
    // -------------------------------------------------------------------------
    {
        Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;

        // +0.25 DC input
        {
            Signal dc; dc.sampleRate = sr;
            dc.left.assign ((size_t) sr, 0.25f);
            dc.right.assign ((size_t) sr, 0.25f);
            PeakDuckerDsp d; d.prepare (sr);
            Signal out = process (d, dc, p);
            double mean = 0.0;
            const int a = (int) (0.9 * sr), b = (int) sr;
            for (int i = a; i < b; ++i) mean += (double) out.left[(size_t) i];
            mean /= (double) (b - a);
            check (std::abs (mean) < 1.0e-4, "DC input 0.25 -> output mean |y| < 1e-4 after 1 s",
                   fmt ("mean %.2e", mean));
        }

        // asymmetric Class-A stage must not leave a DC offset on a 1 kHz tone (0 dBFS)
        {
            Signal t = makeTone (sr, 2.0, 1000.0, 1.0);
            PeakDuckerDsp d; d.prepare (sr);
            Signal out = process (d, t, p);
            double mean = 0.0;
            const int a = out.size() - 48000, b = out.size() - 2400;
            for (int i = a; i < b; ++i) mean += (double) out.left[(size_t) i];
            mean /= (double) (b - a);
            check (std::abs (mean) < 1.0e-4, "asymmetric Class-A stage: 0 dBFS tone output DC < 1e-4",
                   fmt ("mean %.2e", mean));
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n13) L/R component tolerance (+-0.02 dB) & bias spread\n");
    // -------------------------------------------------------------------------
    {
        Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
        Signal t = makeTone (sr, 1.6, 1000.0, 0.1);
        PeakDuckerDsp d; d.prepare (sr);
        Signal out = process (d, t, p);
        const int len = 24000, i0 = out.size() - len - 2400;
        const double aL = dftAmplitude (out.left, i0, len, 1000.0, sr);
        const double aR = dftAmplitude (out.right, i0, len, 1000.0, sr);
        const double diffDb = ampToDb (aL / aR);
        check (std::abs (diffDb - 0.04) <= 0.01, "L/R level tolerance: L +0.02 dB, R -0.02 dB (0.040 dB spread)",
               fmt ("L %.5f, R %.5f -> %.4f dB", aL, aR, diffDb));

        // harmonics differ gently between channels (bias spread)
        Signal loud = makeTone (sr, 1.6, 1000.0, 1.0);
        PeakDuckerDsp d2; d2.prepare (sr);
        Signal o2 = process (d2, loud, p);
        const Harmonics hL = analyseHarmonics (o2.left, sr, 1000.0, 48);
        const Harmonics hR = analyseHarmonics (o2.right, sr, 1000.0, 48);
        const double h2Diff = std::abs (hL.h[2] - hR.h[2]) / std::max (1.0e-9, hL.h[2]);
        check (h2Diff > 0.005 && h2Diff < 0.25, "L/R bias tolerance: 2nd harmonic differs gently between channels",
               fmt ("H2 L %.4f %%, R %.4f %%, diff %.1f %%", hL.h[2], hR.h[2], 100.0 * h2Diff));
    }

    // -------------------------------------------------------------------------
    std::printf ("\n14) ISO 226 equal-loudness weighting filter (29 bands, 20 Hz - 10 kHz)\n");
    // -------------------------------------------------------------------------
    {
        const double fTab[] = { 20, 25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500,
                                630, 800, 1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000 };
        const double wTab[] = { -44.2, -39.2, -34.4, -29.8, -25.8, -22.1, -18.6, -15.6, -12.8, -10.1, -7.9, -5.9,
                                -4.1, -2.6, -1.4, -0.5, 0.2, 0.0, -2.3, -3.5, -0.3, 2.4, 3.3, 2.1, -1.2, -6.6, -11.5, -12.4 };
        const int nTab = (int) (sizeof (fTab) / sizeof (fTab[0]));

        for (double fs : { 44100.0, 48000.0, 96000.0 })
        {
            Iso226Weighting w; w.setup (fs);
            double sumSq = 0.0, maxAbs = 0.0, worstF = 0.0;
            for (int i = 0; i < nTab; ++i)
            {
                const double err = w.magnitudeDb (fTab[i]) - wTab[i];
                sumSq += err * err;
                if (std::abs (err) > std::abs (maxAbs)) { maxAbs = err; worstF = fTab[i]; }
            }
            const double rms = std::sqrt (sumSq / (double) nTab);
            check (std::abs (w.magnitudeDb (1000.0)) < 0.005,
                   fmt ("%.1f kHz host: ISO 226 filter 1 kHz = 0.00 dB", fs / 1000.0),
                   fmt ("%+.4f dB", w.magnitudeDb (1000.0)));
            check (rms <= 0.8 && std::abs (maxAbs) <= 2.2,
                   fmt ("%.1f kHz host: ISO 226 average sensitivity curve matched (29 bands)", fs / 1000.0),
                   fmt ("rms %.2f dB, max %.2f dB @ %.0f Hz", rms, maxAbs, worstF));
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n15) ISO 226 static equal-loudness deviation & duck-immune loudness servo\n");
    // -------------------------------------------------------------------------
    {
        Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f; p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
        const double freqs[] = { 100.0, 1000.0, 4000.0, 8000.0 };
        double worst = 0.0;

        for (double f0 : freqs)
        {
            const double amp = dbToAmp (-9.0);
            Signal t = makeTone (sr, 4.0, f0, amp);
            PeakDuckerDsp d; d.prepare (sr);
            Signal out = process (d, t, p);

            Iso226Weighting wDry, wWet;
            wDry.setup (sr); wWet.setup (sr);
            const int n = t.size();
            const int len = (int) std::llround (1.0 * sr);
            const int i0 = n - len - (int) (0.05 * sr);
            double drySq = 0.0, wetSq = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double wd = wDry.process ((double) t.left[(size_t) i]);
                const double ww = wWet.process ((double) out.left[(size_t) i]);
                if (i >= i0 && i < i0 + len) { drySq += wd * wd; wetSq += ww * ww; }
            }
            const double dev = 10.0 * std::log10 (std::max (1e-30, wetSq) / std::max (1e-30, drySq));
            if (std::abs (dev) > std::abs (worst)) worst = dev;
            std::printf ("     %5.0f Hz @ -9 dBFS : ISO-weighted loudness %+6.3f dB (servo %+.4f dB)\n",
                         f0, dev, d.getIsoServoGainDb());
            check (std::abs (dev) <= 0.10, fmt ("%.0f Hz static pass-through: ISO-weighted loudness within +-0.10 dB", f0),
                   fmt ("%+.3f dB", dev));
        }
        std::printf ("     worst static ISO-weighted deviation: %+.3f dB\n", worst);

        // duck-immune servo: a sustained duck of 400 ms must NOT be lifted by the loudness servo
        {
            Signal duck = makeSpikeSignal (sr, 1.60, 1000.0, {
                { 0.00, 0.30, -10.0 },
                { 0.30, 0.80,  -3.0 },     // spike -> duck (WIDTH 400 ms)
                { 0.80, 1.60, -10.0 },
            });
            Parameters pd; pd.autoDetect = true; pd.thresholdDbfs = -24.0f;
            pd.widthMs = 400.0f; pd.volumeDownDb = 6.0f;

            PeakDuckerDsp d; d.prepare (sr);
            double maxServoAbs = 0.0;
            float maxRed = 0.0f; bool trig = false;
            Signal out = process (d, duck, pd, 512, &trig, &maxRed, 2, &maxServoAbs);
            const int D = d.getLatencySamples();
            const double delaySec = (double) D / sr;
            // middle of the hold: spike should read about -9 dBFS (6 dB down) - never lifted
            const double holdPk = windowPeakDbfs (out.left, sr, 0.42 + delaySec, 0.68 + delaySec);
            check (trig && maxRed >= 5.9f && std::fabs (holdPk + 9.0) <= 0.25,
                   "durant 400 ms duck: VOLUME DOWN reduction preserved (spike still ~ -9 dBFS)",
                   fmt ("trig=%g maxRed %.3f dB, hold peak %.3f dBFS", (double) trig, (double) maxRed, holdPk));
            check (maxServoAbs <= 0.05,
                   "ISO 226 servo gain stays within +-0.05 dB during the duck (no compensation of Volume Down)",
                   fmt ("max |servo| = %.4f dB over the whole run", maxServoAbs));
            const double prePk = windowPeakDbfs (out.left, sr, 0.08, 0.28);
            const double postPk = windowPeakDbfs (out.left, sr, 1.15, 1.50);
            check (std::fabs (prePk + 10.0) <= 0.05 && std::fabs (postPk + 10.0) <= 0.05,
                   "background before / after the duck returns to -10 dBFS",
                   fmt ("pre %.3f, post %.3f dBFS", prePk, postPk));
        }
    }

    // -------------------------------------------------------------------------
    std::printf ("\n==============================================================================\n");
    std::printf (" RESULT: %s (%d checks, %d failure%s)\n", gFailures == 0 ? "ALL PASS" : "FAILED",
                 gChecks, gFailures, gFailures == 1 ? "" : "s");
    std::printf ("==============================================================================\n");
    return gFailures == 0 ? 0 : 1;
}
