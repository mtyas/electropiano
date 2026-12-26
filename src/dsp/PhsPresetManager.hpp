#pragma once

#include "PhsParameters.hpp"
#include <string>
#include <vector>
#include <array>
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <cstdlib>
#include <initializer_list>

namespace phs {

enum class PresetCategory : int {
    All = 0,
    RhodesVintage,
    Wurlitzer,
    DynoMod80s,
    AmbientFX,
    User,
    OtherKeyboards // after User: the numbers are in users' preset files
};

inline const char* getCategoryName(PresetCategory cat) {
    switch (cat) {
        case PresetCategory::All: return "All Categories";
        case PresetCategory::RhodesVintage: return "Rhodes Vintage";
        case PresetCategory::Wurlitzer: return "Wurlitzer Reeds";
        case PresetCategory::DynoMod80s: return "Dyno & Mod 80s";
        case PresetCategory::AmbientFX: return "Ambient & FX";
        case PresetCategory::User: return "User Presets";
        case PresetCategory::OtherKeyboards: return "Clavinet, Grand & Pianet";
    }
    return "General";
}

// The instrument that a set of values plays. The window's instrument row, the preset groups and the names all go by this:
// a Rhodes and a Wurlitzer are only that with their own resonator and pickup; anything else mixed from their parts is a Hybrid.
enum InstrumentKind { kKindRhodes = 0, kKindWurlitzer, kKindClavinet, kKindGrand, kKindPianet, kKindHybrid, kNumKinds };
static constexpr const char* kKindNames[kNumKinds] = {"Rhodes", "Wurlitzer", "Clavinet", "Electric Grand", "Pianet", "Hybrid"};

inline InstrumentKind instrumentKind(const float* values) {
    switch (stepIndex(values[kParamKeyboard], 3)) {
        case kInstClavinet: return kKindClavinet;
        case kInstGrand: return kKindGrand;
        case kInstPianet: return kKindPianet;
        default: break;
    }
    const bool reed = stepIndex(values[kParamResonator], 1) == 1, electrostatic = stepIndex(values[kParamPickupType], 1) == 1;
    const int model = stepIndex(values[kParamModelType], 3);
    if (!reed && !electrostatic && model <= 1) return kKindRhodes;
    if (reed && electrostatic && model == 2) return kKindWurlitzer;
    return kKindHybrid;
}

inline std::string instrumentName(const float* values) {
    const InstrumentKind kind = instrumentKind(values);
    if (kind == kKindWurlitzer) return "Wurlitzer 200A";
    if (kind != kKindRhodes) return kKindNames[kind];
    static const char* years[3] = {"Rhodes Mk I", "Rhodes Mk II", "Rhodes Mk V"};
    const int year = stepIndex(values[kParamEra], 2);
    if (stepIndex(values[kParamModelType], 3) == 1) return year == 0 ? "Rhodes Dyno" : std::string(years[year]) + " Dyno";
    return years[year];
}

struct PresetItem {
    std::string name;
    PresetCategory category;
    std::string author;
    std::string description;
    bool isUserPreset = false;
    bool isFavorite = false;
    std::string filePath; // For user presets on disk
    std::array<float, kNumParams> values{};
};

// -----------------------------------------------------------------------------
// Factory presets: each starts from the parameter defaults, takes its instrument's
// stages (resonator / pickup / amp), then names only the controls it changes.
// -----------------------------------------------------------------------------
enum class Instrument { MkI, Dyno, Wurli200A, Hybrid };

struct PresetOverride {
    uint32_t id;
    float value;
};

inline PresetItem makeFactoryPreset(const char* name, PresetCategory category, const char* description,
                                    Instrument instrument, std::initializer_list<PresetOverride> overrides) {
    PresetItem item;
    item.name = name;
    item.category = category;
    item.author = "mtyas";
    item.description = description;
    for (uint32_t i = 0; i < kNumParams; ++i) item.values[i] = kParamMetadata[i].defaultValue;
    item.values[kParamModelType] = static_cast<float>(instrument) / 3.0f;
    const bool reed = instrument == Instrument::Wurli200A;
    const bool electrostatic = instrument == Instrument::Wurli200A || instrument == Instrument::Hybrid;
    item.values[kParamResonator] = reed ? 1.0f : 0.0f;
    item.values[kParamPickupType] = electrostatic ? 1.0f : 0.0f;
    item.values[kParamAmpType] = electrostatic ? 1.0f : 0.0f;
    if (instrument == Instrument::Wurli200A || instrument == Instrument::Hybrid) {
        item.values[kParamTremoloDepth] = 0.5f;   // OpenWurli default vibrato depth
        item.values[kParamTremoloRate] = 0.4819f; // the Twin-T's own 5.56 Hz
        item.values[kParamReverbMix] = 0.0f;
    }
    for (const auto& o : overrides) item.values[o.id] = o.value;
    return item;
}

inline std::vector<PresetItem> buildFactoryPresets() {
    using C = PresetCategory;
    using I = Instrument;
    return {
        // --- Rhodes ---
        makeFactoryPreset("1973 Suitcase Mk I", C::RhodesVintage,
            "Suitcase Mk I with stereo auto-pan, warm tone bars and a little bark on hard accents.", I::MkI,
            {{kParamTremoloDepth, 0.42f}, {kParamTremoloRate, 0.40f}, {kParamPreampDrive, 0.35f}, {kParamCabinet, 0.45f},
             {kParamBassBoost, 0.56f}, {kParamReverbMix, 0.20f}}),
        makeFactoryPreset("1977 Stage Mk I (DI)", C::RhodesVintage,
            "Passive Stage piano straight into the desk: bell up front, woody decay, audible felt.", I::MkI,
            {{kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.25f}, {kParamTrebleBoost, 0.55f}, {kParamKeyNoise, 0.38f},
             {kParamReverbMix, 0.10f}}),
        makeFactoryPreset("Silver Top '71 Sparkle", C::RhodesVintage,
            "Bright early tines struck near the clamp; glassy chime over a round fundamental.", I::MkI,
            {{kParamTineBell, 0.62f}, {kParamStrikePosition, 0.20f}, {kParamPickupSymmetry, 0.30f}, {kParamTrebleBoost, 0.62f},
             {kParamTremoloDepth, 0.25f}, {kParamReverbMix, 0.22f}}),
        makeFactoryPreset("Mellow Ballad Mk I", C::RhodesVintage,
            "Soft felt, long sustain and a rolled-off top for slow ballads.", I::MkI,
            {{kParamHammerHardness, 0.30f}, {kParamHammerHysteresis, 0.55f}, {kParamTineDecay, 0.78f}, {kParamTrebleBoost, 0.42f},
             {kParamVelocityCurve, 0.45f}, {kParamTremoloDepth, 0.30f}, {kParamTremoloRate, 0.32f}, {kParamReverbMix, 0.32f}}),
        makeFactoryPreset("Barking Mk I Overdrive", C::RhodesVintage,
            "Tines close to the pickup into a pushed amp and speaker: growls when you dig in.", I::MkI,
            {{kParamPickupDistance, 0.80f}, {kParamPickupSymmetry, 0.55f}, {kParamPreampDrive, 0.70f}, {kParamHammerHardness, 0.70f},
             {kParamCabinet, 0.75f}, {kParamTremoloDepth, 0.0f}, {kParamReverbMix, 0.14f}}),
        makeFactoryPreset("Bell Octave Tine", C::RhodesVintage,
            "Tine centred on the pickup (Lv near 0): the Falaize-Helie flux law turns it into an octave bell.", I::MkI,
            {{kParamPickupSymmetry, 0.0f}, {kParamTineBell, 0.55f}, {kParamTremoloDepth, 0.2f}, {kParamReverbMix, 0.28f}, {kParamMasterVolume, 0.95f}}),
        makeFactoryPreset("Herbie Funk Wah-Pan", C::RhodesVintage,
            "Envelope filter into a gently driven suitcase; quacks with your dynamics.", I::MkI,
            {{kParamWahAmount, 0.65f}, {kParamWahSens, 0.55f}, {kParamTremoloDepth, 0.30f}, {kParamPreampDrive, 0.45f},
             {kParamHammerHardness, 0.60f}, {kParamReverbMix, 0.12f}}),
        makeFactoryPreset("Phase-90 Stage Funk", C::RhodesVintage,
            "Close pickups and a slow optical phaser.", I::MkI,
            {{kParamPhaserMix, 0.62f}, {kParamPhaserRate, 0.24f}, {kParamPickupDistance, 0.66f}, {kParamPreampDrive, 0.45f},
             {kParamTremoloDepth, 0.0f}, {kParamReverbMix, 0.16f}, {kParamMasterVolume, 0.66f}}),

        // --- Wurlitzer (OpenWurli) ---
        makeFactoryPreset("200A Factory (OpenWurli)", C::Wurlitzer,
            "OpenWurli's calibrated 200A: reed, electrostatic pickup, preamp, vibrato and power amp at their defaults.", I::Wurli200A, {}),
        makeFactoryPreset("200A Supertramp Stage", C::Wurlitzer,
            "Volume up, vibrato on, a touch of cabinet and room.", I::Wurli200A,
            {{kParamTremoloDepth, 0.38f}, {kParamPreampDrive, 0.55f}, {kParamCabinet, 0.45f}, {kParamReverbMix, 0.15f}}),
        makeFactoryPreset("200A Dry Session", C::Wurlitzer,
            "No vibrato, tight cabinet, small room: sits in a mix.", I::Wurli200A,
            {{kParamTremoloDepth, 0.0f}, {kParamCabinet, 0.25f}, {kParamReverbMix, 0.12f}}),
        makeFactoryPreset("200A Cranked Bark", C::Wurlitzer,
            "Volume pot wide open into the power amp rails, harder hammers, full cabinet.", I::Wurli200A,
            {{kParamPreampDrive, 0.62f}, {kParamHammerHardness, 0.65f}, {kParamCabinet, 0.85f}, {kParamTrebleBoost, 0.58f},
             {kParamTremoloDepth, 0.0f}}),
        makeFactoryPreset("200A Vibrato Lounge", C::Wurlitzer,
            "Deep LDR vibrato inside the preamp loop, longer sustain, plate reverb.", I::Wurli200A,
            {{kParamTremoloDepth, 0.85f}, {kParamTineDecay, 0.72f}, {kParamReverbMix, 0.30f}, {kParamReverbDecay, 0.55f}}),
        makeFactoryPreset("200A Tape Echo", C::Wurlitzer,
            "Reeds into a warm tape echo.", I::Wurli200A,
            {{kParamDelayMix, 0.30f}, {kParamDelayTime, 0.58f}, {kParamDelayFeedback, 0.42f}, {kParamReverbMix, 0.20f},
             {kParamTremoloDepth, 0.25f}}),
        makeFactoryPreset("200A Psychedelic Phase", C::Wurlitzer,
            "Vibrato plus a sweeping phaser.", I::Wurli200A,
            {{kParamPhaserMix, 0.70f}, {kParamPhaserRate, 0.20f}, {kParamTremoloDepth, 0.45f}, {kParamReverbMix, 0.18f}}),

        // --- Dyno / 80s ---
        makeFactoryPreset("Dyno-My-Piano LA Bell", C::DynoMod80s,
            "Hard tips near the clamp, centred voicing, Dyno pickups and lush chorus.", I::Dyno,
            {{kParamHammerHardness, 0.62f}, {kParamHammerHysteresis, 0.22f}, {kParamStrikePosition, 0.19f}, {kParamTineDecay, 0.75f},
             {kParamTineBell, 0.78f}, {kParamToneBarCoupling, 0.65f}, {kParamPickupDistance, 0.62f}, {kParamPickupSymmetry, 0.22f},
             {kParamPickupResonance, 0.65f}, {kParamBassBoost, 0.60f}, {kParamTrebleBoost, 0.70f}, {kParamTremoloDepth, 0.15f},
             {kParamChorusMix, 0.55f}, {kParamReverbMix, 0.32f}, {kParamReverbDecay, 0.58f}}),
        makeFactoryPreset("80s Ballad Chorus EP", C::DynoMod80s,
            "Chorus, long hall and a soft echo tail.", I::Dyno,
            {{kParamTineBell, 0.70f}, {kParamChorusMix, 0.70f}, {kParamReverbMix, 0.42f}, {kParamReverbDecay, 0.65f},
             {kParamDelayMix, 0.15f}, {kParamDelayTime, 0.62f}, {kParamDelayFeedback, 0.30f}, {kParamTremoloDepth, 0.0f}}),
        makeFactoryPreset("Dyno Tine Shimmer", C::DynoMod80s,
            "Strong tone-bar beating and chime with a slow phaser.", I::Dyno,
            {{kParamToneBarCoupling, 0.75f}, {kParamTineBell, 0.70f}, {kParamPhaserMix, 0.28f}, {kParamPhaserRate, 0.15f},
             {kParamReverbMix, 0.30f}, {kParamTremoloDepth, 0.0f}}),
        makeFactoryPreset("Glass Tine", C::DynoMod80s,
            "Very hard, undamped hammers and an octave-leaning pickup: almost FM-like.", I::Dyno,
            {{kParamTineBell, 0.90f}, {kParamHammerHardness, 0.82f}, {kParamHammerHysteresis, 0.15f}, {kParamPickupSymmetry, 0.10f},
             {kParamChorusMix, 0.40f}, {kParamReverbMix, 0.35f}, {kParamTremoloDepth, 0.0f}}),

        // --- Hybrid / FX ---
        makeFactoryPreset("Hybrid: Tine into 200A", C::AmbientFX,
            "A Rhodes tine on the Wurlitzer's electrostatic comb, through the 200A preamp and vibrato.", I::Hybrid,
            {{kParamTremoloDepth, 0.35f}, {kParamCabinet, 0.3f}, {kParamReverbMix, 0.15f}}),
        makeFactoryPreset("Hybrid: Reed into Suitcase", C::AmbientFX,
            "Wurlitzer reeds on a Rhodes magnetic pickup, panning through a suitcase.", I::MkI,
            {{kParamResonator, 1.0f}, {kParamTremoloDepth, 0.45f}, {kParamCabinet, 0.4f}, {kParamReverbMix, 0.18f}}),
        makeFactoryPreset("Reed on Magnetic, 200A Amp", C::AmbientFX,
            "Reeds through a magnetic pickup into the 200A circuit.", I::Wurli200A,
            {{kParamPickupType, 0.0f}, {kParamPickupDistance, 0.65f}, {kParamTremoloDepth, 0.3f}}),
        makeFactoryPreset("Tine on Comb, Suitcase", C::AmbientFX,
            "Rhodes tine on an electrostatic comb with suitcase auto-pan.", I::MkI,
            {{kParamPickupType, 1.0f}, {kParamTremoloDepth, 0.4f}, {kParamReverbMix, 0.2f}}),
        makeFactoryPreset("Mu-Tron Funk Machine", C::AmbientFX,
            "Deep envelope filter, punchy hammers, dry and tight.", I::MkI,
            {{kParamWahAmount, 0.92f}, {kParamWahSens, 0.62f}, {kParamPreampDrive, 0.42f}, {kParamHammerHardness, 0.66f},
             {kParamTremoloDepth, 0.0f}, {kParamReverbMix, 0.08f}}),
        makeFactoryPreset("Dub Echo Chamber", C::AmbientFX,
            "Long, darkening tape repeats and a big room.", I::MkI,
            {{kParamDelayMix, 0.45f}, {kParamDelayTime, 0.72f}, {kParamDelayFeedback, 0.68f}, {kParamReverbMix, 0.38f},
             {kParamReverbDecay, 0.70f}, {kParamTrebleBoost, 0.42f}, {kParamTremoloDepth, 0.0f}}),
        makeFactoryPreset("Ambient Tine Pad", C::AmbientFX,
            "Soft hammers, endless sustain, chorus, echo and a huge reverb.", I::Dyno,
            {{kParamHammerHardness, 0.22f}, {kParamTineDecay, 0.95f}, {kParamReverbMix, 0.65f}, {kParamReverbDecay, 0.88f},
             {kParamChorusMix, 0.50f}, {kParamDelayMix, 0.25f}, {kParamDelayTime, 0.80f}, {kParamDelayFeedback, 0.50f},
             {kParamTremoloDepth, 0.0f}}),
        makeFactoryPreset("Sub-Bark Bass EP", C::AmbientFX,
            "Heavy bass, close pickups and grit for left-hand bass lines.", I::MkI,
            {{kParamBassBoost, 0.78f}, {kParamPickupDistance, 0.75f}, {kParamPreampDrive, 0.55f}, {kParamHammerHardness, 0.70f},
             {kParamTremoloDepth, 0.0f}, {kParamReverbMix, 0.08f}, {kParamMasterVolume, 0.45f}}),
        makeFactoryPreset("Lo-Fi Cassette Keys", C::AmbientFX,
            "Dull top, small speaker, wobbly short echo and chorus.", I::Wurli200A,
            {{kParamTrebleBoost, 0.30f}, {kParamCabinet, 0.95f}, {kParamDelayMix, 0.22f}, {kParamDelayTime, 0.35f},
             {kParamDelayFeedback, 0.30f}, {kParamChorusMix, 0.35f}, {kParamPreampDrive, 0.52f}}),

        // --- Rhodes, the later years ---
        makeFactoryPreset("1980 Stage Mk II", C::RhodesVintage,
            "Harder tips and plastic keys: tighter and brighter than a Mk I, with a slow phaser.", I::MkI,
            {{kParamEra, 0.5f}, {kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.38f}, {kParamCabinet, 0.40f}, {kParamPhaserMix, 0.35f},
             {kParamPhaserRate, 0.12f}, {kParamReverbMix, 0.16f}}),
        makeFactoryPreset("1984 Mk V", C::RhodesVintage,
            "The last Fender-era Rhodes: a longer hammer throw, a big clean bass and a quiet action.", I::MkI,
            {{kParamEra, 1.0f}, {kParamTremoloDepth, 0.22f}, {kParamPreampDrive, 0.28f}, {kParamCabinet, 0.30f}, {kParamReverbMix, 0.20f},
             {kParamMasterVolume, 0.68f}}),

        // --- Clavinet ---
        makeFactoryPreset("Clavinet D6 Funk", C::OtherKeyboards,
            "Both pickups out of phase, Brilliant and Treble open, straight into a small amp.", I::MkI,
            {{kParamKeyboard, 1.0f / 3.0f}, {kParamClavPickups, 1.0f}, {kParamClavTone, 0.5f}, {kParamMute, 0.12f}, {kParamTremoloDepth, 0.0f},
             {kParamPreampDrive, 0.38f}, {kParamCabType, 3.0f / 9.0f}, {kParamCabRoom, 0.10f}, {kParamReverbMix, 0.05f}, {kParamKeyNoise, 0.35f}}),
        makeFactoryPreset("Clavinet Auto-Wah", C::OtherKeyboards,
            "The neck pickup into an envelope filter that opens with your touch.", I::MkI,
            {{kParamKeyboard, 1.0f / 3.0f}, {kParamClavPickups, 0.0f}, {kParamWahAmount, 0.80f}, {kParamWahSens, 0.42f}, {kParamWahReso, 0.65f},
             {kParamMute, 0.08f}, {kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.45f}, {kParamReverbMix, 0.05f}}),
        makeFactoryPreset("Muted Clav Clicks", C::OtherKeyboards,
            "The mute slider most of the way over: short, woody and tight.", I::MkI,
            {{kParamKeyboard, 1.0f / 3.0f}, {kParamClavPickups, 1.0f / 3.0f}, {kParamMute, 0.62f}, {kParamTremoloDepth, 0.0f}, {kParamKeyNoise, 0.45f},
             {kParamDelayMix, 0.18f}, {kParamDelayTime, 0.42f}, {kParamReverbMix, 0.12f}, {kParamMasterVolume, 0.95f}}),
        makeFactoryPreset("Clav Fuzz Riff", C::OtherKeyboards,
            "A Clavinet through a fuzz box and a closed cabinet, as loud as a guitar.", I::MkI,
            {{kParamKeyboard, 1.0f / 3.0f}, {kParamClavPickups, 2.0f / 3.0f}, {kParamPedalType, 2.0f / 3.0f}, {kParamPedalAmount, 0.45f},
             {kParamPedalTone, 0.55f}, {kParamCabType, 4.0f / 9.0f}, {kParamTremoloDepth, 0.0f}, {kParamReverbMix, 0.10f}}),

        // --- Electric grand ---
        makeFactoryPreset("Electric Grand 1976", C::OtherKeyboards,
            "Leather hammers on short strings, piezos under the bridge, a touch of the built-in tremolo.", I::MkI,
            {{kParamKeyboard, 2.0f / 3.0f}, {kParamTremoloDepth, 0.12f}, {kParamPreampDrive, 0.18f}, {kParamTineDecay, 0.65f}, {kParamReverbMix, 0.14f}}),
        makeFactoryPreset("80s Grand & Chorus", C::OtherKeyboards,
            "The electric grand on every ballad of 1982: wide chorus, a hall, compressed.", I::MkI,
            {{kParamKeyboard, 2.0f / 3.0f}, {kParamTineBell, 0.68f}, {kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.15f}, {kParamChorusMix, 0.55f},
             {kParamReverbMix, 0.32f}, {kParamReverbDecay, 0.60f}, {kParamCompAmount, 0.6f}, {kParamCompThresh, 0.45f}, {kParamStereoSpread, 0.35f}}),
        makeFactoryPreset("Grand on the Edge", C::OtherKeyboards,
            "An overdrive pedal pushing a twin: the electric grand as a rock instrument.", I::MkI,
            {{kParamKeyboard, 2.0f / 3.0f}, {kParamPedalType, 1.0f / 3.0f}, {kParamPedalAmount, 0.42f}, {kParamPedalTone, 0.60f}, {kParamCabType, 2.0f / 9.0f},
             {kParamTremoloDepth, 0.0f}, {kParamReverbMix, 0.12f}}),

        // --- Pianet ---
        makeFactoryPreset("Pianet T", C::OtherKeyboards,
            "Sticky pads plucking reeds: soft, round and even, with a little spring behind it.", I::MkI,
            {{kParamKeyboard, 1.0f}, {kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.30f}, {kParamReverbType, 1.0f / 3.0f}, {kParamReverbMix, 0.16f},
             {kParamMasterVolume, 0.95f}}),
        makeFactoryPreset("Pianet N Growl", C::OtherKeyboards,
            "A brighter pickup, driven, with the tremolo of the sixties singles.", I::MkI,
            {{kParamKeyboard, 1.0f}, {kParamTineBell, 0.95f}, {kParamTremoloDepth, 0.45f}, {kParamTremoloRate, 0.55f}, {kParamPreampDrive, 0.60f},
             {kParamCabType, 3.0f / 9.0f}, {kParamReverbMix, 0.10f}}),

        // --- Since 0.86. New presets go at the end: projects from before 0.86 count the presets ---
        makeFactoryPreset("Clavinet Phase", C::OtherKeyboards,
            "Both pickups, the Treble rocker and a slow phaser: verse-long riffs.", I::MkI,
            {{kParamKeyboard, 1.0f / 3.0f}, {kParamClavPickups, 2.0f / 3.0f}, {kParamClavTone, 0.5f}, {kParamPhaserMix, 0.60f}, {kParamPhaserRate, 0.22f},
             {kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.36f}, {kParamReverbMix, 0.10f}}),
        makeFactoryPreset("Clavinet Dub Stabs", C::OtherKeyboards,
            "Half muted, with dark tape repeats and a spring behind it.", I::MkI,
            {{kParamKeyboard, 1.0f / 3.0f}, {kParamClavPickups, 1.0f / 3.0f}, {kParamMute, 0.35f}, {kParamDelayMix, 0.42f}, {kParamDelayTime, 0.66f},
             {kParamDelayFeedback, 0.58f}, {kParamReverbType, 1.0f / 3.0f}, {kParamReverbMix, 0.24f}, {kParamTremoloDepth, 0.0f}}),
        makeFactoryPreset("Clavinet Harpsichord", C::OtherKeyboards,
            "The soft rocker off, long strings and a small hall: nearer to 1730 than to 1973.", I::MkI,
            {{kParamKeyboard, 1.0f / 3.0f}, {kParamClavPickups, 2.0f / 3.0f}, {kParamClavTone, 0.25f}, {kParamTineDecay, 0.76f}, {kParamTremoloDepth, 0.0f},
             {kParamPreampDrive, 0.12f}, {kParamCabinet, 0.10f}, {kParamReverbMix, 0.30f}, {kParamReverbDecay, 0.52f}}),
        makeFactoryPreset("Grand in the Room", C::OtherKeyboards,
            "Clean and wide, with a little of a real room: the electric grand as a piano.", I::MkI,
            {{kParamKeyboard, 2.0f / 3.0f}, {kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.10f}, {kParamCabinet, 0.15f}, {kParamStereoSpread, 0.55f},
             {kParamReverbMix, 0.26f}, {kParamReverbDecay, 0.40f}, {kParamBassBoost, 0.56f}}),
        makeFactoryPreset("Palm-Muted Grand", C::OtherKeyboards,
            "Felt on the strings: short, woody notes for patterns, with an echo in between.", I::MkI,
            {{kParamKeyboard, 2.0f / 3.0f}, {kParamMute, 0.58f}, {kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.28f}, {kParamDelayMix, 0.22f},
             {kParamDelayTime, 0.50f}, {kParamReverbMix, 0.14f}, {kParamMasterVolume, 0.90f}}),
        makeFactoryPreset("Saloon Grand", C::OtherKeyboards,
            "The two strings of every key pulled apart, bright hammers and years of use.", I::MkI,
            {{kParamKeyboard, 2.0f / 3.0f}, {kParamToneBarCoupling, 0.95f}, {kParamHammerHardness, 0.66f}, {kParamCondition, 0.45f}, {kParamTremoloDepth, 0.0f},
             {kParamPreampDrive, 0.22f}, {kParamKeyNoise, 0.42f}, {kParamReverbMix, 0.12f}}),
        makeFactoryPreset("Pianet Echo", C::OtherKeyboards,
            "Soft reeds into a warm tape echo.", I::MkI,
            {{kParamKeyboard, 1.0f}, {kParamTremoloDepth, 0.0f}, {kParamDelayMix, 0.32f}, {kParamDelayTime, 0.60f}, {kParamDelayFeedback, 0.45f},
             {kParamReverbMix, 0.18f}, {kParamMasterVolume, 0.92f}}),
        makeFactoryPreset("Pianet Fuzz Organ", C::OtherKeyboards,
            "Sixties fuzz and a phaser, until the reeds sound like a cheap organ.", I::MkI,
            {{kParamKeyboard, 1.0f}, {kParamTineDecay, 0.85f}, {kParamPedalType, 2.0f / 3.0f}, {kParamPedalAmount, 0.50f}, {kParamPedalTone, 0.45f},
             {kParamPhaserMix, 0.45f}, {kParamPhaserRate, 0.30f}, {kParamTremoloDepth, 0.0f}, {kParamReverbMix, 0.12f}}),
        makeFactoryPreset("Pianet Pulse", C::OtherKeyboards,
            "Muted reeds, a deep fast tremolo and a room.", I::MkI,
            {{kParamKeyboard, 1.0f}, {kParamMute, 0.18f}, {kParamTineBell, 0.75f}, {kParamTremoloDepth, 0.72f}, {kParamTremoloRate, 0.62f},
             {kParamPreampDrive, 0.44f}, {kParamReverbMix, 0.20f}}),
        makeFactoryPreset("Pianet Night Drive", C::OtherKeyboards,
            "Chorus, a long dark plate and rounded reeds.", I::MkI,
            {{kParamKeyboard, 1.0f}, {kParamTineBell, 0.42f}, {kParamTineDecay, 0.78f}, {kParamChorusMix, 0.50f}, {kParamReverbMix, 0.36f},
             {kParamReverbDecay, 0.66f}, {kParamTremoloDepth, 0.0f}, {kParamMasterVolume, 0.95f}}),
        makeFactoryPreset("Tine and Reed Together", C::AmbientFX,
            "Blend at the middle: every key sounds a Rhodes tine and a Wurlitzer reed at once.", I::Hybrid,
            {{kParamResMorph, 0.5f}, {kParamTremoloDepth, 0.25f}, {kParamCabinet, 0.30f}, {kParamReverbMix, 0.16f}}),
        makeFactoryPreset("Glass Tines on a Comb", C::AmbientFX,
            "Tines of glass on the Wurlitzer's pickup, with a long hall.", I::Hybrid,
            {{kParamMaterial, 0.55f}, {kParamTineBell, 0.62f}, {kParamAmpType, 0.0f}, {kParamTremoloDepth, 0.0f}, {kParamPreampDrive, 0.25f},
             {kParamReverbMix, 0.38f}, {kParamReverbDecay, 0.68f}, {kParamStereoSpread, 0.35f}}),
    };
}

// How many factory presets there were before projects remembered theirs by name
static constexpr int kFactoryPresetsBefore086 = 39;

static const std::vector<PresetItem> kExpandedFactoryPresets = buildFactoryPresets();

class PhsPresetManager {
public:
    PhsPresetManager() {
        presets_ = kExpandedFactoryPresets;
        ensureUserPresetDirectory();
        scanUserPresets();
    }

