#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>
#include <numeric>

//==============================================================================
// Late Reactz Vocal Doctor v1.0.0 — on-device vocal analyser + auto-fix.
// Chain DSP order (same as Vocal Chain): high-pass -> EQ -> de-esser ->
// Warm Glow saturation -> compressor -> air shelf -> output.
// Auto-Fix behaviour (confirmed by Edwin, Dec 4 2026): Auto-Fix is ON by
// default. When an analysis finishes, every recommended chain setting is
// applied AUTOMATICALLY, without asking first. All auto-applied parameters
// stay fully editable in the UI afterwards, Undo / A-B reverts to the
// original chain, and the "autoFix" toggle switches to manual-only mode.

VocalDoctorAudioProcessor::VocalDoctorAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", createParameterLayout())
{
    for (auto& b : sectionBypassed)
        b.store (false);
    for (auto& b : mbBypassed)
        b.store (false);
}

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout VocalDoctorAudioProcessor::createParameterLayout()
{
    using FloatParam = juce::AudioParameterFloat;
    using Range = juce::NormalisableRange<float>;
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    auto add = [&params] (const char* id, const char* name,
                          float lo, float hi, float def, float skew = 1.0f)
    {
        params.push_back (std::make_unique<FloatParam> (juce::ParameterID { id, 1 }, name,
                                                         Range (lo, hi, 0.01f, skew), def));
    };

    // --- Built-in vocal chain (Vocal Chain v2 ids, ranges, defaults) ---
    add ("hpf",           "Rumble Cut (Hz)",     20.0f,  300.0f,   90.0f, 0.5f);
    add ("warmth",        "Warmth (dB)",         -6.0f,    6.0f,    0.0f);
    add ("mud",           "Mud Cleaner (dB)",     0.0f,    8.0f,    0.0f);
    add ("presence",      "Presence (dB)",       -6.0f,    6.0f,    0.0f);
    add ("deEssAmount",   "De-Esser Amount",      0.0f,  100.0f,   30.0f);
    add ("deEssFreq",     "De-Esser Pitch (Hz)", 4000.0f, 9000.0f, 6500.0f);
    add ("saturation",    "Warm Glow",            0.0f,  100.0f,   10.0f);
    add ("compThreshold", "Comp Threshold (dB)", -50.0f,    0.0f,  -20.0f);
    add ("compRatio",     "Comp Ratio",           1.0f,   10.0f,    3.0f);
    add ("compAttack",    "Comp Attack (ms)",     1.0f,  100.0f,   10.0f, 0.5f);
    add ("compRelease",   "Comp Release (ms)",   20.0f,  500.0f,  120.0f, 0.5f);
    add ("compMix",       "Comp Mix",             0.0f,  100.0f,  100.0f);
    add ("compMakeup",    "Comp Makeup (dB)",     0.0f,   12.0f,    2.0f);
    add ("air",           "Air (dB)",             0.0f,   12.0f,    2.0f);
    add ("output",        "Output Volume (dB)", -12.0f,   12.0f,    0.0f);
    add ("compKnee",      "Comp Knee (dB)",       0.0f,   10.0f,    6.0f);
    add ("airFreq",       "Air Frequency (Hz)", 8000.0f, 16000.0f, 10000.0f, 0.5f);
    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "compAutoMakeup", 1 }, "Comp Auto Makeup", false));

    // --- Multiband (3-band dynamic control, after EQ/de-esser, before the
    // main compressor). Low = mud/rumble, Mid = presence/harshness,
    // High = sibilance/air. Each band: threshold + gain, all tweakable;
    // bypass is an editor toggle (mbBypassed), not a parameter.
    add ("mbLowThreshold",  "Low Band Threshold (dB)",  -50.0f, 0.0f, -30.0f);
    add ("mbLowGain",       "Low Band Gain (dB)",       -12.0f, 12.0f, 0.0f);
    add ("mbMidThreshold",  "Mid Band Threshold (dB)",  -50.0f, 0.0f, -28.0f);
    add ("mbMidGain",       "Mid Band Gain (dB)",       -12.0f, 12.0f, 0.0f);
    add ("mbHighThreshold", "High Band Threshold (dB)", -50.0f, 0.0f, -30.0f);
    add ("mbHighGain",      "High Band Gain (dB)",      -12.0f, 12.0f, 0.0f);

    // --- Loudness: target for THIS vocal in its mix (NOT a mastering
    // -14 LUFS master target). Auto-Fix trims `loudnessTrim` to hit it.
    add ("loudnessTarget", "Loudness Target (LUFS)", -24.0f, -12.0f, -18.0f);
    add ("loudnessTrim",   "Loudness Trim (dB)",     -12.0f,  12.0f,  0.0f);

    // --- Analysis controls (Auto-Fix never changes these) ---
    add ("analysisLength", "Analysis Length (s)", 5.0f, 10.0f, 8.0f);
    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "autoFix", 1 }, "Auto-Fix", true));

    // --- Music context (Edwin, Dec 4 2026): fixes adapt to the SONG, not
    // to one singer or one "ideal" vocal. Key/scale, tempo and style are
    // set by the user and shape the targets below. Language-agnostic:
    // nothing here depends on words, lyrics or language — only pitch,
    // spectrum, dynamics and sibilance energy from the waveform.
    add ("tempo", "Tempo (BPM)", 60.0f, 180.0f, 100.0f);
    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "key", 1 }, "Key",
        juce::StringArray { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 0));
    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "scale", 1 }, "Scale",
        juce::StringArray { "Major", "Minor", "Pentatonic Major", "Pentatonic Minor" }, 0));
    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "style", 1 }, "Style / Genre",
        juce::StringArray { "Ballad", "Pop", "R&B", "Rap", "Rock" }, 1));

    return { params.begin(), params.end() };
}

//==============================================================================
void VocalDoctorAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;

    juce::dsp::ProcessSpec spec { sampleRate,
                                  (juce::uint32) samplesPerBlock,
                                  (juce::uint32) getTotalNumOutputChannels() };
    highPass.prepare (spec);
    lowShelf.prepare (spec);
    midBell.prepare (spec);
    highBell.prepare (spec);
    airShelf.prepare (spec);
    deEssBand.prepare (spec);
    mbLowPass.prepare (spec);
    mbHighPass.prepare (spec);
    highPass.reset(); lowShelf.reset(); midBell.reset();
    highBell.reset(); airShelf.reset(); deEssBand.reset();
    mbLowPass.reset(); mbHighPass.reset();
    // Fixed crossovers: low band < 250 Hz, high band > 4 kHz.
    *mbLowPass.state = *Coeffs::makeLowPass (sampleRate, 250.0f, 0.707f);
    *mbHighPass.state = *Coeffs::makeHighPass (sampleRate, 4000.0f, 0.707f);

    const int numCh = juce::jmax (1, (int) spec.numChannels);
    dryBuffer.setSize (numCh, samplesPerBlock);
    sibBuffer.setSize (numCh, samplesPerBlock);
    mbLowBuffer.setSize (numCh, samplesPerBlock);
    mbHighBuffer.setSize (numCh, samplesPerBlock);
    bufferCapacitySamples = samplesPerBlock;

    captureBuffer.assign ((size_t) (maxCaptureSeconds * (int) sampleRate) + 1024, 0.0f);
    captureWritePos = 0;
    captureTargetSamples = 0;
    analysisState = AnalysisState::Idle;
    captureProgress = 0.0f;

    deEssEnvelope = 0.0f; deEssGainSmooth = 1.0f;
    compLevelDb = -60.0f; compSmoothedGR = 0.0f;
    compAutoMakeupDb = 0.0f; compDisplayGR = 0.0f;
    gainReductionDb = 0.0f;
    filterCache.valid = false;
    updateFilters();
}

