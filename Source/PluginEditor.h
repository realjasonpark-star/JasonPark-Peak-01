#pragma once

#include <array>
#include <memory>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "PluginProcessor.h"

//==============================================================================
/**
    The editor: "JasonPark Peak-01 — Feelghood Edition" (antique bronze-champagne gold).

    The faceplate is a photographic brushed antique bronze-champagne gold panel
    (Resources/panel_bg.png, 2048 x 683 source pixels = 1280 x 427 design grid),
    tone-matched to the JasonPark EQ-01 Gold Edition plate so both units read as
    one set (same brushed gold ramp, contrast and sheen; black hex-socket screws,
    dark recessed VU bezel). Everything live is drawn by
    this editor on top of it:

      - the three rotary knobs (THRESHOLD, WIDTH, VOLUME DOWN): the red pointers
        are drawn at the exact angle for the current value (135 deg = lower-left
        ... 270 deg = straight up ... 405 deg = lower-right, 270 deg sweep).
        WIDTH uses a quadratic dial taper (angle fraction = sqrt(ms / 1000)) so the
        short 0-200 ms range gets the most dial travel, matching the printed scale
        (0, 50, 100, 200, 350, 500, 750, 1000 ms).
      - two silver chrome photo toggle levers (Resources/toggle_lever.png):
        IN (up = ON/active, down = OFF/bypass) and AUTO DETECT (up = ON).
        They toggle ONLY on click: hovering never changes the lever angle, colour
        or adds a highlight.
      - the red jewel pilot lamp (lit while IN is active)
      - the AUTO DETECT green LED and the ACTIVE amber LED (lit while a duck
        window is reducing the volume; the ACTIVE LED holds ~130 ms and then fades
        out exponentially over ~300-400 ms instead of snapping off)
      - the amber analogue VU meter needle: calibrated 0 VU = -18 dBFS, 300 ms
        ballistics in the processor; the angle follows the measured printed tick
        curve of the VU dial (-20 .. +3 VU)
      - the digital GAIN REDUCTION / INPUT PEAK meter window below the VU:
        24-segment amber bar (0 .. 12 dB) with numeric reduction and peak dBFS
        read-outs (fed from the processor's lock-free atomics). The reduction
        display rises instantly, holds ~120 ms after the duck ends and then eases
        back to 0 dB smoothly.
      - the autograph (Resources/signature_dark.png) under the brand block.

    The editor is resizable with a locked aspect ratio (1280 : 427).
*/
class JasonParkPeakAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                                private juce::Timer
{
public:
    explicit JasonParkPeakAudioProcessorEditor (JasonParkPeakAudioProcessor&);
    ~JasonParkPeakAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    //==============================================================================
    /** Rotary knob: the photo knob is in the background image; this component only
        draws the red pointer at the angle that matches the current value. */
    class KnobSlider final : public juce::Slider
    {
    public:
        enum class Taper { Linear, Quadratic };

        KnobSlider (float valueMin, float valueMax, float angleAtMinDeg, float angleAtMaxDeg, Taper knobTaper);
        void paint (juce::Graphics&) override;

        // Dial taper: the proportion (0..1 along the pointer sweep) is the mapping
        // between value and pointer angle / mouse angle.
        double proportionOfLengthToValue (double proportion) override;
        double valueToProportionOfLength (double value) override;

