#include "PluginEditor.h"

static const juce::Colour kBg      (0xff16181d);
static const juce::Colour kCard    (0xff22252c);
static const juce::Colour kText    (0xffe8e8ea);
static const juce::Colour kMuted   (0xff9a9ea8);
static const juce::Colour kTeal    (0xff2ec4b6);
static const juce::Colour kAmber   (0xfff0a832);
static const juce::Colour kRed     (0xffe4572e);
static const juce::Colour kGreen   (0xff4caf7d);

void VocalDoctorAudioProcessorEditor::WaveformComponent::paint (juce::Graphics& g)
{
    g.fillAll (kCard);
    if (wave.empty())
    {
        g.setColour (kMuted);
        g.setFont (13.0f);
        g.drawText ("Press Analyze Vocal, then sing or speak — the waveform appears here, with loud problem spots highlighted.",
                    getLocalBounds().reduced (12), juce::Justification::centred, true);
        return;
    }
    g.setColour (juce::Colour (0x55e4572e));
    for (auto& r : flagged)
    {
        const int x0 = (int) (r.first * (float) getWidth());
        const int x1 = (int) (r.second * (float) getWidth());
        g.fillRect (x0, 0, juce::jmax (2, x1 - x0), getHeight());
    }
    g.setColour (kTeal);
    const int midY = getHeight() / 2;
    const float xStep = (float) getWidth() / (float) wave.size();
    for (size_t i = 0; i < wave.size(); ++i)
    {
        const float h = wave[i] * (float) (midY - 4);
        const int x = (int) ((float) i * xStep);
        g.drawLine ((float) x, (float) midY - h, (float) x, (float) midY + h, 1.0f);
    }
    g.setColour (juce::Colour (0x44ffffff));
    g.drawLine (0.0f, (float) midY, (float) getWidth(), (float) midY, 1.0f);
}

void VocalDoctorAudioProcessorEditor::SpectrumComponent::paint (juce::Graphics& g)
{
    using P = VocalDoctorAudioProcessor;
    g.fillAll (kCard);
    if (measuredDb.size() != 10)
    {
        g.setColour (kMuted);
        g.setFont (13.0f);
        g.drawText ("Spectrum vs target appears after analysis.",
                    getLocalBounds().reduced (12), juce::Justification::centred, true);
        return;
    }
    const int W = getWidth(), H = getHeight();
    const float dbTop = 6.0f, dbBottom = -30.0f;
    auto yFor = [&] (float db) { return (float) H - (db - dbBottom) / (dbTop - dbBottom) * (float) H; };
    const float barW = (float) W / 10.0f;
    for (int b = 0; b < 10; ++b)
    {
        const float db = juce::jlimit (dbBottom, dbTop, measuredDb[(size_t) b]);
        const float y = yFor (db);
        g.setColour (kTeal);
        g.fillRect ((float) b * barW + 2.0f, y, barW - 4.0f, (float) H - y);
        // Target marker (amber line) for this band.
        const float ty = yFor (P::targetCurveDb[b]);
        g.setColour (kAmber);
        g.drawLine ((float) b * barW + 2.0f, ty, (float) (b + 1) * barW - 2.0f, ty, 2.0f);
        g.setColour (kMuted);
        g.setFont (9.0f);
        juce::String freq = P::spectrumBandFreqs[b] >= 1000
            ? juce::String (P::spectrumBandFreqs[b] / 1000.0f, 0) + "k"
            : juce::String ((int) P::spectrumBandFreqs[b]);
        g.drawText (freq, (int) ((float) b * barW), H - 12, (int) barW, 12, juce::Justification::centred);
    }
}