bool VocalDoctorAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return out == layouts.getMainInputChannelSet();
}

void VocalDoctorAudioProcessor::ensureBufferCapacity (juce::AudioBuffer<float>& buf,
                                                     int numCh, int numSamples)
{
    if (numSamples > bufferCapacitySamples || buf.getNumChannels() < numCh)
    {
        const int newSize = juce::jmax (numSamples, bufferCapacitySamples);
        buf.setSize (juce::jmax (numCh, buf.getNumChannels()), newSize, false, false, true);
        bufferCapacitySamples = newSize;
    }
}

float VocalDoctorAudioProcessor::kneeGainReduction (float levelDb, float thresholdDb,
                                                    float ratio, float kneeDb)
{
    if (ratio <= 1.0f) return 0.0f;
    const float diff = levelDb - thresholdDb;
    const float slope = 1.0f - 1.0f / ratio;
    if (kneeDb <= 0.001f) return diff > 0.0f ? diff * slope : 0.0f;
    if (2.0f * diff < -kneeDb) return 0.0f;
    if (2.0f * diff > kneeDb) return diff * slope;
    const float x = diff + kneeDb * 0.5f;
    return slope * (x * x) / (2.0f * kneeDb);
}

float VocalDoctorAudioProcessor::softClip (float x)
{
    if (x > 0.95f) return 0.95f + 0.05f * std::tanh ((x - 0.95f) / 0.05f);
    if (x < -0.95f) return -0.95f + 0.05f * std::tanh ((x + 0.95f) / 0.05f);
    return x;
}

void VocalDoctorAudioProcessor::updateFilters()
{
    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    const float hpf = get ("hpf"), warmth = get ("warmth"), mud = get ("mud");
    const float presence = get ("presence"), deEssFreqRaw = get ("deEssFreq");
    const float air = get ("air"), airFreqRaw = get ("airFreq");
    if (filterCache.valid
        && hpf == filterCache.hpf && warmth == filterCache.warmth
        && mud == filterCache.mud && presence == filterCache.presence
        && deEssFreqRaw == filterCache.deEssFreq && air == filterCache.air
        && airFreqRaw == filterCache.airFreq)
        return;
    filterCache = { hpf, warmth, mud, presence, deEssFreqRaw, air, airFreqRaw, true };
    const double sr = currentSampleRate;
    auto dbToGain = [] (float db) { return juce::Decibels::decibelsToGain (db); };
    const float airFreq = (float) juce::jmin ((double) airFreqRaw, sr * 0.45);
    const float deEssFreq = (float) juce::jmin ((double) deEssFreqRaw, sr * 0.45);
    *highPass.state  = *Coeffs::makeHighPass   (sr, hpf, 0.707f);
    *lowShelf.state  = *Coeffs::makeLowShelf   (sr, 150.0f,  0.707f, dbToGain (warmth));
    *midBell.state   = *Coeffs::makePeakFilter (sr, 350.0f,  1.0f,   dbToGain (-mud));
    *highBell.state  = *Coeffs::makePeakFilter (sr, 3500.0f, 0.8f,   dbToGain (presence));
    *airShelf.state  = *Coeffs::makeHighShelf  (sr, airFreq, 0.707f, dbToGain (air));
    *deEssBand.state = *Coeffs::makeBandPass   (sr, deEssFreq, 2.0f);
}

void VocalDoctorAudioProcessor::setChainParam (const juce::String& id, float value)
{
    if (auto* p = apvts.getParameter (id))
        p->setValueNotifyingHost (p->convertTo0to1 (value));
}

void VocalDoctorAudioProcessor::snapshotChain (std::array<float, 25>& slot)
{
    for (int i = 0; i < 25; ++i)
        slot[(size_t) i] = apvts.getRawParameterValue (chainParamIds[i])->load();
}

// Style targets: {compThreshold dB, compRatio, compAttack ms, air dB, deEssAmount}.
// A soft ballad gets gentle, slow compression and more air; a punchy rap
// vocal gets harder, faster compression and less air. No single "ideal".
std::array<float, 5> VocalDoctorAudioProcessor::styleTargets (int styleIndex)
{
    switch (styleIndex)
    {
        case 0: return { -20.0f, 2.0f, 20.0f, 6.0f, 45.0f }; // Ballad
        case 2: return { -22.0f, 2.5f, 15.0f, 6.0f, 50.0f }; // R&B
        case 3: return { -26.0f, 4.0f,  5.0f, 3.0f, 50.0f }; // Rap
        case 4: return { -24.0f, 3.5f,  8.0f, 4.0f, 55.0f }; // Rock
        case 1:
        default: return { -24.0f, 3.0f, 10.0f, 5.0f, 55.0f }; // Pop
    }
}

void VocalDoctorAudioProcessor::saveArtistProfile (const juce::String& name)
{
    if (name.isEmpty()) return;
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    ArtistProfile profile;
    profile.name = name;
    profile.pitchMedianHz = diagnosis.pitchMedianHz;
    profile.pitchLowHz = diagnosis.pitchLowHz;
    profile.pitchHighHz = diagnosis.pitchHighHz;
    profile.noiseFloorDb = -60.0f;
    profile.dynRangeDb = 0.0f;
    artistProfiles[name] = profile;
    currentArtistName = name;
    learnedProfile = profile;
    hasLearnedProfile = true;
    storeProfilesIntoState();
}

void VocalDoctorAudioProcessor::loadArtistProfile (const juce::String& name)
{
    auto it = artistProfiles.find (name);
    if (it == artistProfiles.end()) return;
    learnedProfile = it->second;
    hasLearnedProfile = true;
    currentArtistName = name;
    // Loading a profile does NOT change any chain setting and does not
    // skip analysis — the next Analyze still measures this take fresh,
    // and only uses the profile as a reference for pitch range.
}

std::vector<juce::String> VocalDoctorAudioProcessor::getArtistProfileNames()
{
    std::vector<juce::String> names;
    for (auto& kv : artistProfiles) names.push_back (kv.first);
    return names;
}