    // Favourites are kept by preset name in Favorites.txt beside the Presets folder
    static std::string favoritesPath() {
        return (std::filesystem::path(getUserPresetsDirectory()).parent_path() / "Favorites.txt").string();
    }
    void setFavorite(int index, bool favorite) {
        if (index < 0 || index >= static_cast<int>(presets_.size())) return;
        presets_[static_cast<size_t>(index)].isFavorite = favorite;
        std::vector<std::string> names;
        for (const auto& p : presets_) if (p.isFavorite) names.push_back(p.name);
        writeNames(favoritesPath(), names);
    }

    // The presets loaded last, newest first, by name in Recent.txt beside the favourites
    static constexpr size_t kMaxRecent = 24;
    static std::string recentPath() {
        return (std::filesystem::path(getUserPresetsDirectory()).parent_path() / "Recent.txt").string();
    }
    std::vector<int> getRecent() const {
        std::vector<int> out;
        for (const auto& name : recent_) if (const int i = indexOf(name); i >= 0) out.push_back(i);
        return out;
    }
    void noteUsed(int index) {
        const auto* p = getPreset(index);
        if (!p) return;
        const std::string name = p->name;
        recent_ = readNames(recentPath()); // another window may have added to it
        recent_.erase(std::remove(recent_.begin(), recent_.end(), name), recent_.end());
        recent_.insert(recent_.begin(), name);
        if (recent_.size() > kMaxRecent) recent_.resize(kMaxRecent);
        writeNames(recentPath(), recent_);
    }

