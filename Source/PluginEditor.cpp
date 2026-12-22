#include "PluginEditor.h"
#include "BinaryData.h"

#include <cmath>
#include <utility>

//==============================================================================
namespace
{
    inline float degToRad (float degrees) { return degrees * juce::MathConstants<float>::pi / 180.0f; }

    // pointer / needle reds (same palette as JasonPark EQ-01 Feelghood Edition)
    const juce::Colour kPointerBright  (0xffe8483a);
    const juce::Colour kPointerMain    (0xffc2201c);
    const juce::Colour kPointerDark    (0xff7c100e);

    const juce::Colour kNeedleBright   (0xffd9251d);
    const juce::Colour kNeedleMain     (0xffc02019);
    const juce::Colour kNeedleDark     (0xff9a1411);

    // LED colours
    const juce::Colour kAutoLedGreen   (0xff5cf04e);
    const juce::Colour kActiveLedAmber (0xffff9228);

    // reduction meter palette
    const juce::Colour kMeterCream     (0xffe4d6bb);
    const juce::Colour kMeterAmber     (0xffffbe5c);
    const juce::Colour kMeterAmberHot  (0xffff7c38);
    const juce::Colour kMeterUnlit     (0xff3a2d1c);

    inline juce::Font makeSansFont (float height)
    {
        return juce::Font (juce::FontOptions ("Arial", height, juce::Font::plain));
    }

    inline juce::Font makeMonoBoldFont (float height)
    {
        return juce::Font (juce::FontOptions ("Courier New", height, juce::Font::bold));
    }
}

//==============================================================================
// KnobSlider: draws the red pointer on the photo knob at the value's exact angle
//==============================================================================
JasonParkPeakAudioProcessorEditor::KnobSlider::KnobSlider (float valueMin, float valueMax,
                                                           float angleAtMinDeg, float angleAtMaxDeg,
                                                           Taper knobTaper)
    : juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox),
      vmin (valueMin), vmax (valueMax), angMin (angleAtMinDeg), angMax (angleAtMaxDeg), taper (knobTaper)
{
    // JUCE rotary angles are radians clockwise from 12 o'clock; our measured angle is
    // atan2-style (0 deg = +x / right, 90 deg = down), so add 90 degrees.
    setRotaryParameters (degToRad (angMin + 90.0f), degToRad (angMax + 90.0f), true);
    setMouseDragSensitivity (220);
    setWantsKeyboardFocus (false);
}

double JasonParkPeakAudioProcessorEditor::KnobSlider::proportionOfLengthToValue (double proportion)
{
    const double p = juce::jlimit (0.0, 1.0, proportion);
    if (taper == Taper::Quadratic)
        return (double) vmin + (double) (vmax - vmin) * p * p;
    return (double) vmin + (double) (vmax - vmin) * p;
}

double JasonParkPeakAudioProcessorEditor::KnobSlider::valueToProportionOfLength (double value)
{
    const double norm = juce::jlimit (0.0, 1.0, (value - (double) vmin) / (double) (vmax - vmin));
    if (taper == Taper::Quadratic)
        return std::sqrt (norm);
    return norm;
}

void JasonParkPeakAudioProcessorEditor::KnobSlider::paint (juce::Graphics& g)
{
    const float k = (float) getWidth() / kKnobBox;
    const auto centre = getLocalBounds().toFloat().getCentre();

    const float t   = (float) valueToProportionOfLength (getValue());
    const float ang = degToRad (angMin + (angMax - angMin) * t);
    const float dx  = std::cos (ang), dy = std::sin (ang);
    const float nx  = -dy, ny = dx;

    const auto pt = [&] (float radius, float side)
    {
        return juce::Point<float> (centre.x + (dx * radius + nx * side) * k,
                                   centre.y + (dy * radius + ny * side) * k);
    };

    const auto a = pt (kPointerR1,  kPointerHalfBase);
    const auto b = pt (kPointerR2,  kPointerHalfTip);
    const auto c = pt (kPointerR2, -kPointerHalfTip);
    const auto d = pt (kPointerR1, -kPointerHalfBase);

    const auto makePath = [&] (juce::Point<float> offset)
    {
        juce::Path p;
        p.startNewSubPath (a + offset);
        p.lineTo (b + offset);
        p.lineTo (c + offset);
        p.lineTo (d + offset);
        p.closeSubPath();
        p.addEllipse (juce::Rectangle<float> (2.0f * kPointerHalfTip * k, 2.0f * kPointerHalfTip * k).withCentre (b + offset));
        p.addEllipse (juce::Rectangle<float> (2.0f * kPointerHalfBase * k, 2.0f * kPointerHalfBase * k).withCentre (a + offset));
        return p;
    };

    // soft cast shadow onto the brushed cap
    g.setColour (juce::Colours::black.withAlpha (0.28f));
    g.fillPath (makePath ({ 1.15f * k, 1.35f * k }));

    // tapered red pointer
    {
        juce::ColourGradient grad (kPointerBright, a.x, a.y, kPointerDark, b.x, b.y, false);
        grad.addColour (0.30, kPointerMain);
        g.setGradientFill (grad);
        g.fillPath (makePath ({ 0.0f, 0.0f }));
    }

    // specular edge along the upper-left side
    g.setColour (juce::Colours::white.withAlpha (0.30f));
    g.drawLine ({ pt (kPointerR1 + 1.5f, kPointerHalfBase * 0.35f), pt (kPointerR2 - 1.5f, kPointerHalfTip * 0.30f) }, 0.55f * k);
}