VocalDoctorAudioProcessorEditor::VocalDoctorAudioProcessorEditor (VocalDoctorAudioProcessor& p)
    : AudioProcessorEditor (p), audioProcessor (p)
{
    setSize (920, 880);

    analyzeButton.onClick = [this]
    {
        audioProcessor.startAnalysis();
        statusLabel.setText ("Listening… sing or speak for the next few seconds.", juce::dontSendNotification);
    };
    addAndMakeVisible (analyzeButton);
    // Learn / Re-analyze: a different artist in the same session — clear
    // the loaded profile so the new singer starts from a fresh analysis,
    // then re-run Analyze. Fixes re-adapt to the new vocal.
    learnButton.onClick = [this]
    {
        audioProcessor.clearArtistProfile();
        artistNameEditor.clear();
        audioProcessor.startAnalysis();
        statusLabel.setText ("Learning a new vocal… sing or speak for the next few seconds.", juce::dontSendNotification);
    };
    addAndMakeVisible (learnButton);

    analysisLengthSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    analysisLengthSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 44, 20);
    analysisLengthAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        audioProcessor.apvts, "analysisLength", analysisLengthSlider);
    addAndMakeVisible (analysisLengthSlider);
    analysisLengthLabel.setColour (juce::Label::textColourId, kMuted);
    addAndMakeVisible (analysisLengthLabel);

    autoFixToggle.setColour (juce::ToggleButton::textColourId, kText);
    autoFixToggle.setColour (juce::ToggleButton::tickColourId, kTeal);
    autoFixAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        audioProcessor.apvts, "autoFix", autoFixToggle);
    autoFixToggle.setTooltip ("ON (default): fixes are applied automatically after analysis. OFF: manual-only — nothing changes until you press Apply.");
    addAndMakeVisible (autoFixToggle);

    undoButton.onClick = [this] { audioProcessor.undoAutoFix(); };
    addAndMakeVisible (undoButton);
    buttonA.onClick = [this] { showingBefore = true; audioProcessor.recallSlotMatched (0); compareButton.setButtonText ("Compare: Before"); };
    buttonB.onClick = [this] { showingBefore = false; audioProcessor.recallSlotMatched (1); compareButton.setButtonText ("Compare: After"); };
    addAndMakeVisible (buttonA);
    addAndMakeVisible (buttonB);
    // Loudness-matched Before/After: same gain on both sides, so you
    // compare tone, not volume.
    compareButton.onClick = [this]
    {
        showingBefore = ! showingBefore;
        audioProcessor.recallSlotMatched (showingBefore ? 0 : 1);
        compareButton.setButtonText (showingBefore ? "Compare: Before" : "Compare: After");
    };
    addAndMakeVisible (compareButton);
    bypassButton.onClick = [this]
    {
        audioProcessor.bypassed = ! audioProcessor.bypassed.load();
        bypassButton.setToggleState (audioProcessor.bypassed.load(), juce::dontSendNotification);
    };
    addAndMakeVisible (bypassButton);

    // Music context controls.
    keyCombo.addItemList ({ "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 1);
    keyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (audioProcessor.apvts, "key", keyCombo);
    scaleCombo.addItemList ({ "Major", "Minor", "Pentatonic Major", "Pentatonic Minor" }, 1);
    scaleAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (audioProcessor.apvts, "scale", scaleCombo);
    styleCombo.addItemList ({ "Ballad", "Pop", "R&B", "Rap", "Rock" }, 1);
    styleAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (audioProcessor.apvts, "style", styleCombo);
    tempoSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    tempoSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 44, 20);
    tempoAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (audioProcessor.apvts, "tempo", tempoSlider);
    for (auto* l : { &keyLabel, &scaleLabel, &tempoLabel, &styleLabel, &artistLabel })
        l->setColour (juce::Label::textColourId, kMuted);
    addAndMakeVisible (keyCombo); addAndMakeVisible (scaleCombo);
    addAndMakeVisible (styleCombo); addAndMakeVisible (tempoSlider);
    addAndMakeVisible (keyLabel); addAndMakeVisible (scaleLabel);
    addAndMakeVisible (tempoLabel); addAndMakeVisible (styleLabel);

    // Per-artist profile (optional — never required).
    artistNameEditor.setTextToShowWhenEmpty ("Artist name (optional)", kMuted);
    addAndMakeVisible (artistNameEditor);
    addAndMakeVisible (artistLabel);
    saveProfileButton.onClick = [this]
    {
        const auto name = artistNameEditor.getText().trim();
        if (name.isNotEmpty())
        {
            audioProcessor.saveArtistProfile (name);
            refreshProfiles();
            statusLabel.setText ("Saved profile for " + name + " — next time, pick it from the list to start closer.", juce::dontSendNotification);
        }
    };
    addAndMakeVisible (saveProfileButton);
    profileCombo.onChange = [this]
    {
        const int id = profileCombo.getSelectedId();
        if (id > 0)
        {
            const auto name = profileCombo.getItemText (id - 1);
            audioProcessor.loadArtistProfile (name);
            artistNameEditor.setText (name, juce::dontSendNotification);
            statusLabel.setText ("Loaded profile for " + name + " — re-run Analyze to measure this take fresh.", juce::dontSendNotification);
        }
    };
    addAndMakeVisible (profileCombo);
    refreshProfiles();

    addAndMakeVisible (waveform);
    addAndMakeVisible (spectrum);
    spectrumTitle.setColour (juce::Label::textColourId, kMuted);
    spectrumTitle.setFont (juce::Font (12.0f, juce::Font::bold));
    addAndMakeVisible (spectrumTitle);
    scoreLabel.setFont (juce::Font (28.0f, juce::Font::bold));
    scoreLabel.setColour (juce::Label::textColourId, kTeal);
    addAndMakeVisible (scoreLabel);
    summaryLabel.setColour (juce::Label::textColourId, kText);
    addAndMakeVisible (summaryLabel);
    statusLabel.setColour (juce::Label::textColourId, kMuted);
    statusLabel.setText ("Ready. Auto-Fix is ON: after analysis the fixes apply themselves — tweak any knob afterwards, or Undo.", juce::dontSendNotification);
    addAndMakeVisible (statusLabel);

    diagnosisTitle.setColour (juce::Label::textColourId, kMuted);
    diagnosisTitle.setFont (juce::Font (12.0f, juce::Font::bold));
    addAndMakeVisible (diagnosisTitle);
    chainTitle.setColour (juce::Label::textColourId, kMuted);
    chainTitle.setFont (juce::Font (12.0f, juce::Font::bold));
    addAndMakeVisible (chainTitle);

    for (auto& row : issueRows)
    {
        row.text.setColour (juce::Label::textColourId, kText);
        row.text.setFont (13.0f);
        addAndMakeVisible (row.text);
        row.applyButton.onClick = [this, &row] { audioProcessor.applyIssue (row.issueIndex); };
        addAndMakeVisible (row.applyButton);
        row.ignoreButton.onClick = [this, &row]
        {
            const bool nowIgnored = ! row.ignoreButton.getToggleState();
            row.ignoreButton.setToggleState (nowIgnored, juce::dontSendNotification);
            audioProcessor.ignoreIssue (row.issueIndex, nowIgnored);
        };
        addAndMakeVisible (row.ignoreButton);
    }

    // Per-module bypass buttons.
    for (int s = 0; s < 6; ++s)
    {
        auto btn = std::make_unique<juce::TextButton> (juce::String (sectionNames[s]) + "  BYP");
        btn->onClick = [this, s, b = btn.get()]
        {
            const bool now = ! audioProcessor.sectionBypassed[s].load();
            audioProcessor.sectionBypassed[s] = now;
            b->setToggleState (now, juce::dontSendNotification);
        };
        addAndMakeVisible (btn.get());
        sectionBypassButtons[(size_t) s] = std::move (btn);
    }

    addKnob ("hpf", "Rumble Cut");
    addKnob ("warmth", "Warmth");
    addKnob ("mud", "Mud Cleaner");
    addKnob ("presence", "Presence");
    addKnob ("deEssAmount", "De-Esser");
    addKnob ("deEssFreq", "De-Ess Freq");
    addKnob ("saturation", "Warm Glow");
    addKnob ("compThreshold", "Comp Thresh");
    addKnob ("compRatio", "Comp Ratio");
    addKnob ("compAttack", "Attack");
    addKnob ("compRelease", "Release");
    addKnob ("compMix", "Comp Mix");
    addKnob ("compMakeup", "Makeup");
    addKnob ("compKnee", "Knee");
    addKnob ("air", "Air");
    addKnob ("airFreq", "Air Freq");
    addKnob ("output", "Output");
    {
        auto* knob = new Knob();
        knob->slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        knob->slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        knob->slider.setRange (0.0, 1.0, 1.0);
        knob->slider.setValue (audioProcessor.apvts.getRawParameterValue ("compAutoMakeup")->load(), juce::dontSendNotification);
        knob->slider.onValueChange = [this, s = &knob->slider]
        {
            if (auto* par = audioProcessor.apvts.getParameter ("compAutoMakeup"))
                par->setValueNotifyingHost (s->getValue());
        };
        knob->name.setText ("Auto Makeup", juce::dontSendNotification);
        knob->name.setColour (juce::Label::textColourId, kMuted);
        knob->name.setJustificationType (juce::Justification::centred);
        knobs.add (knob);
        addAndMakeVisible (knob->slider);
        addAndMakeVisible (knob->name);
    }

    // Multiband knobs (threshold + gain per band) — all live/tweakable.
    addKnob ("mbLowThreshold", "Low Thresh");
    addKnob ("mbLowGain", "Low Gain");
    addKnob ("mbMidThreshold", "Mid Thresh");
    addKnob ("mbMidGain", "Mid Gain");
    addKnob ("mbHighThreshold", "High Thresh");
    addKnob ("mbHighGain", "High Gain");
    addKnob ("loudnessTrim", "Loudness Trim");
    for (int b = 0; b < 3; ++b)
    {
        auto btn = std::make_unique<juce::TextButton> (juce::String (mbNames[b]) + "  BYP");
        btn->onClick = [this, b, btnPtr = btn.get()]
        {
            const bool now = ! audioProcessor.mbBypassed[b].load();
            audioProcessor.mbBypassed[b] = now;
            btnPtr->setToggleState (now, juce::dontSendNotification);
        };
        addAndMakeVisible (btn.get());
        mbBypassButtons[(size_t) b] = std::move (btn);
    }
    mbTitle.setColour (juce::Label::textColourId, kMuted);
    mbTitle.setFont (juce::Font (12.0f, juce::Font::bold));
    addAndMakeVisible (mbTitle);

    // Loudness target + live readouts.
    loudnessTargetSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    loudnessTargetSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 48, 20);
    loudnessTargetAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        audioProcessor.apvts, "loudnessTarget", loudnessTargetSlider);
    loudnessTargetLabel.setColour (juce::Label::textColourId, kMuted);
    addAndMakeVisible (loudnessTargetSlider);
    addAndMakeVisible (loudnessTargetLabel);
    for (auto* l : { &loudnessMomLabel, &loudnessStLabel, &truePeakLabel })
    {
        l->setColour (juce::Label::textColourId, kText);
        l->setFont (13.0f);
        addAndMakeVisible (l);
    }

    startTimer (100);
    refreshDiagnosis();
}