    int indexOf(const std::string& name) const {
        for (size_t i = 0; i < presets_.size(); ++i) if (presets_[i].name == name) return static_cast<int>(i);
        return -1;
    }
    // The user's preset that saving under this name would replace (-1: none)
    int wouldReplace(const std::string& name) const {
        const std::string path = pathFor(name);
        for (size_t i = 0; i < presets_.size(); ++i)
            if (presets_[i].isUserPreset && (presets_[i].name == name || std::filesystem::path(presets_[i].filePath) == std::filesystem::path(path))) return static_cast<int>(i);
        return -1;
    }
    bool isFactoryName(const std::string& name) const {
        const int i = indexOf(name);
        return i >= 0 && !presets_[static_cast<size_t>(i)].isUserPreset;
    }

    static std::string getUserPresetsDirectory() {
#if defined(_WIN32)
        const char* appData = std::getenv("APPDATA");
        if (appData) {
            return std::string(appData) + "\\mtyas\\electropiano\\Presets";
        }
        return "presets";
#elif defined(__APPLE__)
        const char* home = std::getenv("HOME");
        if (home) {
            return std::string(home) + "/Library/Application Support/mtyas/electropiano/Presets";
        }
        return "presets";
#else
        const char* xdgData = std::getenv("XDG_DATA_HOME");
        if (xdgData) {
            return std::string(xdgData) + "/mtyas/electropiano/Presets";
        }
        const char* home = std::getenv("HOME");
        if (home) {
            return std::string(home) + "/.local/share/mtyas/electropiano/Presets";
        }
        return "presets";
#endif
    }