void VocalDoctorAudioProcessor::storeProfilesIntoState()
{
    auto profiles = apvts.state.getChildWithName ("VocalDoctorProfiles");
    if (! profiles.isValid())
    {
        profiles = juce::ValueTree ("VocalDoctorProfiles");
        apvts.state.addChild (profiles, -1, nullptr);
    }
    profiles.removeAllChildren (nullptr);
    for (auto& kv : artistProfiles)
    {
        auto child = juce::ValueTree ("Profile");
        child.setProperty ("name", kv.second.name, nullptr);
        child.setProperty ("pitchMedianHz", kv.second.pitchMedianHz, nullptr);
        child.setProperty ("pitchLowHz", kv.second.pitchLowHz, nullptr);
        child.setProperty ("pitchHighHz", kv.second.pitchHighHz, nullptr);
        profiles.addChild (child, -1, nullptr);
    }
}

void VocalDoctorAudioProcessor::restoreProfilesFromState()
{
    artistProfiles.clear();
    auto profiles = apvts.state.getChildWithName ("VocalDoctorProfiles");
    if (! profiles.isValid()) return;
    for (int i = 0; i < profiles.getNumChildren(); ++i)
    {
        auto child = profiles.getChild (i);
        ArtistProfile p;
        p.name = child.getProperty ("name").toString();
        p.pitchMedianHz = (float) child.getProperty ("pitchMedianHz");
        p.pitchLowHz = (float) child.getProperty ("pitchLowHz");
        p.pitchHighHz = (float) child.getProperty ("pitchHighHz");
        if (p.name.isNotEmpty()) artistProfiles[p.name] = p;
    }
}

//==============================================================================
// Multiband: 3-band dynamic control, AFTER EQ/de-esser, BEFORE the main
// compressor. Low < 250 Hz (mud/rumble), Mid 250 Hz–4 kHz (presence/
// harshness), High > 4 kHz (sibilance/air). Each band has a static gain
// (lift or cut) plus a dynamic tamer: when the band's level passes its
// threshold, gain is pulled back 2:1 up to 12 dB. Each band has its own
// bypass. Mid band = input − low − high (Linkwitz-style split).
void VocalDoctorAudioProcessor::processMultiband (juce::AudioBuffer<float>& buffer)
{
    const int numCh = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();
    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    const float thr[3] = { get ("mbLowThreshold"), get ("mbMidThreshold"), get ("mbHighThreshold") };
    const float gainDb[3] = { get ("mbLowGain"), get ("mbMidGain"), get ("mbHighGain") };

    ensureBufferCapacity (mbLowBuffer, numCh, numSamples);
    ensureBufferCapacity (mbHighBuffer, numCh, numSamples);
    for (int ch = 0; ch < numCh; ++ch)
    {
        mbLowBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);
        mbHighBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);
    }
    juce::dsp::AudioBlock<float> lowBlock (mbLowBuffer);
    mbLowPass.process (juce::dsp::ProcessContextReplacing<float> (lowBlock));
    juce::dsp::AudioBlock<float> highBlock (mbHighBuffer);
    mbHighPass.process (juce::dsp::ProcessContextReplacing<float> (highBlock));

    const float atk = std::exp (-1.0f / (0.005f * (float) currentSampleRate));
    const float rel = std::exp (-1.0f / (0.100f * (float) currentSampleRate));
    for (int i = 0; i < numSamples; ++i)
    {
        for (int b = 0; b < 3; ++b)
        {
            if (mbBypassed[b].load()) continue;
            float bandLevel = 0.0f;
            for (int ch = 0; ch < numCh; ++ch)
            {
                const float s = (b == 0) ? mbLowBuffer.getSample (ch, i)
                              : (b == 2) ? mbHighBuffer.getSample (ch, i)
                              : buffer.getSample (ch, i) - mbLowBuffer.getSample (ch, i) - mbHighBuffer.getSample (ch, i);
                bandLevel = std::max (bandLevel, std::abs (s));
            }
            const float levelDb = juce::Decibels::gainToDecibels (bandLevel, -60.0f);
            const float coeff = levelDb > mbLevelDb[b] ? atk : rel;
            mbLevelDb[b] = coeff * mbLevelDb[b] + (1.0f - coeff) * levelDb;
            const float over = mbLevelDb[b] - thr[b];
            const float targetGR = over > 0.0f ? juce::jmin (12.0f, over * 0.5f) : 0.0f;
            const float grCoeff = targetGR > mbGR[b] ? atk : rel;
            mbGR[b] = grCoeff * mbGR[b] + (1.0f - grCoeff) * targetGR;
        }
    }
    // Apply per-band static gain + dynamic reduction, then sum back.
    for (int ch = 0; ch < numCh; ++ch)
    {
        auto* out = buffer.getWritePointer (ch);
        auto* low = mbLowBuffer.getWritePointer (ch);
        auto* high = mbHighBuffer.getWritePointer (ch);
        for (int i = 0; i < numSamples; ++i)
        {
            const float mid = out[i] - low[i] - high[i];
            const float g0 = juce::Decibels::decibelsToGain (gainDb[0] - (mbBypassed[0].load() ? 0.0f : mbGR[0]));
            const float g1 = juce::Decibels::decibelsToGain (gainDb[1] - (mbBypassed[1].load() ? 0.0f : mbGR[1]));
            const float g2 = juce::Decibels::decibelsToGain (gainDb[2] - (mbBypassed[2].load() ? 0.0f : mbGR[2]));
            out[i] = (mbBypassed[0].load() ? low[i] : low[i] * g0)
                   + (mbBypassed[1].load() ? mid : mid * g1)
                   + (mbBypassed[2].load() ? high[i] : high[i] * g2);
        }
    }
}

//==============================================================================
// Analysis API
void VocalDoctorAudioProcessor::startAnalysis()
{
    const float lengthSec = apvts.getRawParameterValue ("analysisLength")->load();
    captureTargetSamples = (int) (juce::jlimit (5.0f, 10.0f, lengthSec) * (float) currentSampleRate);
    captureTargetSamples = juce::jmin (captureTargetSamples, (int) captureBuffer.size());
    captureWritePos = 0;
    captureProgress = 0.0f;
    autoFixPending = false;
    analysisState = AnalysisState::Capturing;
}

void VocalDoctorAudioProcessor::cancelAnalysis()
{
    analysisState = AnalysisState::Idle;
    captureProgress = 0.0f;
}

VocalDoctorAudioProcessor::Diagnosis VocalDoctorAudioProcessor::getDiagnosisCopy()
{
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    return diagnosis;
}

std::vector<float> VocalDoctorAudioProcessor::getWaveformCopy()
{
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    return waveformDownsampled;
}

std::vector<float> VocalDoctorAudioProcessor::getSpectrumCopy()
{
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    return spectrumBandsDb;
}

std::vector<std::pair<float, float>> VocalDoctorAudioProcessor::getFlaggedRegions()
{
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    return flaggedRegions;
}