VocalDoctorAudioProcessorEditor::~VocalDoctorAudioProcessorEditor()
{
    stopTimer();
}

void VocalDoctorAudioProcessorEditor::addKnob (const juce::String& paramId, const juce::String& label)
{
    auto* knob = new Knob();
    knob->slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
    knob->slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 56, 16);
    knob->attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        audioProcessor.apvts, paramId, knob->slider);
    knob->name.setText (label, juce::dontSendNotification);
    knob->name.setColour (juce::Label::textColourId, kMuted);
    knob->name.setJustificationType (juce::Justification::centred);
    knobs.add (knob);
    addAndMakeVisible (knob->slider);
    addAndMakeVisible (knob->name);
}

void VocalDoctorAudioProcessorEditor::refreshProfiles()
{
    profileCombo.clear (juce::dontSendNotification);
    const auto names = audioProcessor.getArtistProfileNames();
    for (size_t i = 0; i < names.size(); ++i)
        profileCombo.addItem (names[i], (int) i + 1);
    profileCombo.setText ("Saved artists…", juce::dontSendNotification);
}

void VocalDoctorAudioProcessorEditor::refreshDiagnosis()
{
    lastDiagnosis = audioProcessor.getDiagnosisCopy();
    waveform.wave = audioProcessor.getWaveformCopy();
    waveform.flagged = audioProcessor.getFlaggedRegions();
    waveform.repaint();
    spectrum.measuredDb = audioProcessor.getSpectrumCopy();
    spectrum.repaint();

    if (lastDiagnosis.valid)
    {
        scoreLabel.setText (juce::String ((int) lastDiagnosis.overallScore) + "/100", juce::dontSendNotification);
        scoreLabel.setColour (juce::Label::textColourId,
                              lastDiagnosis.overallScore >= 80.0f ? kGreen
                              : lastDiagnosis.overallScore >= 55.0f ? kAmber : kRed);
        summaryLabel.setText (lastDiagnosis.summary, juce::dontSendNotification);
    }
    else
    {
        scoreLabel.setText ("--", juce::dontSendNotification);
        summaryLabel.setText ("No analysis yet.", juce::dontSendNotification);
    }

    for (size_t r = 0; r < issueRows.size(); ++r)
    {
        auto& row = issueRows[r];
        if (r < lastDiagnosis.issues.size())
        {
            const auto& issue = lastDiagnosis.issues[r];
            juce::String state = issue.ignored ? " [ignored]"
                                 : issue.applied ? " [fixed]"
                                 : issue.hasFix  ? " [fix ready]" : " [no fix — see note]";
            row.text.setText (juce::String ((int) issue.severity) + "  " + issue.title
                              + " — " + issue.measured + state + "\n" + issue.detail,
                             juce::dontSendNotification);
            row.issueIndex = (int) r;
            row.text.setVisible (true);
            row.applyButton.setVisible (issue.hasFix && ! issue.ignored);
            row.applyButton.setEnabled (! issue.applied);
            row.ignoreButton.setVisible (true);
            row.ignoreButton.setToggleState (issue.ignored, juce::dontSendNotification);
            row.ignoreButton.setButtonText (issue.ignored ? "Unignore" : "Ignore");
        }
        else
        {
            row.text.setVisible (false);
            row.applyButton.setVisible (false);
            row.ignoreButton.setVisible (false);
            row.issueIndex = -1;
        }
    }
}

