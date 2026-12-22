#pragma once

#include <array>
#include <atomic>
#include <memory>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PeakDsp.h"

//==============================================================================
/**
    JasonPark Peak-01 — Feelghood Edition.

    Transient Volume Controller: a pure momentary volume automator that turns
    down ONLY the sharp, protruding peaks ("spikes") by a chosen amount
    (VOLUME DOWN, 0–12 dB) for a chosen time span (WIDTH, 0–1000 ms).

    The whole DSP lives in PeakDsp.h (juce-free, shared with the numeric
    verification harness): 64-bit double internal engine, 8x linear-phase
    half-band FIR oversampling, Discrete Class-A input/output stages, ISO 226
    equal-loudness correction and the 300 ms VU meter. This class wires it to
    JUCE parameters (APVTS), reports the total latency (12 ms lookahead +
    oversampling latency: 800 samples = 16.667 ms at 48 kHz) to the DAW and
    publishes lock-free meter values for the editor.

    Parameters (APVTS IDs):
        bypass       (bool)                 IN switch OFF = bypass (output stays delayed)
        autoDetect   (bool)                 false: manual THRESHOLD, true: AUTO DETECT spies +5 dB spikes
        threshold    (-24 .. 0 dBFS)        peak level to trigger (manual) / minimum-peak floor (auto)
        width        (0 .. 1000 ms)         ducking window width (0 ms = bypass)
        volumeDown   (0 .. 12 dB)           amount turned down (0 dB = bypass)

    Metering (identical to EQ-01):
        0 VU = -18 dBFS, 300 ms VU ballistics, measured on the final output
        (the delayed, ducked audio). Extra UI readings: current/max gain
        reduction (dB), short-term input peak level (dBFS) and the auto
        background level (dBFS).
*/
class JasonParkPeakAudioProcessor final : public juce::AudioProcessor
{
public:
    //==============================================================================
    JasonParkPeakAudioProcessor();
    ~JasonParkPeakAudioProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    //==============================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    //==============================================================================
    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    //==============================================================================
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    //==============================================================================
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==============================================================================
    /** APVTS parameter identifiers (shared with the editor and the saved state). */
    static constexpr const char* paramBypass     = "bypass";
    static constexpr const char* paramAutoDetect = "autoDetect";
    static constexpr const char* paramThreshold  = "threshold";
    static constexpr const char* paramWidth      = "width";
    static constexpr const char* paramVolumeDown = "volumeDown";

    static constexpr int maxChannels = 2;

    /** Lookahead delay of the ducker in milliseconds (part of the reported total latency). */
    static constexpr float lookaheadMs = jpeak::PeakDuckerDsp::kLookaheadMs;
    static constexpr float autoRiseDb  = jpeak::PeakDuckerDsp::kAutoRiseDb;

    /** The value tree state holds every parameter, so DAWs can automate them and
        presets can be saved / restored in one go. */
    juce::AudioProcessorValueTreeState apvts;

    //==============================================================================
    /** Lock-free meter values written by the audio thread and read by the editor. */
    float getInputRms   (int channel) const noexcept;
    float getInputPeak  (int channel) const noexcept;
    float getOutputRms  (int channel) const noexcept;
    float getOutputPeak (int channel) const noexcept;

    /** Calibrated VU meter: 0 VU = -18 dBFS (300 ms ballistics), measured on the final output. */
    float getVuDb() const noexcept;

    /** Maximum gain reduction applied during the most recent block, in dB (0 .. VOLUME DOWN). */
    float getGainReductionDb() const noexcept;

    /** Short-term input peak level (10 ms sliding max, max(|L|,|R|)), in dBFS. */
    float getPeakDbfs() const noexcept;

    /** Slow background peak level used by AUTO DETECT, in dBFS. */
    float getBackgroundDbfs() const noexcept;

    /** True while a duck window (attack / hold / release) is running on the audio thread. */
    bool isDucking() const noexcept;

    static constexpr float vuReferenceDbfs      = jpeak::PeakDuckerDsp::kVuReferenceDbfs;
    static constexpr float vuIntegrationSeconds = jpeak::PeakDuckerDsp::kVuIntegrationSeconds;

private:
    //==============================================================================
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    void updateLevelMeters (const juce::AudioBuffer<float>& buffer, int numChannels, int numSamples, bool output);

    //==============================================================================
    // Cached raw parameter pointers (owned by apvts, valid for the processor's lifetime).
    std::atomic<float>* bypassParam     = nullptr;
    std::atomic<float>* autoDetectParam = nullptr;
    std::atomic<float>* thresholdParam  = nullptr;
    std::atomic<float>* widthParam      = nullptr;
    std::atomic<float>* volumeDownParam = nullptr;

    //==============================================================================
    double currentSampleRate = 44100.0;
    int    maxBlockSize      = 0;
    bool   prepared          = false;

    jpeak::PeakDuckerDsp dsp;

    // Lock-free values published to the editor
    std::atomic<float> vuDbAtomic           { -60.0f };
    std::atomic<float> gainReductionAtomic  { 0.0f };
    std::atomic<float> peakDbfsAtomic       { -120.0f };
    std::atomic<float> backgroundDbfsAtomic { -120.0f };
    std::atomic<bool>  duckingAtomic        { false };

    // Lock-free level metering
    std::atomic<float> inputRms[maxChannels]   { 0.0f, 0.0f };
    std::atomic<float> inputPeak[maxChannels]  { 0.0f, 0.0f };
    std::atomic<float> outputRms[maxChannels]  { 0.0f, 0.0f };
    std::atomic<float> outputPeak[maxChannels] { 0.0f, 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (JasonParkPeakAudioProcessor)
};