float VocalDoctorAudioProcessor::slotLoudnessEstimate (int slot) const
{
    if (slot < 0 || slot > 1 || ! slotValid[slot]) return 0.0f;
    // Chain param order: 0 hpf, 1 warmth, 2 mud, 3 presence, 4 deEssAmount,
    // 5 deEssFreq, 6 saturation, 7 compThreshold, 8 compRatio, 9 compAttack,
    // 10 compRelease, 11 compMix, 12 compMakeup, 13 air, 14 output,
    // 15 compKnee, 16 airFreq, 17 compAutoMakeup.
    const auto& s = abSlots[slot];
    const float thr = s[7], ratio = s[8], mix = s[11] * 0.01f;
    // Expected GR at a typical -12 dB vocal level, soft-knee ignored.
    const float diff = -12.0f - thr;
    float gr = (ratio > 1.0f && diff > 0.0f) ? diff * (1.0f - 1.0f / ratio) : 0.0f;
    if (s[17] > 0.5f) gr = 0.0f; // auto-makeup adds the GR back as makeup
    return s[12] + s[14] - gr * mix;
}

void VocalDoctorAudioProcessor::recallSlotMatched (int slot)
{
    if (slot < 0 || slot > 1 || ! slotValid[slot]) return;
    // Loudness-match: when showing the ORIGINAL (slot 0), bring it up to
    // the FIXED side's estimated loudness; when showing FIXED, no offset.
    if (slot == 0 && slotValid[1])
        compareGainDb = slotLoudnessEstimate (1) - slotLoudnessEstimate (0);
    else
        compareGainDb = 0.0f;
    recallSlot (slot);
}

//==============================================================================
// Fix API
void VocalDoctorAudioProcessor::applyAutoFix()
{
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    if (! diagnosis.valid || diagnosis.issues.empty())
        return;
    snapshotChain (undoSlot);
    undoValid = true;
    snapshotChain (abSlots[0]); slotValid[0] = true; // A = original
    for (auto& issue : diagnosis.issues)
    {
        if (issue.ignored || ! issue.hasFix) continue;
        for (auto& fix : issue.fixes)
            setChainParam (fix.first, fix.second);
        issue.applied = true;
    }
    snapshotChain (abSlots[1]); slotValid[1] = true; // B = fixed
}

void VocalDoctorAudioProcessor::applyIssue (int index)
{
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    if (! diagnosis.valid || index < 0 || index >= (int) diagnosis.issues.size())
        return;
    auto& issue = diagnosis.issues[(size_t) index];
    if (issue.ignored || ! issue.hasFix) return;
    if (! undoValid) { snapshotChain (undoSlot); undoValid = true; }
    if (! slotValid[0]) { snapshotChain (abSlots[0]); slotValid[0] = true; }
    for (auto& fix : issue.fixes)
        setChainParam (fix.first, fix.second);
    issue.applied = true;
    snapshotChain (abSlots[1]); slotValid[1] = true;
}

void VocalDoctorAudioProcessor::ignoreIssue (int index, bool ignore)
{
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    if (diagnosis.valid && index >= 0 && index < (int) diagnosis.issues.size())
        diagnosis.issues[(size_t) index].ignored = ignore;
}

void VocalDoctorAudioProcessor::undoAutoFix()
{
    if (! undoValid) return;
    for (int i = 0; i < 25; ++i)
        setChainParam (chainParamIds[i], undoSlot[(size_t) i]);
    std::lock_guard<std::mutex> lock (diagnosisMutex);
    for (auto& issue : diagnosis.issues) issue.applied = false;
}

void VocalDoctorAudioProcessor::snapshotSlot (int slot)
{
    if (slot < 0 || slot > 1) return;
    snapshotChain (abSlots[slot]);
    slotValid[slot] = true;
}

void VocalDoctorAudioProcessor::recallSlot (int slot)
{
    if (slot < 0 || slot > 1 || ! slotValid[slot]) return;
    for (int i = 0; i < 25; ++i)
        setChainParam (chainParamIds[i], abSlots[slot][(size_t) i]);
}

//==============================================================================
// Analysis internals — all on-device, no cloud / LLM / internet.
// FFT band energies + time-domain RMS windows + autocorrelation pitch.
float VocalDoctorAudioProcessor::bandEnergy (const std::vector<float>& mag, int fftSize,
                                            double sampleRate, float fLo, float fHi)
{
    const int binLo = juce::jmax (1, (int) (fLo * fftSize / sampleRate));
    const int binHi = juce::jmin (fftSize / 2, (int) (fHi * fftSize / sampleRate));
    float sum = 0.0f;
    for (int b = binLo; b <= binHi; ++b)
        sum += mag[(size_t) b] * mag[(size_t) b];
    return sum;
}

float VocalDoctorAudioProcessor::estimatePitchHz (const float* data, int numSamples, double sampleRate)
{
    const int minLag = (int) (sampleRate / 500.0); // 500 Hz top
    const int maxLag = juce::jmin (numSamples / 2, (int) (sampleRate / 70.0)); // 70 Hz bottom
    if (maxLag <= minLag) return 0.0f;
    float bestCorr = 0.0f; int bestLag = 0;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        float corr = 0.0f, e0 = 0.0f, e1 = 0.0f;
        for (int i = 0; i < numSamples - lag; i += 2) // stride 2: ~2x faster, still stable
        {
            corr += data[i] * data[i + lag];
            e0 += data[i] * data[i];
            e1 += data[i + lag] * data[i + lag];
        }
        const float norm = std::sqrt (e0 * e1) + 1e-12f;
        const float c = corr / norm;
        if (c > bestCorr) { bestCorr = c; bestLag = lag; }
    }
    if (bestCorr < 0.5f || bestLag == 0) return 0.0f;
    return (float) sampleRate / (float) bestLag;
}