    void ensureUserPresetDirectory() {
        try {
            const std::string dir = getUserPresetsDirectory();
            std::filesystem::create_directories(dir);
        } catch (...) {}
    }

    void scanUserPresets() {
        // Remove existing user presets
        presets_.erase(
            std::remove_if(presets_.begin(), presets_.end(), [](const PresetItem& item) {
                return item.isUserPreset;
            }),
            presets_.end()
        );

        const std::string dirPath = getUserPresetsDirectory();
        try {
            if (std::filesystem::exists(dirPath)) {
                for (const auto& entry : std::filesystem::directory_iterator(dirPath)) {
                    if (entry.is_regular_file() && entry.path().extension() == ".phspreset") {
                        PresetItem item;
                        bool read = false;
                        try { read = loadPresetFile(entry.path().string(), item); } catch (...) {} // a damaged file does not hide the others
                        if (read) {
                            item.isUserPreset = true;
                            item.filePath = entry.path().string();
                            presets_.push_back(item);
                        }
                    }
                }
            }
        } catch (...) {}
        // The folder's own order is no order: the user's presets go by name
        std::sort(presets_.begin() + static_cast<std::ptrdiff_t>(kExpandedFactoryPresets.size()), presets_.end(),
                  [](const PresetItem& a, const PresetItem& b) { return lower(a.name) < lower(b.name); });
        applyFavorites();
        recent_ = readNames(recentPath());
    }