//==============================================================================
// ToggleSwitch: photo lever flipped up for ON / active and down for OFF
//==============================================================================
JasonParkPeakAudioProcessorEditor::ToggleSwitch::ToggleSwitch (juce::Image leverSprite, float restAngleDeg,
                                                               bool activeWhenToggleTrue)
    : juce::Button (activeWhenToggleTrue ? "AUTO DETECT" : "IN"),
      lever (std::move (leverSprite)),
      restAngle (restAngleDeg),
      onWhenToggleTrue (activeWhenToggleTrue)
{
    setClickingTogglesState (true);
    setWantsKeyboardFocus (false);
}

void JasonParkPeakAudioProcessorEditor::ToggleSwitch::paintButton (juce::Graphics& g, bool, bool)
{
    if (lever.isNull())
        return;

    // The highlighted / down flags are deliberately ignored: hover and mouse-press
    // states must not move the lever, change its colour or add any highlight. The
    // lever is drawn identically for every mouse state and flips only when the
    // Button's toggle state changes (i.e. on a click).

    // Component bounds: 100 x 100 design px centred on the lever pivot.
    const float k = (float) getWidth() / kToggleBox;
    const auto centre = getLocalBounds().toFloat().getCentre();
    const bool active = onWhenToggleTrue ? getToggleState() : ! getToggleState();
    const float rot = degToRad (restAngle + (active ? 0.0f : 180.0f));

    const float side = kToggleSide * k;
    const auto transform = juce::AffineTransform::translation (-lever.getWidth() * 0.5f, -lever.getHeight() * 0.5f)
                               .scaled (side / (float) lever.getWidth())
                               .rotated (rot)
                               .translated (centre.x, centre.y);

    g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
    g.drawImageTransformed (lever, transform, false);
}