void VocalDoctorAudioProcessor::runAnalysis()
{
    const int n = captureWritePos;
    const double sr = currentSampleRate;
    Diagnosis result;
    result.valid = true;

    if (n < (int) sr) // less than 1 s captured: not enough to diagnose
    {
        result.summary = "Not enough vocal captured — sing or speak for a few seconds, then Analyze again.";
        result.overallScore = 0.0f;
        std::lock_guard<std::mutex> lock (diagnosisMutex);
        diagnosis = result;
        waveformDownsampled.clear();
        flaggedRegions.clear();
        spectrumBandsDb.clear();
        analysisState = AnalysisState::Done;
        return;
    }

    // --- Time domain: peak, clipping, per-100 ms RMS windows ---
    float peak = 0.0f; int clipCount = 0;
    for (int i = 0; i < n; ++i)
    {
        const float a = std::abs (captureBuffer[(size_t) i]);
        peak = std::max (peak, a);
        if (a >= 0.99f) ++clipCount;
    }
    const int winLen = (int) (sr * 0.1); // 100 ms
    std::vector<float> winRmsDb;
    for (int start = 0; start + winLen <= n; start += winLen)
    {
        double sum = 0.0;
        for (int i = start; i < start + winLen; ++i)
            sum += (double) captureBuffer[(size_t) i] * captureBuffer[(size_t) i];
        winRmsDb.push_back (juce::Decibels::gainToDecibels ((float) std::sqrt (sum / winLen), -80.0f));
    }
    auto percentile = [] (std::vector<float> v, float p)
    {
        if (v.empty()) return -80.0f;
        std::sort (v.begin(), v.end());
        return v[(size_t) juce::jlimit (0, (int) v.size() - 1, (int) (p * (float) (v.size() - 1)))];
    };
    const float p10 = percentile (winRmsDb, 0.10f);
    const float p90 = percentile (winRmsDb, 0.90f);
    const float dynRangeDb = p90 - p10;
    const float noiseFloorDb = p10; // quietest 10% of windows ≈ room / breath noise

    // Overall loudness of this take (LUFS-style, same approximation as the
    // live meters) and the trim needed to hit the user's loudness target.
    double captureSumSq = 0.0;
    for (int i = 0; i < n; ++i)
        captureSumSq += (double) captureBuffer[(size_t) i] * captureBuffer[(size_t) i];
    const float measuredLufs = juce::Decibels::gainToDecibels (
        (float) std::sqrt (captureSumSq / (double) n + 1e-12), -60.0f) + 0.691f;
    const float loudnessTarget = apvts.getRawParameterValue ("loudnessTarget")->load();
    const float loudnessTrimDb = juce::jlimit (-6.0f, 6.0f, loudnessTarget - measuredLufs);
    result.measuredLoudnessLufs = measuredLufs;
    result.loudnessTrimDb = loudnessTrimDb;

    // --- Spectrum: averaged FFT magnitude^2 ---
    constexpr int fftOrder = 12, fftSize = 1 << fftOrder;
    juce::dsp::FFT fft (fftOrder);
    std::vector<float> mag ((size_t) fftSize / 2 + 1, 0.0f);
    std::vector<float> fftBuf ((size_t) fftSize * 2, 0.0f);
    int fftWindows = 0;
    for (int start = 0; start + fftSize <= n; start += fftSize / 2)
    {
        std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
        for (int i = 0; i < fftSize; ++i)
        {
            const float w = 0.5f * (1.0f - std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) fftSize));
            fftBuf[(size_t) i] = captureBuffer[(size_t) (start + i)] * w;
        }
        fft.performFrequencyOnlyForwardTransform (fftBuf.data());
        for (size_t b = 0; b < mag.size(); ++b)
            mag[b] += fftBuf[b] * fftBuf[b];
        ++fftWindows;
    }
    if (fftWindows > 0)
        for (auto& m : mag) m /= (float) fftWindows;
    const float totalEnergy = bandEnergy (mag, fftSize, sr, 20.0f, 20000.0f) + 1e-12f;
    // 10-band spectrum for the target-curve display (dB relative to 1 kHz).
    std::vector<float> spectrumDb;
    {
        const float ref = bandEnergy (mag, fftSize, sr, 800.0f, 1250.0f) + 1e-12f;
        static const float bandEdges[11] = { 40, 90, 180, 350, 700, 1400, 2800, 5000, 8000, 12000, 20000 };
        for (int b = 0; b < 10; ++b)
        {
            const float e = bandEnergy (mag, fftSize, sr, bandEdges[b], bandEdges[b + 1]);
            spectrumDb.push_back (juce::Decibels::gainToDecibels (std::sqrt (e / ref), -60.0f));
        }
    }
    const float rumbleRatio = bandEnergy (mag, fftSize, sr, 20.0f, 80.0f) / totalEnergy;
    const float lowMidEnergy = bandEnergy (mag, fftSize, sr, 80.0f, 1000.0f) + 1e-12f;
    const float mudRatio = bandEnergy (mag, fftSize, sr, 200.0f, 400.0f) / lowMidEnergy;
    const float harshRatio = bandEnergy (mag, fftSize, sr, 2000.0f, 5000.0f) / totalEnergy;
    const float sibRatio = bandEnergy (mag, fftSize, sr, 4000.0f, 8000.0f) / totalEnergy;
    const float airRatio = bandEnergy (mag, fftSize, sr, 10000.0f, 20000.0f) / totalEnergy;
    const float warmthRatio = bandEnergy (mag, fftSize, sr, 100.0f, 300.0f) / totalEnergy;

    // --- Pitch stability: autocorrelation f0 per 200 ms, cents std vs median ---
    std::vector<float> pitches;
    for (int start = 0; start + 2048 <= n; start += (int) (sr * 0.2))
    {
        const float f0 = estimatePitchHz (&captureBuffer[(size_t) start], 2048, sr);
        if (f0 > 0.0f) pitches.push_back (f0);
    }
    // --- Pitch: per-vocal, per-session. No singer profile is assumed:
    // median / low / high are measured from THIS take, and pitch wobble is
    // measured against the SONG's key/scale (user-set), not against one
    // "correct" voice. Language-agnostic: pitch + spectrum only, no words.
    float pitchStdCents = 0.0f;
    float pitchMedianHz = 0.0f, pitchLowHz = 0.0f, pitchHighHz = 0.0f;
    if (pitches.size() >= 5)
    {
        std::vector<float> sorted = pitches;
        std::sort (sorted.begin(), sorted.end());
        pitchMedianHz = sorted[sorted.size() / 2];
        pitchLowHz = sorted[(size_t) (0.10f * (float) (sorted.size() - 1))];
        pitchHighHz = sorted[(size_t) (0.90f * (float) (sorted.size() - 1))];
        // Scale notes for the selected key/scale.
        const int keyIndex = (int) apvts.getRawParameterValue ("key")->load();
        const int scaleIndex = (int) apvts.getRawParameterValue ("scale")->load();
        static const int scaleNotes[4][7] = {
            { 0, 2, 4, 5, 7, 9, 11 },  // Major
            { 0, 2, 3, 5, 7, 8, 10 },  // Minor
            { 0, 2, 4, 7, 9, 0, 0 },   // Pentatonic Major (5 notes)
            { 0, 3, 5, 7, 10, 0, 0 }   // Pentatonic Minor (5 notes)
        };
        const int scaleLen = (scaleIndex >= 2) ? 5 : 7;
        double var = 0.0;
        for (float f : pitches)
        {
            const double midi = 69.0 + 12.0 * std::log2 ((double) f / 440.0);
            // Nearest note in the selected key/scale, any octave.
            double bestDev = 1200.0;
            for (int oct = -2; oct <= 3; ++oct)
                for (int s = 0; s < scaleLen; ++s)
                {
                    const double noteMidi = 12.0 * (double) oct + 60.0 + (double) keyIndex
                                            + (double) scaleNotes[scaleIndex][s];
                    const double dev = std::abs (midi - noteMidi) * 100.0;
                    bestDev = std::min (bestDev, dev);
                }
            var += bestDev * bestDev;
        }
        pitchStdCents = (float) std::sqrt (var / (double) pitches.size());
    }

    // --- Build the ranked diagnosis ---
    // --- Music context for this run: style targets + tempo-aware release.
    // A ballad and a rap vocal do NOT get the same compressor or air.
    const int styleIndex = (int) apvts.getRawParameterValue ("style")->load();
    const auto style = styleTargets (styleIndex);
    const float tempoBpm = apvts.getRawParameterValue ("tempo")->load();
    // Release follows the beat: ~1/4 beat, clamped to a usable range.
    const float tempoReleaseMs = juce::jlimit (60.0f, 250.0f, 60000.0f / tempoBpm * 0.25f);
    static const char* keyNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static const char* scaleNames[4] = { "Major", "Minor", "Pentatonic Major", "Pentatonic Minor" };
    static const char* styleNames[5] = { "Ballad", "Pop", "R&B", "Rap", "Rock" };
    result.pitchMedianHz = pitchMedianHz;
    result.pitchLowHz = pitchLowHz;
    result.pitchHighHz = pitchHighHz;
    result.keyName = keyNames[juce::jlimit (0, 11, (int) apvts.getRawParameterValue ("key")->load())];
    result.scaleName = scaleNames[juce::jlimit (0, 3, (int) apvts.getRawParameterValue ("scale")->load())];
    result.styleName = styleNames[juce::jlimit (0, 4, styleIndex)];
    result.artistName = currentArtistName; // "" = fresh analysis, no profile

    auto addIssue = [&result] (const char* id, const juce::String& title, const juce::String& detail,
                               const juce::String& measured, float severity, bool hasFix,
                               std::vector<std::pair<juce::String, float>> fixes = {})
    {
        Issue issue;
        issue.id = id; issue.title = title; issue.detail = detail;
        issue.measured = measured; issue.severity = severity;
        issue.hasFix = hasFix; issue.fixes = std::move (fixes);
        result.issues.push_back (std::move (issue));
    };

    if (clipCount > 0)
        addIssue ("clip", "Clipping — the vocal is hitting the ceiling",
                  "Samples are hitting full scale, which sounds harsh and distorted. Output was pulled down and the compressor threshold lowered.",
                  juce::String (clipCount) + " clipped samples", 92.0f, true,
                  { { "output", -3.0f }, { "compThreshold", -26.0f } });

    if (rumbleRatio > 0.08f)
        addIssue ("rumble", "Low rumble under the vocal",
                  "A lot of energy below 80 Hz — room noise, mic handling or breath. The rumble cut was raised to clean it out.",
                  juce::String ((int) (rumbleRatio * 100.0f)) + "% of energy below 80 Hz",
                  juce::jlimit (20.0f, 95.0f, rumbleRatio * 500.0f), true,
                  { { "hpf", rumbleRatio > 0.15f ? 120.0f : 100.0f } });

    if (mudRatio > 0.22f)
        addIssue ("mud", "Mud around 250 Hz",
                  "The low-mids are crowding the vocal and making it sound boxy. The mud cleaner was turned up at 350 Hz, and the multiband low band was set to tame the boom.",
                  juce::String ((int) (mudRatio * 100.0f)) + "% of low-mid energy at 200-400 Hz",
                  juce::jlimit (20.0f, 90.0f, (mudRatio - 0.20f) * 400.0f), true,
                  { { "mud", mudRatio > 0.30f ? 4.0f : 3.0f },
                    { "mbLowThreshold", -30.0f }, { "mbLowGain", -3.0f } });

    if (harshRatio > 0.18f)
        addIssue ("harsh", "Harshness in the 2-5 kHz range",
                  "Too much bite in the upper mids — tiring on the ear at volume. Presence was pulled back, and the multiband mid band was set to control it.",
                  juce::String ((int) (harshRatio * 100.0f)) + "% of energy at 2-5 kHz",
                  juce::jlimit (20.0f, 85.0f, (harshRatio - 0.16f) * 500.0f), true,
                  { { "presence", -2.5f },
                    { "mbMidThreshold", -28.0f }, { "mbMidGain", -2.0f } });

    if (sibRatio > 0.20f)
        addIssue ("sibilance", "Harsh S sounds",
                  "Sibilance (4-8 kHz) is jumping out of the vocal. The de-esser was turned up — to the level that fits this style, not a fixed amount — and the multiband high band was set to tame it.",
                  juce::String ((int) (sibRatio * 100.0f)) + "% of energy at 4-8 kHz",
                  juce::jlimit (20.0f, 90.0f, (sibRatio - 0.18f) * 500.0f), true,
                  { { "deEssAmount", style[4] }, { "deEssFreq", 6500.0f },
                    { "mbHighThreshold", -30.0f }, { "mbHighGain", -2.0f } });

    if (dynRangeDb > 12.0f)
        addIssue ("uneven", "Uneven level — verses quiet, choruses loud",
                  "The level swings a long way between quiet and loud phrases. The compressor was set to even it out for this style and tempo, with auto-makeup so it doesn't get quieter.",
                  juce::String (dynRangeDb, 1) + " dB between quiet and loud phrases",
                  juce::jlimit (25.0f, 90.0f, (dynRangeDb - 10.0f) * 6.0f), true,
                  { { "compThreshold", style[0] }, { "compRatio", style[1] },
                    { "compAttack", style[2] }, { "compRelease", tempoReleaseMs },
                    { "compMix", 85.0f }, { "compKnee", 6.0f }, { "compAutoMakeup", 1.0f } });

    if (airRatio < 0.02f)
        addIssue ("dull", "No air / dull top end",
                  "Almost nothing above 10 kHz — the vocal sounds closed-in and dull. Air was added at 10 kHz, to the amount that fits this style, and the multiband high band was lifted.",
                  juce::String ((int) (airRatio * 100.0f)) + "% of energy above 10 kHz",
                  juce::jlimit (15.0f, 70.0f, (0.02f - airRatio) * 2000.0f), true,
                  { { "air", style[3] }, { "airFreq", 10000.0f },
                    { "mbHighGain", 4.0f }, { "mbHighThreshold", -20.0f } });

    if (std::abs (loudnessTrimDb) > 1.0f)
        addIssue ("loudness", loudnessTrimDb > 0.0f ? "Vocal is too quiet for the mix" : "Vocal is too loud for the mix",
                  "This take sits away from your loudness target for the mix. The loudness trim was set to bring it to target — the soft-clip limiter at the output makes sure it still never clips.",
                  juce::String (measuredLufs, 1) + " LUFS measured, target " + juce::String (loudnessTarget, 0) + " LUFS",
                  juce::jlimit (15.0f, 60.0f, std::abs (loudnessTrimDb) * 8.0f), true,
                  { { "loudnessTrim", loudnessTrimDb } });

    if (warmthRatio < 0.05f && mudRatio <= 0.22f)
        addIssue ("thin", "Thin vocal — no body in the low mids",
                  "Very little warmth (100-300 Hz), so the vocal sounds thin. Warmth was added.",
                  juce::String ((int) (warmthRatio * 100.0f)) + "% of energy at 100-300 Hz",
                  45.0f, true, { { "warmth", 2.5f } });

    if (noiseFloorDb > -45.0f)
        addIssue ("noise", "High noise floor between phrases",
                  "The quiet parts are noisy — room tone or a noisy chain. The rumble cut helps a little, but the room itself is the real fix.",
                  juce::String (noiseFloorDb, 1) + " dB noise floor",
                  juce::jlimit (15.0f, 60.0f, (noiseFloorDb + 45.0f) * 2.0f), true,
                  { { "hpf", 90.0f } });

    if (pitchStdCents > 40.0f)
        addIssue ("pitch", "Pitch wanders between notes",
                  "Pitch drifts noticeably from the notes in " + result.keyName + " " + result.scaleName
                  + " — the key and scale you set for this song. Vocal Doctor doesn't tune pitch — use Late Reactz AutoTune, set to the same key and scale, for that. No setting was changed for this one.",
                  juce::String ((int) pitchStdCents) + " cents off the " + result.keyName + " " + result.scaleName + " notes",
                  juce::jlimit (20.0f, 80.0f, pitchStdCents), false);

    std::sort (result.issues.begin(), result.issues.end(),
               [] (const Issue& a, const Issue& b) { return a.severity > b.severity; });

    float worst = 0.0f;
    for (auto& i : result.issues) worst = std::max (worst, i.severity);
    result.overallScore = result.issues.empty() ? 95.0f
                                                : juce::jlimit (5.0f, 98.0f, 100.0f - worst * 0.7f);
    if (result.issues.empty())
        result.summary = "Clean vocal — nothing major found. No fixes needed.";
    else
        result.summary = juce::String ((int) result.issues.size())
            + (result.issues.size() == 1 ? " issue found — " : " issues found — ")
            + "worst: " + result.issues.front().title + ".";
    // Per-vocal context line: this singer's measured range + the song context.
    if (pitchMedianHz > 0.0f)
        result.summary += " This vocal: " + juce::String ((int) pitchMedianHz) + " Hz median ("
            + juce::String ((int) pitchLowHz) + "-" + juce::String ((int) pitchHighHz)
            + " Hz), " + result.keyName + " " + result.scaleName + ", " + result.styleName + "."
            + (result.artistName.isNotEmpty() ? " Profile: " + result.artistName + "." : "");

    // --- Waveform (512 peak points) + flagged loud/quiet regions ---
    std::vector<float> wave;
    const int wavePoints = 512;
    const int perPoint = juce::jmax (1, n / wavePoints);
    for (int p = 0; p < wavePoints; ++p)
    {
        float pk = 0.0f;
        const int start = p * perPoint;
        for (int i = start; i < juce::jmin (n, start + perPoint); ++i)
            pk = std::max (pk, std::abs (captureBuffer[(size_t) i]));
        wave.push_back (pk);
    }
    std::vector<std::pair<float, float>> flagged;
    bool inFlag = false; float flagStart = 0.0f;
    for (size_t w = 0; w < winRmsDb.size(); ++w)
    {
        const bool loud = winRmsDb[w] > -12.0f; // loud / near-clipping phrase
        if (loud && ! inFlag) { inFlag = true; flagStart = (float) w / (float) winRmsDb.size(); }
        if (! loud && inFlag)
        {
            flagged.emplace_back (flagStart, (float) w / (float) winRmsDb.size());
            inFlag = false;
        }
    }
    if (inFlag) flagged.emplace_back (flagStart, 1.0f);

    const bool autoFixOn = apvts.getRawParameterValue ("autoFix")->load() > 0.5f;
    {
        std::lock_guard<std::mutex> lock (diagnosisMutex);
        diagnosis = result;
        waveformDownsampled = std::move (wave);
        flaggedRegions = std::move (flagged);
        spectrumBandsDb = std::move (spectrumDb);
    }
    analysisState = AnalysisState::Done;
    // Auto-Fix ON (default): apply automatically, no asking first.
    // The flag is consumed at the top of the next processBlock so the fix
    // also happens with the editor closed.
    if (autoFixOn)
        autoFixPending = true;
}

