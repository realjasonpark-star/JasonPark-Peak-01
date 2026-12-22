#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cmath>

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout
JasonParkPeakAudioProcessor::createParameterLayout()
{
    using namespace juce;

    AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<AudioParameterBool> (
        ParameterID { paramBypass, 1 },
        "Bypass",
        false));   // IN switch: OFF = bypass

    layout.add (std::make_unique<AudioParameterBool> (
        ParameterID { paramAutoDetect, 1 },
        "Auto Detect",
        false));   // OFF: manual THRESHOLD  /  ON: automatic +5 dB spike detection

    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { paramThreshold, 1 },
        "Threshold",
        NormalisableRange<float> (-24.0f, 0.0f, 0.1f),
        -9.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction (
            [] (float value, int)
            {
                return String (value, 1) + " dBFS";
            }).withLabel ("dBFS")));

    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { paramWidth, 1 },
        "Width",
        NormalisableRange<float> (0.0f, 1000.0f, 1.0f),
        150.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction (
            [] (float value, int)
            {
                return String (roundToInt (value)) + " ms";
            }).withLabel ("ms")));

    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { paramVolumeDown, 1 },
        "Volume Down",
        NormalisableRange<float> (0.0f, 12.0f, 0.1f),
        6.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction (
            [] (float value, int)
            {
                return String (value > 0.05f ? "-" : "") + String (value, 1) + " dB";
            }).withLabel ("dB")));

    return layout;
}

//==============================================================================
JasonParkPeakAudioProcessor::JasonParkPeakAudioProcessor()
    : AudioProcessor (BusesProperties().withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", createParameterLayout())
{
    bypassParam     = apvts.getRawParameterValue (paramBypass);
    autoDetectParam = apvts.getRawParameterValue (paramAutoDetect);
    thresholdParam  = apvts.getRawParameterValue (paramThreshold);
    widthParam      = apvts.getRawParameterValue (paramWidth);
    volumeDownParam = apvts.getRawParameterValue (paramVolumeDown);
}

JasonParkPeakAudioProcessor::~JasonParkPeakAudioProcessor() = default;

//==============================================================================
const juce::String JasonParkPeakAudioProcessor::getName() const
{
    return "JasonPark Peak-01";
}

bool JasonParkPeakAudioProcessor::acceptsMidi() const
{
    return false;
}

bool JasonParkPeakAudioProcessor::producesMidi() const
{
    return false;
}

bool JasonParkPeakAudioProcessor::isMidiEffect() const
{
    return false;
}

double JasonParkPeakAudioProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

int JasonParkPeakAudioProcessor::getNumPrograms()
{
    return 1;   // no factory presets: the DAW handles presets through the state
}

int JasonParkPeakAudioProcessor::getCurrentProgram()
{
    return 0;
}

void JasonParkPeakAudioProcessor::setCurrentProgram (int)
{
}

const juce::String JasonParkPeakAudioProcessor::getProgramName (int)
{
    return {};
}

void JasonParkPeakAudioProcessor::changeProgramName (int, const juce::String&)
{
}

//==============================================================================
void JasonParkPeakAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = (sampleRate > 0.0) ? sampleRate : 44100.0;
    maxBlockSize      = juce::jmax (1, samplesPerBlock);

    dsp.prepare (currentSampleRate);

    // Report the total latency (12 ms lookahead + 8x linear-phase oversampling latency:
    // 576 + 224 = 800 samples = 16.667 ms at 48 kHz) so the DAW compensates it exactly.
    // The delay keeps running in bypass and in WIDTH = 0 / VOLUME DOWN = 0, so the
    // latency stays constant in every state.
    setLatencySamples (dsp.getLatencySamples());

    vuDbAtomic          .store (-60.0f,  std::memory_order_relaxed);
    gainReductionAtomic .store (0.0f,    std::memory_order_relaxed);
    peakDbfsAtomic      .store (-120.0f, std::memory_order_relaxed);
    backgroundDbfsAtomic.store (-120.0f, std::memory_order_relaxed);
    duckingAtomic       .store (false,   std::memory_order_relaxed);

    for (int ch = 0; ch < maxChannels; ++ch)
    {
        inputRms[ch]  .store (0.0f, std::memory_order_relaxed);
        inputPeak[ch] .store (0.0f, std::memory_order_relaxed);
        outputRms[ch] .store (0.0f, std::memory_order_relaxed);
        outputPeak[ch].store (0.0f, std::memory_order_relaxed);
    }

    prepared = true;
}

void JasonParkPeakAudioProcessor::releaseResources()
{
    prepared = false;
}

bool JasonParkPeakAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& mainInput  = layouts.getMainInputChannelSet();
    const auto& mainOutput = layouts.getMainOutputChannelSet();

    if (mainInput != mainOutput)
        return false;

    return mainOutput == juce::AudioChannelSet::mono()
        || mainOutput == juce::AudioChannelSet::stereo();
}