//==============================================================================
// Editor
//==============================================================================
JasonParkPeakAudioProcessorEditor::JasonParkPeakAudioProcessorEditor (JasonParkPeakAudioProcessor& p)
    : juce::AudioProcessorEditor (&p),
      processorRef (p)
{
    backgroundImage   = juce::ImageCache::getFromMemory (BinaryData::panel_bg_png,        BinaryData::panel_bg_pngSize);
    toggleLeverImage  = juce::ImageCache::getFromMemory (BinaryData::toggle_lever_png,    BinaryData::toggle_lever_pngSize);
    signatureImage    = juce::ImageCache::getFromMemory (BinaryData::signature_dark_png,  BinaryData::signature_dark_pngSize);

    // ---- three rotary knobs --------------------------------------------------------------
    // THRESHOLD: -24 .. 0 dBFS, linear dial
    thresholdKnob  = std::make_unique<KnobSlider> (-24.0f, 0.0f, kDialMinDeg, kDialMaxDeg, KnobSlider::Taper::Linear);
    // WIDTH: 0 .. 1000 ms, quadratic dial taper (angle fraction = sqrt(ms / 1000))
    widthKnob      = std::make_unique<KnobSlider> (0.0f, 1000.0f, kDialMinDeg, kDialMaxDeg, KnobSlider::Taper::Quadratic);
    // VOLUME DOWN: 0 .. 12 dB, linear dial
    volumeDownKnob = std::make_unique<KnobSlider> (0.0f, 12.0f, kDialMinDeg, kDialMaxDeg, KnobSlider::Taper::Linear);

    thresholdKnob ->setDoubleClickReturnValue (true,  -9.0);
    widthKnob     ->setDoubleClickReturnValue (true, 150.0);
    volumeDownKnob->setDoubleClickReturnValue (true,   6.0);

    for (auto* knob : { thresholdKnob.get(), widthKnob.get(), volumeDownKnob.get() })
        addAndMakeVisible (*knob);

    // ---- toggles -------------------------------------------------------------------------
    // IN: drives the 'bypass' parameter — lever up while bypass is FALSE (active)
    inSwitch = std::make_unique<ToggleSwitch> (toggleLeverImage, kToggleRest, false);
    addAndMakeVisible (*inSwitch);

    // AUTO DETECT: drives the 'autoDetect' parameter — lever up while autoDetect is TRUE
    autoDetectSwitch = std::make_unique<ToggleSwitch> (toggleLeverImage, kToggleRest, true);
    addAndMakeVisible (*autoDetectSwitch);

    // ---- parameter attachments -----------------------------------------------------------
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;

    thresholdAttachment  = std::make_unique<SliderAttachment> (processorRef.apvts, JasonParkPeakAudioProcessor::paramThreshold,  *thresholdKnob);
    widthAttachment      = std::make_unique<SliderAttachment> (processorRef.apvts, JasonParkPeakAudioProcessor::paramWidth,      *widthKnob);
    volumeDownAttachment = std::make_unique<SliderAttachment> (processorRef.apvts, JasonParkPeakAudioProcessor::paramVolumeDown, *volumeDownKnob);
    inSwitchAttachment   = std::make_unique<ButtonAttachment> (processorRef.apvts, JasonParkPeakAudioProcessor::paramBypass,     *inSwitch);
    autoDetectSwitchAttachment = std::make_unique<ButtonAttachment> (processorRef.apvts, JasonParkPeakAudioProcessor::paramAutoDetect, *autoDetectSwitch);

    if (auto* bypassValue = processorRef.apvts.getRawParameterValue (JasonParkPeakAudioProcessor::paramBypass))
        lastBypassState = bypassValue->load() > 0.5f;
    if (auto* autoValue = processorRef.apvts.getRawParameterValue (JasonParkPeakAudioProcessor::paramAutoDetect))
        lastAutoState = autoValue->load() > 0.5f;

    // ---- resizable with locked 1280 : 427 aspect (the retouched photo's proportions) ------
    aspectConstrainer = std::make_unique<juce::ComponentBoundsConstrainer>();
    aspectConstrainer->setFixedAspectRatio ((double) kDesignWidth / (double) kDesignHeight);
    setConstrainer (aspectConstrainer.get());
    setResizable (true, true);
    setResizeLimits (768, 256, 2560, 854);

    setOpaque (true);
    setSize (kDesignWidth, kDesignHeight);

    startTimerHz (30);
}

JasonParkPeakAudioProcessorEditor::~JasonParkPeakAudioProcessorEditor()
{
    stopTimer();
    setConstrainer (nullptr);
}

//==============================================================================
void JasonParkPeakAudioProcessorEditor::repaintDesign (float x, float y, float w, float h)
{
    const float sc = designScale();
    repaint (juce::Rectangle<int> (juce::roundToInt (x * sc), juce::roundToInt (y * sc),
                                   juce::roundToInt (w * sc), juce::roundToInt (h * sc)).expanded (2));
}