void VocalDoctorAudioProcessorEditor::timerCallback()
{
    const auto state = audioProcessor.getAnalysisState();
    if (state == VocalDoctorAudioProcessor::AnalysisState::Capturing)
    {
        statusLabel.setText ("Listening… " + juce::String ((int) (audioProcessor.getCaptureProgress() * 100.0f))
                             + "% captured.", juce::dontSendNotification);
    }
    else if (state == VocalDoctorAudioProcessor::AnalysisState::Analysing)
    {
        statusLabel.setText ("Analyzing the vocal…", juce::dontSendNotification);
    }
    else if (state == VocalDoctorAudioProcessor::AnalysisState::Done)
    {
        const bool autoFixOn = audioProcessor.apvts.getRawParameterValue ("autoFix")->load() > 0.5f;
        statusLabel.setText (autoFixOn
            ? "Done — Auto-Fix applied the fixes. Tweak any knob, or Undo / Compare to check."
            : "Done — manual mode. Press Apply on any issue to fix it.",
            juce::dontSendNotification);
        refreshDiagnosis();
    }

    undoButton.setEnabled (audioProcessor.canUndo());
    buttonA.setEnabled (audioProcessor.isSlotValid (0));
    buttonB.setEnabled (audioProcessor.isSlotValid (1));
    compareButton.setEnabled (audioProcessor.isSlotValid (0) && audioProcessor.isSlotValid (1));
    for (int s = 0; s < 6; ++s)
        sectionBypassButtons[(size_t) s]->setToggleState (audioProcessor.sectionBypassed[s].load(), juce::dontSendNotification);
    for (int b = 0; b < 3; ++b)
        mbBypassButtons[(size_t) b]->setToggleState (audioProcessor.mbBypassed[b].load(), juce::dontSendNotification);
    loudnessMomLabel.setText ("Momentary: " + juce::String (audioProcessor.loudnessMomentary.load(), 1) + " LUFS", juce::dontSendNotification);
    loudnessStLabel.setText ("Short-term: " + juce::String (audioProcessor.loudnessShortTerm.load(), 1) + " LUFS", juce::dontSendNotification);
    truePeakLabel.setText ("True peak: " + juce::String (audioProcessor.truePeakDb.load(), 1) + " dBTP", juce::dontSendNotification);

    const float in = audioProcessor.inputLevel.load();
    const float out = audioProcessor.outputLevel.load();
    const float gr = audioProcessor.gainReductionDb.load();
    smoothIn = 0.9f * smoothIn + 0.1f * in;
    smoothOut = 0.9f * smoothOut + 0.1f * out;
    smoothGR = 0.9f * smoothGR + 0.1f * gr;
    repaint (meterArea);
}

void VocalDoctorAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (kBg);
    g.setColour (kText);
    g.setFont (juce::Font (20.0f, juce::Font::bold));
    g.drawText ("Late Reactz Vocal Doctor", 16, 8, 360, 26, juce::Justification::left);
    g.setColour (kMuted);
    g.setFont (12.0f);
    g.drawText ("Analyze the vocal, see what is wrong, fix it — automatically, or by hand.",
                16, 34, 560, 16, juce::Justification::left);

    auto drawMeter = [&] (int x, float level, const juce::Colour& c, const char* label)
    {
        g.setColour (kCard);
        g.fillRoundedRectangle ((float) x, (float) meterArea.getY(), 180.0f, 18.0f, 4.0f);
        const float db = juce::Decibels::gainToDecibels (juce::jmax (level, 0.0001f), -60.0f);
        const float frac = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
        g.setColour (c);
        g.fillRoundedRectangle ((float) x, (float) meterArea.getY(), 180.0f * frac, 18.0f, 4.0f);
        g.setColour (kText);
        g.setFont (11.0f);
        g.drawText (label, x + 4, meterArea.getY(), 170, 18, juce::Justification::left);
    };
    drawMeter (meterArea.getX(), smoothIn, kTeal, "Input");
    drawMeter (meterArea.getX() + 200, smoothOut, kGreen, "Output");
    g.setColour (kCard);
    g.fillRoundedRectangle ((float) (meterArea.getX() + 400), (float) meterArea.getY(), 180.0f, 18.0f, 4.0f);
    const float grFrac = juce::jlimit (0.0f, 1.0f, smoothGR / 24.0f);
    g.setColour (kAmber);
    g.fillRoundedRectangle ((float) (meterArea.getX() + 400), (float) meterArea.getY(), 180.0f * grFrac, 18.0f, 4.0f);
    g.setColour (kText);
    g.setFont (11.0f);
    g.drawText ("GR  " + juce::String (smoothGR, 1) + " dB", meterArea.getX() + 404, meterArea.getY(), 170, 18, juce::Justification::left);
}