    private:
        float vmin, vmax, angMin, angMax;
        Taper taper;
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KnobSlider)
    };

    /** Silver metal toggle switch: flips the photo lever up (active) or down (off).
        inActiveWhenToggleTrue == false  ->  lever is up while the Button's toggle
        state is FALSE (the IN switch drives the 'bypass' parameter).

        The switch changes ONLY on a click. Hover events are swallowed and the
        paint routine ignores the highlighted / down flags, so moving the mouse
        over the switch never moves it or changes its colour. */
    class ToggleSwitch final : public juce::Button
    {
    public:
        ToggleSwitch (juce::Image leverSprite, float restAngleDeg, bool activeWhenToggleTrue);
        void paintButton (juce::Graphics&, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
        void mouseEnter (const juce::MouseEvent&) override {}
        void mouseExit  (const juce::MouseEvent&) override {}
        void mouseMove  (const juce::MouseEvent&) override {}

    private:
        juce::Image lever;
        float restAngle;
        bool onWhenToggleTrue;
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ToggleSwitch)
    };

    //==============================================================================
    void timerCallback() override;
    void paintLamp (juce::Graphics&, bool lit) const;
    void paintLed (juce::Graphics&, juce::Point<float> centre, juce::Colour glow, float brightness) const;
    void paintVuNeedle (juce::Graphics&) const;
    void paintReductionMeter (juce::Graphics&) const;
    void repaintDesign (float x, float y, float w, float h);

    float designScale() const noexcept { return (float) getWidth() / (float) kDesignWidth; }
    float getVuDbCached() const noexcept { return vuDbCached; }

    //==============================================================================
    static constexpr int   kDesignWidth  = 1280;
    static constexpr int   kDesignHeight = 427;
    static constexpr float kSrcScale     = (float) kDesignWidth / 2048.0f;   // 0.625 design px per source px

    // Knob pointer geometry (design-grid pixels, identical to EQ-01)
    static constexpr float kKnobBox           = 112.0f;
    static constexpr float kPointerR1         = 16.9f;
    static constexpr float kPointerR2         = 43.8f;
    static constexpr float kPointerHalfBase   = 1.85f;
    static constexpr float kPointerHalfTip    = 1.05f;

    // Dial sweep: 135 deg (lower-left) ... 270 deg (up) ... 405 deg (lower-right)
    static constexpr float kDialMinDeg        = 135.0f;
    static constexpr float kDialMaxDeg        = 405.0f;

    // Knob centres (source px -> design px via kSrcScale)
    static constexpr float kThresholdX = 560.0f  * kSrcScale;   // 350.0
    static constexpr float kThresholdY = 218.0f  * kSrcScale;   // 136.25
    static constexpr float kWidthX     = 900.0f  * kSrcScale;   // 562.5
    static constexpr float kWidthY     = 218.0f  * kSrcScale;
    static constexpr float kVolumeX    = 1240.0f * kSrcScale;   // 775.0
    static constexpr float kVolumeY    = 218.0f  * kSrcScale;

    // Toggle switches (pivot centres, source px)
    static constexpr float kInToggleX    = 207.0f * kSrcScale;  // 129.375
    static constexpr float kInToggleY    = 478.0f * kSrcScale;  // 298.75
    static constexpr float kAutoToggleX  = 700.0f * kSrcScale;  // 437.5
    static constexpr float kAutoToggleY  = 478.0f * kSrcScale;
    static constexpr float kToggleBox    = 100.0f;              // square component around the pivot
    static constexpr float kToggleSide   = 152.0f * kSrcScale;  // 95.0 design px sprite
    static constexpr float kToggleRest   = -0.57f;              // lever rest angle (up)

    // Pilot lamp + LEDs (design px)
    static constexpr float kLampX       = 350.0f * kSrcScale;   // 218.75
    static constexpr float kLampY       = 478.0f * kSrcScale;
    static constexpr float kLampOuterR  =  33.0f * kSrcScale;
    static constexpr float kLampJewelR  =  24.0f * kSrcScale;
    static constexpr float kLedR        =  13.5f * kSrcScale;   // 8.4375
    static constexpr float kAutoLedX    = 802.0f * kSrcScale;   // 501.25
    static constexpr float kAutoLedY    = 478.0f * kSrcScale;   // 298.75
    static constexpr float kActiveLedX  = 1052.0f * kSrcScale;  // 657.5
    static constexpr float kActiveLedY  = 478.0f * kSrcScale;   // 298.75

    // Autograph (design px) — Resources/signature_dark.png (512 x 301)
    static constexpr float kSigX = 68.0f;
    static constexpr float kSigY = 138.0f;
    static constexpr float kSigW = 140.0f;
    static constexpr float kSigH = 140.0f * 301.0f / 512.0f;   // 82.30

    // Digital reduction / peak meter window below the VU (design px)
    static constexpr float kMeterX = 980.0f;
    static constexpr float kMeterY = 201.0f;
    static constexpr float kMeterW = 252.0f;
    static constexpr float kMeterH =  92.0f;
    static constexpr int   kMeterSegments = 24;                 // 0.5 dB per segment over 0 .. 12 dB
    static constexpr float kMeterMaxDb = 12.0f;

    // ACTIVE LED / GAIN REDUCTION soft-release ballistics
    static constexpr float kActiveLedHoldSec   = 0.13f;      // pause before the LED starts to fade
    static constexpr float kActiveLedFadeTau   = 0.07f;      // exponential fade-out time constant (~350-400 ms to dark)
    static constexpr float kReductionHoldSec   = 0.12f;      // pause before the bar starts to fall
    static constexpr float kReductionFallTau   = 0.09f;      // exponential fall time constant back to 0 dB

    // VU meter calibration (design-grid pixels / degrees clockwise from 12 o'clock) — same as EQ-01
    struct VuPoint { float vuDb; float angleDeg; float radius; };
    static constexpr VuPoint kVuCurve[]
    {
        { -20.0f, -62.00f, 133.06f },
        { -10.0f, -47.88f, 118.19f },
        {  -7.0f, -39.65f, 111.38f },
        {  -5.0f, -27.92f, 104.00f },
        {  -3.0f, -10.30f,  98.13f },
        {  -1.0f,   8.75f,  95.25f },
        {   0.0f,  25.52f,  98.13f },
        {   1.0f,  35.54f, 101.88f },
        {   3.0f,  52.26f, 112.13f }
    };
    static constexpr float kVuPivotX = 1795.0f * kSrcScale;   // 1121.875
    static constexpr float kVuPivotY =  252.0f * kSrcScale;   // 157.5
    static constexpr float kVuMinDb  = -20.0f;
    static constexpr float kVuMaxDb  =   3.0f;

    //==============================================================================
    JasonParkPeakAudioProcessor& processorRef;

    juce::Image backgroundImage, toggleLeverImage, signatureImage;

    std::unique_ptr<KnobSlider> thresholdKnob, widthKnob, volumeDownKnob;
    std::unique_ptr<ToggleSwitch> inSwitch, autoDetectSwitch;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> thresholdAttachment,
                                                                          widthAttachment,
                                                                          volumeDownAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> inSwitchAttachment,
                                                                          autoDetectSwitchAttachment;

    std::unique_ptr<juce::ComponentBoundsConstrainer> aspectConstrainer;

    // Cached live state (updated at 30 Hz)
    float  vuDbCached        = -60.0f;
    float  needleAngleDeg    = -62.0f;
    float  needleRadius      = 133.06f;
    bool   hasNeedle         = false;
    float  reductionCached   = 0.0f;   // smoothed value actually drawn by the meter
    float  peakDbCached      = -120.0f;
    bool   duckingCached     = false;
    bool   lastBypassState   = false;
    bool   lastAutoState     = false;

    // Smoothed ballistics for the ACTIVE LED and the GAIN REDUCTION display
    float  reductionDisplayed = 0.0f;  // 0 .. 12 dB, instant rise / hold / exponential fall
    float  reductionHold      = 0.0f;  // seconds of hold remaining before the fall starts
    float  activeLedLevel     = 0.0f;  // 0 .. 1 brightness of the ACTIVE LED
    float  activeLedHold      = 0.0f;  // seconds of hold remaining before the LED fades
    float  activeLedPainted   = 0.0f;  // last brightness repainted onto the faceplate
    double lastTimerMs        = 0.0;   // wall-clock stamp of the previous timer tick

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (JasonParkPeakAudioProcessorEditor)
};