void JasonParkPeakAudioProcessorEditor::timerCallback()
{
    const bool firstTick = ! hasNeedle;

    // ---- frame delta (seconds) for the LED / reduction metre ballistics ---------------------
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    const float dt = (firstTick || lastTimerMs <= 0.0)
                         ? 0.0f
                         : juce::jlimit (0.0f, 0.1f, (float) ((nowMs - lastTimerMs) * 0.001));
    lastTimerMs = nowMs;

    // ---- VU meter needle: interpolate the measured tick table at the processor's VU value ----
    const float vu = juce::jlimit (kVuMinDb, kVuMaxDb, processorRef.getVuDb());
    constexpr int numPoints = (int) (sizeof (kVuCurve) / sizeof (VuPoint));

    float ang    = kVuCurve[0].angleDeg;
    float radius = kVuCurve[0].radius;

    if (vu >= kVuCurve[numPoints - 1].vuDb)
    {
        ang    = kVuCurve[numPoints - 1].angleDeg;
        radius = kVuCurve[numPoints - 1].radius;
    }
    else
    {
        for (int i = 0; i < numPoints - 1; ++i)
        {
            if (vu <= kVuCurve[i + 1].vuDb)
            {
                const float span = kVuCurve[i + 1].vuDb - kVuCurve[i].vuDb;
                const float t    = (span > 0.0f) ? (vu - kVuCurve[i].vuDb) / span : 0.0f;
                ang    = kVuCurve[i].angleDeg + (kVuCurve[i + 1].angleDeg - kVuCurve[i].angleDeg) * t;
                radius = kVuCurve[i].radius   + (kVuCurve[i + 1].radius   - kVuCurve[i].radius)   * t;
                break;
            }
        }
    }

    if (firstTick || std::abs (ang - needleAngleDeg) > 0.06f || std::abs (radius - needleRadius) > 0.05f)
    {
        needleAngleDeg = ang;
        needleRadius   = radius;
        vuDbCached     = vu;
        repaintDesign (985.0f, 35.0f, 245.0f, 150.0f);    // VU glass window
    }

    // ---- pilot lamp + IN lever follow the bypass parameter ----------------------------------
    bool bypassed = lastBypassState;
    if (auto* bypassValue = processorRef.apvts.getRawParameterValue (JasonParkPeakAudioProcessor::paramBypass))
        bypassed = bypassValue->load() > 0.5f;

    if (bypassed != lastBypassState)
    {
        lastBypassState = bypassed;
        repaintDesign (kLampX - 60.0f, kLampY - 60.0f, 120.0f, 120.0f);
        if (inSwitch != nullptr)
            inSwitch->repaint();
    }

    // ---- AUTO DETECT green LED follows the autoDetect parameter ----------------------------
    bool autoOn = lastAutoState;
    if (auto* autoValue = processorRef.apvts.getRawParameterValue (JasonParkPeakAudioProcessor::paramAutoDetect))
        autoOn = autoValue->load() > 0.5f;

    if (autoOn != lastAutoState)
    {
        lastAutoState = autoOn;
        repaintDesign (kAutoLedX - 28.0f, kAutoLedY - 28.0f, 56.0f, 56.0f);
        if (autoDetectSwitch != nullptr)
            autoDetectSwitch->repaint();
    }

    // ---- reduction meter + ACTIVE LED with soft, delayed ballistics -------------------------
    const float red    = juce::jlimit (0.0f, kMeterMaxDb, processorRef.getGainReductionDb());
    const float peakDb = processorRef.getPeakDbfs();
    const bool  ducking = processorRef.isDucking();
    const bool  active  = ducking || red > 0.05f;

    // ACTIVE LED: snaps to full brightness the moment ducking starts. When ducking
    // ends it holds for ~130 ms and then fades out exponentially (time constant
    // 70 ms -> smoothly dark after ~350-400 ms) instead of snapping off.
    if (active)
    {
        activeLedLevel = 1.0f;
        activeLedHold  = kActiveLedHoldSec;
    }
    else if (activeLedLevel > 0.0f)
    {
        if (activeLedHold > 0.0f)
        {
            activeLedHold = juce::jmax (0.0f, activeLedHold - dt);
        }
        else
        {
            activeLedLevel *= std::exp (-dt / kActiveLedFadeTau);
            if (activeLedLevel < 0.004f)
                activeLedLevel = 0.0f;
        }
    }

    // GAIN REDUCTION read-out: rises instantly to every new peak, then when the
    // reduction drops it holds ~120 ms and eases back exponentially to 0 dB.
    if (red >= reductionDisplayed)
    {
        reductionDisplayed = red;
        reductionHold      = kReductionHoldSec;
    }
    else if (reductionDisplayed > 0.0f)
    {
        if (reductionHold > 0.0f)
        {
            reductionHold = juce::jmax (0.0f, reductionHold - dt);
        }
        else
        {
            const float coeff = 1.0f - std::exp (-dt / kReductionFallTau);
            reductionDisplayed += (red - reductionDisplayed) * coeff;
            if (std::abs (reductionDisplayed - red) < 0.004f)
                reductionDisplayed = red;
        }
    }
    else
    {
        reductionDisplayed = red;
    }

    if (firstTick || std::abs (reductionDisplayed - reductionCached) > 0.004f
        || std::abs (peakDb - peakDbCached) > 0.05f || ducking != duckingCached)
    {
        reductionCached = reductionDisplayed;
        peakDbCached    = peakDb;
        duckingCached   = ducking;
        repaintDesign (kMeterX - 8.0f, kMeterY - 8.0f, kMeterW + 16.0f, kMeterH + 16.0f);
    }

    if (firstTick || std::abs (activeLedLevel - activeLedPainted) > 0.003f)
    {
        activeLedPainted = activeLedLevel;
        repaintDesign (kActiveLedX - 28.0f, kActiveLedY - 28.0f, 56.0f, 56.0f);
    }

    hasNeedle = true;
}

//==============================================================================
void JasonParkPeakAudioProcessorEditor::resized()
{
    const float sc = designScale();

    auto placeBox = [sc] (juce::Component& comp, float designCentreX, float designCentreY, float designW, float designH)
    {
        comp.setBounds (juce::roundToInt ((designCentreX - designW * 0.5f) * sc),
                        juce::roundToInt ((designCentreY - designH * 0.5f) * sc),
                        juce::roundToInt (designW * sc),
                        juce::roundToInt (designH * sc));
    };

    placeBox (*thresholdKnob,  kThresholdX, kThresholdY, kKnobBox, kKnobBox);
    placeBox (*widthKnob,      kWidthX,     kWidthY,     kKnobBox, kKnobBox);
    placeBox (*volumeDownKnob, kVolumeX,    kVolumeY,    kKnobBox, kKnobBox);

    placeBox (*inSwitch,         kInToggleX,   kInToggleY,   kToggleBox, kToggleBox);
    placeBox (*autoDetectSwitch, kAutoToggleX, kAutoToggleY, kToggleBox, kToggleBox);
}