    static std::string lower(std::string t) {
        for (auto& ch : t) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return t;
    }

    void applyFavorites() {
        const std::vector<std::string> names = readNames(favoritesPath());
        for (auto& p : presets_) p.isFavorite = std::find(names.begin(), names.end(), p.name) != names.end();
    }

    const std::vector<PresetItem>& getPresets() const { return presets_; }

    int getPresetCount() const { return static_cast<int>(presets_.size()); }

    const PresetItem* getPreset(int index) const {
        if (index >= 0 && index < static_cast<int>(presets_.size())) {
            return &presets_[index];
        }
        return nullptr;
    }

    bool saveUserPreset(const std::string& name,
                        PresetCategory category,
                        const std::string& author,
                        const std::string& description,
                        const float* params) {
        ensureUserPresetDirectory();
        if (name.empty() || !params) return false;

        std::string filePath = pathFor(name);
        if (const int old = wouldReplace(name); old >= 0) filePath = presets_[static_cast<size_t>(old)].filePath;
        std::ofstream out(filePath);
        if (!out) return false;

        out << "# PyPHS Electric Piano Preset\n";
        out << "Version=1\n";
        out << "Name=" << name << "\n";
        out << "Category=" << static_cast<int>(category) << "\n";
        out << "Author=" << (author.empty() ? "User" : author) << "\n";
        out << "Description=" << description << "\n";
        out << "Values=";
        for (uint32_t i = 0; i < kNumParams; ++i) {
            out << params[i] << (i + 1 < kNumParams ? "," : "\n");
        }
        out.close();

        scanUserPresets();
        return true;
    }

