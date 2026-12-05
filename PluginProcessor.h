#pragma once
#include <JuceHeader.h>
#include <array>
#include <map>
#include <mutex>
#include <vector>

//==============================================================================
// Late Reactz Vocal Doctor v1.0.0
//
// NOT AutoTune, NOT the Vocal Chain. A new, separate plugin.
//
// On-device (no cloud, no LLM, no internet) vocal analyser:
//  1. ANALYZE — captures ~5-10 s of the incoming vocal and measures pitch
//     stability, level/dynamics unevenness, spectral balance (mud, harshness,
//     sibilance, air), low-end rumble, noise floor and clipping.
//  2. DIAGNOSE — a ranked list of issues in plain language, each with a
//     measured value and a severity.
//  3. RECOMMEND — every issue maps to a specific fix with a suggested
//     setting on the built-in vocal chain.
//  4. AUTO-FIX — one button applies all recommended settings to the chain
//     (same DSP order as the Vocal Chain: high-pass -> EQ -> de-esser ->
//     Warm Glow -> compressor -> air -> output). Per-issue Apply / Ignore,
//     Undo and A/B compare are included. Nothing changes until the user
//     approves it (manual mode is the default behaviour).
//
// The chain parameters are the Vocal Chain v2 set (18 params). Auto-Fix
// only ever changes chain parameters, never the analysis itself.

class VocalDoctorAudioProcessor : public juce::AudioProcessor
{
public:
    // One diagnosed problem. `fixes` is a list of (parameter id, value)
    // pairs that Auto-Fix / per-issue Apply writes into the chain.
    struct Issue
    {
        juce::String id;
        juce::String title;      // plain language, e.g. "Mud around 250 Hz"
        juce::String detail;     // what was measured, in plain language
        juce::String measured;   // short measured value, e.g. "-3.2 dB"
        float severity = 0.0f;   // 0..100, list is ranked by this
        bool hasFix = true;      // false = diagnosis only (e.g. pitch)
        bool applied = false;
        bool ignored = false;
        std::vector<std::pair<juce::String, float>> fixes;
    };

    struct Diagnosis
    {
        bool valid = false;
        float overallScore = 0.0f; // 0..100, 100 = clean vocal
        juce::String summary;      // one-line verdict
        std::vector<Issue> issues;
        // Per-vocal measurements from THIS singer, THIS session — no
        // hard-coded singer profile. Every Analyze run re-measures them.
        float pitchMedianHz = 0.0f;
        float pitchLowHz = 0.0f;   // 10th percentile of detected pitch
        float pitchHighHz = 0.0f;  // 90th percentile of detected pitch
        juce::String keyName, scaleName, styleName; // music context used
        juce::String artistName;  // profile matched, if any ("" = fresh)
        // Loudness: measured LUFS-style level of this take, and the trim
        // Auto-Fix computed to hit the user's loudness target (vocal
        // target for the mix, NOT a mastering -14 LUFS master target).
        float measuredLoudnessLufs = -60.0f;
        float loudnessTrimDb = 0.0f;
    };

    // Optional per-artist profile: learned ranges from a previous session
    // for a returning artist, so they start closer. NEVER required — a new
    // artist always starts from a fresh analysis.
    struct ArtistProfile
    {
        juce::String name;
        float pitchMedianHz = 0.0f, pitchLowHz = 0.0f, pitchHighHz = 0.0f;
        float noiseFloorDb = -60.0f, dynRangeDb = 0.0f;
    };

    enum class AnalysisState { Idle, Capturing, Analysing, Done };