//==============================================================================
void JasonParkPeakAudioProcessorEditor::paint (juce::Graphics& g)
{
    const float sc = designScale();

    juce::Graphics::ScopedSaveState saved (g);
    g.addTransform (juce::AffineTransform::scale (sc));

    // retouched photographic faceplate (2048 x 683 px -> 1280 x 427 design grid)
    g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
    g.drawImage (backgroundImage, 0, 0, kDesignWidth, kDesignHeight,
                 0, 0, backgroundImage.getWidth(), backgroundImage.getHeight());

    // autograph under the brand block (Resources/signature_dark.png)
    if (! signatureImage.isNull())
        g.drawImage (signatureImage, juce::Rectangle<float> (kSigX, kSigY, kSigW, kSigH),
                     juce::RectanglePlacement::stretchToFit, false);

    bool bypassed = lastBypassState;
    bool autoOn   = lastAutoState;
    if (auto* bypassValue = processorRef.apvts.getRawParameterValue (JasonParkPeakAudioProcessor::paramBypass))
        bypassed = bypassValue->load() > 0.5f;
    if (auto* autoValue = processorRef.apvts.getRawParameterValue (JasonParkPeakAudioProcessor::paramAutoDetect))
        autoOn = autoValue->load() > 0.5f;

    paintLamp (g, ! bypassed);
    paintVuNeedle (g);
    paintReductionMeter (g);

    paintLed (g, { kAutoLedX, kAutoLedY }, kAutoLedGreen, autoOn ? 1.0f : 0.0f);
    paintLed (g, { kActiveLedX, kActiveLedY }, kActiveLedAmber, activeLedLevel);
}

//==============================================================================
void JasonParkPeakAudioProcessorEditor::paintLamp (juce::Graphics& g, bool lit) const
{
    const juce::Point<float> c (kLampX, kLampY);
    const float R  = kLampOuterR;    // chrome bezel outer radius
    const float rj = kLampJewelR;    // red glass jewel radius

    // ---- warm glow spilling onto the brushed gold while the unit is on ----------------------
    if (lit)
    {
        const float gr = R * 2.75f;
        juce::ColourGradient glow (juce::Colour (0x9aff5a34), c.x, c.y, juce::Colour (0x00ff5a34), c.x + gr, c.y, true);
        glow.addColour (0.30, juce::Colour (0x66ff5a34));
        glow.addColour (0.62, juce::Colour (0x26ff6a40));
        g.setGradientFill (glow);
        g.fillEllipse (juce::Rectangle<float> (2.0f * gr, 2.0f * gr).withCentre (c));
    }

    // ---- cast shadow + chrome bezel ring ----------------------------------------------------
    g.setColour (juce::Colours::black.withAlpha (0.38f));
    g.fillEllipse (juce::Rectangle<float> (2.0f * (R + 1.0f), 2.0f * (R + 1.0f)).withCentre ({ c.x + 1.0f, c.y + 1.7f }));

    {
        juce::ColourGradient bez (juce::Colour (0xfff4efe4), c.x - R * 0.55f, c.y - R * 0.65f,
                                  juce::Colour (0xff4f483f), c.x + R * 0.55f, c.y + R * 0.65f, false);
        bez.addColour (0.45, juce::Colour (0xffa69d8d));
        g.setGradientFill (bez);
        g.fillEllipse (juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (c));
        g.setColour (juce::Colours::black.withAlpha (0.80f));
        g.drawEllipse (juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (c), 0.8f);

        // dark seat around the jewel
        g.setColour (juce::Colours::black.withAlpha (0.78f));
        g.fillEllipse (juce::Rectangle<float> (2.0f * (rj + 0.9f), 2.0f * (rj + 0.9f)).withCentre (c));
    }

    // ---- jewel glass -------------------------------------------------------------------------
    {
        juce::ColourGradient jewel (lit ? juce::Colour (0xffffe4d0) : juce::Colour (0xff7c423d),
                                    c.x - rj * 0.32f, c.y - rj * 0.36f,
                                    lit ? juce::Colour (0xff5a0706) : juce::Colour (0xff100404),
                                    c.x + rj * 0.62f, c.y + rj * 0.70f, true);
        if (lit)
        {
            jewel.addColour (0.16, juce::Colour (0xffff7e58));
            jewel.addColour (0.42, juce::Colour (0xffe3271d));
            jewel.addColour (0.78, juce::Colour (0xff8c0f0c));
        }
        else
        {
            jewel.addColour (0.30, juce::Colour (0xff4a1c1a));
            jewel.addColour (0.68, juce::Colour (0xff280c0c));
        }

        g.setGradientFill (jewel);
        g.fillEllipse (juce::Rectangle<float> (2.0f * rj, 2.0f * rj).withCentre (c));

        if (lit)
        {
            // warm hot core
            g.setColour (juce::Colour (0xfff8ad6c).withAlpha (0.75f));
            g.fillEllipse (juce::Rectangle<float> (rj * 0.72f, rj * 0.62f).withCentre ({ c.x - rj * 0.10f, c.y - rj * 0.04f }));
        }

        // glass reflections (present in both states; brighter when lit)
        g.setColour (juce::Colours::white.withAlpha (lit ? 0.72f : 0.30f));
        g.fillEllipse (juce::Rectangle<float> (rj * 0.95f, rj * 0.58f).withCentre ({ c.x - rj * 0.34f, c.y - rj * 0.40f }));
        g.setColour (juce::Colours::white.withAlpha (lit ? 0.32f : 0.15f));
        g.fillEllipse (juce::Rectangle<float> (rj * 0.42f, rj * 0.26f).withCentre ({ c.x - rj * 0.18f, c.y - rj * 0.58f }));

        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.drawEllipse (juce::Rectangle<float> (2.0f * rj, 2.0f * rj).withCentre (c), 0.7f);
    }
}

