# Late Reactz Vocal Doctor — v1

A new, separate plugin — NOT AutoTune, NOT the Vocal Chain. An AI-style
vocal analyser (on-device only: no cloud, no LLM, no internet) that
analyses the actual vocal waveform, tells you what's wrong in plain
language, recommends fixes, and can apply them.

macOS only, AU + VST3, JUCE 8.0.8, C++17, bundle
`com.latereactz.vocaldoctor`, plugin code `Vdoc`.

## Workflow (Ozone Assistant in spirit, vocal-only — not a mastering suite)

One **Analyze** step, then a suggested chain against a target, then
Auto-Fix applies it, then you tweak. No mastering, no multi-band
mastering, no loudness-for-mastering, no codec preview, no stereo
widening, no master-bus processing. Everything serves one job: make
THIS vocal sound perfect in its mix.

1. **Analyze** — press Analyze Vocal (or Learn / Re-analyze for a
   different artist) and sing/speak for 5–10 s. The plugin captures the
   vocal and measures, from the waveform itself: pitch stability
   (against the song's Key/Scale), level/dynamics unevenness, spectral
   balance (mud 200–400 Hz, harshness 2–5 kHz, sibilance 4–8 kHz, air
   >10 kHz), low-end rumble, noise floor and clipping.
2. **Diagnose** — a ranked list in plain language, e.g. "Mud around
   250 Hz", "Harsh S sounds", "Uneven level — verses quiet, choruses
   loud", each with a measured value and a severity. The waveform shows
   flagged loud regions; the spectrum display shows the measured vocal
   against a healthy vocal target curve (teal bars vs amber target line).
3. **Recommend / Auto-Fix** — each issue maps to specific chain
   settings. **Auto-Fix is ON by default: fixes apply automatically
   after analysis, without asking first.** Every auto-applied parameter
   stays fully editable in the UI afterwards. The Auto-Fix toggle
   switches to manual-only mode (nothing changes until you press Apply
   on an issue). Per-issue Apply / Ignore, Undo, and A/B (original vs
   fixed) are included, plus a loudness-matched Before/After compare
   (Compare button) so you compare tone, not volume. Per-module bypass
   (Clean Up / Tone / De-Esser / Warm Glow / Compressor / Air) and
   per-band multiband bypass let you hear exactly what each part does.

## Adapts to EACH artist — not tuned for one singer

- **Per-vocal, per-session:** every Analyze run re-measures THAT
  singer's pitch range (median / low / high), timbre, dynamics,
  sibilance, mud/harshness, noise and level. No hard-coded singer
  profile, no one-artist preset.
- **Language-agnostic:** detection is pitch, spectrum, dynamics and
  sibilance energy — NOT words, language or lyrics. Works for English,
  Hindi, Punjabi, Spanish, any language, so long as the vocal sits in
  the music.
- **Music-context aware:** Key / Scale, tempo (BPM) and style
  (Ballad / Pop / R&B / Rap / Rock) shape the fixes. A soft ballad gets
  gentle, slow compression (−20 dB / 2:1 / 20 ms attack, air +6 dB); a
  punchy rap vocal gets harder, faster compression (−26 dB / 4:1 /
  5 ms attack, air +3 dB). Compressor release follows the beat
  (~1/4 beat from the tempo). Pitch wobble is measured against the
  notes of the selected key/scale. No single "ideal" vocal is forced.
- **Per-artist memory (optional):** save a profile (name + learned
  pitch range) for a returning artist so they start closer. Never
  required — a new artist always starts from a fresh analysis, and
  loading a profile never changes a chain setting or skips analysis.
- **Learn / Re-analyze:** if a different artist sings into the same
  session, press it — the profile is cleared and analysis re-runs
  fresh, so the fixes re-adapt to the new vocal.

## Chain order

High-pass → EQ (warmth / mud / presence) → de-esser → Warm Glow
saturation → **multiband (3-band)** → compressor → air shelf → output
(with loudness trim + soft-clip limiter).

### Multiband (3-band dynamic control)

After the EQ/de-esser, before the main compressor. Low < 250 Hz
(mud/rumble), Mid 250 Hz–4 kHz (presence/harshness), High > 4 kHz
(sibilance/air). Each band has a static gain (lift or cut) plus a
dynamic tamer (2:1 pull-back, up to 12 dB, when the band passes its
threshold), and its own bypass. Auto-Fix sets per-band thresholds/gains
from the analysis — e.g. tames a boomy low band, controls a harsh mid
band, lifts a dull high band. All tweakable.

### Loudness

- **Meters (LUFS-style):** momentary (400 ms), short-term (3 s) and a
  true-peak estimate (dBTP), shown live in the UI. K-weighting is
  approximated (+0.691 dB on RMS); labelled LUFS-style, not BS.1770.
- **Target:** a loudness target control (default −18 LUFS) for THIS
  vocal in its mix — NOT a mastering −14 LUFS master target. Auto-Fix
  measures the take and sets the loudness trim to hit the target
  (clamped ±6 dB), and a loudness issue appears in the diagnosis when
  the take is more than 1 dB off target.
- **Clip guard:** a soft-clip limiter at the output bounds the signal
  at 1.0, so the vocal never hard-clips, even after the trim.

## Parameters

Chain (25, all in Undo / A-B): `hpf, warmth, mud, presence,
deEssAmount, deEssFreq, saturation, compThreshold, compRatio,
compAttack, compRelease, compMix, compMakeup, air, output, compKnee,
airFreq, compAutoMakeup, mbLowThreshold, mbLowGain, mbMidThreshold,
mbMidGain, mbHighThreshold, mbHighGain, loudnessTrim`.
Context / analysis (never changed by Auto-Fix): `analysisLength`
(5–10 s), `autoFix` (default ON), `tempo`, `key`, `scale`, `style`,
`loudnessTarget`.

Pitch is diagnosis-only: if pitch wanders from the song's key/scale,
Vocal Doctor says so and changes nothing — use Late Reactz AutoTune
(set to the same key/scale) for tuning.

## Build

- JUCE 8.0.8, C++17, macOS only, AU + VST3, bundle
  `com.latereactz.vocaldoctor`.
- macOS build runs in GitHub Actions (`.github/workflows/build.yml`).
  **Not pushed to GitHub yet — local build only.**
- Linux VST3 compile check only proves it builds and loads; macOS
  AU/VST3 needs the Actions run. Real-vocal testing still needs Edwin.
