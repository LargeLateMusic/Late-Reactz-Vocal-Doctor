#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

// Dark sleek Late Reactz UI (original design — NOT Ozone's UI, branding,
// module names or presets). Ozone-style WORKFLOW only: one Analyze step,
// a suggested chain against a target curve, module-by-module suggestions,
// and a loudness-matched Before/After compare. Vocal-specific: a single
// vocal track only.
//
// Auto-Fix (Edwin, Dec 4 2026): ON by default, applies automatically after
// analysis; every knob stays live afterwards; Undo / A-B reverts. The
// Auto-Fix toggle switches to manual-only mode.
// Per-artist (Edwin, Dec 4 2026): analysis is per-vocal, per-session and
// language-agnostic; Key/Scale, tempo and style shape the fixes; an
// optional per-artist profile can be saved/loaded, never required; the
// Learn / Re-analyze button re-runs analysis fresh for a different artist.
class VocalDoctorAudioProcessorEditor : public juce::AudioProcessorEditor,
                                        private juce::Timer
{
public:
    explicit VocalDoctorAudioProcessorEditor (VocalDoctorAudioProcessor&);
    ~VocalDoctorAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Knob
    {
        juce::Slider slider;
        juce::Label name;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    struct IssueRow
    {
        juce::Label text;
        juce::TextButton applyButton { "Apply" };
        juce::TextButton ignoreButton { "Ignore" };
        int issueIndex = -1;
    };

    struct WaveformComponent : public juce::Component
    {
        std::vector<float> wave;
        std::vector<std::pair<float, float>> flagged;
        void paint (juce::Graphics& g) override;
    };

    struct SpectrumComponent : public juce::Component
    {
        std::vector<float> measuredDb; // 10 bands, dB rel 1 kHz
        void paint (juce::Graphics& g) override;
    };

    void timerCallback() override;
    void refreshDiagnosis();
    void refreshProfiles();
    void addKnob (const juce::String& paramId, const juce::String& label);

    VocalDoctorAudioProcessor& audioProcessor;
    juce::OwnedArray<Knob> knobs;

    juce::TextButton analyzeButton { "Analyze Vocal" };
    juce::TextButton learnButton { "Learn / Re-analyze" };
    juce::Slider analysisLengthSlider;
    juce::Label analysisLengthLabel { {}, "Length (s)" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> analysisLengthAttachment;
    juce::ToggleButton autoFixToggle { "Auto-Fix" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> autoFixAttachment;
    juce::TextButton undoButton { "Undo Fix" };
    juce::TextButton buttonA { "A  Original" };
    juce::TextButton buttonB { "B  Fixed" };
    juce::TextButton compareButton { "Compare: After" };
    juce::TextButton bypassButton { "Bypass" };

    // Music context: Key / Scale / Tempo / Style shape the fixes.
    juce::ComboBox keyCombo, scaleCombo, styleCombo;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAttachment, scaleAttachment, styleAttachment;
    juce::Slider tempoSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> tempoAttachment;
    juce::Label keyLabel { {}, "Key" }, scaleLabel { {}, "Scale" },
                tempoLabel { {}, "Tempo" }, styleLabel { {}, "Style" };

    // Per-artist profile (optional).
    juce::TextEditor artistNameEditor;
    juce::TextButton saveProfileButton { "Save Artist Profile" };
    juce::ComboBox profileCombo;
    juce::Label artistLabel { {}, "Artist" };

    WaveformComponent waveform;
    SpectrumComponent spectrum;
    juce::Label scoreLabel;
    juce::Label summaryLabel;
    juce::Label statusLabel;
    juce::Label diagnosisTitle { {}, "DIAGNOSIS — what is wrong, and what was fixed" };
    juce::Label chainTitle { {}, "VOCAL CHAIN — every setting stays editable after Auto-Fix" };
    juce::Label spectrumTitle { {}, "SPECTRUM vs TARGET — measured vocal (teal) vs healthy vocal target (amber)" };

    std::array<IssueRow, 8> issueRows;
    // Per-module bypass: Clean Up, Tone, De-Esser, Warm Glow, Compressor, Air.
    std::array<std::unique_ptr<juce::TextButton>, 6> sectionBypassButtons;
    static constexpr const char* sectionNames[6] = {
        "1 Clean Up", "2 Tone", "3 De-Esser", "4 Warm Glow", "5 Compressor", "6 Air"
    };
    // Multiband: 3 bands, each with bypass + threshold + gain knobs.
    std::array<std::unique_ptr<juce::TextButton>, 3> mbBypassButtons;
    static constexpr const char* mbNames[3] = { "Low <250 Hz", "Mid 250-4k", "High >4k" };
    juce::Label mbTitle { {}, "MULTIBAND — low tames mud/rumble, mid controls harshness, high tames sibilance / lifts air" };
    // Loudness: target control + live momentary / short-term / true-peak readouts.
    juce::Slider loudnessTargetSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> loudnessTargetAttachment;
    juce::Label loudnessTargetLabel { {}, "Loudness Target (LUFS)" };
    juce::Label loudnessMomLabel, loudnessStLabel, truePeakLabel;

    VocalDoctorAudioProcessor::Diagnosis lastDiagnosis;
    bool showingBefore = false; // loudness-matched compare state

    juce::Rectangle<int> meterArea;
    float smoothIn = 0.0f, smoothOut = 0.0f, smoothGR = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalDoctorAudioProcessorEditor)
};
