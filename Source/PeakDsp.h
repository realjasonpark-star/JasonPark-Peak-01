#pragma once

//==============================================================================
/**
    JasonPark Peak-01 - pure C++ (no JUCE dependency) DSP core.

    A momentary volume controller ("lookahead peak ducker"): whenever a sharp
    peak / spike arrives, only that moment is turned down by a fixed amount
    (VOLUME DOWN, 0-12 dB) for a chosen time span (WIDTH, 0-1000 ms).

    Signal flow (per sample, stereo-linked sidechain):

        dry input ──┬──► short-term peak detector (sliding max, 10 ms)
                    │        └─► over threshold / above background + 5 dB ?
                    │                    │ rising edge = TRIGGER
                    │                    ▼
                    │        envelope: Lookahead S-curve attack (12 ms)
                    │                  -> hold at 1.0 for WIDTH
                    │                  -> S-curve release (12 ms)
                    │                    │
                    └──► delay line (12 ms lookahead) ──► x gain (-VOLUME DOWN x envelope) ──► output
                                                                                              │
                                                                                         VU meter
                                                             (0 VU = -18 dBFS, 300 ms ballistics)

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
      * widthMs <= 0.5, volumeDownDb <= 0.05 or bypass == true  ->  +0 dB (pure
        delayed bypass; the lookahead delay keeps running so latency never
        changes).
      * Trigger (rising edge at input, sample n0):
            n0 .. n0+L          raised-cosine 0 -> 1   (L = 12 ms lookahead)
            n0+L .. n0+L+W      hold at 1.0            (W = widthMs)
            n0+L+W .. n0+L+W+L  raised-cosine 1 -> 0
        The audio is delayed by L, so the spike emerges from the delay line
        exactly when the envelope reaches full attenuation. Held value is the
        specified VOLUME DOWN in dB (not a ratio of the overshoot).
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
#include <cmath>
#include <vector>

namespace jpeak
{
    struct Parameters
    {
        bool  bypass        = false;   // IN switch OFF (true = pass-through, still delayed)
        bool  autoDetect    = false;   // false: manual threshold, true: auto spike detect
        float thresholdDbfs = -9.0f;   // -24 .. 0 dBFS
        float widthMs       = 150.0f;  // 0 .. 1000 ms  (<= 0.5 = bypass)
        float volumeDownDb  = 6.0f;    // 0 .. 12 dB    (<= 0.05 = bypass)
    };

    class PeakDuckerDsp
    {
    public:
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

        enum Stage : int { StageIdle = 0, StageAttack = 1, StageHold = 2, StageRelease = 3 };

        //==============================================================================
        void prepare (double newSampleRate);

        /** Clears the delay lines, envelope, detectors and meters. Call while audio is stopped. */
        void reset() noexcept;

        int    getLatencySamples() const noexcept { return lookaheadSamples; }
        double getSampleRate()     const noexcept { return sampleRate; }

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

    private:
        //==============================================================================
        double sampleRate = 48000.0;

        // Lookahead delay line (size = lookaheadSamples)
        int lookaheadSamples = 576;
        std::vector<float> delayLineL, delayLineR;
        int delayPos = 0;

        // Sliding-window maximum peak detector (monotonic deque storing the last kPeakWindowMs)
        int peakWindowSamples = 480;
        std::vector<float> dqValue;
        std::vector<long long> dqIndex;
        int dqCapacity = 0, dqHead = 0, dqCount = 0;
        long long sampleCounter = 0;
        float fastPeak = 0.0f;

        // Slow background peak tracker (auto-detect mode)
        float bgCoeff = 0.0f;
        int bgInitSamples = 1440;
        bool bgInitialised = false;
        int bgInitCounter = 0;
        float bgInitMax = 0.0f;
        float backgroundPeak = 0.0f;

        // Detection + envelope
        bool prevOver = false;
        bool lastOver = false;
        int stage = StageIdle;
        int stagePos = 0;
        int holdSamples = 7200;
        float envLevel = 0.0f;
        float attackStartLevel = 0.0f;

        // Smoothed VOLUME DOWN (snaps to the first value after prepare / reset)
        float volumeSmoothCoeff = 0.0f;
        float smoothedVolumeDown = -1.0f;

        // Calibrated VU meter
        float vuSmoothingCoefficient = 0.0f;
        float vuMeanSquare = 0.0f;
        float vuDb = -60.0f;

        // Published per-block readings
        float gainReductionDb = 0.0f;
        float peakDbfs = -120.0f;
        float backgroundDbfs = -120.0f;
        bool  ducking = false;

        PeakDuckerDsp (const PeakDuckerDsp&) = delete;
        PeakDuckerDsp& operator= (const PeakDuckerDsp&) = delete;

    public:
        PeakDuckerDsp() = default;
        ~PeakDuckerDsp() = default;
    };

    //==============================================================================
    inline void PeakDuckerDsp::prepare (double newSampleRate)
    {
        sampleRate = (newSampleRate > 1000.0) ? newSampleRate : 48000.0;

        lookaheadSamples  = std::max (1, (int) std::llround ((double) kLookaheadMs * 0.001 * sampleRate));
        peakWindowSamples = std::max (1, (int) std::llround ((double) kPeakWindowMs * 0.001 * sampleRate));
        holdSamples       = std::max (1, (int) std::llround (150.0 * 0.001 * sampleRate));
        dqCapacity        = peakWindowSamples + 2;

        delayLineL.assign ((size_t) lookaheadSamples, 0.0f);
        delayLineR.assign ((size_t) lookaheadSamples, 0.0f);
        dqValue.assign ((size_t) dqCapacity, 0.0f);
        dqIndex.assign ((size_t) dqCapacity, 0LL);

        bgCoeff               = 1.0f - std::exp (-1.0f / ((float) kBackgroundTauSec * (float) sampleRate));
        bgInitSamples         = std::max (1, (int) std::llround ((double) kBackgroundInitSec * sampleRate));
        volumeSmoothCoeff     = 1.0f - std::exp (-1.0f / ((float) kVolumeSmoothTauSec * (float) sampleRate));
        vuSmoothingCoefficient = 1.0f - std::exp (-1.0f / ((float) kVuIntegrationSeconds * (float) sampleRate));

        reset();
    }

    inline void PeakDuckerDsp::reset() noexcept
    {
        std::fill (delayLineL.begin(), delayLineL.end(), 0.0f);
        std::fill (delayLineR.begin(), delayLineR.end(), 0.0f);
        delayPos = 0;

        std::fill (dqValue.begin(), dqValue.end(), 0.0f);
        std::fill (dqIndex.begin(), dqIndex.end(), 0LL);
        dqHead = 0;
        dqCount = 0;
        sampleCounter = 0;
        fastPeak = 0.0f;

        bgInitialised = false;
        bgInitCounter = 0;
        bgInitMax = 0.0f;
        backgroundPeak = 0.0f;

        prevOver = false;
        lastOver = false;
        stage = StageIdle;
        stagePos = 0;
        envLevel = 0.0f;
        attackStartLevel = 0.0f;

        smoothedVolumeDown = -1.0f;      // snap to the first block's parameter value

        vuMeanSquare = 0.0f;
        vuDb = -60.0f;

        gainReductionDb = 0.0f;
        peakDbfs = -120.0f;
        backgroundDbfs = -120.0f;
        ducking = false;
    }

    inline void PeakDuckerDsp::processBlock (float* const* channels, int numChannels, int numSamples,
                                             const Parameters& params) noexcept
    {
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return;

        numChannels = std::min (numChannels, 2);
        float* left = channels[0];
        float* right = (numChannels > 1) ? channels[1] : nullptr;

        const bool  bypass        = params.bypass;
        const bool  autoDetect    = params.autoDetect;
        const float thresholdDb   = std::min (12.0f, std::max (-60.0f, params.thresholdDbfs));
        const float widthMs       = std::max (0.0f, params.widthMs);
        const float volumeDownDb  = std::max (0.0f, params.volumeDownDb);
        const bool  enabled       = (! bypass) && (widthMs > 0.5f) && (volumeDownDb > 0.05f);

        if (enabled)
            holdSamples = std::max (1, (int) std::llround ((double) widthMs * 0.001 * sampleRate));

        const int attackSamples  = lookaheadSamples;
        const int releaseSamples = lookaheadSamples;
        const float pi = 3.14159265358979323846f;

        if (smoothedVolumeDown < 0.0f)
            smoothedVolumeDown = volumeDownDb;

        float blockPeakReduction = 0.0f;

        for (int i = 0; i < numSamples; ++i)
        {
            const float dryL = left[i];
            const float dryR = (right != nullptr) ? right[i] : 0.0f;

            // ---- 1) stereo-linked instantaneous peak (dry, pre-delay sidechain) ----------
            const float p = std::max (std::abs (dryL), std::abs (dryR));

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
                fastPeak = (dqCount > 0) ? dqValue[(size_t) dqHead] : 0.0f;
            }

            // ---- 2) slow background tracker (frozen while a duck window runs) ------------
            if (! bgInitialised)
            {
                if (fastPeak > bgInitMax)
                    bgInitMax = fastPeak;

                bgInitCounter++;

                if (bgInitCounter >= bgInitSamples)
                {
                    if (bgInitMax >= kMinBackgroundAmp)
                    {
                        backgroundPeak = bgInitMax;
                        bgInitialised = true;
                    }
                    else
                    {
                        bgInitMax = 0.0f;
                        bgInitCounter = 0;
                    }
                }
                backgroundPeak = bgInitMax;
            }
            else if (stage == StageIdle)
            {
                backgroundPeak += bgCoeff * (fastPeak - backgroundPeak);

                if (backgroundPeak < 1.0e-5f)
                {
                    backgroundPeak = 0.0f;
                    bgInitialised = false;
                    bgInitCounter = 0;
                    bgInitMax = 0.0f;
                }
            }

            const float peakDb = 20.0f * std::log10 (std::max (fastPeak, 1.0e-7f));
            const float bgDb   = 20.0f * std::log10 (std::max (backgroundPeak, 1.0e-7f));

            // ---- 3) detection ------------------------------------------------------------
            bool over = false;
            if (enabled)
            {
                if (autoDetect)
                    over = bgInitialised && (peakDb >= thresholdDb) && ((peakDb - bgDb) >= kAutoRiseDb);
                else
                    over = (peakDb > thresholdDb);
            }

            const bool triggerEdge = over && ! prevOver;
            prevOver = over;
            lastOver = over;

            // ---- 4) envelope state machine -----------------------------------------------
            if (! enabled)
            {
                stage = StageIdle;
                stagePos = 0;
                envLevel = 0.0f;
                attackStartLevel = 0.0f;
            }
            else
            {
                if (triggerEdge)
                {
                    if (stage == StageIdle)
                    {
                        stage = StageAttack;
                        stagePos = 0;
                        attackStartLevel = 0.0f;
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
                        envLevel = 0.0f;
                        break;

                    case StageAttack:
                    {
                        const float t = (float) stagePos / (float) attackSamples;
                        const float s = 0.5f - 0.5f * std::cos (pi * std::min (1.0f, t));
                        envLevel = attackStartLevel + (1.0f - attackStartLevel) * s;
                        stagePos++;
                        if (stagePos >= attackSamples)
                        {
                            envLevel = 1.0f;
                            stage = StageHold;
                            stagePos = 0;
                        }
                        break;
                    }

                    case StageHold:
                    {
                        envLevel = 1.0f;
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
                        const float t = (float) stagePos / (float) releaseSamples;
                        const float s = 0.5f + 0.5f * std::cos (pi * std::min (1.0f, t));
                        envLevel = s;
                        if (stagePos >= releaseSamples)
                        {
                            stage = StageIdle;
                            stagePos = 0;
                            envLevel = 0.0f;
                        }
                        break;
                    }

                    default:
                        stage = StageIdle;
                        envLevel = 0.0f;
                        break;
                }
            }

            // ---- 5) smoothed VOLUME DOWN and gain ----------------------------------------
            smoothedVolumeDown += volumeSmoothCoeff * (volumeDownDb - smoothedVolumeDown);
            if (std::abs (volumeDownDb - smoothedVolumeDown) < 1.0e-6f)
                smoothedVolumeDown = volumeDownDb;

            const float reductionDb = enabled ? (smoothedVolumeDown * envLevel) : 0.0f;
            if (reductionDb > blockPeakReduction)
                blockPeakReduction = reductionDb;

            const float gain = (reductionDb > 0.0f)
                                   ? std::pow (10.0f, -reductionDb * 0.05f)   // 10 ^ (-dB / 20)
                                   : 1.0f;

            // ---- 6) lookahead delay line + gain (always runs, also in bypass) ------------
            const float outL = delayLineL[(size_t) delayPos] * gain;
            delayLineL[(size_t) delayPos] = dryL;

            float outR = 0.0f;
            if (right != nullptr)
            {
                outR = delayLineR[(size_t) delayPos] * gain;
                delayLineR[(size_t) delayPos] = dryR;
            }

            delayPos++;
            if (delayPos >= lookaheadSamples)
                delayPos = 0;

            left[i] = outL;
            if (right != nullptr)
                right[i] = outR;

            // ---- 7) VU meter: final output mean-square, 300 ms ballistics ----------------
            const float power = (right != nullptr)
                                    ? 0.5f * (outL * outL + outR * outR)
                                    : (outL * outL);
            vuMeanSquare += vuSmoothingCoefficient * (power - vuMeanSquare);

            sampleCounter++;
        }

        // ---- publish readings for the editor / tests --------------------------------------
        const float rmsDb = 10.0f * std::log10 (std::max (vuMeanSquare, 1.0e-12f));
        vuDb = std::min (30.0f, std::max (-60.0f, rmsDb - kVuReferenceDbfs));

        gainReductionDb = blockPeakReduction;
        peakDbfs = 20.0f * std::log10 (std::max (fastPeak, 1.0e-7f));
        backgroundDbfs = 20.0f * std::log10 (std::max (backgroundPeak, 1.0e-7f));
        ducking = (stage != StageIdle) && enabled;
    }
}
