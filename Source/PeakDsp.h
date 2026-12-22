#pragma once

//==============================================================================
/**
    JasonPark Peak-01 - pure C++ (no JUCE dependency) DSP core.

    A momentary volume controller ("lookahead peak ducker") with a mastering-grade
    64-bit double precision engine:

      * 8x linear-phase half-band FIR oversampling (3 symmetric Type-I half-band
        stages, 257 taps, Kaiser beta = 10.5, stop-band -107.5 dB) around the
        Analog-Class-A colour circuit -> 352.8 / 384 kHz internal rate at
        44.1 / 48 kHz host rates (4x / 2x / 1x at 88.2+ / 176.4+ / 352.8+ kHz);
      * Discrete Class-A input / output stages around the volume control:
          - asymmetric tanh transconductance input stage (a = 0.066, b = 0.0319)
          - C^2 continuous asymmetric smooth-knee output stage
            (+ knee 0.801 -> 1.827, - knee 1.098 -> 1.656) -> harmonics taper
            smoothly H2 > H3 > H4 > H5 > H6, no hard clipping anywhere
          - exact-inverse pre / de-emphasis pair (low shelf +0.85 dB @ 160 Hz,
            bell +1.5 dB @ 3.4 kHz, high shelf +2.0 dB @ 7 kHz): small-signal
            response 0.000 dB, high-order harmonics gently pulled back
          - 2.5 Hz first-order TPT DC blocker
          - +/-0.02 dB L/R component tolerance, small L/R bias tolerance
        THD at 0 dBFS ~0.16 %: H2 -57.0, H3 -63.8, H4 -71.4, H5 -73.5,
        H6 -76.2 dBc (measured at 1 kHz, 48 kHz host, 8x OS);
      * ISO 226 equal-loudness correction (6-section weighting filter fitted to
        the ISO 226:2003 average sensitivity curve 20 Hz - 10 kHz, 1 kHz =
        0.00 dB): a slow loudness servo compares the ISO-weighted dry signal
        with the ISO-weighted *duck-free* Class-A output (the momentary gain
        is divided out of the measurement side-chain only) and trims the
        circuit pass-through gain so it never changes perceived loudness.
        The intentional VOLUME DOWN reduction is applied to the audio after
        the measurement and is never compensated.

    Signal flow (per sample, stereo-linked sidechain, all internal math double):

        dry input ──┬──► short-term peak detector (sliding max, 10 ms)
                    │        └─► over threshold / above background + 5 dB ?
                    │                    │ rising edge = TRIGGER
                    │                    ▼
                    │        envelope: Lookahead S-curve attack (12 ms)
                    │                  -> hold at 1.0 for WIDTH
                    │                  -> S-curve release (12 ms)
                    │                    │  gain[n] = 10^(-VOLUME DOWN x env / 20)
                    │                    ▼
                    └──► lookahead delay line (12 ms) ──► 8x up ──► Class-A in ──► x gain
                                                                        │
                                              ISO 226 loudness servo ◄──┤ (duck-free measurement)
                                                                        ▼
                                                   Class-A out ──► 8x down ──► x servoGain ──► output
                                                                                                   │
                                                                                              VU meter
                                                          (0 VU = -18 dBFS, 300 ms ballistics)

    Reported latency = lookahead (12 ms) + oversampling latency (224 host
    samples for the 3 half-band stages) -> 800 samples = 16.667 ms at 48 kHz.

    Detection modes:
      * AUTO DETECT OFF (manual Threshold mode): trigger when the short-term
        peak level (max (|L|, |R|), dBFS) rises above THRESHOLD (-24 .. 0 dBFS).
      * AUTO DETECT ON: a slow background tracker (400 ms) follows the average
        peak level of the material. A rising edge triggers when the momentary
        peak jumps at least +5 dB above that background, AND is at or above
        THRESHOLD (THRESHOLD acts as an absolute minimum-peak safety floor).
        The background tracker is frozen while a duck window is running, so the
        spike cannot raise its own reference level; it resumes once the window
        ends, which also means a sustained loud passage only gets one duck at
        its onset instead of being held down indefinitely.

    Gain-reduction curve:
      * widthMs <= 0.5, volumeDownDb <= 0.05 or bypass == true  ->  pure delayed
        bypass (bit-exact, delay = lookahead + OS latency keeps running so the
        latency never changes).
      * Trigger (rising edge at input, sample n0):
            n0 .. n0+L          raised-cosine 0 -> 1   (L = 12 ms lookahead)
            n0+L .. n0+L+W      hold at 1.0            (W = widthMs)
            n0+L+W .. n0+L+W+L  raised-cosine 1 -> 0
        The audio is delayed by L (+ OS latency), so the spike emerges from the
        delay line exactly when the envelope reaches full attenuation. Held
        value is the specified VOLUME DOWN in dB (not a ratio of the overshoot).
      * A fresh rising edge during Hold restarts the hold timer from that
        moment; a fresh rising edge during Release re-attacks smoothly from
        the current envelope value.

    Metering (identical to JasonPark EQ-01):
      * VU: mean-square energy of L/R averaged, first-order low-pass with
        tau = 300 ms, then 10*log10(ms) + 18.0 dB  (so -18 dBFS RMS reads 0.0 VU).
      * gainReductionDb: block maximum of the applied reduction (0 .. volumeDown)
      * peakDbfs: short-term input peak level (10 ms sliding max), dBFS
      * backgroundDbfs: slow background peak tracker, dBFS
*/
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace jpeak
{
    //==========================================================================
    //  Small helpers (64-bit double)
    //==========================================================================
    constexpr double kPiD = 3.14159265358979323846;

    inline double dbToLin (double db) noexcept { return std::pow (10.0, db / 20.0); }

    inline double clampd (double v, double lo, double hi) noexcept
    {
        return v < lo ? lo : (v > hi ? hi : v);
    }

    /** Modified Bessel function of the first kind, order 0 (power series). */
    inline double besselI0 (double x) noexcept
    {
        const double y = x * 0.5;
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 80; ++k)
        {
            const double t = y / (double) k;
            term *= t * t;
            sum += term;
            if (term < 1.0e-18 * sum)
                break;
        }
        return sum;
    }

    //==========================================================================
    //  Half-band FIR tap design (shared by every oversampling stage)
    //==========================================================================
    constexpr int    kHalfBandTaps      = 257;   // odd length, centre 128
    constexpr int    kHalfBandOddTaps   = 128;   // h[1], h[3], ... h[255]
    constexpr int    kHalfBandCenterLag = 64;    // low-rate samples (centre 128 at 2x)
    constexpr double kHalfBandBeta      = 10.5;  // Kaiser window -> stop-band ~ -107.5 dB

    /** Designs the 128 odd taps g[k] = h[2k+1] of a 257-tap half-band low-pass
        (cut-off 0.25 cyc/sample). The centre tap is exactly 0.5. */
    inline void designHalfBandTaps (double g[kHalfBandOddTaps]) noexcept
    {
        constexpr int M = kHalfBandTaps / 2;              // 128
        const double i0b = besselI0 (kHalfBandBeta);

        double odd[128];
        double oddSum = 0.0;
        for (int k = 0; k < 128; ++k)
        {
            const int j = 2 * k + 1;
            const double n = (double) (j - M);            // -127 .. 127 (odd)
            const double r = n / (double) M;
            const double win = besselI0 (kHalfBandBeta * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0b;
            const double sinc = std::sin (kPiD * 0.5 * n) / (kPiD * 0.5 * n);
            odd[k] = sinc * win;
            oddSum += odd[k];
        }

        const double scale = 0.5 / oddSum;
        for (int k = 0; k < 128; ++k)
            g[k] = odd[k] * scale;
    }

    //==========================================================================
    //  Biquad (transposed direct form II, double precision)
    //==========================================================================
    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;

        void reset() noexcept { z1 = 0.0; z2 = 0.0; }

        inline double process (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            if (! std::isfinite (y))
            {
                reset();
                return 0.0;
            }
            return y;
        }

        /** First-order analog prototype (nb1*s + nb0)/(da1*s + da0), bilinear
            with pre-warping at fc. Stored as a biquad with b2 = a2 = 0. */
        static Biquad fromAnalog1 (double nb1, double nb0, double da1, double da0,
                                   double fc, double fs) noexcept
        {
            const double w0 = 2.0 * kPiD * fc;
            const double k  = w0 / std::tan (w0 / (2.0 * fs));
            Biquad q;
            const double B0 = nb1 * k + nb0, B1 = nb0 - nb1 * k;
            const double A0 = da1 * k + da0, A1 = da0 - da1 * k;
            q.b0 = B0 / A0; q.b1 = B1 / A0; q.b2 = 0.0;
            q.a1 = A1 / A0; q.a2 = 0.0;
            return q;
        }

        /** Second-order analog prototype (nb2 s^2 + nb1 s + nb0)/(da2 s^2 + da1 s + da0),
            bilinear with pre-warping at fc. */
        static Biquad fromAnalog2 (double nb2, double nb1, double nb0,
                                   double da2, double da1, double da0,
                                   double fc, double fs) noexcept
        {
            const double w0 = 2.0 * kPiD * fc;
            const double k  = w0 / std::tan (w0 / (2.0 * fs));
            const double k2 = k * k;
            Biquad q;
            const double B0 = nb2 * k2 + nb1 * k + nb0;
            const double B1 = -2.0 * nb2 * k2 + 2.0 * nb0;
            const double B2 = nb2 * k2 - nb1 * k + nb0;
            const double A0 = da2 * k2 + da1 * k + da0;
            const double A1 = -2.0 * da2 * k2 + 2.0 * da0;
            const double A2 = da2 * k2 - da1 * k + da0;
            q.b0 = B0 / A0; q.b1 = B1 / A0; q.b2 = B2 / A0;
            q.a1 = A1 / A0; q.a2 = A2 / A0;
            return q;
        }

        /** Exact algebraic inverse H_inv(z) = 1 / H(z) (states reset). */
        Biquad inverse() const noexcept
        {
            Biquad r;
            const double inv = 1.0 / b0;
            r.b0 = inv;               r.b1 = a1 * inv; r.b2 = a2 * inv;
            r.a1 = b1 * inv;          r.a2 = b2 * inv;
            return r;
        }

        /** |H(e^{jw})| in dB at frequency f. */
        double magnitudeDb (double f, double fs) const noexcept
        {
            const double w = 2.0 * kPiD * f / fs;
            const std::complex<double> zm1 (std::cos (w), -std::sin (w));
            const std::complex<double> zm2 = zm1 * zm1;
            const std::complex<double> num = b0 + b1 * zm1 + b2 * zm2;
            const std::complex<double> den = 1.0 + a1 * zm1 + a2 * zm2;
            return 20.0 * std::log10 (std::max (1.0e-30, std::abs (num))
                                      / std::max (1.0e-30, std::abs (den)));
        }
    };

    //==========================================================================
    //  ISO 226 Equal-Loudness weighting filter (loudness side-chain only)
    //
    //  Magnitude response = average sensitivity curve of ISO 226:2003 at
    //  60/70/80 phon (relative to 1 kHz = 0 dB), 20 Hz - 10 kHz.
    //  6-section RBJ cookbook cascade fitted numerically over 29 third-octave
    //  bands: rms ~0.4 dB at 44.1/48 kHz, normalised to exactly 0.00 dB at 1 kHz.
    //      HP2    50.78 Hz   Q 0.7045
    //      LS1   108.58 Hz  -29.11 dB  Q 0.4775
    //      PK   1563.63 Hz   -6.90 dB  Q 1.4804
    //      PK   3681.84 Hz  +14.87 dB  Q 0.4137
    //      LP2  4100.98 Hz   Q 0.2467
    //      HS1  9062.06 Hz   +2.36 dB  Q 2.0048
    //==========================================================================
    class Iso226Weighting
    {
    public:
        static constexpr int kNumSections = 6;

        static Biquad rbjHighPass (double fc, double Q, double fs) noexcept
        {
            fc = std::min (fc, 0.45 * fs);
            const double w = 2.0 * kPiD * fc / fs;
            const double cs = std::cos (w), sn = std::sin (w), al = sn / (2.0 * Q);
            Biquad q;
            const double a0 = 1.0 + al;
            q.b0 = ((1.0 + cs) * 0.5) / a0;
            q.b1 = -(1.0 + cs) / a0;
            q.b2 = ((1.0 + cs) * 0.5) / a0;
            q.a1 = (-2.0 * cs) / a0;
            q.a2 = (1.0 - al) / a0;
            return q;
        }

        static Biquad rbjLowPass (double fc, double Q, double fs) noexcept
        {
            fc = std::min (fc, 0.45 * fs);
            const double w = 2.0 * kPiD * fc / fs;
            const double cs = std::cos (w), sn = std::sin (w), al = sn / (2.0 * Q);
            Biquad q;
            const double a0 = 1.0 + al;
            q.b0 = ((1.0 - cs) * 0.5) / a0;
            q.b1 = (1.0 - cs) / a0;
            q.b2 = ((1.0 - cs) * 0.5) / a0;
            q.a1 = (-2.0 * cs) / a0;
            q.a2 = (1.0 - al) / a0;
            return q;
        }

        static Biquad rbjPeaking (double fc, double gainDb, double Q, double fs) noexcept
        {
            fc = std::min (fc, 0.45 * fs);
            const double w = 2.0 * kPiD * fc / fs;
            const double cs = std::cos (w), sn = std::sin (w);
            const double A = std::pow (10.0, gainDb / 40.0);
            const double al = sn / (2.0 * Q);
            Biquad q;
            const double a0 = 1.0 + al / A;
            q.b0 = (1.0 + al * A) / a0;
            q.b1 = (-2.0 * cs) / a0;
            q.b2 = (1.0 - al * A) / a0;
            q.a1 = (-2.0 * cs) / a0;
            q.a2 = (1.0 - al / A) / a0;
            return q;
        }

        static Biquad rbjLowShelf (double fc, double gainDb, double Q, double fs) noexcept
        {
            fc = std::min (fc, 0.45 * fs);
            const double w = 2.0 * kPiD * fc / fs;
            const double cs = std::cos (w), sn = std::sin (w);
            const double A = std::pow (10.0, gainDb / 40.0);
            const double al = sn / (2.0 * Q);
            const double sa = 2.0 * std::sqrt (A) * al;
            Biquad q;
            const double a0 = (A + 1.0) + (A - 1.0) * cs + sa;
            q.b0 = A * ((A + 1.0) - (A - 1.0) * cs + sa) / a0;
            q.b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs) / a0;
            q.b2 = A * ((A + 1.0) - (A - 1.0) * cs - sa) / a0;
            q.a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs) / a0;
            q.a2 = ((A + 1.0) + (A - 1.0) * cs - sa) / a0;
            return q;
        }

        static Biquad rbjHighShelf (double fc, double gainDb, double Q, double fs) noexcept
        {
            fc = std::min (fc, 0.45 * fs);
            const double w = 2.0 * kPiD * fc / fs;
            const double cs = std::cos (w), sn = std::sin (w);
            const double A = std::pow (10.0, gainDb / 40.0);
            const double al = sn / (2.0 * Q);
            const double sa = 2.0 * std::sqrt (A) * al;
            Biquad q;
            const double a0 = (A + 1.0) - (A - 1.0) * cs + sa;
            q.b0 = A * ((A + 1.0) + (A - 1.0) * cs + sa) / a0;
            q.b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cs) / a0;
            q.b2 = A * ((A + 1.0) + (A - 1.0) * cs - sa) / a0;
            q.a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cs) / a0;
            q.a2 = ((A + 1.0) - (A - 1.0) * cs - sa) / a0;
            return q;
        }

        void setup (double sampleRate) noexcept
        {
            fs = (sampleRate > 0.0) ? sampleRate : 48000.0;

            s[0] = rbjHighPass  (  50.77616, 0.70449, fs);
            s[1] = rbjLowShelf  ( 108.58202, -29.10782, 0.47752, fs);
            s[2] = rbjPeaking   (1563.63158,  -6.90110, 1.48044, fs);
            s[3] = rbjPeaking   (3681.83818, +14.86684, 0.41370, fs);
            s[4] = rbjLowPass   (4100.97529, 0.24671, fs);
            s[5] = rbjHighShelf (9062.06313,  +2.35913, 2.00484, fs);

            // Normalise overall gain to 0.000 dB at 1 kHz.
            double db1k = 0.0;
            for (int i = 0; i < kNumSections; ++i)
                db1k += s[i].magnitudeDb (1000.0, fs);
            const double lin = dbToLin (-db1k);
            s[0].b0 *= lin; s[0].b1 *= lin; s[0].b2 *= lin;

            reset();
        }

        void reset() noexcept
        {
            for (auto& q : s)
                q.reset();
        }

        inline double process (double x) noexcept
        {
            for (int i = 0; i < kNumSections; ++i)
                x = s[i].process (x);
            return x;
        }

        /** Magnitude response (dB) of the realised digital filter at f. */
        double magnitudeDb (double f) const noexcept
        {
            double sum = 0.0;
            for (int i = 0; i < kNumSections; ++i)
                sum += s[i].magnitudeDb (f, fs);
            return sum;
        }

    private:
        double fs = 48000.0;
        std::array<Biquad, kNumSections> s {};
    };

    //==========================================================================
    //  Polyphase half-band oversampling stages (linear phase, symmetric)
    //==========================================================================
    struct UpStageState
    {
        double hist[kHalfBandOddTaps] {};   // ring buffer of low-rate input
        int    pos = 0;                      // index of the newest sample

        void reset() noexcept
        {
            for (auto& v : hist) v = 0.0;
            pos = 0;
        }

        /** Low-rate x[n] (n samples) -> high-rate y[0..2n-1].
            Zero-stuffed interpolation needs passband gain 2 (centre tap 1.0,
            odd taps 2*g[k]) so that the composite up+down stage is unity gain:
            y[2n]   = x[n-64]
            y[2n+1] = 2 * sum_k g[k] * x[n-k]
            The half-band taps are symmetric (g[k] == g[127-k]), so each inner
            loop folds the 128 taps into 64 multiply-accumulate steps. */
        void upsample (const double* in, int n, double* out, const double* g) noexcept
        {
            for (int i = 0; i < n; ++i)
            {
                hist[pos] = in[i];
                out[2 * i] = hist[(pos - kHalfBandCenterLag) & 127];

                double acc = 0.0;
                int idxLo = pos;                              // lag k      (0 .. 63)
                int idxHi = (pos - 127) & 127;                // lag 127-k  (127 .. 64)
                for (int k = 0; k < 64; ++k)
                {
                    acc += g[k] * (hist[idxLo] + hist[idxHi]);
                    idxLo = (idxLo - 1) & 127;
                    idxHi = (idxHi + 1) & 127;
                }
                out[2 * i + 1] = 2.0 * acc;
                pos = (pos + 1) & 127;
            }
        }
    };

    struct DownStageState
    {
        double hist[256] {};     // ring buffer of high-rate input
        int    pos = 0;          // index of the newest (even) sample

        void reset() noexcept
        {
            for (auto& v : hist) v = 0.0;
            pos = 0;
        }

        /** High-rate v[0..2n-1] -> low-rate w[0..n-1], evaluated after the
            even sample 2n arrives:
            w[n] = 0.5 * v[2n-128] + sum_k g[k] * v[2n-(2k+1)]
            Symmetric taps are folded into 64 multiply-accumulate steps. */
        void downsample (const double* in, int nOut, double* out, const double* g) noexcept
        {
            for (int j = 0; j < nOut; ++j)
            {
                hist[pos] = in[2 * j];                       // even sample 2j
                double acc = 0.5 * hist[(pos - 128) & 255];
                int idxLo = (pos - 1) & 255;                 // lag 2k+1   (1 .. 127)
                int idxHi = (pos - 255) & 255;               // lag 255-2k (255 .. 129)
                for (int k = 0; k < 64; ++k)
                {
                    acc += g[k] * (hist[idxLo] + hist[idxHi]);
                    idxLo = (idxLo - 2) & 255;
                    idxHi = (idxHi + 2) & 255;
                }
                out[j] = acc;

                pos = (pos + 1) & 255;
                hist[pos] = in[2 * j + 1];                   // odd sample
                pos = (pos + 1) & 255;
            }
        }
    };

    //==========================================================================
    //  Parameters
    //==========================================================================
    struct Parameters
    {
        bool  bypass        = false;   // IN switch OFF (true = pass-through, still delayed)
        bool  autoDetect    = false;   // false: manual threshold, true: auto spike detect
        float thresholdDbfs = -9.0f;   // -24 .. 0 dBFS
        float widthMs       = 150.0f;  // 0 .. 1000 ms  (<= 0.5 = bypass)
        float volumeDownDb  = 6.0f;    // 0 .. 12 dB    (<= 0.05 = bypass)
    };

    //==========================================================================
    //  PeakDuckerDsp
    //==========================================================================
    class PeakDuckerDsp
    {
    public:
        /** Internal arithmetic precision of the complete DSP engine. */
        using Precision = double;
        static constexpr int kPrecisionBits = 64;

        //==============================================================================
        static constexpr float kLookaheadMs          = 12.0f;   // reported via setLatencySamples
        static constexpr float kPeakWindowMs         = 10.0f;   // sliding-max peak window
        static constexpr float kAutoRiseDb           = 5.0f;    // auto detect: peak must exceed background by this
        static constexpr float kBackgroundTauSec     = 0.4f;    // slow background tracker
        static constexpr float kBackgroundInitSec    = 0.03f;   // learn-in window after start / silence
        static constexpr float kVolumeSmoothTauSec   = 0.02f;   // 20 ms smoothing of VOLUME DOWN
        static constexpr float kMinBackgroundAmp     = 3.0e-4f; // ~ -70 dBFS: below this we treat as silence
        static constexpr float kVuReferenceDbfs      = -18.0f;  // 0 VU reference
        static constexpr float kVuIntegrationSeconds = 0.300f;  // VU ballistics

        // Discrete Class-A colour stage constants
        static constexpr int    kMaxChannels      = 2;
        static constexpr int    kMaxStages        = 3;      // 2^3 = 8x oversampling
        static constexpr int    kMaxBlock         = 512;    // internal chunk (no allocation in processBlock)
        static constexpr double kClassAGain       = 0.066;  // a: transconductance of the input stage
        static constexpr double kClassABias       = 0.0319; // b: quiescent asymmetry
        static constexpr double kKneeStartPos     = 0.801;  // C^2 smooth knee: + half linear-zone end
        static constexpr double kKneeCeilPos      = 1.827;  // + half ceiling (asymptote)
        static constexpr double kKneeStartNeg     = 1.098;  // - half linear-zone end
        static constexpr double kKneeCeilNeg      = 1.656;  // - half ceiling
        static constexpr double kDcBlockHz        = 2.5;    // DC blocker corner
        static constexpr double kEmphLowShelfDb   = 0.85;   // pre-emphasis low shelf @ 160 Hz
        static constexpr double kEmphLowShelfHz   = 160.0;
        static constexpr double kEmphBellDb       = 1.5;    // pre-emphasis bell @ 3.4 kHz
        static constexpr double kEmphBellHz       = 3400.0;
        static constexpr double kEmphBellQ        = 0.9;
        static constexpr double kEmphHighShelfDb  = 2.0;    // pre-emphasis high shelf @ 7 kHz
        static constexpr double kEmphHighShelfHz  = 7000.0;

        // per-channel component tolerances (+-0.02 dB level, tiny bias spread)
        static constexpr double kTolGainDb[kMaxChannels] = { +0.02, -0.02 };
        static constexpr double kTolBias[kMaxChannels]   = { +0.02, -0.02 };

        // ISO 226 equal-loudness servo timing
        static constexpr double kLoudPowerTauSec = 0.300;
        static constexpr double kServoTauSec     = 0.080;

        enum Stage : int { StageIdle = 0, StageAttack = 1, StageHold = 2, StageRelease = 3 };

        //==============================================================================
        void prepare (double newSampleRate);

        /** Clears the delay lines, envelope, detectors and meters. Call while audio is stopped. */
        void reset() noexcept;

        /** Total reported latency (host samples): 12 ms lookahead + oversampling latency. */
        int    getLatencySamples()              const noexcept { return totalLatencySamples; }
        int    getLookaheadSamples()            const noexcept { return lookaheadSamples; }
        int    getOversamplingLatencySamples()  const noexcept { return osLatencySamples; }
        int    getOversamplingFactor()          const noexcept { return factor; }
        int    getOversamplingStages()          const noexcept { return stages; }
        double getInternalSampleRate()          const noexcept { return internalRate; }
        double getSampleRate()                  const noexcept { return sampleRate; }

        /** Processes the channel buffers in place. numChannels is 1 (mono) or 2 (stereo). */
        void processBlock (float* const* channels, int numChannels, int numSamples, const Parameters& params) noexcept;

        //==============================================================================
        // Results read by the editor (audio thread writes them; the processor publishes atomics)
        float getVuDb()             const noexcept { return vuDb; }
        float getGainReductionDb()  const noexcept { return gainReductionDb; }
        float getPeakDbfs()         const noexcept { return peakDbfs; }
        float getBackgroundDbfs()   const noexcept { return backgroundDbfs; }
        bool  isDucking()           const noexcept { return ducking; }
        float getEnvelopeLevel()    const noexcept { return envLevel; }
        int   getStage()            const noexcept { return stage; }
        int   getHoldSamples()      const noexcept { return holdSamples; }
        bool  isTriggered()         const noexcept { return lastOver; }

        /** Last ISO 226 loudness-servo gain in dB (diagnostics / verification tests). */
        double getIsoServoGainDb()  const noexcept { return 20.0 * std::log10 (std::max (servoGain, 1.0e-9)); }

        /** Public access to the C^2 smooth-knee shaping law (curve continuity / verification). */
        static inline double softKneeSidePublic (double x, double t, double C) noexcept
        {
            return softKneeSide (x, t, C);
        }

    private:
        //==============================================================================
        struct ColourChannel
        {
            Biquad lsPre, pkPre, hsPre;      // pre-emphasis
            Biquad hsDe, pkDe, lsDe;         // de-emphasis (exact inverse)
            double bias     = kClassABias;   // Class-A quiescent bias (with L/R tolerance)
            double tanhBias = 0.0;           // tanh(bias)
            double norm     = 1.0;           // cosh(bias)^2 / a  (slope 1 at 0)
            double dcLp     = 0.0;           // 2.5 Hz TPT DC blocker state
            double gainTol  = 1.0;           // +-0.02 dB channel level tolerance

            void reset() noexcept
            {
                lsPre.reset(); pkPre.reset(); hsPre.reset();
                hsDe.reset();  pkDe.reset();  lsDe.reset();
                dcLp = 0.0;
            }
        };

        double sampleRate     = 48000.0;
        double internalRate   = 384000.0;

        // ---- oversampling configuration ------------------------------------------
        int factor = 8;                        // 8 at <= 48 kHz host, 4 / 2 / 1 at high host rates
        int stages = 3;                        // log2(factor)
        int osLatencySamples = 224;            // host samples (128 + 64 + 32)
        double hbTaps[kHalfBandOddTaps] {};

        // ---- lookahead delay line (size = lookaheadSamples) ----------------------
        int lookaheadSamples     = 576;
        int totalLatencySamples  = 800;
        std::vector<double> delayLineL, delayLineR;
        int delayPos = 0;

        // ---- align delay (OS latency) : turns the lookahead output into the
        //      total-latency delayed dry signal (bit-exact bypass path + ISO dry)
        std::vector<double> alignDelayL, alignDelayR;
        std::vector<double> gainAlignRing;
        int alignPos = 0;

        // ---- sliding-window maximum peak detector (monotonic deque) --------------
        int peakWindowSamples = 480;
        std::vector<double> dqValue;
        std::vector<long long> dqIndex;
        int dqCapacity = 0, dqHead = 0, dqCount = 0;
        long long sampleCounter = 0;
        double fastPeak = 0.0;

        // ---- slow background peak tracker (auto-detect mode) ---------------------
        double bgCoeff = 0.0;
        int bgInitSamples = 1440;
        bool bgInitialised = false;
        int bgInitCounter = 0;
        double bgInitMax = 0.0;
        double backgroundPeak = 0.0;

        // ---- detection + envelope ------------------------------------------------
        bool prevOver = false;
        bool lastOver = false;
        int stage = StageIdle;
        int stagePos = 0;
        int holdSamples = 7200;
        double envLevel = 0.0;
        double attackStartLevel = 0.0;

        // ---- smoothed VOLUME DOWN (snaps to the first value after prepare / reset) 
        double volumeSmoothCoeff = 0.0;
        double smoothedVolumeDown = -1.0;

        // ---- calibrated VU meter -------------------------------------------------
        double vuSmoothingCoefficient = 0.0;
        double vuMeanSquare = 0.0;
        double vuDb = -60.0;

        // ---- published per-block readings ----------------------------------------
        float gainReductionDb = 0.0f;
        float peakDbfs = -120.0f;
        float backgroundDbfs = -120.0f;
        bool  ducking = false;

        // ---- Discrete Class-A colour + oversampling state ------------------------
        ColourChannel colour[kMaxChannels];
        UpStageState   upState[kMaxChannels][kMaxStages];
        DownStageState downState[kMaxChannels][kMaxStages];
        double dcG = 0.0;

        // ---- ISO 226 equal-loudness loudness servo -------------------------------
        Iso226Weighting weightDry[kMaxChannels];
        Iso226Weighting weightWet[kMaxChannels];
        double pDry = 0.0;
        double pWet = 0.0;
        double servoGain = 1.0;
        double servoApplied = 1.0;

        // ---- scratch buffers (sized once in prepare; no allocation in processBlock)
        std::vector<double> bufIn[kMaxChannels];     // lookahead-delayed input (host) -> ping-pong
        std::vector<double> bufOS[kMaxChannels];     // oversampling ping-pong buffer (internal)
        std::vector<double> bufDry[kMaxChannels];    // dry aligned to the output timeline (host)
        std::vector<double> bufWet[kMaxChannels];    // Class-A output, pre ISO servo (host)
        std::vector<double> bufOut[kMaxChannels];    // final output (host, double)
        std::vector<double> bufGain;                 // momentary gain per host sample
        std::vector<double> bufGainAligned;          // momentary gain aligned to the output sample

        bool wasEnabled = false;

        PeakDuckerDsp (const PeakDuckerDsp&) = delete;
        PeakDuckerDsp& operator= (const PeakDuckerDsp&) = delete;

    public:
        PeakDuckerDsp() = default;
        ~PeakDuckerDsp() = default;

    private:
        /** One side of the C^2 continuous smooth-knee soft limiter: linear
            below t, smooth cubic knee over [t, t+w] (w = 2(C - t)), constant
            ceiling C above. Value, slope and curvature match at both ends. */
        static inline double softKneeSide (double x, double t, double C) noexcept
        {
            if (x <= t)
                return x;
            const double w = 2.0 * (C - t);
            if (x >= t + w)
                return C;
            const double u = (x - t) / w;
            return t + w * (u - u * u * u + 0.5 * u * u * u * u);
        }

        /** Complete Class-A colour for one internal sample: input stage ->
            momentary gain -> output stage. */
        inline double processColour (int ch, double x, double gain) noexcept
        {
            ColourChannel& cs = colour[ch];

            // 1) pre-emphasis (drive the core with a balanced spectrum)
            x = cs.lsPre.process (x);
            x = cs.pkPre.process (x);
            x = cs.hsPre.process (x);

            // 2) discrete Class-A input stage: asymmetric transconductance
            x = (std::tanh (kClassAGain * x + cs.bias) - cs.tanhBias) * cs.norm;

            // 3) momentary volume control (the momentary gain sits between the stages)
            x *= gain;

            // 4) discrete Class-A output stage: C^2 smooth-knee (asymmetric -> even + odd taper)
            if (x >= 0.0)
                x = softKneeSide (x, kKneeStartPos, kKneeCeilPos);
            else
                x = -softKneeSide (-x, kKneeStartNeg, kKneeCeilNeg);

            // 5) de-emphasis (exact algebraic inverse of the pre-emphasis)
            x = cs.hsDe.process (x);
            x = cs.pkDe.process (x);
            x = cs.lsDe.process (x);

            // 6) 2.5 Hz first-order TPT DC blocker
            {
                const double v = (x - cs.dcLp) * dcG;
                const double lpOut = v + cs.dcLp;
                x = x - lpOut;
                cs.dcLp = lpOut + v;
            }

            // 7) +-0.02 dB channel level tolerance
            x *= cs.gainTol;

            return std::isfinite (x) ? x : 0.0;
        }

        void processChunk (float* left, float* right, int numChannels, int n,
                           bool enabled, bool autoDetect, double thresholdDb,
                           double volumeDownDb, double& blockPeakReduction) noexcept;
    };

    //==============================================================================
    inline void PeakDuckerDsp::prepare (double newSampleRate)
    {
        sampleRate = (newSampleRate > 1000.0) ? newSampleRate : 48000.0;

        // ---- oversampling configuration (8x at 44.1 / 48 kHz) --------------------
        if (sampleRate >= 300000.0)      factor = 1;
        else if (sampleRate >= 150000.0) factor = 2;
        else if (sampleRate >= 75000.0)  factor = 4;
        else                             factor = 8;

        stages = (factor == 8) ? 3 : (factor == 4) ? 2 : (factor == 2) ? 1 : 0;
        internalRate = sampleRate * (double) factor;
        osLatencySamples = (stages == 3) ? 224 : (stages == 2) ? 192 : (stages == 1) ? 128 : 0;

        designHalfBandTaps (hbTaps);

        lookaheadSamples    = std::max (1, (int) std::llround ((double) kLookaheadMs * 0.001 * sampleRate));
        totalLatencySamples = lookaheadSamples + osLatencySamples;
        peakWindowSamples   = std::max (1, (int) std::llround ((double) kPeakWindowMs * 0.001 * sampleRate));
        holdSamples         = std::max (1, (int) std::llround (150.0 * 0.001 * sampleRate));
        dqCapacity          = peakWindowSamples + 2;

        delayLineL.assign ((size_t) lookaheadSamples, 0.0);
        delayLineR.assign ((size_t) lookaheadSamples, 0.0);
        dqValue.assign ((size_t) dqCapacity, 0.0);
        dqIndex.assign ((size_t) dqCapacity, 0LL);

        const size_t osDelaySize = (size_t) std::max (1, osLatencySamples);
        alignDelayL.assign (osDelaySize, 0.0);
        alignDelayR.assign (osDelaySize, 0.0);
        gainAlignRing.assign (osDelaySize, 1.0);

        bgCoeff                = 1.0 - std::exp (-1.0 / ((double) kBackgroundTauSec * sampleRate));
        bgInitSamples          = std::max (1, (int) std::llround ((double) kBackgroundInitSec * sampleRate));
        volumeSmoothCoeff      = 1.0 - std::exp (-1.0 / ((double) kVolumeSmoothTauSec * sampleRate));
        vuSmoothingCoefficient = 1.0 - std::exp (-1.0 / ((double) kVuIntegrationSeconds * sampleRate));

        // ---- Class-A colour filters at the internal rate -------------------------
        {
            const double gLs = dbToLin (kEmphLowShelfDb);
            const double wLs = 2.0 * kPiD * kEmphLowShelfHz;
            const Biquad ls = Biquad::fromAnalog1 (1.0, gLs * wLs, 1.0, wLs, kEmphLowShelfHz, internalRate);

            const double gPk = dbToLin (kEmphBellDb);
            const double wPk = 2.0 * kPiD * kEmphBellHz;
            const Biquad pk = Biquad::fromAnalog2 (1.0, wPk * gPk / kEmphBellQ, wPk * wPk,
                                                   1.0, wPk / kEmphBellQ, wPk * wPk, kEmphBellHz, internalRate);

            const double gHs = dbToLin (kEmphHighShelfDb);
            const double wHs = 2.0 * kPiD * kEmphHighShelfHz;
            const Biquad hs = Biquad::fromAnalog1 (gHs, wHs, 1.0, wHs, kEmphHighShelfHz, internalRate);

            for (int ch = 0; ch < kMaxChannels; ++ch)
            {
                ColourChannel& cs = colour[ch];
                cs.lsPre = ls; cs.pkPre = pk; cs.hsPre = hs;
                cs.hsDe  = hs.inverse(); cs.pkDe = pk.inverse(); cs.lsDe = ls.inverse();

                cs.bias     = kClassABias * (1.0 + kTolBias[ch]);
                cs.tanhBias = std::tanh (cs.bias);
                cs.norm     = std::cosh (cs.bias) * std::cosh (cs.bias) / kClassAGain;
                cs.gainTol  = dbToLin (kTolGainDb[ch]);
            }

            dcG = std::tan (kPiD * kDcBlockHz / internalRate);
        }

        // ---- ISO 226 weighting filters for the loudness servo (host rate) --------
        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            weightDry[ch].setup (sampleRate);
            weightWet[ch].setup (sampleRate);
        }

        // ---- scratch buffers (sized once here; never in processBlock) ------------
        const size_t hostSize = (size_t) kMaxBlock + 16;
        const size_t osSize   = (size_t) kMaxBlock * (size_t) std::max (1, factor) + 16;
        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            bufIn[ch].assign (osSize, 0.0);
            bufOS[ch].assign (osSize, 0.0);
            bufDry[ch].assign (hostSize, 0.0);
            bufWet[ch].assign (hostSize, 0.0);
            bufOut[ch].assign (hostSize, 0.0);
        }
        bufGain.assign (hostSize, 1.0);
        bufGainAligned.assign (hostSize, 1.0);

        reset();
    }

    inline void PeakDuckerDsp::reset() noexcept
    {
        std::fill (delayLineL.begin(), delayLineL.end(), 0.0);
        std::fill (delayLineR.begin(), delayLineR.end(), 0.0);
        delayPos = 0;

        std::fill (alignDelayL.begin(), alignDelayL.end(), 0.0);
        std::fill (alignDelayR.begin(), alignDelayR.end(), 0.0);
        std::fill (gainAlignRing.begin(), gainAlignRing.end(), 1.0);
        alignPos = 0;

        std::fill (dqValue.begin(), dqValue.end(), 0.0);
        std::fill (dqIndex.begin(), dqIndex.end(), 0LL);
        dqHead = 0;
        dqCount = 0;
        sampleCounter = 0;
        fastPeak = 0.0;

        bgInitialised = false;
        bgInitCounter = 0;
        bgInitMax = 0.0;
        backgroundPeak = 0.0;

        prevOver = false;
        lastOver = false;
        stage = StageIdle;
        stagePos = 0;
        envLevel = 0.0;
        attackStartLevel = 0.0;

        smoothedVolumeDown = -1.0;      // snap to the first block's parameter value

        vuMeanSquare = 0.0;
        vuDb = -60.0;

        gainReductionDb = 0.0f;
        peakDbfs = -120.0f;
        backgroundDbfs = -120.0f;
        ducking = false;

        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            colour[ch].reset();
            for (int s = 0; s < kMaxStages; ++s)
            {
                upState[ch][s].reset();
                downState[ch][s].reset();
            }
            weightDry[ch].reset();
            weightWet[ch].reset();
        }
        pDry = 0.0;
        pWet = 0.0;
        servoGain = 1.0;
        servoApplied = 1.0;
        wasEnabled = false;
    }

    //==============================================================================
    inline void PeakDuckerDsp::processBlock (float* const* channels, int numChannels, int numSamples,
                                             const Parameters& params) noexcept
    {
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return;

        numChannels = std::min (numChannels, 2);
        float* left = channels[0];
        float* right = (numChannels > 1) ? channels[1] : nullptr;

        const bool   bypass       = params.bypass;
        const bool   autoDetect   = params.autoDetect;
        const double thresholdDb  = clampd ((double) params.thresholdDbfs, -60.0, 12.0);
        const double widthMs      = std::max (0.0, (double) params.widthMs);
        const double volumeDownDb = std::max (0.0, (double) params.volumeDownDb);
        const bool   enabled      = (! bypass) && (widthMs > 0.5) && (volumeDownDb > 0.05);

        if (enabled)
            holdSamples = std::max (1, (int) std::llround (widthMs * 0.001 * sampleRate));

        if (smoothedVolumeDown < 0.0)
            smoothedVolumeDown = volumeDownDb;

        double blockPeakReduction = 0.0;

        int done = 0;
        while (done < numSamples)
        {
            const int n = std::min (numSamples - done, kMaxBlock);

            if (enabled != wasEnabled)
            {
                // entering / leaving the coloured path: start the Class-A / oversampling
                // state clean so no stale filter memory leaks into the new mode
                for (int ch = 0; ch < kMaxChannels; ++ch)
                {
                    colour[ch].reset();
                    for (int s = 0; s < kMaxStages; ++s)
                    {
                        upState[ch][s].reset();
                        downState[ch][s].reset();
                    }
                    weightDry[ch].reset();
                    weightWet[ch].reset();
                }
                if (enabled)
                {
                    pDry = 0.0;
                    pWet = 0.0;
                    servoGain = 1.0;
                    servoApplied = 1.0;
                }
                wasEnabled = enabled;
            }

            processChunk (left + done, (right != nullptr) ? (right + done) : nullptr,
                          numChannels, n, enabled, autoDetect, thresholdDb, volumeDownDb,
                          blockPeakReduction);

            done += n;
        }

        // ---- publish readings for the editor / tests --------------------------------------
        const double rmsDb = 10.0 * std::log10 (std::max (vuMeanSquare, 1.0e-12));
        vuDb = (float) clampd (rmsDb - (double) kVuReferenceDbfs, -60.0, 30.0);

        gainReductionDb = (float) blockPeakReduction;
        peakDbfs        = (float) (20.0 * std::log10 (std::max (fastPeak, 1.0e-7)));
        backgroundDbfs  = (float) (20.0 * std::log10 (std::max (backgroundPeak, 1.0e-7)));
        ducking         = (stage != StageIdle) && enabled;
    }

    //==============================================================================
    inline void PeakDuckerDsp::processChunk (float* left, float* right, int numChannels, int n,
                                             bool enabled, bool autoDetect, double thresholdDb,
                                             double volumeDownDb, double& blockPeakReduction) noexcept
    {
        // ==========================================================================
        //  1) peak detection, envelope state machine, momentary gain, lookahead delay
        // ==========================================================================
        const int    attackSamples  = lookaheadSamples;
        const int    releaseSamples = lookaheadSamples;
        const double pi = kPiD;
        double chunkPeakReduction = 0.0;

        for (int i = 0; i < n; ++i)
        {
            const double dryL = (double) left[i];
            const double dryR = (right != nullptr) ? (double) right[i] : 0.0;

            // ---- stereo-linked instantaneous peak (dry, pre-delay sidechain) ----------
            const double p = std::max (std::abs (dryL), std::abs (dryR));

            // sliding-window maximum over the last peakWindowSamples samples
            {
                while (dqCount > 0)
                {
                    const int back = (dqHead + dqCount - 1) % dqCapacity;
                    if (dqValue[(size_t) back] <= p) dqCount--;
                    else break;
                }
                const int tail = (dqHead + dqCount) % dqCapacity;
                dqValue[(size_t) tail] = p;
                dqIndex[(size_t) tail] = sampleCounter;
                dqCount++;

                while (dqCount > 0 && dqIndex[(size_t) dqHead] <= sampleCounter - (long long) peakWindowSamples)
                {
                    dqHead = (dqHead + 1) % dqCapacity;
                    dqCount--;
                }
                fastPeak = (dqCount > 0) ? dqValue[(size_t) dqHead] : 0.0;
            }

            // ---- slow background tracker (frozen while a duck window runs) ------------
            if (! bgInitialised)
            {
                if (fastPeak > bgInitMax)
                    bgInitMax = fastPeak;

                bgInitCounter++;

                if (bgInitCounter >= bgInitSamples)
                {
                    if (bgInitMax >= (double) kMinBackgroundAmp)
                    {
                        backgroundPeak = bgInitMax;
                        bgInitialised = true;
                    }
                    else
                    {
                        bgInitMax = 0.0;
                        bgInitCounter = 0;
                    }
                }
                backgroundPeak = bgInitMax;
            }
            else if (stage == StageIdle)
            {
                backgroundPeak += bgCoeff * (fastPeak - backgroundPeak);

                if (backgroundPeak < 1.0e-5)
                {
                    backgroundPeak = 0.0;
                    bgInitialised = false;
                    bgInitCounter = 0;
                    bgInitMax = 0.0;
                }
            }

            const double peakDb = 20.0 * std::log10 (std::max (fastPeak, 1.0e-7));
            const double bgDb   = 20.0 * std::log10 (std::max (backgroundPeak, 1.0e-7));

            // ---- detection ------------------------------------------------------------
            bool over = false;
            if (enabled)
            {
                if (autoDetect)
                    over = bgInitialised && (peakDb >= thresholdDb) && ((peakDb - bgDb) >= (double) kAutoRiseDb);
                else
                    over = (peakDb > thresholdDb);
            }

            const bool triggerEdge = over && ! prevOver;
            prevOver = over;
            lastOver = over;

            // ---- envelope state machine -----------------------------------------------
            if (! enabled)
            {
                stage = StageIdle;
                stagePos = 0;
                envLevel = 0.0;
                attackStartLevel = 0.0;
            }
            else
            {
                if (triggerEdge)
                {
                    if (stage == StageIdle)
                    {
                        stage = StageAttack;
                        stagePos = 0;
                        attackStartLevel = 0.0;
                    }
                    else if (stage == StageHold)
                    {
                        stagePos = 0;                        // extend the hold window from this spike
                    }
                    else if (stage == StageRelease)
                    {
                        stage = StageAttack;                 // re-attack smoothly from current level
                        stagePos = 0;
                        attackStartLevel = envLevel;
                    }
                    // StageAttack: keep attacking; hold starts when the attack completes
                }

                switch (stage)
                {
                    case StageIdle:
                        envLevel = 0.0;
                        break;

                    case StageAttack:
                    {
                        const double t = (double) stagePos / (double) attackSamples;
                        const double s = 0.5 - 0.5 * std::cos (pi * std::min (1.0, t));
                        envLevel = attackStartLevel + (1.0 - attackStartLevel) * s;
                        stagePos++;
                        if (stagePos >= attackSamples)
                        {
                            envLevel = 1.0;
                            stage = StageHold;
                            stagePos = 0;
                        }
                        break;
                    }

                    case StageHold:
                    {
                        envLevel = 1.0;
                        if (stagePos >= holdSamples)
                        {
                            stage = StageRelease;
                            stagePos = 0;
                        }
                        else
                        {
                            stagePos++;
                        }
                        break;
                    }

                    case StageRelease:
                    {
                        stagePos++;
                        const double t = (double) stagePos / (double) releaseSamples;
                        const double s = 0.5 + 0.5 * std::cos (pi * std::min (1.0, t));
                        envLevel = s;
                        if (stagePos >= releaseSamples)
                        {
                            stage = StageIdle;
                            stagePos = 0;
                            envLevel = 0.0;
                        }
                        break;
                    }

                    default:
                        stage = StageIdle;
                        envLevel = 0.0;
                        break;
                }
            }

            // ---- smoothed VOLUME DOWN and momentary gain ------------------------------
            smoothedVolumeDown += volumeSmoothCoeff * (volumeDownDb - smoothedVolumeDown);
            if (std::abs (volumeDownDb - smoothedVolumeDown) < 1.0e-6)
                smoothedVolumeDown = volumeDownDb;

            const double reductionDb = enabled ? (smoothedVolumeDown * envLevel) : 0.0;
            if (reductionDb > chunkPeakReduction)
                chunkPeakReduction = reductionDb;

            bufGain[(size_t) i] = (reductionDb > 0.0)
                                      ? std::pow (10.0, -reductionDb * 0.05)   // 10 ^ (-dB / 20)
                                      : 1.0;

            // ---- lookahead delay line (always runs, also in bypass) -------------------
            bufIn[0][(size_t) i] = delayLineL[(size_t) delayPos];
            delayLineL[(size_t) delayPos] = dryL;
            if (right != nullptr)
            {
                bufIn[1][(size_t) i] = delayLineR[(size_t) delayPos];
                delayLineR[(size_t) delayPos] = dryR;
            }
            else
            {
                bufIn[1][(size_t) i] = 0.0;
            }

            delayPos++;
            if (delayPos >= lookaheadSamples)
                delayPos = 0;

            // ---- align delay (oversampling latency): dry delayed by the total latency
            if (osLatencySamples > 0)
            {
                bufDry[0][(size_t) i] = alignDelayL[(size_t) alignPos];
                alignDelayL[(size_t) alignPos] = bufIn[0][(size_t) i];
                bufDry[1][(size_t) i] = alignDelayR[(size_t) alignPos];
                alignDelayR[(size_t) alignPos] = bufIn[1][(size_t) i];

                bufGainAligned[(size_t) i] = gainAlignRing[(size_t) alignPos];
                gainAlignRing[(size_t) alignPos] = bufGain[(size_t) i];

                alignPos++;
                if (alignPos >= osLatencySamples)
                    alignPos = 0;
            }
            else
            {
                bufDry[0][(size_t) i] = bufIn[0][(size_t) i];
                bufDry[1][(size_t) i] = bufIn[1][(size_t) i];
                bufGainAligned[(size_t) i] = bufGain[(size_t) i];
            }

            sampleCounter++;
        }

        if (chunkPeakReduction > blockPeakReduction)
            blockPeakReduction = chunkPeakReduction;

        // ==========================================================================
        //  2) audio path
        // ==========================================================================
        if (enabled)
        {
            const double invFactor = 1.0 / (double) factor;

            // ---- per-channel oversampling + Class-A chain -------------------------
            for (int ch = 0; ch < numChannels; ++ch)
            {
                // upsample cascade: bufIn -> bufOS -> bufIn -> bufOS ... (ping-pong)
                const double* cur = bufIn[ch].data();
                double* nxt = bufOS[ch].data();
                int len = n;
                for (int s = 0; s < stages; ++s)
                {
                    upState[ch][s].upsample (cur, len, nxt, hbTaps);
                    const double* prev = cur;
                    cur = nxt;
                    nxt = const_cast<double*> (prev);
                    len *= 2;
                }
                double* internal = const_cast<double*> (cur);

                // Class-A input stage -> momentary gain -> Class-A output stage
                for (int m = 0; m < len; ++m)
                {
                    const int k = m / factor;
                    const int sub = m - k * factor;
                    double g = bufGain[(size_t) k];
                    if (sub != 0)
                    {
                        const double gNext = bufGain[(size_t) ((k + 1 < n) ? (k + 1) : (n - 1))];
                        g += (gNext - g) * ((double) sub * invFactor);
                    }
                    internal[m] = processColour (ch, internal[m], g);
                }

                // downsample cascade: internal -> ... -> host rate (n samples)
                const double* din = internal;
                double* dout = bufIn[ch].data();
                int dlen = len;
                for (int s = stages - 1; s >= 0; --s)
                {
                    downState[ch][s].downsample (din, dlen / 2, dout, hbTaps);
                    const double* prev = din;
                    din = dout;
                    dout = const_cast<double*> (prev);
                    dlen /= 2;
                }
                // after 3 stages the result ends in bufIn[ch] (host rate, n samples)
                for (int i = 0; i < n; ++i)
                    bufWet[ch][(size_t) i] = din[i];
            }

            // ---- ISO 226 equal-loudness servo (duck-free loudness measurement) -----
            {
                double sumDry = 0.0, sumWet = 0.0;
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    for (int i = 0; i < n; ++i)
                    {
                        const double wd = weightDry[ch].process (bufDry[ch][(size_t) i]);
                        sumDry += wd * wd;

                        // divide the momentary gain out of the measurement side-chain
                        // only: the servo sees the static Class-A pass-through loudness
                        // and never compensates the intentional VOLUME DOWN reduction
                        const double gA = std::max (bufGainAligned[(size_t) i], 0.05);
                        const double ww = weightWet[ch].process (bufWet[ch][(size_t) i] / gA);
                        sumWet += ww * ww;
                    }
                }

                const double dt = (double) n / sampleRate;
                const double normPower = 1.0 / ((double) std::max (1, n) * (double) std::max (1, numChannels));
                const double pD = sumDry * normPower;
                const double pW = sumWet * normPower;
                const double aP = 1.0 - std::exp (-dt / kLoudPowerTauSec);
                pDry += (pD - pDry) * aP;
                pWet += (pW - pWet) * aP;

                const double target = clampd (std::sqrt ((pDry + 1.0e-14) / (pWet + 1.0e-14)), 0.25, 4.0);
                const double aG = 1.0 - std::exp (-dt / kServoTauSec);
                servoGain += (target - servoGain) * aG;

                // servo gain ramp across the chunk + momentary gain already applied
                const double gStart = servoApplied;
                const double gEnd   = servoGain;
                const double invN = (n > 1) ? 1.0 / (double) (n - 1) : 0.0;
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    for (int i = 0; i < n; ++i)
                    {
                        const double gs = gStart + (gEnd - gStart) * ((double) i * invN);
                        bufOut[ch][(size_t) i] = bufWet[ch][(size_t) i] * gs;
                    }
                }
                servoApplied = gEnd;
            }
        }
        else
        {
            // pure delayed bypass (bit-exact: float -> double -> float round trip)
            for (int ch = 0; ch < numChannels; ++ch)
                for (int i = 0; i < n; ++i)
                    bufOut[ch][(size_t) i] = bufDry[ch][(size_t) i];
        }

        // ==========================================================================
        //  3) VU meter (final output, double) and float output conversion
        // ==========================================================================
        for (int i = 0; i < n; ++i)
        {
            const double outL = bufOut[0][(size_t) i];
            const double outR = (right != nullptr) ? bufOut[1][(size_t) i] : 0.0;

            const double power = (right != nullptr)
                                     ? 0.5 * (outL * outL + outR * outR)
                                     : (outL * outL);
            vuMeanSquare += vuSmoothingCoefficient * (power - vuMeanSquare);

            left[i] = std::isfinite (outL) ? (float) outL : 0.0f;
            if (right != nullptr)
                right[i] = std::isfinite (outR) ? (float) outR : 0.0f;
        }
    }
}