    VocalDoctorAudioProcessor();
    ~VocalDoctorAudioProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Late Reactz Vocal Doctor"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    static constexpr const char* chainParamIds[25] = {
        "hpf", "warmth", "mud", "presence", "deEssAmount", "deEssFreq",
        "saturation", "compThreshold", "compRatio", "compAttack",
        "compRelease", "compMix", "compMakeup", "air", "output",
        "compKnee", "airFreq", "compAutoMakeup",
        // Multiband (v1 addition): per-band threshold + gain.
        "mbLowThreshold", "mbLowGain", "mbMidThreshold", "mbMidGain",
        "mbHighThreshold", "mbHighGain",
        // Loudness trim (v1 addition): output trim to hit the loudness target.
        "loudnessTrim"
    };

    // --- Analysis API (called from the editor) ---
    void startAnalysis();                 // begin capturing analysisLength seconds
    void cancelAnalysis();
    AnalysisState getAnalysisState() const { return analysisState.load(); }
    float getCaptureProgress() const { return captureProgress.load(); } // 0..1
    // Ozone-style workflow (spirit only — NOT a mastering suite, no copied
    // UI/branding/modules/presets): one Analyze step, a suggested chain
    // against a target, module-by-module suggestions, A/B before/after.
    // Vocal-specific: single vocal track only — mud, sibilance, uneven
    // level, pitch, rumble, dull top.
    Diagnosis getDiagnosisCopy();         // thread-safe copy for the editor
    std::vector<float> getWaveformCopy(); // downsampled mono capture, -1..1
    std::vector<float> getSpectrumCopy(); // measured spectrum, dB per band
    static constexpr float spectrumBandFreqs[10] = { 60, 125, 250, 500, 1000, 2000, 4000, 6000, 10000, 14000 };
    // Target / reference curve for a healthy vocal, dB relative to 1 kHz.
    static constexpr float targetCurveDb[10] = { -14, -8, -4, -1, 0, -1, -3, -5, -8, -12 };
    // Flagged problem regions in the waveform, as (start, end) fractions 0..1
    std::vector<std::pair<float, float>> getFlaggedRegions();

    // --- Per-artist profiles (optional, in-memory + saved with the session) ---
    void saveArtistProfile (const juce::String& name);
    void loadArtistProfile (const juce::String& name);
    std::vector<juce::String> getArtistProfileNames();
    juce::String getCurrentArtistName() const { return currentArtistName; }
    void clearArtistProfile() { currentArtistName.clear(); learnedProfile = {}; hasLearnedProfile = false; }

    // --- Fix API (called from the editor) ---
    // Auto-Fix behaviour (confirmed by Edwin): ON by default. After an
    // analysis finishes, all recommended chain settings are applied
    // AUTOMATICALLY, without asking first. Every auto-applied parameter
    // stays fully editable in the UI afterwards (knobs remain live), and
    // Undo / A-B lets the user revert to the original chain. The "autoFix"
    // parameter is the ON/OFF toggle for users who want manual-only mode.
    void applyAutoFix();                  // apply every non-ignored fixable issue
    void applyIssue (int index);          // apply one issue's fix
    void ignoreIssue (int index, bool ignore);
    void undoAutoFix();                   // restore the pre-Auto-Fix chain settings
    bool canUndo() const { return undoValid; }
    // A/B compare: slot 0 = original (pre-fix), slot 1 = fixed
    void snapshotSlot (int slot);
    void recallSlot (int slot);
    bool isSlotValid (int slot) const { return slotValid[slot]; }
    // Loudness-matched Before/After compare: recalls a slot AND applies a
    // gain offset so the quieter side is brought up to the louder side's
    // estimated loudness — you compare tone, not volume. Estimate is from
    // the slot's makeup + output minus its expected compressor gain
    // reduction at a typical -12 dB vocal level.
    void recallSlotMatched (int slot);
    float slotLoudnessEstimate (int slot) const;

    // Meters read by the editor
    std::atomic<float> inputLevel { 0.0f };
    std::atomic<float> outputLevel { 0.0f };
    std::atomic<float> gainReductionDb { 0.0f };
    std::atomic<bool> bypassed { false };
    // Loudness meters (LUFS-style, K-weighting approximated — see .cpp):
    // momentary (400 ms), short-term (3 s), true-peak estimate (dBTP).
    std::atomic<float> loudnessMomentary { -60.0f };
    std::atomic<float> loudnessShortTerm { -60.0f };
    std::atomic<float> truePeakDb { -60.0f };
    // Per-module bypass, index 0..5 = Clean Up, Tone, De-Esser, Warm Glow,
    // Compressor, Air. Editor toggles, not parameters.
    std::atomic<bool> sectionBypassed[6];
    // Multiband per-band bypass (Low / Mid / High). Editor toggles.
    std::atomic<bool> mbBypassed[3];
    // Loudness-match gain (dB) applied in processBlock during compare.
    std::atomic<float> compareGainDb { 0.0f };