//==============================================================================
void JasonParkPeakAudioProcessor::updateLevelMeters (const juce::AudioBuffer<float>& buffer, int numChannels,
                                                      int numSamples, bool output)
{
    float rms [maxChannels] { 0.0f, 0.0f };
    float peak[maxChannels] { 0.0f, 0.0f };

    for (int ch = 0; ch < numChannels; ++ch)
    {
        rms[(size_t) ch]  = buffer.getRMSLevel (ch, 0, numSamples);
        peak[(size_t) ch] = buffer.getMagnitude (ch, 0, numSamples);
    }

    // Mono material: mirror channel 0 so both meter bars show the signal.
    if (numChannels == 1)
    {
        rms[1]  = rms[0];
        peak[1] = peak[0];
    }

    auto* rmsAtomics  = output ? outputRms  : inputRms;
    auto* peakAtomics = output ? outputPeak : inputPeak;

    for (int ch = 0; ch < maxChannels; ++ch)
    {
        rmsAtomics[(size_t) ch] .store (rms[(size_t) ch],  std::memory_order_relaxed);
        peakAtomics[(size_t) ch].store (peak[(size_t) ch], std::memory_order_relaxed);
    }
}

float JasonParkPeakAudioProcessor::getInputRms (int channel) const noexcept
{
    return (channel >= 0 && channel < maxChannels) ? inputRms[channel].load (std::memory_order_relaxed) : 0.0f;
}

float JasonParkPeakAudioProcessor::getInputPeak (int channel) const noexcept
{
    return (channel >= 0 && channel < maxChannels) ? inputPeak[channel].load (std::memory_order_relaxed) : 0.0f;
}

float JasonParkPeakAudioProcessor::getOutputRms (int channel) const noexcept
{
    return (channel >= 0 && channel < maxChannels) ? outputRms[channel].load (std::memory_order_relaxed) : 0.0f;
}

float JasonParkPeakAudioProcessor::getOutputPeak (int channel) const noexcept
{
    return (channel >= 0 && channel < maxChannels) ? outputPeak[channel].load (std::memory_order_relaxed) : 0.0f;
}

float JasonParkPeakAudioProcessor::getVuDb() const noexcept
{
    return vuDbAtomic.load (std::memory_order_relaxed);
}

float JasonParkPeakAudioProcessor::getGainReductionDb() const noexcept
{
    return gainReductionAtomic.load (std::memory_order_relaxed);
}

float JasonParkPeakAudioProcessor::getPeakDbfs() const noexcept
{
    return peakDbfsAtomic.load (std::memory_order_relaxed);
}

float JasonParkPeakAudioProcessor::getBackgroundDbfs() const noexcept
{
    return backgroundDbfsAtomic.load (std::memory_order_relaxed);
}

bool JasonParkPeakAudioProcessor::isDucking() const noexcept
{
    return duckingAtomic.load (std::memory_order_relaxed);
}

//==============================================================================
void JasonParkPeakAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused (midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const int numSamples  = buffer.getNumSamples();
    const int numChannels = juce::jmin (buffer.getNumChannels(), maxChannels);

    // Any output channels without a matching input stay silent.
    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, numSamples);

    if (numSamples <= 0 || numChannels <= 0 || ! prepared)
        return;

    // Input meters are measured before any processing.
    updateLevelMeters (buffer, numChannels, numSamples, false);

    jpeak::Parameters params;
    params.bypass        = bypassParam     ->load (std::memory_order_relaxed) > 0.5f;
    params.autoDetect    = autoDetectParam ->load (std::memory_order_relaxed) > 0.5f;
    params.thresholdDbfs = thresholdParam  ->load (std::memory_order_relaxed);
    params.widthMs       = widthParam      ->load (std::memory_order_relaxed);
    params.volumeDownDb  = volumeDownParam ->load (std::memory_order_relaxed);

    float* channelData[maxChannels] { nullptr, nullptr };
    for (int ch = 0; ch < numChannels; ++ch)
        channelData[ch] = buffer.getWritePointer (ch);

    // Lookahead peak ducker (+ Class-A colour, 8x OS, ISO 226 loudness servo and
    // calibrated VU meter on the final output). The complete delay (lookahead +
    // oversampling) always runs, even in bypass, so the reported latency never changes.
    dsp.processBlock (channelData, numChannels, numSamples, params);

    // Output meters (after the ducker, i.e. what the DAW receives).
    updateLevelMeters (buffer, numChannels, numSamples, true);

    // Publish lock-free readings for the editor.
    vuDbAtomic          .store (dsp.getVuDb(),            std::memory_order_relaxed);
    gainReductionAtomic .store (dsp.getGainReductionDb(), std::memory_order_relaxed);
    peakDbfsAtomic      .store (dsp.getPeakDbfs(),         std::memory_order_relaxed);
    backgroundDbfsAtomic.store (dsp.getBackgroundDbfs(),   std::memory_order_relaxed);
    duckingAtomic       .store (dsp.isDucking(),           std::memory_order_relaxed);
}

//==============================================================================
juce::AudioProcessorEditor* JasonParkPeakAudioProcessor::createEditor()
{
    return new JasonParkPeakAudioProcessorEditor (*this);
}

bool JasonParkPeakAudioProcessor::hasEditor() const
{
    return true;
}

//==============================================================================
void JasonParkPeakAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());

    if (xml != nullptr)
        copyXmlToBinary (*xml, destData);
}

void JasonParkPeakAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));

    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    auto tree = juce::ValueTree::fromXml (*xml);

    if (tree.isValid())
        apvts.replaceState (tree);
}

//==============================================================================
// This creates the plugin instance. The VST3 wrapper and the Standalone app both
// call this function.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new JasonParkPeakAudioProcessor();
}