    // Keeps its star. Refuses a name that another preset has
    bool renameUserPreset(int index, const std::string& name) {
        const auto* old = getPreset(index);
        if (!old || !old->isUserPreset || name.empty()) return false;
        const PresetItem item = *old;
        if (name == item.name) return true;
        if (isFactoryName(name)) return false;
        if (const int other = wouldReplace(name); other >= 0 && other != index) return false;
        try {
            // Under its own file name first, so that nothing is lost if the second step fails
            std::ifstream in(item.filePath);
            std::stringstream text;
            std::string line;
            bool named = false;
            while (std::getline(in, line)) {
                if (line.rfind("Name=", 0) == 0) { line = "Name=" + name; named = true; }
                text << line << "\n";
            }
            in.close();
            if (!named) text << "Name=" << name << "\n";
            std::ofstream out(item.filePath);
            out << text.str();
            out.close();
            if (!out) return false;
            const std::filesystem::path to(pathFor(name));
            if (!std::filesystem::exists(to)) std::filesystem::rename(item.filePath, to);
        } catch (...) {
            scanUserPresets();
            return false;
        }
        const auto swapName = [&](const std::string& path) {
            auto names = readNames(path);
            std::replace(names.begin(), names.end(), item.name, name);
            writeNames(path, names);
        };
        swapName(favoritesPath());
        swapName(recentPath());
        scanUserPresets();
        return true;
    }