private:
    using Filter = juce::dsp::IIR::Filter<float>;
    using Coeffs = juce::dsp::IIR::Coefficients<float>;
    using Duplicator = juce::dsp::ProcessorDuplicator<Filter, Coeffs>;

    Duplicator highPass, lowShelf, midBell, highBell, airShelf;
    Duplicator deEssBand;
    // Multiband crossovers (fixed): low < 250 Hz, mid 250 Hz–4 kHz, high > 4 kHz.
    Duplicator mbLowPass, mbHighPass;
    juce::AudioBuffer<float> mbLowBuffer, mbHighBuffer;
    float mbLevelDb[3] = { -60.0f, -60.0f, -60.0f };
    float mbGR[3] = { 0.0f, 0.0f, 0.0f };

    juce::AudioBuffer<float> dryBuffer, sibBuffer;
    int bufferCapacitySamples = 0;
    double currentSampleRate = 44100.0;
    float deEssEnvelope = 0.0f;
    float deEssGainSmooth = 1.0f;
    float compLevelDb = -60.0f;
    float compSmoothedGR = 0.0f;
    float compAutoMakeupDb = 0.0f;
    float compDisplayGR = 0.0f;

    struct FilterCache
    {
        float hpf = -1.0f, warmth = -999.0f, mud = -999.0f, presence = -999.0f;
        float deEssFreq = -1.0f, air = -999.0f, airFreq = -1.0f;
        bool valid = false;
    } filterCache;

    void updateFilters();
    static float kneeGainReduction (float levelDb, float thresholdDb,
                                    float ratio, float kneeDb);
    static float softClip (float x);
    void ensureBufferCapacity (juce::AudioBuffer<float>& buf, int numCh, int numSamples);
    void setChainParam (const juce::String& id, float value);
    void snapshotChain (std::array<float, 25>& slot);
    void processMultiband (juce::AudioBuffer<float>& buffer);

    // --- Analysis internals ---
    static constexpr int maxCaptureSeconds = 10;
    std::vector<float> captureBuffer;     // mono, pre-allocated 10 s
    int captureWritePos = 0;
    int captureTargetSamples = 0;
    std::atomic<AnalysisState> analysisState { AnalysisState::Idle };
    std::atomic<float> captureProgress { 0.0f };
    std::atomic<bool> captureRequested { false };
    // Set by runAnalysis(); consumed at the top of the next processBlock so
    // the automatic Auto-Fix happens even with the editor closed.
    std::atomic<bool> autoFixPending { false };

    std::mutex diagnosisMutex;
    Diagnosis diagnosis;
    std::vector<std::pair<float, float>> flaggedRegions; // guarded by diagnosisMutex
    std::vector<float> waveformDownsampled;              // guarded by diagnosisMutex
    std::vector<float> spectrumBandsDb;                  // guarded, 10 bands, dB rel 1 kHz

    void runAnalysis(); // runs on the audio thread when capture completes
    static float bandEnergy (const std::vector<float>& mag, int fftSize,
                             double sampleRate, float fLo, float fHi);
    static float estimatePitchHz (const float* data, int numSamples, double sampleRate);

    // Undo / A-B slots (chain parameters only, 25 params)
    std::array<float, 25> undoSlot {};
    bool undoValid = false;
    std::array<float, 25> abSlots[2] {};
    bool slotValid[2] = { false, false };

    // Loudness meter smoothing state (audio thread only).
    float loudnessMomSmooth = 0.0f; // linear RMS, 400 ms
    float loudnessStSmooth = 0.0f;  // linear RMS, 3 s
    float truePeakHold = 0.0f;

    // --- Music context + per-artist memory ---
    // Key / scale / style / tempo are parameters (see createParameterLayout);
    // they shape the fixes, they are never a hard-coded "ideal vocal".
    std::map<juce::String, ArtistProfile> artistProfiles;
    ArtistProfile learnedProfile;
    bool hasLearnedProfile = false;
    juce::String currentArtistName;
    void storeProfilesIntoState();
    void restoreProfilesFromState();
    // Style-aware fix values: 0 Ballad, 1 Pop, 2 R&B, 3 Rap, 4 Rock.
    // Returns {compThreshold, compRatio, compAttackMs, airDb, deEssAmount}.
    static std::array<float, 5> styleTargets (int styleIndex);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalDoctorAudioProcessor)
};