//==============================================================================
// brightness: 0 = unlit glass, 1 = fully lit lens. Intermediate values cross-fade
// the lit lens / halo over the dark glass so the ACTIVE LED can fade smoothly.
void JasonParkPeakAudioProcessorEditor::paintLed (juce::Graphics& g, juce::Point<float> c, juce::Colour glow, float brightness) const
{
    const float R = kLedR;
    const float level = juce::jlimit (0.0f, 1.0f, brightness);

    // glow spilling onto the brushed gold while lit (scaled with the LED level)
    if (level > 0.001f)
    {
        const float gr = R * 3.6f;
        juce::ColourGradient halo (glow.withAlpha (0.60f * level), c.x, c.y, glow.withAlpha (0.0f), c.x + gr, c.y, true);
        halo.addColour (0.32, glow.withAlpha (0.28f * level));
        halo.addColour (0.64, glow.withAlpha (0.08f * level));
        g.setGradientFill (halo);
        g.fillEllipse (juce::Rectangle<float> (2.0f * gr, 2.0f * gr).withCentre (c));
    }

    // cast shadow + chrome bezel
    g.setColour (juce::Colours::black.withAlpha (0.42f));
    g.fillEllipse (juce::Rectangle<float> (2.0f * (R + 2.2f), 2.0f * (R + 2.2f)).withCentre ({ c.x + 0.6f, c.y + 1.0f }));

    {
        juce::ColourGradient bez (juce::Colour (0xfff0eadf), c.x - R * 0.6f, c.y - R * 0.7f,
                                  juce::Colour (0xff4a433a), c.x + R * 0.6f, c.y + R * 0.7f, false);
        bez.addColour (0.45, juce::Colour (0xffa49b8b));
        g.setGradientFill (bez);
        g.fillEllipse (juce::Rectangle<float> (2.0f * (R + 1.5f), 2.0f * (R + 1.5f)).withCentre (c));
        g.setColour (juce::Colours::black.withAlpha (0.85f));
        g.drawEllipse (juce::Rectangle<float> (2.0f * (R + 1.5f), 2.0f * (R + 1.5f)).withCentre (c), 0.6f);

        // dark seat around the lens
        g.setColour (juce::Colours::black.withAlpha (0.85f));
        g.fillEllipse (juce::Rectangle<float> (2.0f * (R + 0.3f), 2.0f * (R + 0.3f)).withCentre (c));
    }

    // lens: dark glass first, then the lit lens composited on top at `level`
    {
        juce::ColourGradient darkLens (glow.withMultipliedBrightness (0.28f).withAlpha (0.92f),
                                       c.x - R * 0.30f, c.y - R * 0.35f,
                                       juce::Colour (0xff0c0a08), c.x + R * 0.60f, c.y + R * 0.65f, true);
        g.setGradientFill (darkLens);
        g.fillEllipse (juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (c));

        if (level > 0.001f)
        {
            juce::Graphics::ScopedSaveState dimmed (g);
            g.setOpacity (level);

            juce::ColourGradient lens (juce::Colour (0xffffffe6), c.x - R * 0.35f, c.y - R * 0.40f,
                                       glow.darker (0.72f), c.x + R * 0.65f, c.y + R * 0.70f, true);
            lens.addColour (0.35, glow.brighter (0.30f));
            g.setGradientFill (lens);
            g.fillEllipse (juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (c));
        }

        // glass highlight
        g.setColour (juce::Colours::white.withAlpha (0.22f + 0.43f * level));
        g.fillEllipse (juce::Rectangle<float> (R * 0.85f, R * 0.50f).withCentre ({ c.x - R * 0.32f, c.y - R * 0.36f }));

        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.drawEllipse (juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (c), 0.5f);
    }
}

