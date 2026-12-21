// Numeric verification of the JasonPark Peak-01 DSP engine (peak ducking + VU meter).
// Includes the exact DSP header used by the plugin:  scratch/vst3-peak-01/Source/PeakDsp.h
//
// Build (host / CI):
//   zig c++ -std=c++20 -O2 -I scratch/vst3-peak-01/Source tmp/peak01/dsp_test.cpp -o tmp/peak01/dsp_test
// Run:
//   ./tmp/peak01/dsp_test

#include "PeakDsp.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <tuple>
#include <vector>

using jpeak::Parameters;
using jpeak::PeakDuckerDsp;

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

/** RMS-referenced sine (used for the VU calibration test, identical convention to EQ-01's vu_test). */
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

/** Runs the DSP over the signal in blocks; returns a copy of the processed signal. */
static Signal process (PeakDuckerDsp& dsp, const Signal& in, const Parameters& p, int blockSize = 512,
                       bool* triggeredAny = nullptr, float* maxReductionOut = nullptr, int numChannels = 2)
{
    Signal out;
    out.sampleRate = in.sampleRate;
    out.left = in.left;
    out.right = in.right;

    const int n = in.size();
    float maxRed = 0.0f;
    bool trig = false;

    for (int start = 0; start < n; start += blockSize)
    {
        const int len = std::min (blockSize, n - start);
        float* ch[2] = { out.left.data() + start, out.right.data() + start };
        dsp.processBlock (ch, numChannels, len, p);
        if (dsp.isTriggered()) trig = true;
        if (dsp.getGainReductionDb() > maxRed) maxRed = dsp.getGainReductionDb();
    }

    if (triggeredAny) *triggeredAny = trig;
    if (maxReductionOut) *maxReductionOut = maxRed;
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

/** Max |out[n+D] - in[n]| over the whole signal (D = lookahead latency in samples). */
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

/** First and last sample where out[n] differs from the delayed input. */
static bool duckSpan (const Signal& in, const Signal& out, int delaySamples, int& first, int& last)
{
    first = -1; last = -1;
    for (int i = 0; i + delaySamples < in.size(); ++i)
    {
        const float dl = std::abs (out.left[(size_t) (i + delaySamples)] - in.left[(size_t) i]);
        const float dr = std::abs (out.right[(size_t) (i + delaySamples)] - in.right[(size_t) i]);
        if (std::max (dl, dr) > 1.0e-7f)
        {
            if (first < 0) first = i;
            last = i;
        }
    }
    return first >= 0;
}

//==============================================================================
static int gFailures = 0;

static void check (bool ok, const std::string& label, const std::string& detail)
{
    if (! ok) gFailures++;
    std::printf ("  [%s] %-58s %s\n", ok ? "PASS" : "FAIL", label.c_str(), detail.c_str());
}

#include <cstdarg>
static std::string fmt (const char* f, ...)
{
    char buf[384];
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
    std::printf ("======================================================================\n");
    std::printf (" JasonPark Peak-01 — DSP numeric verification (sample rate %.0f Hz)\n", sr);
    std::printf ("======================================================================\n");

    // -------------------------------------------------------------------------
    std::printf ("\n1) VU meter calibration (0 VU = -18 dBFS, 300 ms ballistics; same code as EQ-01)\n");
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

        // VU must still follow the output while bypassed (bulk of signal is untouched)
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
    std::printf ("\n2) Lookahead delay & lossless pass-through (WIDTH = 0 / VOLUME DOWN = 0 / bypass)\n");
    // -------------------------------------------------------------------------
    const Signal spikeSig = makeSpikeSignal (sr, 0.90, 1000.0, {
        { 0.00, 0.40, -10.0 },     // normal background: peak level -10 dBFS
        { 0.40, 0.50,  -3.0 },     // +7 dB spike (100 ms)
        { 0.50, 0.90, -10.0 },     // back to normal background
    });

    const int expectedLatency = (int) std::llround (0.012 * sr);   // 576 samples @ 48 kHz = 12 ms
    {
        PeakDuckerDsp dsp; dsp.prepare (sr);
        check (dsp.getLatencySamples() == expectedLatency, "reported lookahead latency = 12 ms",
               fmt ("latencySamples = %.0f (expect 576 @ 48 kHz)", (double) dsp.getLatencySamples()));

        // normal -10 dBFS background before the spike: peak and RMS as generated
        std::printf ("  signal: normal peak %.2f dBFS (RMS %.2f), spike peak %.2f dBFS (RMS %.2f)\n",
                     windowPeakDbfs (spikeSig.left, sr, 0.05, 0.35),
                     windowRmsDbfs (spikeSig.left, sr, 0.05, 0.35),
                     windowPeakDbfs (spikeSig.left, sr, 0.43, 0.49),
                     windowRmsDbfs (spikeSig.left, sr, 0.43, 0.49));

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
        const bool any = duckSpan (spikeSig, out, D, first, last);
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

        // (b) auto on, threshold -24 dBFS (low safety floor: auto detection is the primary trigger)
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

        // (c) auto on, threshold 0 dBFS -> safety floor blocks the -3 dBFS spike
        {
            Parameters p; p.autoDetect = true; p.thresholdDbfs = 0.0f;
            p.widthMs = 150.0f; p.volumeDownDb = 6.0f;
            PeakDuckerDsp d; d.prepare (sr);
            Signal out = process (d, spikeSig, p);
            const double err = maxDelayError (spikeSig, out, d.getLatencySamples());
            check (err == 0.0, "AUTO ON, threshold 0 dBFS: -3 dBFS spike stays below the safety floor (bit-exact)",
                   fmt ("max |out[n+D]-in[n]| = %.3e", err));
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
            Signal out = process (d, stepSig, p);
            const double err = maxDelayError (stepSig, out, d.getLatencySamples());
            check (err == 0.0, "AUTO ON: +4 dB jump (below +5 dB rise) is not treated as a spike (bit-exact)",
                   fmt ("max |out[n+D]-in[n]| = %.3e", err));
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
        // process only channel 0 as a 1-channel buffer
        const int n = (int) mono.left.size();
        for (int s = 0; s < n; s += 512)
        {
            const int len = std::min (512, n - s);
            float* ch[1] = { mono.left.data() + s };
            d.processBlock (ch, 1, len, p);
        }
        const int D = d.getLatencySamples();
        float* outMono[1] = { mono.left.data() };
        (void) outMono;
        const double prePeak = windowPeakDbfs (mono.left, sr, 0.05, 0.35);
        const double spikePk = windowPeakDbfs (mono.left, sr, 0.40 + (double) D / sr + 0.015, 0.50 + (double) D / sr - 0.005);
        const double postPeak = windowPeakDbfs (mono.left, sr, 0.65, 0.85);
        check (std::fabs (prePeak + 10.0) <= 0.05 && std::fabs (spikePk + 9.0) <= 0.20 && std::fabs (postPeak + 10.0) <= 0.05,
               "mono: background kept, spike ducked to about -9 dBFS",
               fmt ("pre=%.3f, spike=%.3f, post=%.3f dBFS", prePeak, spikePk, postPeak));
    }

    // -------------------------------------------------------------------------
    std::printf ("\n======================================================================\n");
    std::printf (" RESULT: %s (%d failure%s)\n", gFailures == 0 ? "ALL PASS" : "FAILED",
                 gFailures, gFailures == 1 ? "" : "s");
    std::printf ("======================================================================\n");
    return gFailures == 0 ? 0 : 1;
}