    // A deleted preset goes to a folder of its own beside the presets, from where it can be put back
    static std::string deletedDirectory() {
        return (std::filesystem::path(getUserPresetsDirectory()).parent_path() / "Deleted Presets").string();
    }
    bool deleteUserPreset(int index) {
        if (index < 0 || index >= static_cast<int>(presets_.size())) return false;
        const auto& item = presets_[index];
        if (!item.isUserPreset || item.filePath.empty()) return false;

        try {
            if (std::filesystem::exists(item.filePath)) {
                std::filesystem::create_directories(deletedDirectory());
                const std::filesystem::path from(item.filePath);
                std::filesystem::path to = std::filesystem::path(deletedDirectory()) / from.filename();
                for (int n = 2; std::filesystem::exists(to); ++n)
                    to = std::filesystem::path(deletedDirectory()) / (from.stem().string() + " " + std::to_string(n) + from.extension().string());
                std::filesystem::rename(from, to);
            }
        } catch (...) {
            return false;
        }

        scanUserPresets();
        return true;
    }

private:
    std::vector<PresetItem> presets_;
    std::vector<std::string> recent_;

    static std::string pathFor(const std::string& name) {
        std::string safeName = name;
        for (char& c : safeName) {
            if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
                c = '_';
            }
        }
        return getUserPresetsDirectory() + "/" + safeName + ".phspreset";
    }
    static std::vector<std::string> readNames(const std::string& path) {
        std::ifstream in(path);
        std::vector<std::string> names;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) names.push_back(line);
        }
        return names;
    }
    static void writeNames(const std::string& path, const std::vector<std::string>& names) {
        try {
            std::ofstream out(path);
            for (const auto& n : names) out << n << "\n";
        } catch (...) {}
    }

    bool loadPresetFile(const std::string& path, PresetItem& outItem) {
        std::ifstream in(path);
        if (!in) return false;

        outItem = {};
        outItem.isUserPreset = true;
        outItem.filePath = path;
        outItem.category = PresetCategory::User;
        for (uint32_t i = 0; i < kNumParams; ++i) outItem.values[i] = kParamMetadata[i].defaultValue;

        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;

            std::string key = line.substr(0, eq);
            std::string val = line.substr(eq + 1);

            if (key == "Name") {
                outItem.name = val;
            } else if (key == "Category") {
                int catId = std::atoi(val.c_str());
                outItem.category = (catId >= 0 && catId <= 6) ? static_cast<PresetCategory>(catId) : PresetCategory::User;
            } else if (key == "Author") {
                outItem.author = val;
            } else if (key == "Description") {
                outItem.description = val;
            } else if (key == "Values") {
                std::stringstream ss(val);
                std::string token;
                uint32_t pIdx = 0;
                while (std::getline(ss, token, ',') && pIdx < kNumParams) {
                    outItem.values[pIdx++] = std::stof(token);
                }
            }
        }
        if (outItem.name.empty()) {
            outItem.name = std::filesystem::path(path).stem().string();
        }
        return true;
    }
};

} // namespace phs