//==============================================================================
void JasonParkPeakAudioProcessorEditor::paintVuNeedle (juce::Graphics& g) const
{
    const juce::Point<float> pivot (kVuPivotX, kVuPivotY);
    const float rad = degToRad (needleAngleDeg);
    const juce::Point<float> dir (std::sin (rad), -std::cos (rad));   // clockwise from 12 o'clock
    const juce::Point<float> nrm (-dir.y, dir.x);

    const juce::Point<float> base = pivot + dir * 1.5f;
    const juce::Point<float> tip  = pivot + dir * needleRadius;

    const float wBase = 1.55f;
    const float wTip  = 0.95f;

    const auto makePath = [&] (juce::Point<float> offset)
    {
        juce::Path p;
        p.startNewSubPath (base + nrm * wBase + offset);
        p.lineTo (tip + nrm * wTip + offset);
        p.lineTo (tip - nrm * wTip + offset);
        p.lineTo (base - nrm * wBase + offset);
        p.closeSubPath();
        p.addEllipse (juce::Rectangle<float> (2.0f * wTip, 2.0f * wTip).withCentre (tip + offset));
        p.addEllipse (juce::Rectangle<float> (2.0f * wBase, 2.0f * wBase).withCentre (base + offset));
        return p;
    };

    // soft shadow falling to the lower right of the needle
    g.setColour (juce::Colours::black.withAlpha (0.22f));
    g.fillPath (makePath ({ 2.0f, 1.5f }));

    // tapered red needle
    {
        juce::ColourGradient grad (kNeedleBright, base.x, base.y, kNeedleDark, tip.x, tip.y, false);
        grad.addColour (0.45, kNeedleMain);
        g.setGradientFill (grad);
        g.fillPath (makePath ({ 0.0f, 0.0f }));
    }

    // specular edge along the upper-left side of the needle
    g.setColour (juce::Colour (0xffff9278).withAlpha (0.55f));
    g.drawLine (juce::Line<float> (base + nrm * (wBase * 0.35f) + dir * 4.0f,
                                   tip  + nrm * (wTip  * 0.30f) - dir * 2.0f), 0.55f);
}