void VocalDoctorAudioProcessorEditor::resized()
{
    const int W = getWidth();
    // Row 0: Analyze / Learn / length / Auto-Fix / Undo / A / B / Compare / Bypass
    analyzeButton.setBounds (16, 8, 130, 36);
    learnButton.setBounds (154, 8, 160, 36);
    analysisLengthLabel.setBounds (322, 14, 70, 20);
    analysisLengthSlider.setBounds (392, 10, 110, 28);
    autoFixToggle.setBounds (512, 12, 90, 24);
    undoButton.setBounds (610, 10, 80, 28);
    buttonA.setBounds (698, 10, 96, 28);
    buttonB.setBounds (802, 10, 96, 28);
    compareButton.setBounds (16, 52, 150, 28);
    bypassButton.setBounds (W - 96, 52, 80, 28);

    // Row 1: music context + artist profile
    int y = 88;
    keyLabel.setBounds (16, y + 4, 30, 20);      keyCombo.setBounds (48, y, 70, 26);
    scaleLabel.setBounds (128, y + 4, 40, 20);   scaleCombo.setBounds (170, y, 130, 26);
    tempoLabel.setBounds (310, y + 4, 46, 20);   tempoSlider.setBounds (358, y, 120, 26);
    styleLabel.setBounds (488, y + 4, 36, 20);   styleCombo.setBounds (526, y, 100, 26);
    artistLabel.setBounds (636, y + 4, 40, 20);  artistNameEditor.setBounds (678, y, 110, 26);
    saveProfileButton.setBounds (796, y, 108, 26);
    profileCombo.setBounds (16, y + 32, 220, 26);
    y += 66;

    // Waveform + spectrum
    waveform.setBounds (16, y, (W - 32) / 2 - 8, 96);
    spectrum.setBounds (16 + (W - 32) / 2 + 8, y, (W - 32) / 2 - 8, 96);
    scoreLabel.setBounds (W - 126, y + 100, 110, 36);
    summaryLabel.setBounds (16, y + 100, W - 160, 40);
    y += 148;
    statusLabel.setBounds (16, y, W - 32, 18);
    y += 24;

    diagnosisTitle.setBounds (16, y, W - 32, 16);
    y += 20;
    for (auto& row : issueRows)
    {
        row.text.setBounds (16, y, W - 32 - 170, 34);
        row.applyButton.setBounds (W - 186, y + 4, 76, 26);
        row.ignoreButton.setBounds (W - 102, y + 4, 86, 26);
        y += 36;
    }
    y += 4;

    // Per-module bypass row, then chain knobs (6 per row, 3 rows)
    chainTitle.setBounds (16, y, W - 32, 16);
    y += 20;
    {
        const int bw = (W - 32) / 6;
        for (int s = 0; s < 6; ++s)
            sectionBypassButtons[(size_t) s]->setBounds (16 + s * bw, y, bw - 8, 24);
    }
    y += 30;
    const int cols = 6;
    const int knobW = (W - 32) / cols;
    for (int i = 0; i < knobs.size(); ++i)
    {
        const int col = i % cols;
        const int rowIdx = i / cols;
        const int kx = 16 + col * knobW;
        const int ky = y + rowIdx * 62;
        knobs[i]->slider.setBounds (kx + (knobW - 52) / 2, ky, 52, 44);
        knobs[i]->name.setBounds (kx, ky + 44, knobW, 16);
    }
    y += ((int) knobs.size() + 5) / 6 * 62 + 8;

    // Multiband bypass row (knobs are in the 4th knob row above).
    mbTitle.setBounds (16, y, W - 32, 16);
    y += 20;
    {
        const int bw = (W - 32) / 3;
        for (int b = 0; b < 3; ++b)
            mbBypassButtons[(size_t) b]->setBounds (16 + b * bw, y, bw - 8, 24);
    }
    y += 30;

    // Loudness: target slider + live momentary / short-term / true-peak.
    loudnessTargetLabel.setBounds (16, y + 4, 150, 20);
    loudnessTargetSlider.setBounds (170, y, 160, 26);
    loudnessMomLabel.setBounds (350, y + 4, 170, 20);
    loudnessStLabel.setBounds (530, y + 4, 170, 20);
    truePeakLabel.setBounds (710, y + 4, 180, 20);
    y += 32;
    meterArea = juce::Rectangle<int> (16, y, W - 32, 18);
}