//==============================================================================
// Audio path — capture for analysis first, then the Vocal Chain DSP.
void VocalDoctorAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numCh = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();

    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, numSamples);

    inputLevel = buffer.getMagnitude (0, numSamples);

    // Automatic Auto-Fix after an analysis (default ON, toggle in the UI).
    if (autoFixPending.exchange (false))
        applyAutoFix();

    // --- Capture (mono mix) while analysing ---
    if (analysisState.load() == AnalysisState::Capturing && captureTargetSamples > 0)
    {
        for (int i = 0; i < numSamples && captureWritePos < captureTargetSamples; ++i)
        {
            float mono = 0.0f;
            for (int ch = 0; ch < numCh; ++ch)
                mono += buffer.getSample (ch, i);
            captureBuffer[(size_t) captureWritePos++] = mono / (float) juce::jmax (1, numCh);
        }
        captureProgress = (float) captureWritePos / (float) captureTargetSamples;
        if (captureWritePos >= captureTargetSamples)
        {
            analysisState = AnalysisState::Analysing;
            runAnalysis(); // one-off, on the audio thread
        }
    }

    if (bypassed.load())
    {
        gainReductionDb = 0.0f;
        outputLevel = inputLevel.load();
        return;
    }

    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    updateFilters();

    juce::dsp::AudioBlock<float> block (buffer);
    juce::dsp::ProcessContextReplacing<float> ctx (block);

    if (! sectionBypassed[0].load())
        highPass.process (ctx);                       // 1. Rumble cut
    if (! sectionBypassed[1].load())
    {
        lowShelf.process (ctx);                       // 2. EQ
        midBell.process (ctx);
        highBell.process (ctx);
    }

    // 3. De-esser
    const float deEssAmt = get ("deEssAmount") * 0.01f;
    if (deEssAmt > 0.0f && ! sectionBypassed[2].load())
    {
        ensureBufferCapacity (sibBuffer, numCh, numSamples);
        for (int ch = 0; ch < numCh; ++ch)
            sibBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);
        juce::dsp::AudioBlock<float> sibBlock (sibBuffer);
        deEssBand.process (juce::dsp::ProcessContextReplacing<float> (sibBlock));
        const float threshold = juce::Decibels::decibelsToGain (-10.0f - 25.0f * deEssAmt);
        const float atk = std::exp (-1.0f / (0.001f * (float) currentSampleRate));
        const float rel = std::exp (-1.0f / (0.030f * (float) currentSampleRate));
        const float gainAtk = std::exp (-1.0f / (0.0005f * (float) currentSampleRate));
        const float gainRel = std::exp (-1.0f / (0.030f * (float) currentSampleRate));
        for (int i = 0; i < numSamples; ++i)
        {
            float level = 0.0f;
            for (int ch = 0; ch < numCh; ++ch)
                level = std::max (level, std::abs (sibBuffer.getSample (ch, i)));
            const float coeff = level > deEssEnvelope ? atk : rel;
            deEssEnvelope = coeff * deEssEnvelope + (1.0f - coeff) * level;
            float targetGain = 1.0f;
            if (deEssEnvelope > threshold)
                targetGain = std::pow (threshold / deEssEnvelope, 0.5f);
            const float gCoeff = targetGain < deEssGainSmooth ? gainAtk : gainRel;
            deEssGainSmooth = gCoeff * deEssGainSmooth + (1.0f - gCoeff) * targetGain;
            const float cut = 1.0f - deEssGainSmooth;
            if (cut > 0.0f)
                for (int ch = 0; ch < numCh; ++ch)
                    buffer.getWritePointer (ch)[i] -= sibBuffer.getSample (ch, i) * cut;
        }
    }

    // 4. Warm Glow
    const float sat = get ("saturation") * 0.01f;
    if (sat > 0.0f && ! sectionBypassed[3].load())
    {
        const float drive = 1.0f + sat * 3.2f;
        for (int ch = 0; ch < numCh; ++ch)
        {
            auto* d = buffer.getWritePointer (ch);
            for (int i = 0; i < numSamples; ++i)
                d[i] = std::tanh (drive * d[i]) / drive;
        }
    }

    // 4b. Multiband (3-band dynamic control) — after EQ/de-esser/Warm Glow,
    // before the main compressor.
    processMultiband (buffer);

    // 5. Compressor (custom soft-knee, stereo-linked, true GR)
    if (! sectionBypassed[4].load())
    {
        const float mix = get ("compMix") * 0.01f;
        ensureBufferCapacity (dryBuffer, numCh, numSamples);
        for (int ch = 0; ch < numCh; ++ch)
            dryBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);
        const float thr = get ("compThreshold");
        const float ratio = get ("compRatio");
        const float knee = get ("compKnee");
        const float atkC = std::exp (-1.0f / (get ("compAttack") * 0.001f * (float) currentSampleRate));
        const float relC = std::exp (-1.0f / (get ("compRelease") * 0.001f * (float) currentSampleRate));
        const bool autoMakeup = get ("compAutoMakeup") > 0.5f;
        for (int i = 0; i < numSamples; ++i)
        {
            float level = 0.0f;
            for (int ch = 0; ch < numCh; ++ch)
                level = std::max (level, std::abs (buffer.getSample (ch, i)));
            const float levelDb = juce::Decibels::gainToDecibels (level, -60.0f);
            const float detCoeff = levelDb > compLevelDb ? atkC : relC;
            compLevelDb = detCoeff * compLevelDb + (1.0f - detCoeff) * levelDb;
            const float targetGR = kneeGainReduction (compLevelDb, thr, ratio, knee);
            const float grCoeff = targetGR > compSmoothedGR ? atkC : relC;
            compSmoothedGR = grCoeff * compSmoothedGR + (1.0f - grCoeff) * targetGR;
            if (compSmoothedGR > compDisplayGR) compDisplayGR = compSmoothedGR;
            else compDisplayGR *= 0.9995f;
            const float gain = juce::Decibels::decibelsToGain (-compSmoothedGR);
            for (int ch = 0; ch < numCh; ++ch)
                buffer.getWritePointer (ch)[i] *= gain;
        }
        gainReductionDb = compDisplayGR;
        compAutoMakeupDb += 0.02f * (compSmoothedGR - compAutoMakeupDb);
        compAutoMakeupDb = juce::jlimit (0.0f, 12.0f, compAutoMakeupDb);
        const float makeup = get ("compMakeup") + (autoMakeup ? compAutoMakeupDb : 0.0f);
        buffer.applyGain (juce::Decibels::decibelsToGain (makeup));
        for (int ch = 0; ch < numCh; ++ch)
        {
            auto* wet = buffer.getWritePointer (ch);
            auto* dry = dryBuffer.getReadPointer (ch);
            for (int i = 0; i < numSamples; ++i)
                wet[i] = dry[i] * (1.0f - mix) + wet[i] * mix;
        }
    }
    else
    {
        compDisplayGR *= 0.9f;
        gainReductionDb = compDisplayGR;
    }

    // 6. Air + 7. Output: output knob + loudness trim (to hit the loudness
    // target) + loudness-matched compare gain, then the soft-clip limiter
    // (clip guard — output is bounded at 1.0, it can never hard-clip).
    if (! sectionBypassed[5].load())
        airShelf.process (ctx);
    buffer.applyGain (juce::Decibels::decibelsToGain (get ("output") + get ("loudnessTrim") + compareGainDb.load()));
    float blockPeak = 0.0f;
    double blockSumSq = 0.0;
    for (int ch = 0; ch < numCh; ++ch)
    {
        auto* d = buffer.getWritePointer (ch);
        for (int i = 0; i < numSamples; ++i)
        {
            d[i] = softClip (d[i]);
            blockPeak = std::max (blockPeak, std::abs (d[i]));
            blockSumSq += (double) d[i] * d[i];
        }
    }
    // Loudness meters (LUFS-style): momentary 400 ms, short-term 3 s.
    // K-weighting is approximated by the standard +0.691 dB offset on the
    // RMS level; true peak is estimated from the sample peak plus an
    // inter-sample allowance. Labelled LUFS-style in the UI, not BS.1770.
    const float blockRms = (float) std::sqrt (blockSumSq / (double) (numSamples * numCh) + 1e-12);
    const float momCoeff = std::exp (-1.0f / (0.400f * (float) currentSampleRate / (float) numSamples));
    const float stCoeff = std::exp (-1.0f / (3.0f * (float) currentSampleRate / (float) numSamples));
    loudnessMomSmooth = momCoeff * loudnessMomSmooth + (1.0f - momCoeff) * blockRms;
    loudnessStSmooth = stCoeff * loudnessStSmooth + (1.0f - stCoeff) * blockRms;
    loudnessMomentary = juce::Decibels::gainToDecibels (loudnessMomSmooth, -60.0f) + 0.691f;
    loudnessShortTerm = juce::Decibels::gainToDecibels (loudnessStSmooth, -60.0f) + 0.691f;
    truePeakHold = std::max (truePeakHold * 0.999f, blockPeak * 1.03f);
    truePeakDb = juce::Decibels::gainToDecibels (truePeakHold, -60.0f);
    outputLevel = buffer.getMagnitude (0, numSamples);
}

//==============================================================================
juce::AudioProcessorEditor* VocalDoctorAudioProcessor::createEditor()
{
    return new VocalDoctorAudioProcessorEditor (*this);
}

void VocalDoctorAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    storeProfilesIntoState();
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
}

void VocalDoctorAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml != nullptr && xml->hasTagName (apvts.state.getType()))
    {
        apvts.replaceState (juce::ValueTree::fromXml (*xml));
        restoreProfilesFromState();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VocalDoctorAudioProcessor();
}