//==============================================================================
void JasonParkPeakAudioProcessorEditor::paintReductionMeter (juce::Graphics& g) const
{
    const float bx = kMeterX, by = kMeterY, bw = kMeterW, bh = kMeterH;

    // ---- dark metal bezel (antique bronze-champagne gold, EQ-01 Gold Edition family) + smoked glass window ---
    g.setColour (juce::Colours::black.withAlpha (0.42f));
    g.fillRoundedRectangle (bx - 3.2f, by - 2.2f, bw + 6.4f, bh + 6.8f, 7.0f);

    {
        juce::ColourGradient bezel (juce::Colour (0xffecdbb4), bx - 4.0f, by - 4.0f,
                                    juce::Colour (0xff4c391c), bx + bw + 4.0f, by + bh + 4.0f, false);
        bezel.addColour (0.42, juce::Colour (0xffb19866));
        bezel.addColour (0.72, juce::Colour (0xff7a623a));
        g.setGradientFill (bezel);
        g.fillRoundedRectangle (bx - 3.0f, by - 3.0f, bw + 6.0f, bh + 6.0f, 6.5f);
        g.setColour (juce::Colours::black.withAlpha (0.85f));
        g.drawRoundedRectangle (bx - 3.0f, by - 3.0f, bw + 6.0f, bh + 6.0f, 6.5f, 0.8f);
    }

    {
        juce::ColourGradient glass (juce::Colour (0xff2e261d), bx, by,
                                    juce::Colour (0xff0e0c0a), bx + bw, by + bh, false);
        glass.addColour (0.45, juce::Colour (0xff1d1813));
        g.setGradientFill (glass);
        g.fillRoundedRectangle (bx, by, bw, bh, 5.0f);
        g.setColour (juce::Colours::black.withAlpha (0.9f));
        g.drawRoundedRectangle (bx, by, bw, bh, 5.0f, 0.8f);
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawHorizontalLine (juce::roundToInt (by + 1.2f), bx + 3.0f, bx + bw - 3.0f);
    }

    const float red  = juce::jlimit (0.0f, kMeterMaxDb, reductionCached);
    const float peak = juce::jlimit (-60.0f, 9.9f, peakDbCached);

    // ---- row 1: GAIN REDUCTION + numeric read-out ---------------------------------------------
    g.setFont (makeSansFont (8.6f));
    g.setColour (kMeterCream.withAlpha (0.86f));
    g.drawText ("GAIN REDUCTION", juce::Rectangle<float> (bx + 12.0f, by + 3.0f, 132.0f, 21.0f),
                juce::Justification::centredLeft, false);

    {
        const juce::String redText = (red > 0.05f ? "-" : "") + juce::String (red, 1) + " dB";
        g.setFont (makeMonoBoldFont (14.5f));
        g.setColour (red > 0.05f ? kMeterAmber : kMeterCream.withAlpha (0.55f));
        g.drawText (redText, juce::Rectangle<float> (bx + bw - 110.0f, by + 1.0f, 98.0f, 25.0f),
                    juce::Justification::centredRight, false);
    }

    // ---- 24-segment amber bar (0 .. 12 dB, 0.5 dB per segment) ---------------------------------
    {
        const float barX = bx + 12.0f, barW = bw - 24.0f, barY = by + 27.0f, barH = 11.0f;
        const float gap  = 1.5f;
        const float segW = (barW - gap * (float) (kMeterSegments - 1)) / (float) kMeterSegments;

        int litCount = juce::roundToInt (juce::jlimit (0.0f, 1.0f, red / kMeterMaxDb) * (float) kMeterSegments);
        if (red > 0.05f && litCount == 0)
            litCount = 1;

        for (int i = 0; i < kMeterSegments; ++i)
        {
            const float x = barX + (float) i * (segW + gap);
            const auto area = juce::Rectangle<float> (x, barY, segW, barH);
            const float frac = (float) i / (float) (kMeterSegments - 1);

            if (i < litCount)
            {
                const juce::Colour litCol = kMeterAmber.interpolatedWith (kMeterAmberHot, frac * frac);
                g.setColour (litCol.withAlpha (0.22f));
                g.fillRoundedRectangle (area.expanded (1.3f), 2.2f);
                g.setColour (litCol);
                g.fillRoundedRectangle (area, 1.4f);
            }
            else
            {
                g.setColour (kMeterUnlit.withAlpha (0.92f));
                g.fillRoundedRectangle (area, 1.4f);
                g.setColour (juce::Colours::black.withAlpha (0.35f));
                g.drawRoundedRectangle (area, 1.4f, 0.4f);
            }
        }

        // scale ticks + numbers 0, 2, 4, 6, 8, 10, 12 dB
        g.setFont (makeSansFont (7.4f));
        const int scaleDb[] = { 0, 2, 4, 6, 8, 10, 12 };
        for (int sv : scaleDb)
        {
            const float f  = (float) sv / kMeterMaxDb;
            const float tx = barX + f * barW;

            g.setColour (kMeterCream.withAlpha (0.55f));
            g.drawLine (tx, barY + barH + 0.8f, tx, barY + barH + 3.0f, 0.7f);

            g.setColour (kMeterCream.withAlpha (0.80f));
            if (sv == 0)
                g.drawText ("0", juce::Rectangle<float> (barX - 1.0f, by + 40.5f, 16.0f, 11.0f), juce::Justification::centredLeft, false);
            else if (sv == 12)
                g.drawText ("12", juce::Rectangle<float> (barX + barW - 17.0f, by + 40.5f, 18.0f, 11.0f), juce::Justification::centredRight, false);
            else
                g.drawText (juce::String (sv), juce::Rectangle<float> (tx - 10.0f, by + 40.5f, 20.0f, 11.0f), juce::Justification::centred, false);
        }
    }

    // ---- divider -------------------------------------------------------------------------------
    g.setColour (juce::Colour (0xff8c7456).withAlpha (0.48f));
    g.drawLine (bx + 12.0f, by + 55.5f, bx + bw - 12.0f, by + 55.5f, 0.7f);

    // ---- row 2: INPUT PEAK + numeric read-out ---------------------------------------------------
    g.setFont (makeSansFont (8.6f));
    g.setColour (kMeterCream.withAlpha (0.86f));
    g.drawText ("INPUT PEAK", juce::Rectangle<float> (bx + 12.0f, by + 56.5f, 120.0f, 21.0f),
                juce::Justification::centredLeft, false);

    {
        const juce::String peakText = (peak > -99.0f ? juce::String (peak, 1) : juce::String ("-inf")) + " dBFS";
        g.setFont (makeMonoBoldFont (12.5f));
        g.setColour (kMeterAmber.withAlpha (0.95f));
        g.drawText (peakText, juce::Rectangle<float> (bx + bw - 140.0f, by + 57.0f, 128.0f, 20.0f),
                    juce::Justification::centredRight, false);
    }
}
