#include "PhsEditor.hpp"
#include "PhsTheme.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <complex>
#include <fstream>
#include <vector>

namespace phs::gui {

namespace {

constexpr double kTipDelay = 0.5;
double nowSeconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// Smoothed magnitude spectrum (dBFS) of the last `n` output samples at kPts log-spaced points, 20 Hz .. 20 kHz
void computeSpectrumDb(const float* ring, uint32_t pos, int n, float fs, float* outDb, int pts) {
    std::vector<std::complex<float>> a(n);
    for (int i = 0; i < n; ++i) {
        const float w = 0.5f - 0.5f * std::cos(6.2831853f * i / (n - 1));
        a[i] = ring[(pos + static_cast<uint32_t>(i)) & static_cast<uint32_t>(n - 1)] * w;
    }
    for (int i = 1, j = 0; i < n; ++i) { // bit reversal
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= n; len <<= 1) {
        const std::complex<float> wl(std::cos(6.2831853f / len), -std::sin(6.2831853f / len));
        for (int i = 0; i < n; i += len) {
            std::complex<float> w(1.0f, 0.0f);
            for (int k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    for (int j = 0; j < pts; ++j) {
        const float f0 = 20.0f * std::pow(1000.0f, static_cast<float>(j) / pts), f1 = 20.0f * std::pow(1000.0f, static_cast<float>(j + 1) / pts);
        const int b0 = std::clamp(static_cast<int>(f0 * n / fs), 1, n / 2 - 1);
        const int b1 = std::clamp(static_cast<int>(std::ceil(f1 * n / fs)), b0, n / 2 - 1);
        float m = 0.0f;
        for (int b = b0; b <= b1; ++b) m = std::max(m, std::abs(a[b]));
        outDb[j] = 20.0f * std::log10(m * 4.0f / n + 1e-9f);
    }
}

// Keyboard geometry (49 keys, C2..C6; the Easy knobs sit to its right)
constexpr int kKbStartNote = 36;
constexpr int kKbNumKeys = 49;
constexpr int kKbNumNaturals = 29;
constexpr bool kIsBlackKey[12] = {false, true, false, true, false, false, true, false, true, false, true, false};

enum MenuAction { kMenuLearn, kMenuForget, kMenuReset, kMenuType, kMenuShowMatrix, kMenuUnmodulate, kMenuModulate = 100 };
enum Icon { kIconNone, kIconUndo, kIconRedo, kIconInfo };

} // namespace

Editor::Editor(PhsSynthEngine* engine, EditorHost host) : engine_(engine), host_(std::move(host)) {
    std::fill(std::begin(eqSpec_), std::end(eqSpec_), -120.0f); // analyser starts from silence
    layout();
}

// =============================================================================
// LAYOUT
// Canvas 900 x 776, origin bottom-left. 16 px outer margin, 8 px panel gutters.
//   header 726..776 | instruments 676..720 | page bar 640..670 | the instrument and its pickups 404..634
//   amp / filter / phaser 268..396 | chorus / echo / reverb / output 132..260 | keys 12..124
// The first row has only what the chosen instrument has.
// =============================================================================
InstrumentKind Editor::instrument() const {
    if (!engine_) return kKindRhodes;
    float v[kNumParams];
    for (uint32_t i : {kParamKeyboard, kParamResonator, kParamPickupType, kParamModelType}) v[i] = engine_->getParamNormalized(i);
    const InstrumentKind kind = instrumentKind(v);
    return mixing_ && mixingPreset_ == engine_->getCurrentPreset() && (kind == kKindRhodes || kind == kKindWurlitzer) ? kKindHybrid : kind;
}

void Editor::syncLayout() {
    const Stages s = stages();
    const int now = static_cast<int>(instrument()) * 4 + s.reed * 2 + s.electrostatic;
    if (now == laidOutFor_) return;
    laidOutFor_ = now;
    draggedKnob_ = -1;
    lastClickedKnob_ = -1;
    if (page_ == kPageSound && typeCandidate_ < kNumParams) typeCandidate_ = kNumParams;
    layout();
}

void Editor::layout() {
    knobs_.clear();
    panels_.clear();
    choices_.clear();
    const float W = kEditorWidth, H = kEditorHeight;
    const float margin = 16.0f, gutter = 8.0f, contentW = W - 2.0f * margin;

    // 1. Header
    const float hy = H - 39.0f, hh = 28.0f;
    presetPrev_ = {190.0f, hy, 28.0f, hh};
    presetBox_ = {218.0f, hy, 404.0f, hh};
    presetNext_ = {622.0f, hy, 28.0f, hh};
    saveBtn_ = {658.0f, hy, 54.0f, hh};
    undoBtn_ = {726.0f, hy, 28.0f, hh};
    redoBtn_ = {756.0f, hy, 28.0f, hh};
    midiBtn_ = {798.0f, hy, 50.0f, hh};
    aboutBtn_ = {856.0f, hy, 28.0f, hh};
    pageBarY_ = 640.0f; // between the instruments and their panels

    // 2. The instruments
    const float tileW = (contentW - gutter * (kNumKinds - 1)) / kNumKinds;
    for (int i = 0; i < kNumKinds; ++i) instrumentTiles_[i] = {margin + (tileW + gutter) * static_cast<float>(i), 676.0f, tileW, 44.0f};

    // 3. The chosen instrument, and what picks it up
    auto cellHeight = [](float r) { return 32.0f + 2.0f * (r + kArcInset); };
    auto addKnob = [&](uint32_t pid, float cx, float y, float w, float h, float r, bool bipolar) {
        knobs_.push_back({pid, {cx - w * 0.5f, y, w, h}, r, bipolar});
    };
    const InstrumentKind kind = instrument();
    const Stages s = stages();
    const float pianoY = 404.0f, pianoH = 230.0f;
    const Rect resonator{margin, pianoY, 496.0f, pianoH};
    const Rect pickup{resonator.maxX() + gutter, pianoY, contentW - resonator.w - gutter, pianoH};
    panels_.push_back({resonator, PanelKind::Resonator});
    panels_.push_back({pickup, PanelKind::Pickup});
    const float bigR = 23.0f, bigCellH = cellHeight(bigR);
    const float row1Y = pianoY + pianoH - 30.0f - bigCellH, row2Y = row1Y - bigCellH - 6.0f;
    auto place = [&](const Rect& in, std::vector<uint32_t> ids) {
        const size_t perRow = ids.size() > 8 ? 5 : ids.size() > 6 ? 4 : 3;
        const float cw = in.w / static_cast<float>(perRow);
        for (size_t i = 0; i < ids.size(); ++i) {
            const size_t row = i / perRow, inRow = std::min(perRow, ids.size() - row * perRow);
            const float left = in.x + (in.w - cw * static_cast<float>(inRow)) * 0.5f;
            addKnob(ids[i], left + cw * (static_cast<float>(i - row * perRow) + 0.5f), row == 0 ? row1Y : row2Y, std::min(111.0f, cw - 12.0f), bigCellH, bigR, false);
        }
    };
    // Choices in a panel's header, from its right edge
    float headX = resonator.maxX() - 12.0f;
    const auto headChoice = [&](uint32_t id, const char* caption, float captionW, float each, std::vector<const char*> labels) {
        const float w = each * static_cast<float>(labels.size());
        const Rect r{headX - w, resonator.maxY() - 28.0f, w, 22.0f};
        choices_.push_back({id, r, std::move(labels), caption, {r.x - captionW, r.y, captionW - 6.0f, r.h}});
        headX = r.x - captionW - 8.0f;
    };
    const uint32_t hard = kParamHammerHardness, cushion = kParamHammerHysteresis, strike = kParamStrikePosition, decay = kParamTineDecay, bell = kParamTineBell,
                   bar = kParamToneBarCoupling, thump = kParamKeyNoise, touch = kParamVelocityCurve;
    switch (kind) {
        case kKindClavinet: place(resonator, {hard, bell, decay, cushion, kParamMute, thump, touch}); break;
        case kKindGrand: place(resonator, {hard, strike, bell, decay, bar, cushion, kParamMute, thump, touch}); break;
        case kKindPianet: place(resonator, {bell, decay, cushion, kParamMute, thump, touch}); break;
        case kKindHybrid:
            if (s.reed) place(resonator, {hard, cushion, decay, bell, bar, thump, touch, kParamResMorph});
            else place(resonator, {hard, cushion, strike, decay, bell, bar, thump, touch, kParamResMorph});
            headChoice(kParamModelType, "VOICED AS", 72.0f, 46.0f, {"Mk I", "Dyno", "200A", "Mix"});
            headChoice(kParamResonator, "", 0.0f, 48.0f, {"Tine", "Reed"});
            break;
        default:
            if (s.reed) place(resonator, {hard, cushion, decay, bell, bar, thump, touch});
            else place(resonator, {hard, cushion, strike, decay, bell, bar, thump, touch});
            break;
    }
    if (kind == kKindRhodes) {
        headX -= 70.0f; // the Dyno switch
        headChoice(kParamEra, "YEARS", 48.0f, 48.0f, {"Mk I", "Mk II", "Mk V"});
    }

    noteView_ = {pickup.x + 14.0f, pickup.y + 12.0f, pickup.w - 28.0f, 82.0f};
    if (kind == kKindClavinet) {
        const Rect in{pickup.x + 14.0f, 0.0f, pickup.w - 28.0f, 24.0f};
        choices_.push_back({kParamClavPickups, {in.x, pickup.maxY() - 72.0f, in.w, in.h}, {"Neck", "Bridge", "Both", "Out of Phase"}, "PICKUPS", {in.x, pickup.maxY() - 46.0f, in.w, 12.0f}});
        choices_.push_back({kParamClavTone, {in.x, pickup.maxY() - 120.0f, in.w, in.h}, {"Open", "Brilliant", "Treble", "Medium", "Soft"}, "ROCKERS", {in.x, pickup.maxY() - 94.0f, in.w, 12.0f}});
    } else if (kind == kKindGrand || kind == kKindPianet) {
        noteView_.h = pianoH - 12.0f - 34.0f; // no pickup to set: the picture has the panel
    } else {
        const float cw = pickup.w / 3.0f;
        const uint32_t ids[3] = {kParamPickupDistance, kParamPickupSymmetry, kParamPickupResonance};
        for (int i = 0; i < 3; ++i) addKnob(ids[i], pickup.x + cw * (static_cast<float>(i) + 0.5f), row1Y, cw - 12.0f, bigCellH, bigR, false);
        if (kind == kKindHybrid) {
            const Rect r{pickup.maxX() - 12.0f - 172.0f, pickup.maxY() - 28.0f, 172.0f, 22.0f};
            choices_.push_back({kParamPickupType, r, {"Magnetic", "Electrostatic"}, "", {}});
        }
    }

    // 4. Two effects rows, equal columns per row
    const float smallR = 19.0f, smallCellH = cellHeight(smallR), fxH = 128.0f;
    auto buildRow = [&](float y, std::initializer_list<std::pair<Panel, std::vector<uint32_t>>> modules) {
        int cols = 0;
        for (const auto& m : modules) cols += static_cast<int>(m.second.size());
        const float cw = (contentW - gutter * (modules.size() - 1)) / cols;
        const float rowY = y + fxH - 30.0f - smallCellH;
        float x = margin;
        for (const auto& m : modules) {
            const Rect r{x, y, cw * m.second.size(), fxH};
            Panel panel = m.first;
            panel.rect = r;
            panels_.push_back(panel);
            for (size_t i = 0; i < m.second.size(); ++i)
                addKnob(m.second[i], x + cw * (i + 0.5f), rowY, cw - 8.0f, smallCellH, smallR, m.second[i] == kParamBassBoost || m.second[i] == kParamTrebleBoost);
            x += r.w + gutter;
        }
    };
    const auto module = [](PanelKind k, int page) { Panel p{}; p.kind = k; p.page = page; return p; };
    buildRow(268.0f, {
        {module(PanelKind::Amp, 0), {kParamPreampDrive, kParamBassBoost, kParamTrebleBoost, kParamCabinet, kParamTremoloDepth, kParamTremoloRate}},
        {module(PanelKind::EnvFilter, kPageFx), {kParamWahAmount, kParamWahSens}},
        {module(PanelKind::Phaser, kPageFx), {kParamPhaserMix, kParamPhaserRate}},
    });
    buildRow(132.0f, {
        {module(PanelKind::Chorus, kPageFx), {kParamChorusMix}},
        {module(PanelKind::Echo, kPageSpace), {kParamDelayMix, kParamDelayTime, kParamDelayFeedback}},
        {module(PanelKind::Reverb, kPageSpace), {kParamReverbMix, kParamReverbDecay}},
        {module(PanelKind::Output, 0), {kParamMasterVolume}},
    });
    for (const auto& p : panels_)
        if (p.kind == PanelKind::Amp) choices_.push_back({kParamAmpType, {p.rect.x + 62.0f, p.rect.maxY() - 28.0f, 176.0f, 22.0f}, {"Suitcase", "200A Circuit"}, "", {}});

    // 5. Performance strip
    performance_ = {margin, 12.0f, contentW, 112.0f};
    pedal_ = {margin + 10.0f, 22.0f, 56.0f, 92.0f};
    pitchWheel_ = {margin + 76.0f, 22.0f, 22.0f, 92.0f};
    modWheel_ = {margin + 104.0f, 22.0f, 22.0f, 92.0f};
    keyboard_ = {margin + 136.0f, 20.0f, contentW - 144.0f - 232.0f, 96.0f};
    easyArea_ = {keyboard_.maxX() + 10.0f, 16.0f, performance_.maxX() - 8.0f - (keyboard_.maxX() + 10.0f), 104.0f};
    easyKnobs_.clear();
    {
        const uint32_t ids[4] = {kParamEasyDecay, kParamEasyTone, kParamEasyDrive, kParamEasyMod};
        const float cw = easyArea_.w / 4.0f, r = 15.0f;
        for (int i = 0; i < 4; ++i) easyKnobs_.push_back({ids[i], {easyArea_.x + cw * i + 1.0f, easyArea_.y + 2.0f, cw - 2.0f, cellHeight(r)}, r, true});
    }

    // Effect switches in the Sound page's panel headers
    panelToggles_.clear();
    for (const auto& p : panels_) {
        uint32_t id = kNumParams;
        const char* label = nullptr;
        switch (p.kind) {
            case PanelKind::Resonator: if (kind == kKindRhodes) { id = kParamModelType; label = "DYNO"; } break;
            case PanelKind::Amp: id = kParamTremOn; label = "TREMOLO"; break;
            case PanelKind::EnvFilter: id = kParamWahOn; break;
            case PanelKind::Phaser: id = kParamPhaserOn; break;
            case PanelKind::Chorus: id = kParamChorusOn; break;
            case PanelKind::Echo: id = kParamEchoOn; break;
            case PanelKind::Reverb: id = kParamReverbOn; break;
            default: break;
        }
        if (id == kNumParams) continue;
        // A narrow panel (Chorus) gets the switch's light alone, clear of its title
        const float w = p.kind == PanelKind::Amp ? 74.0f : label ? 58.0f : (p.rect.w < 150.0f ? 24.0f : 44.0f);
        panelToggles_.push_back({id, {p.rect.maxX() - 12.0f - w, p.rect.maxY() - 25.0f, w, 18.0f}, label});
    }
}

// =============================================================================
// Helpers
// =============================================================================
Editor::Stages Editor::stages() const {
    Stages s;
    if (engine_) {
        s.reed = stepIndex(engine_->getParamNormalized(kParamResonator), 1) == 1;
        s.electrostatic = stepIndex(engine_->getParamNormalized(kParamPickupType), 1) == 1;
        s.amp200A = stepIndex(engine_->getParamNormalized(kParamAmpType), 1) == 1;
        s.keyboard = stepIndex(engine_->getParamNormalized(kParamKeyboard), 3);
    }
    return s;
}

void Editor::setParam(uint32_t id, float v) {
    if (engine_) engine_->setParamNormalized(id, v);
    if (host_.paramChanged) host_.paramChanged(id, v);
}

void Editor::sendMidi(uint8_t status, uint8_t d1, uint8_t d2) {
    if (engine_) engine_->pushGuiMidiEvent(status, d1, d2); // lock-free queue to the audio thread
}

const char* Editor::panelTitle(PanelKind kind, const Stages& c) const {
    if (c.keyboard != kInstStages && kind == PanelKind::Resonator) {
        return c.keyboard == kInstClavinet ? "STRINGS & RUBBER TANGENTS" : c.keyboard == kInstGrand ? "STRINGS & LEATHER HAMMERS" : "REEDS & STICKY PADS";
    }
    if (c.keyboard != kInstStages && kind == PanelKind::Pickup) return c.keyboard == kInstClavinet ? "PICKUPS & ROCKERS" : "ONE NOTE";
    switch (kind) {
        case PanelKind::Resonator: return instrument() == kKindHybrid ? "RESONATOR" : c.reed ? "REEDS & HAMMERS" : "TINES & HAMMERS";
        case PanelKind::Pickup: return instrument() == kKindHybrid ? "PICKUP" : c.electrostatic ? "ELECTROSTATIC PICKUP" : "MAGNETIC PICKUP";
        case PanelKind::Amp: return "AMP";
        case PanelKind::EnvFilter: return "ENV FILTER";
        case PanelKind::Phaser: return "PHASER";
        case PanelKind::Chorus: return "CHORUS";
        case PanelKind::Echo: return "TAPE ECHO";
        case PanelKind::Reverb: return "REVERB";
        case PanelKind::Output: return "OUTPUT";
    }
    return "";
}

bool Editor::knobInactive(uint32_t id, const Stages& s) const {
    if (s.keyboard != kInstStages) {
        switch (id) {
            case kParamPickupDistance: case kParamPickupSymmetry: case kParamPickupResonance:
            case kParamPickupCount: case kParamPickupSpread: case kParamGapFmDepth: case kParamGapFmRatio: case kParamGapFmExact: case kParamResMorph: return true;
            case kParamStrikePosition: case kParamToneBarCoupling: if (s.keyboard != kInstGrand) return true; break;
            case kParamHammerHardness: if (s.keyboard == kInstPianet) return true; break;
            default: break;
        }
    } else {
        if (id == kParamMute || (s.reed && id == kParamStrikePosition)) return true;
        if (s.electrostatic && (id == kParamPickupCount || id == kParamPickupSpread)) return true; // they are magnets
    }
    if (s.keyboard != kInstStages && id == kParamEra) return true;
    // A tempo-synced LFO follows the host, so its free rate knob is parked
    if (engine_ && id == kParamLfo1Rate) return stepIndex(engine_->getParamNormalized(kParamLfo1Sync), 7) != 0;
    if (engine_ && id == kParamLfo2Rate) return stepIndex(engine_->getParamNormalized(kParamLfo2Sync), 7) != 0;
    return false;
}

const char* Editor::knobLabel(uint32_t id, const Stages& c) const {
    if (c.keyboard != kInstStages) {
        if (id == kParamHammerHysteresis) return "Damper";
        if (id == kParamTineBell) return "Brightness";
        if (id == kParamToneBarCoupling) return "Detune";
        if (id == kParamKeyNoise) return c.keyboard == kInstClavinet ? "Clack" : "Thump";
    }
    switch (id) {
        case kParamVelocityCurve: return "Touch";
        case kParamPedalAmount: return engine_ && stepIndex(engine_->getParamNormalized(kParamPedalType), 3) == kPedalWah ? "Position" : "Drive";
        case kParamPedalTone: return engine_ && stepIndex(engine_->getParamNormalized(kParamPedalType), 3) == kPedalWah ? "Resonance" : "Tone";
        case kParamPedalLevel: return "Level";
        case kParamDamperNoise: return "Dampers";
        case kParamPedalNoise: return "Pedal";
        case kParamMechMain: return "To Amp";
        case kParamVelLow: return "Softest";
        case kParamVelHigh: return "Hardest";
        case kParamLfo1Rate: case kParamLfo2Rate: return "Rate";
        case kParamEqB1Freq: case kParamEqB2Freq: case kParamEqFreq: case kParamEqB4Freq: return "Freq";
        case kParamEqB1Gain: case kParamEqB2Gain: case kParamEqGain: case kParamEqB4Gain: return "Gain";
        case kParamEqB1Q: case kParamEqB2Q: case kParamEqB3Q: case kParamEqB4Q: return "Q";
        case kParamCompThresh: return "Threshold";
        case kParamCompRatio: return "Ratio";
        case kParamCompAttack: return "Attack";
        case kParamCompRelease: return "Release";
        case kParamCompKnee: return "Knee";
        case kParamCompMakeup: return "Makeup";
        case kParamCompHpf: return "SC HPF";
        case kParamCompAmount: return "Mix";
        case kParamLimCeil: return "Ceiling";
        case kParamCabMic: return "Mic Pos";
        case kParamCabDistance: return "Distance";
        case kParamPressureAmt: return "Pressure";
        case kParamCabinet: return engine_ && stepIndex(engine_->getParamNormalized(kParamCabType), 9) != 0 ? "Cab Drive" : "Cabinet";
        case kParamHammerHysteresis: return c.reed ? "Damper" : "Cushion";
        case kParamTineBell: return c.reed ? "Overtones" : "Chime";
        case kParamToneBarCoupling: return c.reed ? "Tip Mass" : "Tone Bar";
        case kParamKeyNoise: return c.reed ? "Attack" : "Thump";
        case kParamPickupDistance: return c.electrostatic ? "Swing" : "Air Gap";
        case kParamPickupSymmetry: return c.electrostatic ? "Rest Gap" : "Voicing";
        case kParamPickupResonance: return c.electrostatic ? "Plate C" : "Coil Q";
        case kParamPreampDrive: return c.amp200A ? "Volume" : "Drive";
        case kParamTremoloDepth: return c.amp200A ? "Vibrato" : "Tremolo";
        case kParamTremoloRate: return "Speed";
        case kParamWahAmount: return "Amount";
        case kParamWahSens: return "Sens";
        case kParamPhaserMix: case kParamChorusMix: case kParamDelayMix: case kParamReverbMix: return "Mix";
        case kParamPhaserRate: return "Rate";
        case kParamDelayTime: return "Time";
        case kParamDelayFeedback: return "Repeats";
        case kParamReverbDecay: return "Decay";
        case kParamReverbPreDelay: return "Pre-Delay";
        case kParamMasterTune: return "Tune";
        case kParamWahFreq: return "Freq";
        case kParamWahReso: return "Resonance";
        case kParamWahRelease: return "Release";
        case kParamPhaserDepth: case kParamChorusDepth: return "Depth";
        case kParamPhaserCenter: return "Center";
        case kParamPhaserFeedback: return "Feedback";
        case kParamPhaserSpread: return "Stereo";
        case kParamChorusRate: return "Rate";
        case kParamChorusDelay: return "Delay";
        case kParamChorusWidth: return "Width";
        case kParamEasyDecay: return "Decay";
        case kParamEasyTone: return "Tone";
        case kParamEasyDrive: return "Drive";
        case kParamEasyMod: return "Mod";
        default: return kParamMetadata[id].name;
    }
}

std::string Editor::valueText(uint32_t id, float norm, const Stages& c) const {
    char buf[64];
    if (knobInactive(id, c)) {
        if (id == kParamLfo1Rate || id == kParamLfo2Rate) {
            const float sync = engine_->getParamNormalized(id == kParamLfo1Rate ? kParamLfo1Sync : kParamLfo2Sync);
            return kSyncNames[stepIndex(sync, 7)];
        }
        return "\xE2\x80\x94"; // em dash
    }
    switch (id) {
        case kParamTineDecay:
            if (c.reed || c.keyboard != kInstStages) { std::snprintf(buf, sizeof(buf), "x%.2f", std::pow(2.0f, (norm - 0.65f) * 4.0f)); return buf; }
            break;
        case kParamPickupDistance:
            if (c.electrostatic) { std::snprintf(buf, sizeof(buf), "x%.2f", electrostaticSwingScale(norm)); return buf; }
            break;
        case kParamPickupSymmetry:
            if (c.electrostatic) { std::snprintf(buf, sizeof(buf), "%.3f mm", electrostaticRestMm(norm)); return buf; }
            break;
        case kParamPickupResonance:
            if (c.electrostatic) { std::snprintf(buf, sizeof(buf), "%.0f pF", 240.0f * std::pow(2.0f, (0.45f - norm) * 2.0f)); return buf; }
            break;
        case kParamGapFmRatio:
            formatGapFmRatio(norm, stepIndex(engine_ ? engine_->getParamNormalized(kParamGapFmExact) : 0.0f, 1) == 1, buf, sizeof(buf));
            return buf;
        case kParamPreampDrive:
            if (c.amp200A) { std::snprintf(buf, sizeof(buf), "%.0f%%", wurliVolumePot(norm) * 100.0); return buf; }
            break;
        default: break;
    }
    formatParamDisplay(id, norm, buf, sizeof(buf));
    return buf;
}

void Editor::drawCentered(Canvas& c, const std::string& s, const Rect& r, const TextStyle& st, Color col) {
    const float w = c.textWidth(s, st), h = c.lineHeight(st);
    c.drawText(s, std::round(r.x + (r.w - w) * 0.5f), std::round(r.y + (r.h - h) * 0.5f), st, col);
}

std::vector<std::string> Editor::wrap(Canvas& c, const std::string& text, float width, const TextStyle& st) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t nl = text.find('\n', start);
        const std::string para = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::string line;
        size_t i = 0;
        while (i <= para.size()) {
            const size_t sp = para.find(' ', i);
            const std::string word = para.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
            const std::string trial = line.empty() ? word : line + " " + word;
            if (!line.empty() && c.textWidth(trial, st) > width) {
                lines.push_back(line);
                line = word;
            } else {
                line = trial;
            }
            if (sp == std::string::npos) break;
            i = sp + 1;
        }
        lines.push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

std::string Editor::ellipsize(Canvas& c, const std::string& s, float width, const TextStyle& st) {
    if (c.textWidth(s, st) <= width) return s;
    std::string t = s;
    while (!t.empty()) {
        do { t.pop_back(); } while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80);
        if (c.textWidth(t + "\xE2\x80\xA6", st) <= width) return t + "\xE2\x80\xA6";
    }
    return t;
}

// =============================================================================
// DRAW
// =============================================================================
void Editor::draw(Canvas& c) { draw(c, {0, 0, static_cast<float>(kEditorWidth), static_cast<float>(kEditorHeight)}); }

void Editor::draw(Canvas& c, const Rect& area) {
    // A partial repaint only brings the live regions it covers up to date; anything else that
    // changed meanwhile is still pending and gets the full repaint it needs
    const bool full = area.x <= 0.5f && area.y <= 0.5f && area.maxX() >= kEditorWidth - 0.5f && area.maxY() >= kEditorHeight - 0.5f;
    Rect live[kNumLiveRegions];
    uint64_t liveHash[kNumLiveRegions];
    liveRegions(live, liveHash);
    for (int i = 0; i < kNumLiveRegions; ++i) if (full || overlaps(live[i], area)) lastLive_[i] = liveHash[i];
    if (full) {
        lastHash_ = stateHash();
        forceRedraw_ = false;
    }
    drawArea_ = area;
    syncLayout();
    // What every parameter is after the Easy knobs, for the knobs to show
    easyShifted_ = false;
    if (engine_) {
        for (uint32_t i = 0; i < kNumParams; ++i) effParams_[i] = engine_->getParamNormalized(i);
        for (uint32_t id : {kParamEasyDecay, kParamEasyTone, kParamEasyDrive, kParamEasyMod}) {
            easyShifted_ = easyShifted_ || std::fabs(effParams_[id] - 0.5f) > 1e-4f;
        }
        if (easyShifted_) applyEasyControls(effParams_);
    }
    readModulation();
    c.save();
    c.fillRoundRectGradient({0, 0, static_cast<float>(kEditorWidth), static_cast<float>(kEditorHeight)}, 0.0f, kBgTop, kBgBottom);
    drawHeader(c);
    drawInstruments(c);
    drawPageBar(c);
    if (page_ == 0) {
        pads_.clear();
        drawPanels(c);
        for (size_t i = 0; i < knobs_.size(); ++i) {
            if (overlaps(knobs_[i].rect, drawArea_)) drawKnob(c, knobs_[i], draggedKnob_ == static_cast<int>(i));
        }
    } else {
        drawPage(c);
    }
    drawPerformance(c);
    drawTyping(c);
    if (listOpen_) drawList(c);
    if (browserOpen_) drawPresetBrowser(c);
    if (saveOpen_) drawSaveDialog(c);
    if (aboutOpen_) drawAbout(c);
    if (menuOpen_) drawMenu(c);
    drawTip(c);
    c.restore();
}

void Editor::headerButton(Canvas& c, const Rect& r, int icon, const char* label, bool enabled, bool active) {
    c.fillRoundRect(r, 5.0f, active ? kAccent : kPanelBg);
    c.strokeRoundRect(r, 5.0f, active ? kAccent : kPanelBorder, 1.0f);
    const Color tc = active ? kHeaderBg : (enabled ? kTextPrimary : kTextDim);
    const float cx = r.midX(), cy = r.midY();
    if (icon == kIconUndo || icon == kIconRedo) {
        // U-turn arrow: half circle plus an arrowhead on its top end
        const float s = icon == kIconUndo ? 1.0f : -1.0f; // undo points left, redo right
        const float ax = cx + s * 1.0f, ay = cy - 1.0f;
        if (s > 0) c.strokeArc(ax, ay, 4.5f, -kPi * 0.5f, kPi * 0.5f, tc, 1.6f);
        else c.strokeArc(ax, ay, 4.5f, kPi * 0.5f, kPi * 1.5f, tc, 1.6f);
        const float tipX = cx - s * 4.0f, tipY = ay + 4.5f;
        c.strokeLine(ax, tipY, tipX, tipY, tc, 1.6f);
        c.strokeLine(tipX, tipY, tipX + s * 2.6f, tipY + 2.6f, tc, 1.6f);
        c.strokeLine(tipX, tipY, tipX + s * 2.6f, tipY - 2.6f, tc, 1.6f);
    } else if (icon == kIconInfo) {
        c.fillCircle(cx, cy + 5.0f, 1.3f, tc);
        c.strokeLine(cx, cy - 5.0f, cx, cy + 1.5f, tc, 2.0f);
    } else {
        drawCentered(c, label, r, kButton, tc);
    }
}

void Editor::drawHeader(Canvas& c) {
    const float top = kEditorHeight;
    c.fillRect({0, top - 50.0f, static_cast<float>(kEditorWidth), 50.0f}, kHeaderBg);
    c.fillRect({0, top - 50.0f, static_cast<float>(kEditorWidth), 1.0f}, kHairline);

    c.drawText("electropiano", 16.0f, top - 31.0f, kBrand, kTextPrimary);
    const float brandW = c.textWidth("electropiano", kBrand);
    c.drawText("by mtyas", 16.0f + brandW + 6.0f, top - 27.0f, kBrandBy, kAccent);
    float now[kNumParams];
    for (uint32_t i = 0; i < kNumParams; ++i) now[i] = norm(i);
    std::string modelName = instrument() == kKindHybrid ? "Hybrid" : instrumentName(now);
    for (auto& ch : modelName) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    c.drawText(modelName, 16.0f, top - 43.0f, kModelName, kTextMuted);

    // Preset stepper: [<][ name v ][>]
    const Rect stepper{presetPrev_.x, presetPrev_.y, presetNext_.maxX() - presetPrev_.x, presetPrev_.h};
    c.fillRoundRect(stepper, 6.0f, kInsetBg);
    c.strokeRoundRect(stepper, 6.0f, kPanelBorder, 1.0f);
    c.fillRect({presetPrev_.maxX(), presetPrev_.y + 1.0f, 1.0f, presetPrev_.h - 2.0f}, kPanelBorder);
    c.fillRect({presetNext_.x - 1.0f, presetNext_.y + 1.0f, 1.0f, presetNext_.h - 2.0f}, kPanelBorder);
    auto chevron = [&](float cx, float cy, float dx, float dy) {
        c.strokeLine(cx - dx, cy + dy, cx, cy, kTextMuted, 1.5f);
        c.strokeLine(cx, cy, cx - dx, cy - dy, kTextMuted, 1.5f);
    };
    chevron(presetPrev_.midX() - 2.0f, presetPrev_.midY(), -3.5f, 4.0f);
    chevron(presetNext_.midX() + 2.0f, presetNext_.midY(), 3.5f, 4.0f);

    std::string presetName = "No preset";
    if (engine_) {
        if (const auto* p = engine_->getPresetManager().getPreset(engine_->getCurrentPreset())) presetName = p->name;
    }
    const Rect nameRect{presetBox_.x + 8.0f, presetBox_.y, presetBox_.w - 28.0f, presetBox_.h};
    drawCentered(c, ellipsize(c, presetName, nameRect.w, kPresetName), nameRect, kPresetName, kTextPrimary);
    const float chx = presetBox_.maxX() - 13.0f, chy = presetBox_.midY();
    c.strokeLine(chx - 3.5f, chy + 1.5f, chx, chy - 2.0f, kTextMuted, 1.4f);
    c.strokeLine(chx, chy - 2.0f, chx + 3.5f, chy + 1.5f, kTextMuted, 1.4f);

    const bool canUndo = engine_ && engine_->canUndo();
    const bool canRedo = engine_ && engine_->canRedo();
    const bool learning = engine_ && engine_->getLearningParamId() >= 0;
    headerButton(c, saveBtn_, kIconNone, "SAVE", true, saveOpen_ && !renaming_);
    headerButton(c, undoBtn_, kIconUndo, "UNDO", canUndo, false);
    headerButton(c, redoBtn_, kIconRedo, "REDO", canRedo, false);
    headerButton(c, midiBtn_, kIconNone, learning ? "LEARN" : "MIDI", true, learning);
    headerButton(c, aboutBtn_, kIconInfo, "?", true, aboutOpen_);
}

// =============================================================================
// INSTRUMENTS
// =============================================================================
void Editor::chooseInstrument(InstrumentKind kind) {
    if (kind == instrument()) return;
    if (engine_) engine_->pushUndoState("Instrument");
    mixing_ = kind == kKindHybrid;
    mixingPreset_ = engine_ ? engine_->getCurrentPreset() : -1;
    const int keyboard = kind == kKindClavinet ? kInstClavinet : kind == kKindGrand ? kInstGrand : kind == kKindPianet ? kInstPianet : kInstStages;
    const bool reed = kind == kKindWurlitzer, comb = kind == kKindWurlitzer || kind == kKindHybrid;
    // Each instrument comes with its own pickup and amplifier; every knob and effect stays as it is
    setParam(kParamKeyboard, static_cast<float>(keyboard) / 3.0f);
    setParam(kParamModelType, kind == kKindWurlitzer ? 2.0f / 3.0f : kind == kKindHybrid ? 1.0f : 0.0f);
    setParam(kParamResonator, reed ? 1.0f : 0.0f);
    setParam(kParamPickupType, comb ? 1.0f : 0.0f);
    setParam(kParamAmpType, comb ? 1.0f : 0.0f);
    forceRedraw_ = true;
}

void Editor::drawInstruments(Canvas& c) {
    static const char* what[kNumKinds] = {"Tines", "Reeds", "Struck strings", "Hammered strings", "Plucked reeds", "Mix their parts"};
    const InstrumentKind now = instrument();
    for (int i = 0; i < kNumKinds; ++i) {
        const Rect& r = instrumentTiles_[i];
        if (!overlaps(r, drawArea_)) continue;
        const bool on = i == now, over = r.contains(mouseX_, mouseY_);
        if (on) c.fillRoundRect(r, 8.0f, kAccent);
        else c.fillRoundRectGradient(r, 8.0f, kPanelTop, kPanelBg);
        c.strokeRoundRect(r, 8.0f, on ? kAccent : over ? kTextDim : kPanelBorder, 1.0f);
        const Color ink = on ? kHeaderBg : kTextPrimary;
        drawInstrumentIcon(c, static_cast<InstrumentKind>(i), {r.x + 9.0f, r.y + 10.0f, 24.0f, 24.0f}, on ? kHeaderBg : kTextMuted);
        c.drawText(kKindNames[i], r.x + 40.0f, r.y + 22.0f, kSegmentOn, ink);
        c.drawText(what[i], r.x + 40.0f, r.y + 8.5f, kLinkSub, on ? kHeaderBg.withAlpha(0.8f) : kTextDim);
    }
}

void Editor::drawInstrumentIcon(Canvas& c, InstrumentKind kind, const Rect& r, Color col) const {
    const float x = r.x, y = r.y, w = r.w, h = r.h;
    const auto line = [&](float x0, float y0, float x1, float y1, float t) { c.strokeLine(x + x0 * w, y + y0 * h, x + x1 * w, y + y1 * h, col, t); };
    switch (kind) {
        case kKindRhodes: // tine under its tone bar, and the pickup in front of it
            line(0.05f, 0.72f, 0.72f, 0.72f, 3.0f);
            line(0.05f, 0.72f, 0.05f, 0.34f, 1.6f);
            line(0.05f, 0.34f, 0.72f, 0.34f, 1.4f);
            c.strokeRoundRect({x + 0.80f * w, y + 0.20f * h, 0.18f * w, 0.28f * h}, 2.0f, col, 1.4f);
            break;
        case kKindWurlitzer: // a reed, wide at the clamp, between the teeth of the comb
            line(0.04f, 0.64f, 0.70f, 0.57f, 1.5f);
            line(0.04f, 0.36f, 0.70f, 0.43f, 1.5f);
            line(0.04f, 0.64f, 0.04f, 0.36f, 1.5f);
            c.fillCircle(x + 0.72f * w, y + 0.50f * h, 2.6f, col);
            line(0.62f, 0.85f, 0.98f, 0.85f, 1.5f);
            line(0.62f, 0.15f, 0.98f, 0.15f, 1.5f);
            line(0.98f, 0.85f, 0.98f, 0.15f, 1.5f);
            break;
        case kKindClavinet: // strings, with the tangent coming up from below
            for (float at : {0.86f, 0.68f, 0.50f}) line(0.02f, at, 0.98f, at, 1.2f);
            line(0.34f, 0.44f, 0.34f, 0.08f, 3.0f);
            line(0.34f, 0.08f, 0.70f, 0.08f, 1.5f);
            break;
        case kKindGrand: // hammer on a string
            line(0.02f, 0.88f, 0.98f, 0.88f, 1.4f);
            c.fillRoundRect({x + 0.52f * w, y + 0.50f * h, 0.28f * w, 0.28f * h}, 2.5f, col);
            line(0.66f, 0.50f, 0.66f, 0.18f, 1.8f);
            line(0.66f, 0.18f, 0.06f, 0.18f, 1.8f);
            break;
        case kKindPianet: // a pad on a reed
            line(0.02f, 0.40f, 0.94f, 0.40f, 2.0f);
            line(0.02f, 0.62f, 0.02f, 0.18f, 1.6f);
            c.strokeCircle(x + 0.62f * w, y + 0.62f * h, 4.4f, col, 1.4f);
            line(0.62f, 0.82f, 0.62f, 0.98f, 1.4f);
            break;
        default:
            c.strokeCircle(x + 0.36f * w, y + 0.5f * h, 7.6f, col, 1.4f);
            c.strokeCircle(x + 0.64f * w, y + 0.5f * h, 7.6f, col, 1.4f);
            break;
    }
}

void Editor::drawChoice(Canvas& c, const Choice& ch) {
    const bool armed = engine_ && engine_->getLearningParamId() == static_cast<int32_t>(ch.param);
    if (*ch.caption) {
        const bool beside = ch.captionRect.y == ch.rect.y;
        c.drawText(ch.caption, beside ? ch.captionRect.maxX() - c.textWidth(ch.caption, kPanelTitle) : ch.captionRect.x,
                   beside ? ch.rect.midY() - 5.5f : ch.captionRect.y, kPanelTitle, kTextDim);
    }
    c.fillRoundRect(ch.rect, 5.0f, kInsetBg);
    c.strokeRoundRect(ch.rect, 5.0f, armed ? kLearn : kPanelBorder, 1.0f);
    const int n = static_cast<int>(ch.labels.size()), now = stepIndex(norm(ch.param), n - 1);
    const float w = ch.rect.w / static_cast<float>(n);
    for (int i = 0; i < n; ++i) {
        const Rect r{ch.rect.x + w * static_cast<float>(i), ch.rect.y, w, ch.rect.h};
        if (i == now) c.fillRoundRect(r.inset(2.0f, 2.0f), 4.0f, armed ? kLearn : kAccent);
        drawCentered(c, ch.labels[static_cast<size_t>(i)], r, i == now ? kStripOptionOn : kStripOption, i == now ? kHeaderBg : r.contains(mouseX_, mouseY_) ? kTextPrimary : kTextMuted);
    }
}

bool Editor::mouseDownChoice(float x, float y) {
    for (const auto& ch : choices_) {
        if (!ch.rect.contains(x, y)) continue;
        if (engine_ && engine_->getLearningParamId() >= 0) { engine_->startMidiLearn(ch.param); return true; }
        const int n = static_cast<int>(ch.labels.size());
        const int i = std::clamp(static_cast<int>((x - ch.rect.x) * static_cast<float>(n) / ch.rect.w), 0, n - 1);
        if (instrument() == kKindHybrid) { mixing_ = true; mixingPreset_ = engine_ ? engine_->getCurrentPreset() : -1; }
        if (i == stepIndex(norm(ch.param), n - 1)) return true;
        if (engine_) engine_->pushUndoState(kParamMetadata[ch.param].name);
        setParam(ch.param, static_cast<float>(i) / static_cast<float>(n - 1));
        return true;
    }
    return false;
}

// Middle C of the instrument as it is set, before pedals and amplifier: a few swings of it, and its overtones
void Editor::drawNote(Canvas& c) {
    constexpr int kFft = 4096;
    constexpr float kFs = 48000.0f, kFrom = 180.0f, kTo = 12000.0f;
    static constexpr uint32_t shapes[] = {
        kParamModelType, kParamHammerHardness, kParamHammerHysteresis, kParamStrikePosition, kParamTineDecay, kParamTineBell, kParamToneBarCoupling,
        kParamPickupDistance, kParamPickupSymmetry, kParamPickupResonance, kParamResonator, kParamPickupType, kParamMaterial, kParamPickupCount,
        kParamPickupSpread, kParamGapFmDepth, kParamGapFmRatio, kParamGapFmExact, kParamResMorph, kParamKeyboard, kParamEra, kParamClavPickups,
        kParamClavTone, kParamMute, kParamVelocityCurve};
    bool changed = !noteVoice_;
    if (!noteVoice_) {
        noteVoice_ = std::make_unique<PhsVoice>();
        for (uint32_t i = 0; i < kNumParams; ++i) noteParams_[i] = kParamMetadata[i].defaultValue;
        noteParams_[kParamCondition] = noteParams_[kParamKeyNoise] = 0.0f;
    }
    for (uint32_t id : shapes) {
        const float v = norm(id);
        changed = changed || std::fabs(v - noteParams_[id]) > 0.002f;
        if (changed) noteParams_[id] = v;
    }
    if (changed) {
        for (uint32_t id : shapes) noteParams_[id] = norm(id);
        noteVoice_->prepare(kFs);
        noteVoice_->noteOn(60, 0.75f, noteParams_.data());
        noteWave_.assign(kFft, 0.0f);
        for (int i = 0; i < 1200; ++i) noteVoice_->processSample(noteParams_.data()); // past the blow itself
        for (auto& v : noteWave_) v = noteVoice_->processSample(noteParams_.data());
        float spec[256];
        computeSpectrumDb(noteWave_.data(), 0, kFft, kFs, spec, 256);
        float top = -200.0f;
        for (float v : spec) top = std::max(top, v);
        for (int i = 0; i < kNotePts; ++i) {
            // spec runs over three decades from 20 Hz
            const float f = kFrom * std::pow(kTo / kFrom, (static_cast<float>(i) + 0.5f) / kNotePts), at = std::log10(f / 20.0f) / 3.0f * 256.0f - 0.5f;
            const int k = std::clamp(static_cast<int>(at), 0, 254);
            noteSpec_[i] = std::max(spec[k], spec[k + 1]) - top;
        }
    }

    const Rect& v = noteView_;
    c.fillRoundRect(v, 6.0f, kInsetBg);
    c.strokeRoundRect(v, 6.0f, kPanelBorder, 1.0f);
    const float split = std::round(v.x + v.w * 0.36f);
    c.fillRect({split, v.y + 6.0f, 1.0f, v.h - 12.0f}, kHairline);
    const Rect wave{v.x + 8.0f, v.y + 17.0f, split - v.x - 16.0f, v.h - 24.0f}, spec{split + 9.0f, v.y + 17.0f, v.maxX() - split - 17.0f, v.h - 24.0f};
    c.drawText("MIDDLE C", wave.x, v.y + 4.0f, kWheelLabel, kTextDim);
    c.drawText("ITS OVERTONES", spec.x, v.y + 4.0f, kWheelLabel, kTextDim);

    // The wave starts where it rises through zero, so that it stands still while a knob turns
    float peak = 1e-6f;
    for (float s : noteWave_) peak = std::max(peak, std::fabs(s));
    int from = 0;
    while (from < 1000 && !(noteWave_[static_cast<size_t>(from)] <= 0.0f && noteWave_[static_cast<size_t>(from) + 1] > 0.0f)) ++from;
    const int length = 560, points = static_cast<int>(wave.w);
    float px = 0.0f, py = 0.0f;
    c.fillRect({wave.x, wave.midY() - 0.5f, wave.w, 1.0f}, kHairline);
    for (int i = 0; i <= points; ++i) {
        const float at = static_cast<float>(from) + static_cast<float>(length * i) / static_cast<float>(points);
        const size_t k = static_cast<size_t>(at);
        const float s = noteWave_[k] + (at - static_cast<float>(k)) * (noteWave_[k + 1] - noteWave_[k]);
        const float nx = wave.x + static_cast<float>(i), ny = wave.midY() + s / peak * wave.h * 0.48f;
        if (i > 0) c.strokeLine(px, py, nx, ny, kAccent, 1.4f);
        px = nx;
        py = ny;
    }
    const float bw = spec.w / kNotePts;
    for (int i = 0; i < kNotePts; ++i) {
        const float h = std::clamp((noteSpec_[i] + 66.0f) / 66.0f, 0.0f, 1.0f) * spec.h;
        if (h > 0.5f) c.fillRect({spec.x + bw * static_cast<float>(i), spec.y, bw * 0.72f, h}, kAccent.withAlpha(0.35f + 0.65f * h / spec.h));
    }
}

void Editor::drawPanels(Canvas& c) {
    const Stages s = stages();
    for (auto& p : panels_) {
        if (!overlaps(p.rect, drawArea_)) continue;
        c.fillRoundRectGradient(p.rect, 8.0f, kPanelTop, kPanelBg);
        c.strokeRoundRect(p.rect, 8.0f, kPanelBorder, 1.0f);
        const float ty = p.rect.maxY() - 22.0f;
        c.fillRect({p.rect.x + 12.0f, ty + 3.0f, 2.0f, 9.0f}, kAccent);
        c.drawText(panelTitle(p.kind, s), p.rect.x + 20.0f, ty + 0.5f, kPanelTitle, kTextMuted);
        const float tw = c.textWidth(panelTitle(p.kind, s), kPanelTitle);
        if (p.page != 0) { // a click on the title opens the page with the rest of this effect
            p.title = {p.rect.x + 8.0f, ty - 4.0f, tw + 30.0f, 22.0f};
            const float ax = p.rect.x + 20.0f + tw + 9.0f, ay = ty + 7.0f;
            const Color ac = p.title.contains(mouseX_, mouseY_) ? kAccent : kTextDim;
            c.strokeLine(ax - 3.0f, ay + 3.0f, ax, ay, ac, 1.3f);
            c.strokeLine(ax, ay, ax - 3.0f, ay - 3.0f, ac, 1.3f);
        }
    }
    for (const auto& ch : choices_) if (overlaps(ch.rect.inset(-80.0f, -20.0f), drawArea_)) drawChoice(c, ch);
    if (overlaps(noteView_, drawArea_)) drawNote(c);
    for (const auto& t : panelToggles_) if (overlaps(t.rect, drawArea_)) drawToggle(c, t.rect, t.paramId, t.label);
}

void Editor::drawKnob(Canvas& c, const Knob& k, bool dragged) {
    const float norm = engine_ ? engine_->getParamNormalized(k.paramId) : kParamMetadata[k.paramId].defaultValue;
    const int8_t midiCc = engine_ ? engine_->getParamCc(k.paramId) : -1;
    const bool armed = engine_ && engine_->getLearningParamId() == static_cast<int32_t>(k.paramId);
    const Stages s = stages();

    if (k.paramId < kNumParams && drawArea_.x <= k.rect.x && drawArea_.y <= k.rect.y && drawArea_.maxX() >= k.rect.maxX() && drawArea_.maxY() >= k.rect.maxY())
        knobDrawn_[k.paramId] = knobLook(k.paramId);
    const bool over = tip_.param == k.paramId || dragged;

    c.save();
    if (knobInactive(k.paramId, s)) c.setAlpha(0.35f);
    else if (effectOff(k.paramId)) c.setAlpha(0.45f);
    const Rect& cell = k.rect;
    const float r = k.radius, arcR = r + kArcInset;
    const float cx = std::round(cell.midX()), cy = std::round(cell.maxY() - 20.0f - arcR);

    drawCentered(c, knobLabel(k.paramId, s), {cell.x, cell.maxY() - 14.0f, cell.w, 14.0f}, kKnobLabel, kTextPrimary);

    // Value arc: 270 degree sweep, 7:30 to 4:30 o'clock
    const float a0 = 225.0f * kPi / 180.0f, a1 = -45.0f * kPi / 180.0f;
    const float aCur = a0 - norm * (a0 - a1);
    c.strokeArc(cx, cy, arcR, a0, a1, kArcTrack, 3.0f);
    // Scale ticks outside the arc: the ones the value has passed light up
    if (r >= 16.0f) {
        for (int t = 0; t <= 10; ++t) {
            const float ta = a0 - (a0 - a1) * t / 10.0f, c0 = std::cos(ta), s0 = std::sin(ta);
            const bool passed = static_cast<float>(t) / 10.0f <= norm + 0.001f;
            c.strokeLine(cx + c0 * (arcR + 4.5f), cy + s0 * (arcR + 4.5f), cx + c0 * (arcR + (t % 5 == 0 ? 7.5f : 6.0f)),
                         cy + s0 * (arcR + (t % 5 == 0 ? 7.5f : 6.0f)), passed ? kAccent.withAlpha(0.55f) : kHairline, 1.0f);
        }
    }
    const float aFrom = k.bipolar ? kPi * 0.5f : a0;
    if (std::fabs(aFrom - aCur) > 0.01f) {
        c.strokeArc(cx, cy, arcR, aFrom, aCur, (armed ? kLearn : kAccent).withAlpha(0.20f), 7.0f); // soft glow
        c.strokeArc(cx, cy, arcR, aFrom, aCur, armed ? kLearn : kAccent, 3.0f);
    }
    // Where the Easy knobs have taken this knob: a blue ring from its own setting to the value
    // that is playing, ending in a dot (the pointer stays on the knob's own setting)
    const float eff = k.paramId < kNumParams ? effParams_[k.paramId] : norm;
    const bool shifted = easyShifted_ && std::fabs(eff - norm) > 0.002f;
    if (shifted) {
        const float aEff = a0 - eff * (a0 - a1);
        c.strokeArc(cx, cy, arcR, aCur, aEff, kLearn, 3.0f);
        c.fillCircle(cx + std::cos(aEff) * arcR, cy + std::sin(aEff) * arcR, 3.0f, kLearn);
    }

    // Modulation: a thin ring as far as the slots can take the knob, and a dot where it is now
    if (k.paramId < kNumParams && modOn_[k.paramId]) {
        const auto angle = [&](float v) { return a0 - std::clamp(v, 0.0f, 1.0f) * (a0 - a1); };
        c.strokeArc(cx, cy, arcR - 3.4f, angle(eff - modDown_[k.paramId]), angle(eff + modUp_[k.paramId]), kLearn.withAlpha(0.65f), 1.4f);
        const float at = angle(eff + modDelta_[k.paramId]);
        c.fillCircle(cx + std::cos(at) * arcR, cy + std::sin(at) * arcR, 2.8f, kLearn);
    }

    // Knob body: soft drop shadow, machined skirt, darker cap
    c.shadowCircle(cx, cy, r, 3.0f, -2.0f, kBlack.withAlpha(0.6f));
    c.fillCircleGradient(cx, cy, r, {0.30f, 0.315f, 0.345f, 1.0f}, {0.13f, 0.14f, 0.16f, 1.0f});
    const float capR = r * 0.80f;
    c.fillCircleGradient(cx, cy, capR, {0.185f, 0.195f, 0.22f, 1.0f}, {0.115f, 0.122f, 0.14f, 1.0f});
    c.strokeCircle(cx, cy, capR - 0.5f, {1.0f, 1.0f, 1.0f, over ? 0.22f : 0.06f}, 1.0f);

    // Pointer
    const float ca = std::cos(aCur), sa = std::sin(aCur);
    c.strokeLine(cx + ca * r * 0.30f, cy + sa * r * 0.30f, cx + ca * r * 0.74f, cy + sa * r * 0.74f, kTextPrimary, 2.2f);

    // Value readout (or LEARN prompt) under the arc's open bottom, MIDI CC tag beside it
    const Rect valRect{cell.x, cell.y, cell.w, 14.0f};
    if (armed) {
        drawCentered(c, "LEARNING", valRect, kLearning, kLearn);
    } else {
        const std::string val = valueText(k.paramId, shifted ? eff : norm, s);
        drawCentered(c, val, valRect, kKnobValue, dragged ? kAccent : (shifted ? kLearn : kTextMuted));
        if (midiCc >= 0) {
            char cc[16];
            std::snprintf(cc, sizeof(cc), "CC%d", midiCc);
            const float ccW = c.textWidth(cc, kCcTag), valW = c.textWidth(val, kKnobValue);
            const Rect tag{std::round(cx + valW * 0.5f + 4.0f), cell.y + 1.5f, ccW + 6.0f, 11.0f};
            c.fillRoundRect(tag, 3.0f, kLearn.withAlpha(0.14f));
            drawCentered(c, cc, tag, kCcTag, kLearn);
        }
    }
    c.restore();
}

bool Editor::keyRect(int note, Rect& out) const {
    if (note < kKbStartNote || note >= kKbStartNote + kKbNumKeys) return false;
    const float naturalW = keyboard_.w / kKbNumNaturals;
    int naturalsBefore = 0;
    for (int n = kKbStartNote; n < note; ++n) if (!kIsBlackKey[n % 12]) ++naturalsBefore;
    const float x0 = keyboard_.x + naturalsBefore * naturalW;
    if (kIsBlackKey[note % 12]) {
        const float sw = naturalW * 0.60f, sh = keyboard_.h * 0.60f;
        out = {x0 - sw * 0.5f, keyboard_.maxY() - sh, sw, sh};
    } else {
        out = {x0, keyboard_.y, naturalW, keyboard_.h};
    }
    return true;
}

int Editor::noteAtPoint(float x, float y) const {
    if (!keyboard_.contains(x, y)) return -1;
    Rect r{};
    for (int pass = 0; pass < 2; ++pass) {
        for (int note = kKbStartNote; note < kKbStartNote + kKbNumKeys; ++note) {
            if (kIsBlackKey[note % 12] == (pass == 0) && keyRect(note, r) && r.contains(x, y)) return note;
        }
    }
    return -1;
}

void Editor::drawPerformance(Canvas& c) {
    c.fillRoundRect(performance_, 8.0f, kInsetBg);
    c.strokeRoundRect(performance_, 8.0f, kPanelBorder, 1.0f);

    const bool sustained = engine_ && engine_->isSustainActive();
    c.fillRoundRect(pedal_, 6.0f, sustained ? kAccent.withAlpha(0.16f) : kPanelBg);
    c.strokeRoundRect(pedal_, 6.0f, sustained ? kAccent : kPanelBorder, 1.0f);
    const float ledX = pedal_.midX(), ledY = pedal_.maxY() - 20.0f;
    if (sustained) c.glowCircle(ledX, ledY, 3.5f, 6.0f, kAccent.withAlpha(0.8f));
    c.fillCircle(ledX, ledY, 3.5f, sustained ? kAccent : kArcTrack);
    drawCentered(c, "SUSTAIN", {pedal_.x, pedal_.y + 10.0f, pedal_.w, 12.0f}, kSustain, sustained ? kAccent : kTextMuted);

    auto wheel = [&](const Rect& r, const char* label, float norm) {
        const Rect slot{r.x, r.y + 14.0f, r.w, r.h - 14.0f};
        c.fillRoundRect(slot, 5.0f, {0.02f, 0.022f, 0.027f, 1.0f});
        c.strokeRoundRect(slot, 5.0f, kPanelBorder, 1.0f);
        const Rect w = slot.inset(3.0f, 3.0f);
        c.fillRoundRectGradient(w, 3.0f, {0.13f, 0.14f, 0.16f, 1.0f}, {0.22f, 0.23f, 0.26f, 1.0f});
        for (float y = w.y + 4.0f; y < w.maxY() - 2.0f; y += 4.0f) c.fillRect({w.x + 2.0f, y - 0.5f, w.w - 4.0f, 1.0f}, kBlack.withAlpha(0.55f));
        const float my = w.y + 4.0f + norm * (w.h - 8.0f);
        c.fillRect({w.x + 1.0f, my - 1.0f, w.w - 2.0f, 2.0f}, kTextPrimary.withAlpha(0.85f));
        drawCentered(c, label, {r.x - 6.0f, r.y, r.w + 12.0f, 11.0f}, kWheelLabel, kTextMuted);
    };
    const ScopeSnapshot* sc = engine_ ? &engine_->getScopeSnapshot() : nullptr;
    wheel(pitchWheel_, "PITCH", sc ? 0.5f + 0.5f * std::clamp(sc->pitchBend, -1.0f, 1.0f) : 0.5f);
    wheel(modWheel_, "MOD", sc ? std::clamp(sc->modWheel, 0.0f, 1.0f) : 0.0f);

    auto held = [&](int note) { return (engine_ && engine_->isNoteActive(note)) || heldNote_ == note; };
    Rect kr{};
    for (int note = kKbStartNote; note < kKbStartNote + kKbNumKeys; ++note) {
        if (kIsBlackKey[note % 12] || !keyRect(note, kr)) continue;
        const bool h = held(note);
        c.fillRoundRectGradient(kr.inset(0.5f, 0.0f), 2.5f, h ? Color{0.95f, 0.80f, 0.60f, 1.0f} : Color{0.93f, 0.925f, 0.91f, 1.0f},
                                h ? Color{0.90f, 0.69f, 0.44f, 1.0f} : Color{0.99f, 0.985f, 0.975f, 1.0f});
        c.fillRect({kr.maxX() - 1.0f, kr.y + 1.0f, 1.0f, kr.h - 1.0f}, kBlack.withAlpha(0.35f));
    }
    for (int note = kKbStartNote; note < kKbStartNote + kKbNumKeys; ++note) {
        if (!kIsBlackKey[note % 12] || !keyRect(note, kr)) continue;
        const bool h = held(note);
        c.shadowRoundRect(kr.offset(0.5f, 0.0f), 2.0f, 1.5f, -1.5f, kBlack.withAlpha(0.5f));
        c.fillRoundRect(kr, 2.0f, h ? kAccent : Color{0.08f, 0.085f, 0.095f, 1.0f});
        if (!h) c.fillRoundRectGradient({kr.x + 1.5f, kr.y + 4.0f, kr.w - 3.0f, kr.h - 5.0f}, 1.5f, {0.17f, 0.18f, 0.20f, 1.0f}, {0.10f, 0.105f, 0.115f, 1.0f});
    }
    // Key-slip shadow across the top of the keys
    c.fillRoundRectGradient({keyboard_.x, keyboard_.maxY() - 5.0f, keyboard_.w, 5.0f}, 0.0f, kBlack.withAlpha(0.45f), kBlack.withAlpha(0.0f));

    // Easy controls: each moves every setting behind one idea
    c.fillRect({easyArea_.x - 6.0f, easyArea_.y + 4.0f, 1.0f, easyArea_.h - 8.0f}, kHairline);
    drawCentered(c, "EASY CONTROLS", {easyArea_.x, easyArea_.maxY() - 16.0f, easyArea_.w, 12.0f}, kSustain, kTextDim);
    for (size_t i = 0; i < easyKnobs_.size(); ++i) drawKnob(c, easyKnobs_[i], draggedEasyKnob_ == static_cast<int>(i));
}

// =============================================================================
// MODALS
// =============================================================================
Rect Editor::modalFrame(Canvas& c, float w, float h, const char* title, Rect& closeRect) {
    c.fillRect({0, 0, static_cast<float>(kEditorWidth), static_cast<float>(kEditorHeight)}, kBlack.withAlpha(0.62f));
    const Rect r{std::round((kEditorWidth - w) * 0.5f), std::round((kEditorHeight - h) * 0.5f), w, h};
    c.shadowRoundRect(r, 10.0f, 16.0f, -8.0f, kBlack.withAlpha(0.6f));
    c.fillRoundRect(r, 10.0f, kPanelBg);
    c.strokeRoundRect(r, 10.0f, kPanelBorder, 1.0f);
    c.drawText(title, r.x + 20.0f, r.maxY() - 34.0f, kModalTitle, kTextPrimary);
    closeRect = {r.maxX() - 38.0f, r.maxY() - 38.0f, 26.0f, 26.0f};
    c.fillRoundRect(closeRect, 13.0f, kInsetBg);
    const float x = closeRect.midX(), y = closeRect.midY();
    c.strokeLine(x - 4.0f, y - 4.0f, x + 4.0f, y + 4.0f, kTextMuted, 1.4f);
    c.strokeLine(x - 4.0f, y + 4.0f, x + 4.0f, y - 4.0f, kTextMuted, 1.4f);
    c.fillRect({r.x, r.maxY() - 49.0f, r.w, 1.0f}, kHairline);
    return r;
}

void Editor::modalButton(Canvas& c, const Rect& r, const char* label, bool primary, bool enabled) {
    c.save();
    if (!enabled) c.setAlpha(0.4f);
    c.fillRoundRect(r, 6.0f, primary ? kAccent : kInsetBg);
    c.strokeRoundRect(r, 6.0f, primary ? kAccent : kPanelBorder, 1.0f);
    drawCentered(c, label, r, kModalButton, primary ? kHeaderBg : kTextPrimary);
    c.restore();
}

const char* Editor::groupName(int group) {
    static const char* names[kGroupKinds] = {"All presets", "Favourites", "Last used", "Your own"};
    return group < kGroupKinds ? names[group] : kKindNames[group - kGroupKinds];
}

std::vector<int> Editor::presetsIn(int group) const {
    std::vector<int> out;
    if (!engine_) return out;
    const auto& manager = engine_->getPresetManager();
    if (group == kGroupRecent) return manager.getRecent();
    const auto& presets = manager.getPresets();
    for (size_t i = 0; i < presets.size(); ++i) {
        const auto& p = presets[i];
        const bool in = group == kGroupAll || (group == kGroupFavourites && p.isFavorite) || (group == kGroupOwn && p.isUserPreset) ||
                        (group >= kGroupKinds && instrumentKind(p.values.data()) == group - kGroupKinds);
        if (in) out.push_back(static_cast<int>(i));
    }
    return out;
}

std::vector<int> Editor::visiblePresets() const {
    std::vector<int> out = presetsIn(group_);
    if (search_.empty()) return out;
    const auto& presets = engine_->getPresetManager().getPresets();
    const std::string needle = PhsPresetManager::lower(search_);
    out.erase(std::remove_if(out.begin(), out.end(), [&](int i) {
        const auto& p = presets[static_cast<size_t>(i)];
        return PhsPresetManager::lower(p.name + " " + p.description + " " + p.author + " " + instrumentName(p.values.data())).find(needle) == std::string::npos;
    }), out.end());
    return out;
}

void Editor::loadPresetAt(int index) {
    if (!engine_ || !engine_->getPresetManager().getPreset(index)) return;
    mixing_ = false;
    engine_->loadPreset(index);
    if (group_ != kGroupRecent) engine_->getPresetManager().noteUsed(index); // going through that list leaves its order alone
    for (uint32_t i = 0; i < kNumParams; ++i) if (host_.paramChanged) host_.paramChanged(i, engine_->getParamNormalized(i));
    selectedPreset_ = index;
    forceRedraw_ = true;
}

// The arrows and Random stay in the group chosen in the browser
void Editor::stepPreset(int direction) {
    if (!engine_) return;
    auto items = browserOpen_ ? visiblePresets() : presetsIn(group_);
    if (items.empty() && !browserOpen_) items = presetsIn(kGroupAll);
    if (items.empty()) return;
    const int count = static_cast<int>(items.size());
    const auto at = std::find(items.begin(), items.end(), engine_->getCurrentPreset());
    const int next = at == items.end() ? (direction > 0 ? 0 : count - 1) : (static_cast<int>(at - items.begin()) + direction + count) % count;
    loadPresetAt(items[static_cast<size_t>(next)]);
    if (browserOpen_) showSelectedPreset();
}

void Editor::randomPreset() {
    if (!engine_) return;
    auto items = visiblePresets();
    if (items.size() > 1) items.erase(std::remove(items.begin(), items.end(), engine_->getCurrentPreset()), items.end());
    if (items.empty()) return;
    static uint32_t seed = static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count()) | 1u;
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    loadPresetAt(items[seed % items.size()]);
    showSelectedPreset();
}

void Editor::showSelectedPreset() {
    const auto items = visiblePresets();
    const auto at = std::find(items.begin(), items.end(), selectedPreset_);
    if (at == items.end()) { listScroll_ = 0; return; }
    const int row = static_cast<int>(at - items.begin()), rows = static_cast<int>((presetListRect().h - 8.0f) / 24.0f);
    if (row < listScroll_) listScroll_ = row;
    if (row >= listScroll_ + rows) listScroll_ = row - rows + 1;
}

Rect Editor::presetListRect() const {
    const float w = 700.0f, h = 520.0f, x = std::round((kEditorWidth - w) * 0.5f), y = std::round((kEditorHeight - h) * 0.5f);
    return {x + 188.0f, y + 102.0f, w - 208.0f, h - 102.0f - 62.0f};
}

void Editor::drawPresetBrowser(Canvas& c) {
    browserRect_ = modalFrame(c, 700.0f, 520.0f, "Presets", browserClose_);
    const Rect& m = browserRect_;

    // Search: typing while the browser is open filters the group by name, description, author and instrument
    searchRect_ = {m.x + 188.0f, m.maxY() - 40.0f, 344.0f, 26.0f};
    browserRandom_ = {searchRect_.maxX() + 10.0f, searchRect_.y, 90.0f, 26.0f};
    modalButton(c, browserRandom_, "Random", false);
    c.fillRoundRect(searchRect_, 6.0f, kInsetBg);
    c.strokeRoundRect(searchRect_, 6.0f, search_.empty() ? kPanelBorder : kAccent, 1.0f);
    {
        const float sx = searchRect_.x + 14.0f, sy = searchRect_.midY() + 1.0f;
        c.strokeCircle(sx, sy, 4.5f, kTextDim, 1.4f);
        c.strokeLine(sx + 3.2f, sy - 3.2f, sx + 6.5f, sy - 6.5f, kTextDim, 1.4f);
        const float th = c.lineHeight(kListItem);
        const float ty = std::round(searchRect_.y + (searchRect_.h - th) * 0.5f);
        if (search_.empty()) {
            c.drawText("Type to search", searchRect_.x + 28.0f, ty, kListItem, kTextDim);
        } else {
            const std::string shown = ellipsize(c, search_, searchRect_.w - 40.0f, kListItem);
            c.drawText(shown, searchRect_.x + 28.0f, ty, kListItem, kTextPrimary);
            c.fillRect({searchRect_.x + 29.0f + c.textWidth(shown, kListItem), searchRect_.y + 6.0f, 1.5f, searchRect_.h - 12.0f}, kAccent);
        }
    }

    // Groups: the lists first, then the instruments in the order of the window
    float gy = m.maxY() - 62.0f - 26.0f;
    for (int i = 0; i < kNumGroups; ++i) {
        if (i == kGroupKinds) {
            c.fillRect({m.x + 26.0f, gy + 20.0f, 140.0f, 1.0f}, kHairline);
            gy -= 12.0f;
        }
        const size_t count = presetsIn(i).size();
        groupRects_[i] = {m.x + 14.0f, gy, 164.0f, 26.0f};
        const bool on = group_ == i, over = groupRects_[i].contains(mouseX_, mouseY_);
        if (on || over) c.fillRoundRect(groupRects_[i], 5.0f, on ? kAccent : kAccent.withAlpha(0.10f));
        const Color ink = on ? kHeaderBg : count == 0 ? kTextDim : kTextPrimary;
        c.drawText(groupName(i), groupRects_[i].x + 12.0f, gy + 6.0f, on ? kListItemOn : kListItem, ink);
        const std::string n = std::to_string(count);
        c.drawText(n, groupRects_[i].maxX() - 12.0f - c.textWidth(n, kLinkSub), gy + 7.0f, kLinkSub, on ? kHeaderBg : kTextDim);
        gy -= 28.0f;
    }

    const Rect list = presetListRect();
    c.fillRoundRect(list, 6.0f, kInsetBg);
    c.strokeRoundRect(list, 6.0f, kPanelBorder, 1.0f);
    const std::vector<int> items = visiblePresets();
    const int rows = static_cast<int>((list.h - 8.0f) / 24.0f);
    listScroll_ = std::clamp(listScroll_, 0, std::max(0, static_cast<int>(items.size()) - rows));
    if (engine_) {
        c.save();
        c.clip(list.inset(1.0f, 1.0f));
        const auto& presets = engine_->getPresetManager().getPresets();
        float rowY = list.maxY() - 28.0f;
        for (int k = listScroll_; k < static_cast<int>(items.size()) && rowY >= list.y; ++k) {
            const auto& p = presets[static_cast<size_t>(items[static_cast<size_t>(k)])];
            const bool current = engine_->getCurrentPreset() == items[static_cast<size_t>(k)];
            const Rect row{list.x + 4.0f, rowY - 2.0f, list.w - 18.0f, 22.0f};
            if (current || row.contains(mouseX_, mouseY_)) c.fillRoundRect(row, 4.0f, kAccent.withAlpha(current ? 0.16f : 0.07f));
            // Favourite star (click it to toggle)
            {
                const float cx = list.x + 16.0f, cy = rowY + 8.0f, ro = 5.5f, ri = 2.4f;
                float px = 0, py = 0;
                const Color sc = p.isFavorite ? kAccent : kTextDim.withAlpha(0.6f);
                for (int v = 0; v <= 10; ++v) {
                    const float a = 1.5707963f + v * 0.6283185f, rr = (v & 1) ? ri : ro;
                    const float x = cx + rr * std::cos(a), y = cy + rr * std::sin(a);
                    if (v > 0) c.strokeLine(px, py, x, y, sc, p.isFavorite ? 1.6f : 1.0f);
                    px = x; py = y;
                }
                if (p.isFavorite) c.fillCircle(cx, cy, 2.2f, kAccent);
            }
            const std::string side = (p.isUserPreset && group_ != kGroupOwn ? "Yours \xC2\xB7 " : "") + instrumentName(p.values.data());
            const float sideW = c.textWidth(side, kLinkSub);
            c.drawText(side, list.maxX() - 24.0f - sideW, rowY + 3.0f, kLinkSub, kTextDim);
            c.drawText(ellipsize(c, p.name, list.w - 72.0f - sideW, current ? kListItemOn : kListItem), list.x + 32.0f, rowY + 2.0f, current ? kListItemOn : kListItem,
                       current ? kAccent : kTextPrimary);
            rowY -= 24.0f;
        }
        c.restore();
        // Scroll bar
        if (static_cast<int>(items.size()) > rows) {
            const float track = list.h - 8.0f;
            const float thumbH = std::max(24.0f, track * rows / items.size());
            const float t = static_cast<float>(listScroll_) / (items.size() - rows);
            c.fillRoundRect({list.maxX() - 8.0f, list.maxY() - 4.0f - thumbH - t * (track - thumbH), 4.0f, thumbH}, 2.0f, kTextDim);
        }
        if (items.empty()) {
            const char* why = !search_.empty() ? "Nothing here matches the search." : group_ == kGroupFavourites ? "Click a preset's star to keep it here."
                              : group_ == kGroupOwn ? "Save... keeps the sound you are playing here." : "The presets you load appear here.";
            drawCentered(c, why, list, kListItem, kTextDim);
        }
    }

    // The loaded preset's description
    const PresetItem* chosen = engine_ ? engine_->getPresetManager().getPreset(selectedPreset_ >= 0 ? selectedPreset_ : engine_->getCurrentPreset()) : nullptr;
    if (chosen) {
        float dy = list.y - 18.0f;
        int lines = 0;
        for (const auto& line : wrap(c, chosen->description, list.w, kLinkSub)) {
            if (++lines > 2) break;
            c.drawText(line, list.x, dy, kLinkSub, kTextMuted);
            dy -= c.lineHeight(kLinkSub) + 1.0f;
        }
    }
    const bool own = chosen && chosen->isUserPreset;
    browserSave_ = {list.x, m.y + 16.0f, 112.0f, 28.0f};
    browserRename_ = {browserSave_.maxX() + 8.0f, m.y + 16.0f, 96.0f, 28.0f};
    browserDelete_ = {browserRename_.maxX() + 8.0f, m.y + 16.0f, 96.0f, 28.0f};
    modalButton(c, browserSave_, "Save\xE2\x80\xA6", true);
    modalButton(c, browserRename_, "Rename\xE2\x80\xA6", false, own);
    modalButton(c, browserDelete_, "Delete", false, own);
    c.drawText("Click or arrow keys to load", m.x + 20.0f, m.y + 32.0f, kLinkSub, kTextDim);
    c.drawText("Double-click to load and close", m.x + 20.0f, m.y + 19.0f, kLinkSub, kTextDim);
}

// The dialog that names a new preset, or gives one of the user's a new name
void Editor::openSave(bool rename) {
    if (!engine_) return;
    const auto* p = engine_->getPresetManager().getPreset(rename ? selectedPreset_ : engine_->getCurrentPreset());
    if (rename && (!p || !p->isUserPreset)) return;
    saveOpen_ = true;
    renaming_ = rename;
    saveName_ = p && p->isUserPreset ? p->name : "My Piano";
}

void Editor::confirmSave() {
    if (saveName_.empty() || !engine_) return;
    auto& manager = engine_->getPresetManager();
    if (manager.isFactoryName(saveName_)) return; // the dialog says so
    const auto* now = manager.getPreset(engine_->getCurrentPreset());
    std::string current = now ? now->name : "";
    if (renaming_) {
        const auto* p = manager.getPreset(selectedPreset_);
        const std::string old = p ? p->name : "";
        if (!manager.renameUserPreset(selectedPreset_, saveName_)) return;
        if (current == old) current = saveName_;
    } else {
        float values[kNumParams];
        for (uint32_t i = 0; i < kNumParams; ++i) values[i] = engine_->getParamNormalized(i);
        if (!manager.saveUserPreset(saveName_, PresetCategory::User, "mtyas", "", values)) return;
        current = saveName_;
        manager.noteUsed(manager.indexOf(saveName_));
        if (browserOpen_) group_ = kGroupOwn;
    }
    // The list has changed, and the numbers with it
    engine_->setCurrentPreset(manager.indexOf(current));
    selectedPreset_ = manager.indexOf(saveName_);
    saveOpen_ = false;
    search_.clear();
    if (browserOpen_) showSelectedPreset();
}

void Editor::drawSaveDialog(Canvas& c) {
    saveRect_ = modalFrame(c, 420.0f, 216.0f, renaming_ ? "Rename Preset" : "Save Preset", saveClose_);
    const Rect& m = saveRect_;
    c.drawText("Name", m.x + 20.0f, m.maxY() - 78.0f, kPanelTitle, kTextMuted);
    const Rect field{m.x + 20.0f, m.maxY() - 116.0f, m.w - 40.0f, 30.0f};
    c.fillRoundRect(field, 6.0f, kInsetBg);
    c.strokeRoundRect(field, 6.0f, kAccent, 1.0f);
    const std::string shown = ellipsize(c, saveName_, field.w - 24.0f, kTextField);
    const float th = c.lineHeight(kTextField);
    const float ty = std::round(field.y + (field.h - th) * 0.5f);
    c.drawText(shown, field.x + 10.0f, ty, kTextField, kTextPrimary);
    const float caretX = field.x + 11.0f + c.textWidth(shown, kTextField);
    c.fillRect({caretX, field.y + 7.0f, 1.5f, field.h - 14.0f}, kAccent);

    saveOk_ = {m.maxX() - 140.0f, m.y + 16.0f, 120.0f, 28.0f};
    saveCancel_ = {m.maxX() - 268.0f, m.y + 16.0f, 120.0f, 28.0f};
    bool possible = !saveName_.empty(), replaces = false;
    std::string note;
    if (engine_ && possible) {
        const auto& manager = engine_->getPresetManager();
        const int other = manager.wouldReplace(saveName_);
        if (manager.isFactoryName(saveName_)) { possible = false; note = "A factory preset has this name."; }
        else if (renaming_ && other >= 0 && other != selectedPreset_) { possible = false; note = "Another preset has this name."; }
        else if (!renaming_ && other >= 0) { replaces = true; note = "This replaces your preset of the same name."; }
    }
    c.drawText(note, m.x + 20.0f, m.maxY() - 138.0f, kLinkSub, kAccent);
    modalButton(c, saveCancel_, "Cancel", false);
    modalButton(c, saveOk_, renaming_ ? "Rename" : replaces ? "Replace" : "Save", true, possible);
}

void Editor::drawAbout(Canvas& c) {
    aboutRect_ = modalFrame(c, 560.0f, 440.0f, "electropiano", aboutClose_);
    const Rect& m = aboutRect_;
    c.drawText("by mtyas  \xC2\xB7  v" PHS_VERSION_STRING "  \xC2\xB7  GPL-3.0", m.x + 28.0f + c.textWidth("electropiano", kModalTitle), m.maxY() - 31.0f, kAboutBy, kAccent);

    const float x = m.x + 24.0f, w = m.w - 48.0f;
    float y = m.maxY() - 78.0f;
    auto heading = [&](const char* s) { c.drawText(s, x, y, kAboutHead, kTextPrimary); y -= 6.0f; };
    auto body = [&](const std::string& text) {
        const float lh = c.lineHeight(kAboutBody) + 1.0f;
        for (const auto& line : wrap(c, text, w, kAboutBody)) {
            y -= lh;
            c.drawText(line, x, y, kAboutBody, kTextMuted);
        }
        y -= 22.0f;
    };
    heading("Physically modelled electric pianos, stage by stage");
    body("Pick a resonator, a pickup and an amp, and mix them freely: a Rhodes tine through the Wurlitzer 200A circuit, "
         "a Wurlitzer reed on a Rhodes pickup, or either instrument as built.");
    heading("Built on the work of");
    body("\xE2\x80\xA2  Rhodes tine, felt hammer and magnetic pickup: Antoine Falaize & Thomas H\xC3\xA9lie, \"Passive simulation of the "
         "nonlinear port-Hamiltonian modeling of a Rhodes piano\", J. Sound Vib. 390 (2017), and the PyPHS project. The tine is "
         "solved with their energy-conserving discrete-gradient method and the pickup uses their flux law (eq. 25).\n"
         "\xE2\x80\xA2  Wurlitzer 200A reed, electrostatic pickup, preamp, LDR vibrato, power amp and speaker: a C++ port of "
         "OpenWurli by hal0zer0 and contributors, derived from the 200A schematic and SPICE.");
    heading("Created by Matthew Tyas");
    body("electropiano is free software under the GNU GPL v3. If it ends up in your music, please consider supporting it "
         "and the projects above.");

    const float bw = (w - 3 * 8.0f) / 4.0f;
    const char* titles[4] = {"Website", "Support on Ko-fi", "PyPHS", "OpenWurli"};
    const char* subs[4] = {"mtyas.com", "ko-fi.com/mtyas", "github.com/pyphs", "github.com/hal0zer0"};
    for (int i = 0; i < 4; ++i) {
        aboutLinks_[i] = {x + i * (bw + 8.0f), m.y + 20.0f, bw, 40.0f};
        const bool primary = i == 1;
        const Rect& r = aboutLinks_[i];
        c.fillRoundRect(r, 6.0f, primary ? kAccent : kInsetBg);
        c.strokeRoundRect(r, 6.0f, primary ? kAccent : kPanelBorder, 1.0f);
        drawCentered(c, titles[i], {r.x, r.y + 19.0f, r.w, 16.0f}, kLinkTitle, primary ? kHeaderBg : kTextPrimary);
        drawCentered(c, subs[i], {r.x, r.y + 5.0f, r.w, 14.0f}, kLinkSub, primary ? Color{0.15f, 0.10f, 0.04f, 1.0f} : kTextMuted);
    }
}

void Editor::drawMenu(Canvas& c) {
    c.shadowRoundRect(menuRect_, 6.0f, 8.0f, -3.0f, kBlack.withAlpha(0.6f));
    c.fillRoundRect(menuRect_, 6.0f, kPanelBg);
    c.strokeRoundRect(menuRect_, 6.0f, kPanelBorder, 1.0f);
    float y = menuRect_.maxY() - 6.0f - 24.0f;
    for (const auto& item : menuItems_) {
        if (Rect{menuRect_.x, y, menuRect_.w, 24.0f}.contains(mouseX_, mouseY_)) c.fillRoundRect({menuRect_.x + 4.0f, y + 1.0f, menuRect_.w - 8.0f, 22.0f}, 4.0f, kAccent.withAlpha(0.18f));
        c.drawText(item.label, menuRect_.x + 12.0f, y + 5.0f, kModalButton, kTextPrimary);
        y -= 24.0f;
    }
}

// =============================================================================
// INPUT
// =============================================================================
void Editor::mouseDown(float x, float y, bool fine, double timeSec) {
    forceRedraw_ = true;
    syncLayout();
    hideTip();
    typeCandidate_ = kNumParams;
    pressMoved_ = false;
    pressX_ = x;
    pressY_ = y;
    if (typingParam_ < kNumParams) {
        const bool inside = typingRect_.contains(x, y);
        if (inside) { typingFresh_ = false; return; }
        finishTyping(true);
    }

    if (listOpen_) { mouseDownList(x, y); return; }

    if (menuOpen_) {
        menuOpen_ = false;
        if (menuRect_.contains(x, y)) {
            const int idx = static_cast<int>((menuRect_.maxY() - 6.0f - y) / 24.0f);
            if (idx >= 0 && idx < static_cast<int>(menuItems_.size())) runMenuAction(menuItems_[idx].action);
        }
        return;
    }

    if (saveOpen_) {
        if (saveClose_.contains(x, y) || saveCancel_.contains(x, y)) { saveOpen_ = false; return; }
        if (saveOk_.contains(x, y)) keyAction(Key::Enter);
        return;
    }

    if (aboutOpen_) {
        static const char* urls[4] = {"https://mtyas.com", "https://ko-fi.com/mtyas", "https://github.com/pyphs/pyphs",
                                      "https://github.com/hal0zer0/openwurli"};
        for (int i = 0; i < 4; ++i) {
            if (aboutLinks_[i].contains(x, y)) { if (host_.openUrl) host_.openUrl(urls[i]); return; }
        }
        if (aboutClose_.contains(x, y) || !aboutRect_.contains(x, y)) aboutOpen_ = false;
        return;
    }

    if (browserOpen_) {
        if (browserClose_.contains(x, y) || !browserRect_.contains(x, y)) { browserOpen_ = false; return; }
        for (int i = 0; i < kNumGroups; ++i) {
            if (!groupRects_[i].contains(x, y)) continue;
            group_ = i;
            listScroll_ = 0;
            showSelectedPreset();
            return;
        }
        if (browserRandom_.contains(x, y)) { randomPreset(); return; }
        if (browserSave_.contains(x, y)) { openSave(false); return; }
        if (browserRename_.contains(x, y)) { openSave(true); return; }
        if (browserDelete_.contains(x, y)) {
            if (!engine_) return;
            auto& manager = engine_->getPresetManager();
            const auto* p = manager.getPreset(selectedPreset_);
            const auto* now = manager.getPreset(engine_->getCurrentPreset());
            const std::string current = now ? now->name : "";
            if (p && p->isUserPreset && manager.deleteUserPreset(selectedPreset_)) {
                engine_->setCurrentPreset(manager.indexOf(current));
                selectedPreset_ = -1;
            }
            return;
        }
        const Rect list = presetListRect();
        if (list.contains(x, y) && engine_) {
            const std::vector<int> items = visiblePresets();
            const int row = static_cast<int>((list.maxY() - 4.0f - y) / 24.0f), k = listScroll_ + row;
            if (row < 0 || k >= static_cast<int>(items.size())) return;
            const int index = items[static_cast<size_t>(k)];
            if (x < list.x + 28.0f) {
                const auto* fav = engine_->getPresetManager().getPreset(index);
                if (fav) engine_->getPresetManager().setFavorite(index, !fav->isFavorite);
                return;
            }
            const bool twice = lastClickedPreset_ == index && timeSec - lastClickTime_ < 0.35;
            lastClickedPreset_ = index;
            lastClickTime_ = timeSec;
            if (twice) { browserOpen_ = false; return; }
            loadPresetAt(index);
        }
        return;
    }

    for (int i = 0; i < kNumKinds; ++i) {
        if (instrumentTiles_[i].contains(x, y)) { chooseInstrument(static_cast<InstrumentKind>(i)); return; }
    }
    if (saveBtn_.contains(x, y)) { openSave(false); return; }
    if (undoBtn_.contains(x, y)) { mixing_ = false; if (engine_) engine_->undo(); return; }
    if (redoBtn_.contains(x, y)) { mixing_ = false; if (engine_) engine_->redo(); return; }
    if (midiBtn_.contains(x, y)) {
        if (engine_) { if (engine_->getLearningParamId() >= 0) engine_->stopMidiLearn(); else engine_->startMidiLearn(0); }
        return;
    }
    if (presetPrev_.contains(x, y)) { stepPreset(-1); return; }
    if (presetNext_.contains(x, y)) { stepPreset(1); return; }
    if (presetBox_.contains(x, y)) {
        browserOpen_ = true;
        if (presetsIn(group_).empty()) group_ = kGroupAll;
        selectedPreset_ = engine_ ? engine_->getCurrentPreset() : -1;
        lastClickedPreset_ = -1;
        search_.clear();
        showSelectedPreset();
        return;
    }
    if (aboutBtn_.contains(x, y)) { aboutOpen_ = true; return; }
    for (int i = 0; i < kNumPages; ++i) {
        if (pageTabs_[i].contains(x, y)) {
            page_ = i;
            if (i == kPagePlay) refreshTunings();
            return;
        }
    }
    if (mouseDownToggle(x, y)) return;
    if (page_ == kPageSound) {
        if (mouseDownChoice(x, y)) return;
        for (const auto& p : panels_) if (p.page != 0 && p.title.contains(x, y)) { page_ = p.page; return; }
    }
    for (size_t i = 0; i < easyKnobs_.size(); ++i) {
        if (!easyKnobs_[i].rect.contains(x, y)) continue;
        const uint32_t pid = easyKnobs_[i].paramId;
        if (engine_ && engine_->getLearningParamId() >= 0) { engine_->startMidiLearn(pid); return; }
        const int key = 7000 + static_cast<int>(i);
        if (lastClickedKnob_ == key && timeSec - lastClickTime_ < 0.35) {
            setParam(pid, kParamMetadata[pid].defaultValue); // double-click resets
            lastClickTime_ = -1.0;
            return;
        }
        lastClickTime_ = timeSec;
        lastClickedKnob_ = key;
        draggedEasyKnob_ = static_cast<int>(i);
        if (y < easyKnobs_[i].rect.y + 15.0f) typeCandidate_ = pid;
        beginKnobDrag(pid, y, fine);
        return;
    }
    if (page_ == kPagePlay && mouseDownPlay(x, y)) return;
    if (page_ == kPageKeys && mouseDownKeys(x, y, fine)) return;
    if (page_ == kPageSpace && mouseDownSpace(x, y)) return;

    if (pedal_.contains(x, y)) {
        sendMidi(0xB0, 64, (engine_ && engine_->isSustainActive()) ? 0 : 127);
        return;
    }

    for (int w = 0; w < 2; ++w) {
        if (!(w == 0 ? pitchWheel_ : modWheel_).inset(-3.0f, 0.0f).contains(x, y)) continue;
        draggedWheel_ = w;
        setWheel(w, y);
        return;
    }

    if (page_ != 0 && mouseDownModPanel(x, y, fine, timeSec)) return;
    for (size_t i = 0; page_ == 0 && i < knobs_.size(); ++i) {
        if (!knobs_[i].rect.contains(x, y)) continue;
        const uint32_t pid = knobs_[i].paramId;
        if (engine_ && engine_->getLearningParamId() >= 0) { engine_->startMidiLearn(pid); return; }
        if (lastClickedKnob_ == static_cast<int>(i) && timeSec - lastClickTime_ < 0.35) {
            setParam(pid, kParamMetadata[pid].defaultValue); // double-click resets
            draggedKnob_ = -1;
            lastClickTime_ = -1.0;
            return;
        }
        lastClickTime_ = timeSec;
        lastClickedKnob_ = static_cast<int>(i);
        draggedKnob_ = static_cast<int>(i);
        if (y < knobs_[i].rect.y + 15.0f) typeCandidate_ = pid;
        beginKnobDrag(pid, y, fine);
        return;
    }

    const int note = noteAtPoint(x, y);
    if (note >= 0) {
        heldNote_ = note;
        sendMidi(0x90, static_cast<uint8_t>(note), 108);
    }
}

void Editor::beginKnobDrag(uint32_t pid, float y, bool fine) {
    dragStartY_ = y;
    dragStartVal_ = engine_ ? engine_->getParamNormalized(pid) : 0.5f;
    fineDrag_ = fine;
    if (engine_) engine_->pushUndoState(kParamMetadata[pid].name);
}

void Editor::mouseDrag(float x, float y) {
    if (std::fabs(x - pressX_) + std::fabs(y - pressY_) > 2.0f) pressMoved_ = true;
    if (typeCandidate_ < kNumParams && !pressMoved_) return;
    if (draggedWheel_ >= 0) {
        setWheel(draggedWheel_, y);
        return;
    }
    if (draggedPad_ >= 0) {
        dragPad(x, y);
        return;
    }
    if (painting_) {
        paintKeys(x, y);
        return;
    }
    if (tuneDragPc_ >= 0) {
        setCustomTuningFromY(tuneDragPc_, y);
        return;
    }
    if (draggedEasyKnob_ >= 0 && draggedEasyKnob_ < static_cast<int>(easyKnobs_.size())) {
        const float sens = fineDrag_ ? 0.0015f : 0.0065f;
        setParam(easyKnobs_[draggedEasyKnob_].paramId, std::clamp(dragStartVal_ + (y - dragStartY_) * sens, 0.0f, 1.0f));
        return;
    }
    if (eqDragBand_ >= 0) {
        setEqNode(eqDragBand_, x, y);
        return;
    }
    if (draggedSlider_ >= 0 && draggedSlider_ < static_cast<int>(modSliders_.size())) {
        setSliderFromX(draggedSlider_, x);
        return;
    }
    const float sens = fineDrag_ ? 0.0015f : 0.0065f;
    if (draggedModKnob_ >= 0 && draggedModKnob_ < static_cast<int>(modKnobs_.size())) {
        setParam(modKnobs_[draggedModKnob_].paramId, std::clamp(dragStartVal_ + (y - dragStartY_) * sens, 0.0f, 1.0f));
        return;
    }
    if (draggedKnob_ < 0 || draggedKnob_ >= static_cast<int>(knobs_.size())) return;
    setParam(knobs_[draggedKnob_].paramId, std::clamp(dragStartVal_ + (y - dragStartY_) * sens, 0.0f, 1.0f));
}

void Editor::mouseUp(float, float) {
    if (typeCandidate_ < kNumParams && !pressMoved_) startTyping(typeCandidate_, valueRect(typeCandidate_));
    typeCandidate_ = kNumParams;
    if (draggedWheel_ == 0) sendMidi(0xE0, 0, 64); // the pitch wheel springs back
    draggedWheel_ = -1;
    draggedPad_ = -1;
    draggedKnob_ = -1;
    draggedModKnob_ = -1;
    draggedEasyKnob_ = -1;
    draggedSlider_ = -1;
    eqDragBand_ = -1;
    tuneDragPc_ = -1;
    painting_ = false;
    if (heldNote_ >= 0) {
        sendMidi(0x80, static_cast<uint8_t>(heldNote_), 0);
        heldNote_ = -1;
    }
    forceRedraw_ = true;
}

void Editor::rightMouseDown(float x, float y) {
    forceRedraw_ = true;
    menuOpen_ = false;
    hideTip();
    if (typingParam_ < kNumParams) finishTyping(true);
    if (browserOpen_ || aboutOpen_ || saveOpen_) return;
    std::vector<Knob> candidates = page_ == kPageSound ? knobs_ : modKnobs_;
    candidates.insert(candidates.end(), easyKnobs_.begin(), easyKnobs_.end());
    for (const auto& k : candidates) {
        if (!k.rect.contains(x, y)) continue;
        menuParam_ = k.paramId;
        menuItems_ = {{"Type a Value...", kMenuType}, {"Reset to Default", kMenuReset}, {"MIDI Learn", kMenuLearn}};
        const int8_t cc = engine_ ? engine_->getParamCc(k.paramId) : -1;
        if (cc >= 0) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "Forget MIDI CC %d", cc);
            menuItems_.push_back({buf, kMenuForget});
        }
        // Modulation from here: one click puts the first free slot of the matrix on this knob
        bool target = false, freeSlot = false;
        for (int i = 1; i < kNumModDests; ++i) target = target || kModDestParam[i] == k.paramId;
        for (int i = 0; i < kNumModSlots; ++i) freeSlot = freeSlot || stepIndex(norm(kFirstModSlotParam + static_cast<uint32_t>(i) * 3), kNumModSources - 1) == kSrcNone;
        if (target && freeSlot)
            for (int source : {kSrcLfo1, kSrcLfo2, kSrcModWheel, kSrcVelocity, kSrcEnvelope})
                menuItems_.push_back({std::string("Move with ") + kModSourceNames[source], kMenuModulate + source});
        if (!modulationText(k.paramId).empty()) {
            menuItems_.push_back({"Show in the Matrix", kMenuShowMatrix});
            menuItems_.push_back({"Remove Modulation", kMenuUnmodulate});
        }
        const float h = 12.0f + 24.0f * menuItems_.size();
        menuRect_ = {std::min(x, kEditorWidth - 182.0f), std::max(y - h, 4.0f), 172.0f, h};
        menuOpen_ = true;
        return;
    }
}

void Editor::runMenuAction(int action) {
    if (!engine_) return;
    switch (action) {
        case kMenuLearn: engine_->startMidiLearn(menuParam_); break;
        case kMenuForget: engine_->clearMidiMapping(menuParam_); break;
        case kMenuReset:
            engine_->pushUndoState("Reset");
            setParam(menuParam_, kParamMetadata[menuParam_].defaultValue);
            break;
        case kMenuType: startTyping(menuParam_, valueRect(menuParam_)); break;
        case kMenuShowMatrix: page_ = kPageMod; break;
        case kMenuUnmodulate: removeModulation(menuParam_); break;
        default: if (action >= kMenuModulate) assignModulation(menuParam_, action - kMenuModulate); break;
    }
}

void Editor::scroll(float x, float y, float deltaLines) {
    hideTip();
    if (typingParam_ < kNumParams) finishTyping(true);
    if (browserOpen_ && presetListRect().contains(x, y)) {
        listScroll_ -= static_cast<int>(std::round(deltaLines));
        forceRedraw_ = true;
        return;
    }
    if (!browserOpen_ && !aboutOpen_ && !saveOpen_) {
        for (const auto& k : easyKnobs_) {
            if (!k.rect.contains(x, y)) continue;
            const float v = engine_ ? engine_->getParamNormalized(k.paramId) : 0.5f;
            noteScroll(k.paramId);
            setParam(k.paramId, std::clamp(v + deltaLines * 0.01f, 0.0f, 1.0f));
            forceRedraw_ = true;
            return;
        }
    }
    if (page_ != 0 && !browserOpen_ && !aboutOpen_ && !saveOpen_) {
        forceRedraw_ = true;
        if (page_ == kPageEq && engine_) { // over a node (or the plot): scroll sets that band's Q
            int band = -1;
            for (int b = 0; b < 4; ++b) if (eqNodes_[b].contains(x, y)) band = b;
            if (band < 0 && eqPlot_.contains(x, y)) band = eqSel_;
            if (band >= 0) {
                eqSel_ = band;
                noteScroll(kEqQId[band]);
                setParam(kEqQId[band], std::clamp(engine_->getParamNormalized(kEqQId[band]) + deltaLines * 0.02f, 0.0f, 1.0f));
                return;
            }
        }
        for (const auto& st : modSteppers_) {
            if (st.rect.contains(x, y)) { stepParam(st.paramId, deltaLines > 0 ? 1 : -1); return; }
        }
        for (const auto& sl : modSliders_) {
            if (!sl.rect.contains(x, y)) continue;
            const float v = engine_ ? engine_->getParamNormalized(sl.paramId) : 0.5f;
            noteScroll(sl.paramId);
            setParam(sl.paramId, std::clamp(v + deltaLines * 0.02f, 0.0f, 1.0f));
            return;
        }
        for (const auto& k : modKnobs_) {
            if (!k.rect.contains(x, y)) continue;
            const float v = engine_ ? engine_->getParamNormalized(k.paramId) : 0.5f;
            noteScroll(k.paramId);
            setParam(k.paramId, std::clamp(v + deltaLines * 0.01f, 0.0f, 1.0f));
            return;
        }
        return;
    }
    // Wheel over a knob nudges it
    if (browserOpen_ || aboutOpen_ || saveOpen_) return;
    for (const auto& k : knobs_) {
        if (!k.rect.contains(x, y)) continue;
        const float v = engine_ ? engine_->getParamNormalized(k.paramId) : 0.5f;
        noteScroll(k.paramId);
        setParam(k.paramId, std::clamp(v + deltaLines * 0.01f, 0.0f, 1.0f));
        return;
    }
}

bool Editor::keyChar(uint32_t cp) {
    if (typingParam_ < kNumParams) {
        if (cp < 32 || cp > 126) return true;
        if (typingFresh_) typingText_.clear();
        typingFresh_ = false;
        if (typingText_.size() < 14) typingText_ += static_cast<char>(cp);
        forceRedraw_ = true;
        return true;
    }
    // Typing goes to the save dialog's name, or to the preset browser's search
    std::string* target = saveOpen_ ? &saveName_ : (browserOpen_ ? &search_ : nullptr);
    if (!target || cp < 32 || cp == 127) return false;
    if (target->size() >= 48) return true;
    if (cp < 0x80) {
        *target += static_cast<char>(cp);
    } else if (cp < 0x800) {
        *target += static_cast<char>(0xC0 | (cp >> 6));
        *target += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        *target += static_cast<char>(0xE0 | (cp >> 12));
        *target += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        *target += static_cast<char>(0x80 | (cp & 0x3F));
    }
    if (!saveOpen_) listScroll_ = 0;
    forceRedraw_ = true;
    return true;
}

bool Editor::keyAction(Key k) {
    forceRedraw_ = true;
    if (typingParam_ < kNumParams) {
        if (k == Key::Backspace) {
            if (typingFresh_) typingText_.clear();
            else if (!typingText_.empty()) typingText_.pop_back();
            typingFresh_ = false;
        } else if (k == Key::Enter || k == Key::Escape) {
            finishTyping(k == Key::Enter);
        }
        return true;
    }
    if (saveOpen_) {
        if (k == Key::Escape) { saveOpen_ = false; return true; }
        if (k == Key::Backspace) {
            while (!saveName_.empty() && (static_cast<unsigned char>(saveName_.back()) & 0xC0) == 0x80) saveName_.pop_back();
            if (!saveName_.empty()) saveName_.pop_back();
            return true;
        }
        if (k == Key::Enter) confirmSave();
        return true;
    }
    if (browserOpen_ && !search_.empty() && (k == Key::Escape || k == Key::Backspace)) {
        // Escape clears the search first; Backspace edits it
        if (k == Key::Escape) search_.clear();
        else {
            while (!search_.empty() && (static_cast<unsigned char>(search_.back()) & 0xC0) == 0x80) search_.pop_back();
            if (!search_.empty()) search_.pop_back();
        }
        listScroll_ = 0;
        return true;
    }
    if (browserOpen_ && (k == Key::Up || k == Key::Down)) { stepPreset(k == Key::Down ? 1 : -1); return true; }
    if (k == Key::Enter && browserOpen_ && engine_) {
        // Return keeps what is loaded; after a search it loads the first match
        const auto items = visiblePresets();
        if (!items.empty() && !search_.empty() && std::find(items.begin(), items.end(), engine_->getCurrentPreset()) == items.end()) loadPresetAt(items[0]);
        browserOpen_ = false;
        return true;
    }
    if (k == Key::Escape) {
        const bool any = menuOpen_ || aboutOpen_ || browserOpen_ || listOpen_;
        menuOpen_ = aboutOpen_ = browserOpen_ = listOpen_ = false;
        return any;
    }
    return false;
}

// Everything the editor shows, folded into one number: redraw only when it changes
uint64_t Editor::stateHash() const {
    uint64_t h = 1469598103934665603ull;
    auto mixIn = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    if (engine_) {
        for (uint32_t i = 0; i < kNumParams; ++i) {
            float v = engine_->getParamNormalized(i);
            uint32_t bits;
            std::memcpy(&bits, &v, 4);
            mixIn(bits);
            mixIn(static_cast<uint64_t>(engine_->getParamCc(i) + 1));
        }
        mixIn(static_cast<uint64_t>(engine_->getLearningParamId() + 2));
        mixIn(static_cast<uint64_t>(engine_->getCurrentPreset() + 1));
        mixIn(engine_->canUndo() * 2 + engine_->canRedo());
        mixIn(static_cast<uint64_t>(engine_->getPresetManager().getPresetCount()));
        mixIn(static_cast<uint64_t>(page_));
        mixIn(listOpen_);
        mixIn(engine_->getTuning().generation());
        mixIn(engine_->getKeyVoicing().generation());
        mixIn(engine_->cabinetGeneration());
        if (engine_->isLearningVelocity()) mixIn(static_cast<uint64_t>(engine_->learntVelocityLow() * 256 + engine_->learntVelocityHigh() + 1));
        mixIn(std::hash<std::string>()(search_));
        mixIn(static_cast<uint64_t>(group_ * 4 + mixing_ * 2 + abSlot_));
        for (const auto& p : engine_->getPresetManager().getPresets()) mixIn(p.isFavorite);
        mixIn(static_cast<uint64_t>(zoom_ * 100.0f));
    }
    return h;
}

void Editor::liveRegions(Rect rects[kNumLiveRegions], uint64_t hashes[kNumLiveRegions]) const {
    float tabsW = 0.0f;
    for (float w : kPageTabWidths) tabsW += w;
    const float meterX = 16.0f + tabsW + 16.0f;
    rects[0] = {meterX, pageBarY_, kEditorWidth - meterX, 30.0f}; // CPU, voices, output and GR meters
    rects[1] = performance_;                                      // keys and the sustain pedal
    rects[2] = {16.0f, 132.0f, 868.0f, 502.0f};                   // the page, where it animates
    for (int i = 0; i < kNumLiveRegions; ++i) hashes[i] = 0;
    if (!engine_) return;
    auto mixer = [](uint64_t& h) { return [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; }; };
    const ScopeSnapshot& sc = engine_->getScopeSnapshot();
    {
        uint64_t& h = hashes[0] = 1469598103934665603ull;
        auto mixIn = mixer(h);
        // Meters move in small steps
        mixIn(static_cast<uint64_t>(sc.meterL * 400.0f));
        mixIn(static_cast<uint64_t>(sc.meterR * 400.0f));
        mixIn(static_cast<uint64_t>(-sc.gainReductionDb * 4.0f));
        mixIn(static_cast<uint64_t>(sc.cpuLoad * 100.0f));
        mixIn(static_cast<uint64_t>(sc.activeVoices * 1000 + sc.polyphony));
    }
    {
        uint64_t& h = hashes[1] = 1469598103934665603ull;
        auto mixIn = mixer(h);
        for (int n = kKbStartNote; n < kKbStartNote + kKbNumKeys; ++n) mixIn(engine_->isNoteActive(n) ? n : 0);
        mixIn(engine_->isSustainActive());
        mixIn(static_cast<uint64_t>((sc.pitchBend + 1.0f) * 100.0f) * 1000 + static_cast<uint64_t>(sc.modWheel * 127.0f));
    }
    {
        uint64_t& h = hashes[2] = 1469598103934665603ull;
        auto mixIn = mixer(h);
        // The EQ's analyser and the dynamics history animate every block while notes ring
        if (page_ == kPageEq) mixIn(sc.writePos);
        if (page_ == kPageDynamics) mixIn(sc.grPos);
        // The Mod page shows the LFOs and the matrix moving; Play shows the CPU load
        if (page_ == kPageMod) {
            for (int i = 0; i < 2; ++i) mixIn(static_cast<uint64_t>(sc.lfoPhase[i] * 120.0f));
            for (float v : sc.slotMod) mixIn(static_cast<uint64_t>(static_cast<int64_t>(v * 200.0f) + 1000));
        }
        if (page_ == kPageFx) {
            if (norm(kParamWahAmount) > 0.001f && !effectOff(kParamWahAmount)) mixIn(static_cast<uint64_t>(std::log2(std::max(1.0f, sc.filterHz)) * 24.0f));
            if (norm(kParamPhaserMix) > 0.001f && !effectOff(kParamPhaserMix)) mixIn(static_cast<uint64_t>(std::log2(std::max(1.0f, sc.phaserHz[0])) * 24.0f));
            if (norm(kParamChorusMix) > 0.001f && !effectOff(kParamChorusMix)) mixIn(static_cast<uint64_t>(sc.chorusPhase * 160.0f));
        }
        if (page_ == kPagePlay) mixIn(static_cast<uint64_t>(sc.cpuLoad * 1000.0f) * 1000 + static_cast<uint64_t>(sc.activeVoices));
    }
}

bool Editor::wantsRedraw() { return !dirtyRects().empty(); }

std::vector<Rect> Editor::dirtyRects() {
    if (tipReady_ && !tipShown_ && nowSeconds() - tipSince_ > kTipDelay) tipShown_ = forceRedraw_ = true;
    if (forceRedraw_ || stateHash() != lastHash_) return {{0, 0, static_cast<float>(kEditorWidth), static_cast<float>(kEditorHeight)}};
    Rect live[kNumLiveRegions];
    uint64_t liveHash[kNumLiveRegions];
    liveRegions(live, liveHash);
    std::vector<Rect> out;
    for (int i = 0; i < kNumLiveRegions; ++i) if (liveHash[i] != lastLive_[i]) out.push_back(live[i]);
    // Knobs that modulation is moving, one by one
    readModulation();
    for (const auto* list : {page_ == kPageSound ? &knobs_ : &modKnobs_, &easyKnobs_})
        for (const auto& k : *list) if (knobLook(k.paramId) != knobDrawn_[k.paramId]) out.push_back(k.rect.inset(-3.0f, -3.0f));
    return out;
}

// =============================================================================
// MODULATION & EXPRESSION PANEL
// =============================================================================
void Editor::stepParam(uint32_t id, int dir) {
    const int steps = kParamMetadata[id].steps;
    if (steps <= 0) return;
    const int cur = stepIndex(engine_ ? engine_->getParamNormalized(id) : kParamMetadata[id].defaultValue, steps);
    const int next = (cur + dir + steps + 1) % (steps + 1);
    if (engine_) engine_->pushUndoState(kParamMetadata[id].name);
    setParam(id, static_cast<float>(next) / static_cast<float>(steps));
}

void Editor::setSliderFromX(int index, float x) {
    const Rect& r = modSliders_[index].rect;
    const float trackW = r.w - 56.0f;
    setParam(modSliders_[index].paramId, std::clamp((x - r.x) / trackW, 0.0f, 1.0f));
}

bool Editor::mouseDownModPanel(float x, float y, bool fine, double timeSec) {
    const bool learning = engine_ && engine_->getLearningParamId() >= 0;
    if (!learning && mouseDownPads(x, y, fine, timeSec)) return true;

    if (page_ == kPageEq) {
        for (int b = 0; b < 4; ++b) {
            if (!eqNodes_[b].contains(x, y)) continue;
            eqSel_ = b;
            const int key = 5000 + b;
            if (lastClickedKnob_ == key && timeSec - lastClickTime_ < 0.35) {
                setParam(kEqGainId[b], 0.5f); // double-click flattens the band
                lastClickTime_ = -1.0;
                return true;
            }
            lastClickTime_ = timeSec;
            lastClickedKnob_ = key;
            if (engine_) engine_->pushUndoState("EQ");
            eqDragBand_ = b;
            return true;
        }
    }
    for (const auto& st : modSteppers_) {
        if (!st.rect.contains(x, y)) continue;
        if (learning) { engine_->startMidiLearn(st.paramId); return true; }
        // Choices with more than two entries open a list; the chevrons at either end step through them
        if (kParamMetadata[st.paramId].steps >= 2 && x >= st.rect.x + st.rect.w * 0.2f && x <= st.rect.maxX() - st.rect.w * 0.2f) {
            openList(st.paramId, st.rect);
        } else {
            stepParam(st.paramId, kParamMetadata[st.paramId].steps >= 2 && x > st.rect.midX() ? 1 : (x < st.rect.midX() ? -1 : 1));
        }
        return true;
    }
    for (size_t i = 0; i < modSliders_.size(); ++i) {
        if (!modSliders_[i].rect.contains(x, y)) continue;
        const uint32_t pid = modSliders_[i].paramId;
        if (learning) { engine_->startMidiLearn(pid); return true; }
        const int key = 3000 + static_cast<int>(i);
        if (lastClickedKnob_ == key && timeSec - lastClickTime_ < 0.35) {
            setParam(pid, kParamMetadata[pid].defaultValue);
            lastClickTime_ = -1.0;
            return true;
        }
        lastClickTime_ = timeSec;
        lastClickedKnob_ = key;
        if (engine_) engine_->pushUndoState(kParamMetadata[pid].name);
        if (x > modSliders_[i].rect.maxX() - 52.0f) { typeCandidate_ = pid; return true; } // on its value
        draggedSlider_ = static_cast<int>(i);
        setSliderFromX(draggedSlider_, x);
        return true;
    }
    for (size_t i = 0; i < modKnobs_.size(); ++i) {
        if (!modKnobs_[i].rect.contains(x, y)) continue;
        const uint32_t pid = modKnobs_[i].paramId;
        if (learning) { engine_->startMidiLearn(pid); return true; }
        const int key = 1000 + static_cast<int>(i);
        if (lastClickedKnob_ == key && timeSec - lastClickTime_ < 0.35) {
            setParam(pid, kParamMetadata[pid].defaultValue);
            lastClickTime_ = -1.0;
            return true;
        }
        lastClickTime_ = timeSec;
        lastClickedKnob_ = key;
        draggedModKnob_ = static_cast<int>(i);
        if (y < modKnobs_[i].rect.y + 15.0f) typeCandidate_ = pid;
        beginKnobDrag(pid, y, fine);
        return true;
    }
    return false;
}

void Editor::drawCard(Canvas& c, const Rect& r, const char* title) {
    c.fillRoundRectGradient(r, 8.0f, kPanelTop, kPanelBg);
    c.strokeRoundRect(r, 8.0f, kPanelBorder, 1.0f);
    const float ty = r.maxY() - 22.0f;
    c.fillRect({r.x + 12.0f, ty + 3.0f, 2.0f, 9.0f}, kAccent);
    c.drawText(title, r.x + 20.0f, ty + 0.5f, kPanelTitle, kTextMuted);
}

void Editor::addStepper(Canvas& c, const Rect& r, uint32_t id, bool enabled) {
    modSteppers_.push_back({id, r});
    drawStepper(c, r, id, enabled);
}

void Editor::addSlider(Canvas& c, const Rect& r, uint32_t id, bool enabled) {
    modSliders_.push_back({id, r});
    drawSlider(c, r, id, enabled);
}

void Editor::drawToggle(Canvas& c, const Rect& r, uint32_t id, const char* label) {
    const bool on = id == kParamModelType ? stepIndex(norm(id), 3) == 1 : engine_ ? switchOn(engine_->getParamNormalized(id)) : true;
    const bool armed = engine_ && engine_->getLearningParamId() == static_cast<int32_t>(id);
    c.fillRoundRect(r, r.h * 0.5f, on ? kAccent.withAlpha(0.16f) : kInsetBg);
    c.strokeRoundRect(r, r.h * 0.5f, armed ? kLearn : (on ? kAccent.withAlpha(0.7f) : kPanelBorder), 1.0f);
    const bool compact = r.w < 30.0f;
    const float lx = compact ? r.midX() : r.x + 9.0f, ly = r.midY();
    if (on) c.glowCircle(lx, ly, 3.0f, 5.0f, kAccent.withAlpha(0.7f));
    c.fillCircle(lx, ly, 3.0f, on ? kAccent : kArcTrack);
    if (compact) return;
    const std::string text = label ? label : (on ? "ON" : "OFF");
    drawCentered(c, text, {r.x + 14.0f, r.y, r.w - 16.0f, r.h}, kWheelLabel, on ? kAccent : kTextMuted);
}

void Editor::addToggle(Canvas& c, const Rect& r, uint32_t id, const char* label) {
    toggles_.push_back({id, r, label});
    drawToggle(c, r, id, label);
}

bool Editor::mouseDownToggle(float x, float y) {
    const std::vector<Toggle>& list = page_ == kPageSound ? panelToggles_ : toggles_;
    for (const auto& t : list) {
        if (!t.rect.contains(x, y)) continue;
        if (engine_ && engine_->getLearningParamId() >= 0) { engine_->startMidiLearn(t.paramId); return true; }
        if (engine_) engine_->pushUndoState(kParamMetadata[t.paramId].name);
        if (t.paramId == kParamModelType) { // Dyno-My-Piano: a Rhodes with other pickups and voicing
            setParam(kParamModelType, stepIndex(norm(kParamModelType), 3) == 1 ? 0.0f : 1.0f / 3.0f);
            return true;
        }
        const bool on = engine_ ? switchOn(engine_->getParamNormalized(t.paramId)) : true;
        setParam(t.paramId, on ? 0.0f : 1.0f);
        return true;
    }
    return false;
}

uint32_t Editor::effectSwitchFor(uint32_t id) {
    switch (id) {
        case kParamWahAmount: case kParamWahSens: case kParamWahReso: case kParamWahMode: case kParamWahDir:
        case kParamWahFreq: case kParamWahRelease:
            return kParamWahOn;
        case kParamPhaserMix: case kParamPhaserRate: case kParamPhaserSync: case kParamPhaserDepth: case kParamPhaserFeedback:
        case kParamPhaserStages: case kParamPhaserCenter: case kParamPhaserSpread:
            return kParamPhaserOn;
        case kParamTremoloDepth: case kParamTremoloRate: case kParamTremSync:
            return kParamTremOn;
        case kParamChorusMix: case kParamChorusMode: case kParamChorusRate: case kParamChorusDepth: case kParamChorusDelay:
        case kParamChorusWidth:
            return kParamChorusOn;
        case kParamDelayMix: case kParamDelayTime: case kParamDelayFeedback: case kParamEchoSync:
            return kParamEchoOn;
        case kParamReverbMix: case kParamReverbDecay: case kParamReverbPreDelay: case kParamReverbType:
            return kParamReverbOn;
        case kParamEqB1Freq: case kParamEqB1Gain: case kParamEqB1Q: case kParamEqB1Shelf: case kParamEqB2Freq: case kParamEqB2Gain:
        case kParamEqB2Q: case kParamEqFreq: case kParamEqGain: case kParamEqB3Q: case kParamEqB4Freq: case kParamEqB4Gain:
        case kParamEqB4Q: case kParamEqB4Shelf:
            return kParamEqOn;
        case kParamCompAmount: case kParamCompThresh: case kParamCompRatio: case kParamCompAttack: case kParamCompRelease:
        case kParamCompKnee: case kParamCompMakeup: case kParamCompHpf: case kParamCompDetect: case kParamCompAuto:
            return kParamCompOn;
        default: return kNumParams;
    }
}

bool Editor::effectOff(uint32_t id) const {
    if (engine_ && (id == kParamPedalAmount || id == kParamPedalTone || id == kParamPedalLevel)) return stepIndex(engine_->getParamNormalized(kParamPedalType), 3) == kPedalOff;
    const uint32_t sw = effectSwitchFor(id);
    return sw < kNumParams && engine_ && !switchOn(engine_->getParamNormalized(sw));
}

// ---- FX page: envelope filter, phaser and chorus in full -----------------------------------------
void Editor::drawLabFx(Canvas& c, const Rect& area) {
    struct Module {
        const char* title;
        uint32_t onId;
        std::vector<uint32_t> knobs;
        std::vector<std::pair<const char*, uint32_t>> steppers;
        const char* help;
    };
    const Module modules[4] = {
        {"PEDAL", kNumParams, {kParamPedalAmount, kParamPedalTone, kParamPedalLevel}, {{"PEDAL", kParamPedalType}},
         "A stomp box straight after the instrument. Put Position on an expression pedal for the wah."},
        {"ENVELOPE FILTER", kParamWahOn, {kParamWahAmount, kParamWahSens, kParamWahFreq, kParamWahReso, kParamWahRelease},
         {{"MODE", kParamWahMode}, {"DIRECTION", kParamWahDir}},
         "Play harder to sweep the filter. Freq is where it rests, Release how fast it falls back."},
        {"PHASER", kParamPhaserOn, {kParamPhaserMix, kParamPhaserRate, kParamPhaserDepth, kParamPhaserCenter, kParamPhaserFeedback, kParamPhaserSpread},
         {{"STAGES", kParamPhaserStages}, {"TEMPO SYNC", kParamPhaserSync}},
         "More stages, more notches. Feedback below zero hollows, above zero sings."},
        {"CHORUS", kParamChorusOn, {kParamChorusMix, kParamChorusRate, kParamChorusDepth, kParamChorusDelay, kParamChorusWidth},
         {{"MODE", kParamChorusMode}},
         "Short delays flange, long ones double. Width spreads the wet signal."},
    };
    const float gap = 8.0f, ch = (area.h - 3.0f * gap) / 4.0f;
    const float r = 19.0f, cellH = 32.0f + 2.0f * (r + kArcInset);
    for (int m = 0; m < 4; ++m) {
        const Module& mod = modules[m];
        const Rect card{area.x, area.maxY() - (m + 1) * ch - m * gap, area.w, ch};
        drawCard(c, card, mod.title);
        const bool hasSwitch = mod.onId < kNumParams; // the pedal's own list has Off
        if (hasSwitch) addToggle(c, {card.maxX() - 12.0f - 44.0f, card.maxY() - 25.0f, 44.0f, 18.0f}, mod.onId);
        const bool on = !hasSwitch || !engine_ || switchOn(engine_->getParamNormalized(mod.onId));
        const float side = 232.0f, kw = 456.0f, cw = kw / static_cast<float>(mod.knobs.size());
        for (size_t i = 0; i < mod.knobs.size(); ++i) {
            modKnobs_.push_back({mod.knobs[i], {card.x + 12.0f + cw * i, card.y + 7.0f, cw, cellH}, r, mod.knobs[i] == kParamPhaserFeedback || mod.knobs[i] == kParamPedalLevel});
        }
        const float sx = card.maxX() - side;
        for (size_t k = 0; k < mod.steppers.size(); ++k) {
            const float cy = card.maxY() - 60.0f - 34.0f * k;
            c.drawText(mod.steppers[k].first, sx, cy + 8.0f, kPanelTitle, kTextDim);
            addStepper(c, {sx + 84.0f, cy, side - 96.0f, 26.0f}, mod.steppers[k].second, on);
        }
        const Rect view{card.x + 12.0f + kw + 6.0f, card.y + 10.0f, sx - 14.0f - (card.x + 18.0f + kw), ch - 42.0f};
        c.save();
        if (!on) c.setAlpha(0.5f);
        switch (m) {
            case 0: drawPedalView(c, view); break;
            case 1: drawFilterView(c, view); break;
            case 2: drawPhaserView(c, view); break;
            default: drawChorusView(c, view); break;
        }
        c.restore();
        const float hx = card.x + 34.0f + c.textWidth(mod.title, kPanelTitle);
        c.drawText(ellipsize(c, mod.help, card.maxX() - 70.0f - hx, kLinkSub), hx, card.maxY() - 21.5f, kLinkSub, kTextDim);
    }
}

void Editor::drawStepper(Canvas& c, const Rect& r, uint32_t id, bool enabled) {
    const float norm = engine_ ? engine_->getParamNormalized(id) : kParamMetadata[id].defaultValue;
    const bool armed = engine_ && engine_->getLearningParamId() == static_cast<int32_t>(id);
    c.save();
    if (!enabled) c.setAlpha(0.45f);
    c.fillRoundRect(r, 5.0f, kInsetBg);
    c.strokeRoundRect(r, 5.0f, armed ? kLearn : kPanelBorder, 1.0f);
    auto chevron = [&](float cx, float cy, float dx) {
        c.strokeLine(cx - dx, cy + 3.5f, cx, cy, kTextDim, 1.4f);
        c.strokeLine(cx, cy, cx - dx, cy - 3.5f, kTextDim, 1.4f);
    };
    chevron(r.x + 11.0f, r.midY(), -3.0f);
    chevron(r.maxX() - 11.0f, r.midY(), 3.0f);
    char buf[64];
    formatParamDisplay(id, norm, buf, sizeof(buf));
    const bool dim = norm <= 0.0001f && kParamMetadata[id].defaultValue <= 0.0001f;
    drawCentered(c, ellipsize(c, armed ? "LEARNING" : buf, r.w - 34.0f, kStripOptionOn), r, kStripOptionOn,
                 armed ? kLearn : (dim ? kTextMuted : kTextPrimary));
    c.restore();
}

void Editor::drawSlider(Canvas& c, const Rect& r, uint32_t id, bool enabled) {
    const float norm = engine_ ? engine_->getParamNormalized(id) : kParamMetadata[id].defaultValue;
    const bool armed = engine_ && engine_->getLearningParamId() == static_cast<int32_t>(id);
    c.save();
    if (!enabled) c.setAlpha(0.45f);
    const Rect track{r.x, r.midY() - 3.0f, r.w - 56.0f, 6.0f};
    c.fillRoundRect(track, 3.0f, kArcTrack);
    const float cx = track.x + track.w * 0.5f, tx = track.x + norm * track.w;
    c.fillRect({cx - 0.5f, track.y - 3.0f, 1.0f, track.h + 6.0f}, kTextDim);
    const Rect fill{std::min(cx, tx), track.y, std::fabs(tx - cx), track.h};
    if (fill.w > 0.5f) c.fillRoundRect(fill, 3.0f, armed ? kLearn : kAccent);
    c.shadowCircle(tx, track.midY(), 6.0f, 3.0f, -1.0f, kBlack.withAlpha(0.6f));
    c.fillCircleGradient(tx, track.midY(), 6.0f, {0.36f, 0.375f, 0.405f, 1.0f}, {0.16f, 0.17f, 0.19f, 1.0f});
    char buf[48];
    formatParamDisplay(id, norm, buf, sizeof(buf));
    drawCentered(c, armed ? "LEARN" : buf, {r.maxX() - 52.0f, r.y, 52.0f, r.h}, kKnobValue, armed ? kLearn : kTextMuted);
    c.restore();
}

void Editor::drawScope(Canvas& c, const Rect& r) {
    const Rect portrait{r.x + 12.0f, r.y + 8.0f, 64.0f, 64.0f};
    const Rect wave{r.x + 88.0f, r.y + 8.0f, r.w - 100.0f, 64.0f};
    for (const Rect& box : {portrait, wave}) {
        c.fillRoundRect(box, 5.0f, kInsetBg);
        c.strokeRoundRect(box, 5.0f, kPanelBorder, 1.0f);
    }
    c.fillRect({portrait.midX() - 0.5f, portrait.y + 3.0f, 1.0f, portrait.h - 6.0f}, kHairline);
    c.fillRect({portrait.x + 3.0f, portrait.midY() - 0.5f, portrait.w - 6.0f, 1.0f}, kHairline);
    c.fillRect({wave.x + 3.0f, wave.midY() - 0.5f, wave.w - 6.0f, 1.0f}, kHairline);
    if (!engine_) return;

    const ScopeSnapshot& sc = engine_->getScopeSnapshot();
    constexpr int kPoints = 256;
    float maxW = 1e-6f, maxV = 1e-6f, maxA = 1e-6f;
    for (int i = 0; i < kPoints; ++i) {
        const int idx = static_cast<int>((sc.writePos + kScopeRingSize - kPoints + i) % kScopeRingSize);
        maxW = std::max(maxW, std::fabs(sc.phaseW[idx]));
        maxV = std::max(maxV, std::fabs(sc.phaseV[idx]));
        maxA = std::max(maxA, std::fabs(sc.waveL[idx]));
    }
    c.save();
    c.clip(portrait.inset(2.0f, 2.0f));
    float px = 0, py = 0;
    for (int i = 0; i < kPoints; ++i) {
        const int idx = static_cast<int>((sc.writePos + kScopeRingSize - kPoints + i) % kScopeRingSize);
        const float x = portrait.midX() + sc.phaseW[idx] / maxW * (portrait.w * 0.45f);
        const float y = portrait.midY() + sc.phaseV[idx] / maxV * (portrait.h * 0.45f);
        if (i > 0) c.strokeLine(px, py, x, y, kAccent.withAlpha(0.25f + 0.75f * i / kPoints), 1.2f);
        px = x; py = y;
    }
    c.restore();
    c.save();
    c.clip(wave.inset(2.0f, 2.0f));
    for (int i = 0; i < kPoints; ++i) {
        const int idx = static_cast<int>((sc.writePos + kScopeRingSize - kPoints + i) % kScopeRingSize);
        const float x = wave.x + wave.w * i / (kPoints - 1);
        const float y = wave.midY() + sc.waveL[idx] / maxA * (wave.h * 0.42f);
        if (i > 0) c.strokeLine(px, py, x, y, kTextPrimary.withAlpha(0.8f), 1.2f);
        px = x; py = y;
    }
    c.restore();
    c.drawText("tip x velocity", portrait.x + 2.0f, r.y - 1.0f, kLinkSub, kTextDim);
    c.drawText("output", wave.x + 2.0f, r.y - 1.0f, kLinkSub, kTextDim);
}

void Editor::drawMeter(Canvas& c, const Rect& r, float level, bool reverse) {
    c.fillRoundRect(r, 3.0f, kInsetBg);
    constexpr int kCells = 36;
    const float cw = (r.w - 4.0f) / kCells;
    for (int i = 0; i < kCells; ++i) {
        const float pos = static_cast<float>(i) / kCells;
        const bool lit = reverse ? pos < level : pos < level;
        Color col = pos < 0.72f ? Color{0.46f, 0.70f, 0.53f, 1.0f} : pos < 0.9f ? kAccent : Color{0.83f, 0.38f, 0.32f, 1.0f};
        if (reverse) col = kLearn;
        c.fillRect({r.x + 2.0f + i * cw, r.y + 2.0f, cw - 1.0f, r.h - 4.0f}, lit ? col : col.withAlpha(0.14f));
    }
}

// =============================================================================
// PAGES: Sound (the instrument panels), Modulation, Macros, FX, Space, EQ, Dynamics, Keys, Play.
// Every page fills the same 868 x 502 area under the page bar, so the header, signal
// chain, keyboard and output meters stay put and the plugin reads as one instrument.
// =============================================================================
void Editor::drawPageBar(Canvas& c) {
    static const char* names[kNumPages] = {"SOUND", "FX", "SPACE", "EQ", "DYNAMICS", "MOD", "LAB", "KEYS", "PLAY"};
    const float* widths = kPageTabWidths;
    float x = 16.0f;
    const float y = pageBarY_, h = 30.0f;
    float total = 0.0f;
    for (float w : kPageTabWidths) total += w;
    const Rect all{x, y, total, h};
    c.fillRoundRect(all, 8.0f, kPanelBg);
    c.strokeRoundRect(all, 8.0f, kPanelBorder, 1.0f);
    for (int i = 0; i < kNumPages; ++i) {
        pageTabs_[i] = {x, y, widths[i], h};
        const bool on = page_ == i;
        if (on) c.fillRoundRect(pageTabs_[i].inset(3.0f, 3.0f), 5.0f, kAccent);
        drawCentered(c, names[i], pageTabs_[i], kButton, on ? kHeaderBg : kTextMuted);
        x += widths[i];
    }

    // Output meters, always visible: peak L / R and the compressor's gain reduction
    const ScopeSnapshot* sc = engine_ ? &engine_->getScopeSnapshot() : nullptr;
    auto toLevel = [](float v) { return std::clamp((20.0f * std::log10(v + 1e-6f) + 60.0f) / 60.0f, 0.0f, 1.0f); };
    const float mx = 16.0f + all.w + 16.0f + 64.0f, mw = kEditorWidth - 16.0f - mx - 112.0f;
    // CPU (share of the real-time budget) and voices in use
    if (sc) {
        char cpu[32];
        std::snprintf(cpu, sizeof(cpu), "CPU %.0f%%", std::min(999.0f, sc->cpuLoad * 100.0f));
        c.drawText(cpu, mx - 64.0f, y + 16.0f, kLinkSub, sc->cpuLoad > 0.7f ? kAccent : kTextMuted);
        std::snprintf(cpu, sizeof(cpu), "%d / %d", sc->activeVoices, sc->polyphony);
        c.drawText(cpu, mx - 64.0f, y + 4.0f, kLinkSub, kTextDim);
    }
    c.drawText("OUT", mx, y + 10.0f, kPanelTitle, kTextMuted);
    drawMeter(c, {mx + 34.0f, y + 16.0f, mw - 34.0f, 9.0f}, toLevel(sc ? sc->meterL : 0.0f));
    drawMeter(c, {mx + 34.0f, y + 5.0f, mw - 34.0f, 9.0f}, toLevel(sc ? sc->meterR : 0.0f));
    const float gx = mx + mw + 12.0f;
    c.drawText("COMP", gx, y + 10.0f, kPanelTitle, kTextMuted);
    drawMeter(c, {gx + 40.0f, y + 10.0f, 60.0f, 10.0f}, sc ? std::clamp(-sc->gainReductionDb / 18.0f, 0.0f, 1.0f) : 0.0f, true);
}

void Editor::drawPage(Canvas& c) {
    pads_.clear();
    toggles_.clear();
    modSteppers_.clear();
    modSliders_.clear();
    modKnobs_.clear();
    const Rect area{16.0f, 132.0f, 868.0f, 502.0f};
    switch (page_) {
        case kPageMod: drawLabMod(c, area); break;
        case kPageLab: drawLabMaterials(c, area); break;
        case kPageFx: drawLabFx(c, area); break;
        case kPageSpace: drawLabSpace(c, area); break;
        case kPageEq: drawLabEq(c, area); break;
        case kPageDynamics: drawLabDynamics(c, area); break;
        case kPageKeys: drawLabKeys(c, area); break;
        case kPagePlay: drawLabPlay(c, area); break;
        default: break;
    }
    for (size_t i = 0; i < modKnobs_.size(); ++i) if (overlaps(modKnobs_[i].rect, drawArea_)) drawKnob(c, modKnobs_[i], draggedModKnob_ == static_cast<int>(i));
}

void Editor::drawLabMod(Canvas& c, const Rect& area) {
    auto caption = [&](const char* s, float x, float y) { c.drawText(s, x, y, kPanelTitle, kTextDim); };
    const float topY = area.maxY();

    // --- Two LFOs -------------------------------------------------------------
    const uint32_t lfoParams[2][3] = {{kParamLfo1Rate, kParamLfo1Shape, kParamLfo1Sync},
                                      {kParamLfo2Rate, kParamLfo2Shape, kParamLfo2Sync}};
    for (int i = 0; i < 2; ++i) {
        const Rect card{area.x + i * 438.0f, topY - 106.0f, 430.0f, 106.0f};
        drawCard(c, card, i == 0 ? "LFO 1" : "LFO 2");
        modKnobs_.push_back({lfoParams[i][0], {card.x + 10.0f, card.y + 4.0f, 84.0f, 73.0f}, 15.0f, false});
        drawLfoView(c, {card.x + 100.0f, card.y + 10.0f, 156.0f, card.h - 40.0f}, i);
        caption("SHAPE", card.x + 266.0f, card.y + 51.0f);
        addStepper(c, {card.x + 314.0f, card.y + 44.0f, 104.0f, 24.0f}, lfoParams[i][1]);
        caption("SYNC", card.x + 266.0f, card.y + 19.0f);
        addStepper(c, {card.x + 314.0f, card.y + 12.0f, 104.0f, 24.0f}, lfoParams[i][2]);
    }
    const float colTop = topY - 106.0f - 8.0f;
    const float colH = colTop - area.y;

    // --- Modulation matrix ----------------------------------------------------
    const Rect matrix{area.x, area.y, 560.0f, colH};
    drawCard(c, matrix, "MODULATION MATRIX");
    caption("SOURCE", matrix.x + 36.0f, matrix.maxY() - 44.0f);
    caption("TARGET", matrix.x + 206.0f, matrix.maxY() - 44.0f);
    caption("AMOUNT", matrix.x + 398.0f, matrix.maxY() - 44.0f);
    for (int i = 0; i < kNumModSlots; ++i) {
        const uint32_t base = kFirstModSlotParam + static_cast<uint32_t>(i) * 3;
        const float rowY = matrix.maxY() - 54.0f - 44.0f * (i + 1) + 12.0f;
        const bool on = engine_ && stepIndex(engine_->getParamNormalized(base), kNumModSources - 1) != kSrcNone;
        char idx[4];
        std::snprintf(idx, sizeof(idx), "%d", i + 1);
        c.drawText(idx, matrix.x + 16.0f, rowY + 7.0f, kKnobLabel, on ? kAccent : kTextDim);
        addStepper(c, {matrix.x + 34.0f, rowY, 140.0f, 26.0f}, base);
        const float ax = matrix.x + 180.0f, ay = rowY + 13.0f;
        c.strokeLine(ax, ay, ax + 16.0f, ay, on ? kAccent : kTextDim, 1.5f);
        c.strokeLine(ax + 11.0f, ay + 4.0f, ax + 16.0f, ay, on ? kAccent : kTextDim, 1.5f);
        c.strokeLine(ax + 16.0f, ay, ax + 11.0f, ay - 4.0f, on ? kAccent : kTextDim, 1.5f);
        addStepper(c, {matrix.x + 204.0f, rowY, 180.0f, 26.0f}, base + 1, on);
        addSlider(c, {matrix.x + 396.0f, rowY + 2.0f, 150.0f, 22.0f}, base + 2, on);
        // Live: what the slot is adding to its target right now, under the amount slider's track
        if (on && engine_) {
            const float live = std::clamp(engine_->getScopeSnapshot().slotMod[i], -1.0f, 1.0f);
            const Rect track{matrix.x + 396.0f, rowY - 3.0f, 150.0f - 56.0f, 3.0f};
            c.fillRoundRect(track, 1.5f, kArcTrack.withAlpha(0.6f));
            const float cx = track.midX(), tx = cx + live * track.w * 0.5f;
            if (std::fabs(tx - cx) > 0.5f) c.fillRoundRect({std::min(cx, tx), track.y, std::fabs(tx - cx), track.h}, 1.5f, kLearn);
            c.fillCircle(tx, track.midY(), 2.5f, kLearn);
        }
    }
    {
        float y = matrix.y + 40.0f;
        for (const auto& line : wrap(c, "Each slot adds its source, scaled by Amount, to the target knob. LFOs swing both ways; "
                                        "the other sources run from 0 upward. Targets keep their panel setting as the centre.",
                                     matrix.w - 32.0f, kAboutBody)) {
            c.drawText(line, matrix.x + 16.0f, y, kAboutBody, kTextDim);
            y -= c.lineHeight(kAboutBody) + 1.0f;
        }
    }

    // --- Expression and tempo sync --------------------------------------------
    const float colX = area.x + 568.0f, colW = area.w - 568.0f;
    auto row = [&](const Rect& card, int k, const char* label) {
        const float cy = card.maxY() - 48.0f - 34.0f * k;
        c.drawText(label, card.x + 16.0f, cy - 6.0f, kKnobLabel, kTextMuted);
        return Rect{card.x + 104.0f, cy - 12.0f, card.w - 120.0f, 24.0f};
    };
    const Rect expr{colX, colTop - 190.0f, colW, 190.0f};
    drawCard(c, expr, "EXPRESSION (MPE)");
    addStepper(c, row(expr, 0, "MPE"), kParamMpeMode);
    addStepper(c, row(expr, 1, "Bend range"), kParamBendRange);
    addSlider(c, row(expr, 2, "Pressure"), kParamPressureAmt);
    addSlider(c, row(expr, 3, "Slide"), kParamSlideAmt);
    c.drawText("Pressure closes the pickup, slide opens the coil", expr.x + 16.0f, expr.y + 8.0f, kLinkSub, kTextDim);
    const Rect sync{colX, area.y, colW, colH - 190.0f - 8.0f};
    drawCard(c, sync, "TEMPO SYNC & QUALITY");
    addStepper(c, row(sync, 0, "Tremolo"), kParamTremSync);
    addStepper(c, row(sync, 1, "Phaser"), kParamPhaserSync);
    addStepper(c, row(sync, 2, "Echo"), kParamEchoSync);
    addStepper(c, row(sync, 3, "Oversampling"), kParamQuality);
}

// One cycle of an LFO's shape with a dot running along it at the LFO's phase (its speed is the
// rate). Above about 30 Hz the dot would only flicker, so the view says "audio rate" instead.
void Editor::drawLfoView(Canvas& c, const Rect& r, int lfo) {
    c.fillRoundRect(r, 5.0f, kInsetBg);
    c.strokeRoundRect(r, 5.0f, kPanelBorder, 1.0f);
    c.fillRect({r.x + 3.0f, r.midY() - 0.5f, r.w - 6.0f, 1.0f}, kHairline);
    if (!engine_) return;
    const uint32_t shapeId = lfo == 0 ? kParamLfo1Shape : kParamLfo2Shape;
    const uint32_t rateId = lfo == 0 ? kParamLfo1Rate : kParamLfo2Rate, syncId = lfo == 0 ? kParamLfo1Sync : kParamLfo2Sync;
    const int shape = stepIndex(engine_->getParamNormalized(shapeId), 4);
    auto valueAt = [shape](float ph) {
        switch (shape) {
            case 0: return std::sin(6.2831853f * ph);
            case 1: return 1.0f - 4.0f * std::fabs(ph - 0.5f);
            case 2: return 2.0f * ph - 1.0f;
            case 3: return ph < 0.5f ? 1.0f : -1.0f;
            default: { // sample & hold: a fixed staircase stands in for the random steps
                static const float steps[8] = {0.3f, -0.7f, 0.9f, -0.2f, 0.55f, -0.95f, 0.1f, -0.45f};
                return steps[std::min(7, static_cast<int>(ph * 8.0f))];
            }
        }
    };
    const Rect plot = r.inset(8.0f, 8.0f);
    auto px = [&](float ph) { return plot.x + ph * plot.w; };
    auto py = [&](float v) { return plot.midY() + v * plot.h * 0.5f; };
    constexpr int kN = 64;
    for (int k = 1; k <= kN; ++k) {
        const float p0 = (k - 1) / static_cast<float>(kN), p1 = k / static_cast<float>(kN);
        c.strokeLine(px(p0), py(valueAt(p0 + 1e-4f)), px(p1), py(valueAt(p1 - 1e-4f)), kAccent.withAlpha(0.55f), 1.5f);
    }
    const ScopeSnapshot& sc = engine_->getScopeSnapshot();
    const float hz = syncedHz(lfoRateHz(engine_->getParamNormalized(rateId)), engine_->getParamNormalized(syncId), 120.0f);
    if (stepIndex(engine_->getParamNormalized(syncId), 7) == 0 && hz > 30.0f) {
        drawCentered(c, "audio rate", {r.x, r.maxY() - 16.0f, r.w, 12.0f}, kLinkSub, kTextMuted);
        return;
    }
    if (stepIndex(engine_->getParamNormalized(syncId), 7) == 0) {
        pads_.push_back({r, r.x + engine_->getParamNormalized(rateId) * r.w * 2.0f, r.midY(), rateId, kNumParams,
                         [r](float x) { return (x - r.x) / (r.w * 2.0f); }, {}, "Drag sideways for the Rate."});
    }
    const float ph = sc.lfoPhase[lfo];
    const float x = px(ph), y = py(shape == 4 ? sc.lfoValue[lfo] : valueAt(ph));
    c.fillRect({x - 0.5f, plot.y, 1.0f, plot.h}, kLearn.withAlpha(0.35f));
    c.glowCircle(x, y, 3.5f, 6.0f, kLearn.withAlpha(0.7f));
    c.fillCircle(x, y, 3.5f, kLearn);
}

void Editor::drawLabMaterials(Canvas& c, const Rect& area) {
    const Rect card{area.x, area.maxY() - 150.0f, area.w, 150.0f};
    drawCard(c, card, "MATERIALS & PICKUPS");
    const float cw = card.w / 7.0f;
    auto knobAt = [&](int col, uint32_t id) {
        modKnobs_.push_back({id, {card.x + cw * col + 9.0f, card.y + 10.0f, cw - 18.0f, 89.0f}, 23.0f, false});
    };
    knobAt(0, kParamMaterial);
    knobAt(2, kParamPickupSpread);
    knobAt(3, kParamGapFmDepth);
    knobAt(4, kParamGapFmRatio);
    knobAt(6, kParamResMorph);
    drawCentered(c, "Pickups", {card.x + cw, card.y + 76.0f, cw, 14.0f}, kKnobLabel, kTextPrimary);
    addStepper(c, {card.x + cw + 14.0f, card.y + 44.0f, cw - 28.0f, 26.0f}, kParamPickupCount);
    drawCentered(c, "Ratio Mode", {card.x + cw * 5, card.y + 76.0f, cw, 14.0f}, kKnobLabel, kTextPrimary);
    addStepper(c, {card.x + cw * 5 + 14.0f, card.y + 44.0f, cw - 28.0f, 26.0f}, kParamGapFmExact);

    const Rect help{area.x, area.y, 560.0f, area.h - 150.0f - 8.0f};
    drawPartialMap(c, {area.x + 568.0f, area.y, area.w - 568.0f, help.h});
    drawCard(c, help, "WHAT THEY DO");
    float y = help.maxY() - 46.0f;
    const struct { const char* head; const char* body; } items[] = {
        {"Material", "Steel to glass to carbon fibre. A longer ring, stretched, inharmonic bell overtones and a louder chime as the knob moves right, even with the Chime knob low. Applies to tines and reeds."},
        {"Pickups and Spread", "Put one to four magnetic pickups along the tine and sum them in phase; Spread sets how far apart they sit. The tine's bark moves from the single-pickup law to a comb-like blend. (Magnetic pickup only.)"},
        {"Gap FM and Ratio", "Swings the pickup gap and offset at an audio-rate multiple of every note's pitch. Small amounts add shimmer; large amounts turn into bell-like FM, and it stays tuned because it follows the note. Ratio Mode Exact snaps the ratio to 1:4, 1:2, 1:1, 2:1 .. 8:1 for harmonic tones."},
        {"Morph", "Crossfades from the instrument's tine or reed to the other one while the note rings. Have it above zero when you play the note; automate or modulate it to sweep from Rhodes to Wurlitzer within a held chord."}};
    for (const auto& it : items) {
        c.drawText(it.head, help.x + 20.0f, y, kAboutHead, kTextPrimary);
        y -= 4.0f;
        for (const auto& line : wrap(c, it.body, help.w - 40.0f, kAboutBody)) {
            y -= c.lineHeight(kAboutBody) + 1.0f;
            c.drawText(line, help.x + 20.0f, y, kAboutBody, kTextMuted);
        }
        y -= 24.0f;
    }
}

// ---- shared curve grid: log frequency (20 Hz .. 20 kHz) against dB -------------------------
void Editor::drawCurveGrid(Canvas& c, const Rect& plot, float dbLo, float dbHi, float dbStep) {
    c.fillRoundRect(plot, 6.0f, kInsetBg);
    c.strokeRoundRect(plot, 6.0f, kPanelBorder, 1.0f);
    const float freqs[10] = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
    const char* names[10] = {"20", "50", "100", "200", "500", "1k", "2k", "5k", "10k", "20k"};
    for (int i = 0; i < 10; ++i) {
        const float x = plot.x + plot.w * std::log10(freqs[i] / 20.0f) / 3.0f;
        if (i > 0 && i < 9) c.fillRect({x - 0.5f, plot.y + 1.0f, 1.0f, plot.h - 2.0f}, kHairline.withAlpha(0.7f));
        const float tw = c.textWidth(names[i], kLinkSub);
        c.drawText(names[i], std::clamp(x - tw * 0.5f, plot.x + 3.0f, plot.maxX() - tw - 3.0f), plot.y + 3.0f, kLinkSub, kTextDim);
    }
    for (float db = std::ceil(dbLo / dbStep) * dbStep; db <= dbHi + 0.01f; db += dbStep) {
        const float y = plot.y + plot.h * (db - dbLo) / (dbHi - dbLo);
        c.fillRect({plot.x + 1.0f, y - 0.5f, plot.w - 2.0f, 1.0f}, std::fabs(db) < 0.01f ? kTextDim.withAlpha(0.7f) : kHairline.withAlpha(0.7f));
        if (db - dbLo < 0.5f * dbStep || dbHi - db < 0.5f * dbStep) continue; // edge labels would sit on the frequency scale
        char b[12];
        std::snprintf(b, sizeof(b), "%+.0f", db);
        c.drawText(b, plot.x + 4.0f, y + 2.0f, kLinkSub, kTextDim);
    }
}

// ---- Space: reverb, echo and the miked cabinet ------------------------------------------------
void Editor::drawLabSpace(Canvas& c, const Rect& area) {
    const Rect cab{area.x, area.y, 560.0f, area.h};
    drawCard(c, cab, "CABINET & MICROPHONE");
    const int type = engine_ ? stepIndex(engine_->getParamNormalized(kParamCabType), 9) : 0;
    c.drawText("Cabinet", cab.x + 18.0f, cab.maxY() - 56.0f, kKnobLabel, kTextMuted);
    const auto ir = engine_ ? engine_->getCabinet() : nullptr;
    const bool own = ir && switchOn(engine_->getParamNormalized(kParamCabIrOn));
    addStepper(c, {cab.x + 80.0f, cab.maxY() - 62.0f, 236.0f, 26.0f}, kParamCabType, !own);
    irLoad_ = {cab.x + 328.0f, cab.maxY() - 62.0f, 132.0f, 26.0f};
    irRemove_ = {irLoad_.maxX() + 8.0f, irLoad_.y, 78.0f, 26.0f};
    modalButton(c, irLoad_, "Load your own...", false, static_cast<bool>(host_.chooseImpulseFile));
    modalButton(c, irRemove_, "Remove", false, ir != nullptr);
    if (ir) addToggle(c, {cab.maxX() - 12.0f - 86.0f, cab.maxY() - 25.0f, 86.0f, 18.0f}, kParamCabIrOn, "OWN CABINET");
    const Rect plot{cab.x + 14.0f, cab.y + 102.0f, cab.w - 28.0f - 178.0f, cab.h - 62.0f - 102.0f - 14.0f};
    const Rect room{plot.maxX() + 8.0f, plot.y, 170.0f, plot.h};
    drawMicView(c, room, type != 0 && !own);
    if (type == 0 || own) {
        float ly = room.maxY() - 18.0f;
        for (const auto& line : wrap(c, own ? "Your own cabinet has its microphone built in." : "Choose a miked cabinet to place the microphone.", room.w - 24.0f, kLinkSub)) {
            c.drawText(line, room.x + 12.0f, ly, kLinkSub, kTextMuted);
            ly -= c.lineHeight(kLinkSub) + 1.0f;
        }
    }
    drawCurveGrid(c, plot, -24.0f, 18.0f, 6.0f);
    if (!irError_.empty()) c.drawText(ellipsize(c, irError_, plot.w - 20.0f, kLinkSub), plot.x + 10.0f, plot.maxY() - 16.0f, kLinkSub, kAccent);
    if (own) {
        // The response of the loaded file, with its broad level at 0 dB
        if (irCurveFor_ != engine_->cabinetGeneration()) {
            irCurveFor_ = engine_->cabinetGeneration();
            double energy = 1.0e-12;
            for (float v : ir->samples) energy += static_cast<double>(v) * v;
            for (int i = 0; i <= 240; ++i) {
                const double w = 6.283185307179586 * 20.0 * std::pow(1000.0, i / 240.0) / ir->sampleRate;
                const std::complex<double> step(std::cos(w), -std::sin(w));
                std::complex<double> turn(1.0, 0.0), sum(0.0, 0.0);
                for (float v : ir->samples) { sum += static_cast<double>(v) * turn; turn *= step; }
                irCurve_[i] = w < 3.14159 ? static_cast<float>(10.0 * std::log10(std::norm(sum) / energy + 1.0e-9)) : -90.0f;
            }
        }
        for (int i = 1; i <= 240; ++i) {
            const auto at = [&](int k) { return plot.y + plot.h * (std::clamp(irCurve_[k], -24.0f, 18.0f) + 24.0f) / 42.0f; };
            c.strokeLine(plot.x + plot.w * static_cast<float>(i - 1) / 240.0f, at(i - 1), plot.x + plot.w * static_cast<float>(i) / 240.0f, at(i), kAccent, 2.0f);
        }
        char length[32];
        std::snprintf(length, sizeof(length), "   %.0f ms", 1000.0 * static_cast<double>(ir->samples.size()) / ir->sampleRate);
        c.drawText(ellipsize(c, ir->name, 300.0f, kKnobLabel) + length, plot.x + 34.0f, plot.y + 18.0f, kKnobLabel, kTextPrimary);
    } else if (type == 0) {
        drawCentered(c, "The speaker built into the 200A.", plot.offset(0.0f, 8.0f), kAboutBody, kTextMuted);
        drawCentered(c, "Turn up Cabinet to hear more of it; at 0% the sound is direct.", plot.offset(0.0f, -10.0f), kAboutBody, kTextMuted);
    } else {
        const float mic = engine_->getParamNormalized(kParamCabMic), dist = engine_->getParamNormalized(kParamCabDistance);
        float px = 0, py = 0;
        constexpr int kPts = 240;
        for (int i = 0; i <= kPts; ++i) {
            const float f = 20.0f * std::pow(1000.0f, static_cast<float>(i) / kPts);
            const float db = std::clamp(static_cast<float>(CabinetModel::responseDb(type, mic, dist, f)), -24.0f, 18.0f);
            const float x = plot.x + plot.w * i / kPts, y = plot.y + plot.h * (db + 24.0f) / 42.0f;
            c.fillRect({x, plot.y + plot.h * 24.0f / 42.0f, 1.2f, y - (plot.y + plot.h * 24.0f / 42.0f)}, kAccent.withAlpha(0.10f));
            if (i > 0) c.strokeLine(px, py, x, y, kAccent, 2.2f);
            px = x; py = y;
        }
    }
    const float cw = cab.w / 4.0f;
    const uint32_t ids[4] = {kParamCabMic, kParamCabDistance, kParamCabRoom, kParamCabinet};
    for (int i = 0; i < 4; ++i) modKnobs_.push_back({ids[i], {cab.x + cw * i + 12.0f, cab.y + 10.0f, cw - 24.0f, 77.0f}, 17.0f, false});

    const float colX = area.x + 568.0f, colW = area.w - 568.0f;
    const Rect rev{colX, area.maxY() - 247.0f, colW, 247.0f};
    drawCard(c, rev, "REVERB");
    c.drawText("Type", rev.x + 16.0f, rev.maxY() - 56.0f, kKnobLabel, kTextMuted);
    addStepper(c, {rev.x + 70.0f, rev.maxY() - 62.0f, colW - 86.0f, 26.0f}, kParamReverbType);
    const float rw = colW / 3.0f;
    const uint32_t rids[3] = {kParamReverbMix, kParamReverbDecay, kParamReverbPreDelay};
    for (int i = 0; i < 3; ++i) modKnobs_.push_back({rids[i], {rev.x + rw * i + 6.0f, rev.y + 10.0f, rw - 12.0f, 83.0f}, 20.0f, false});
    drawReverbView(c, {rev.x + 14.0f, rev.y + 100.0f, rev.w - 28.0f, rev.h - 100.0f - 70.0f});
    const Rect echo{colX, area.y, colW, area.h - 247.0f - 8.0f};
    drawCard(c, echo, "TAPE ECHO");
    c.drawText("Sync", echo.x + 16.0f, echo.maxY() - 56.0f, kKnobLabel, kTextMuted);
    addStepper(c, {echo.x + 70.0f, echo.maxY() - 62.0f, colW - 86.0f, 26.0f}, kParamEchoSync);
    addToggle(c, {rev.maxX() - 56.0f, rev.maxY() - 25.0f, 44.0f, 18.0f}, kParamReverbOn);
    addToggle(c, {echo.maxX() - 56.0f, echo.maxY() - 25.0f, 44.0f, 18.0f}, kParamEchoOn);
    drawEchoView(c, {echo.x + 14.0f, echo.y + 100.0f, echo.w - 28.0f, echo.h - 100.0f - 70.0f});
    const float ew = colW / 3.0f;
    const uint32_t eids[3] = {kParamDelayMix, kParamDelayTime, kParamDelayFeedback};
    for (int i = 0; i < 3; ++i) modKnobs_.push_back({eids[i], {echo.x + ew * i + 6.0f, echo.y + 10.0f, ew - 12.0f, 83.0f}, 20.0f, false});
}

// ---- EQ: four-band parametric mastering equaliser with live spectrum -------------------------
void Editor::setEqNode(int band, float x, float y) {
    if (!engine_) return;
    const float f = 20.0f * std::pow(1000.0f, std::clamp((x - eqPlot_.x) / eqPlot_.w, 0.0f, 1.0f));
    const float db = (std::clamp((y - eqPlot_.y) / eqPlot_.h, 0.0f, 1.0f) - 0.5f) * 30.0f; // plot spans +-15 dB
    setParam(kEqFreqId[band], eqBandFreqNorm(band, f));
    setParam(kEqGainId[band], std::clamp(db / 24.0f + 0.5f, 0.0f, 1.0f));
}

void Editor::drawLabEq(Canvas& c, const Rect& area) {
    const Rect card{area.x, area.maxY() - 338.0f, area.w, 338.0f};
    drawCard(c, card, "MASTERING EQ");
    addToggle(c, {card.maxX() - 12.0f - 44.0f, card.maxY() - 25.0f, 44.0f, 18.0f}, kParamEqOn);
    eqPlot_ = {card.x + 12.0f, card.y + 12.0f, card.w - 24.0f, card.h - 42.0f};
    drawCurveGrid(c, eqPlot_, -15.0f, 15.0f, 5.0f);

    float pv[kNumParams];
    for (uint32_t i = 0; i < kNumParams; ++i) pv[i] = engine_ ? engine_->getParamNormalized(i) : kParamMetadata[i].defaultValue;
    auto xOf = [&](float f) { return eqPlot_.x + eqPlot_.w * std::log10(f / 20.0f) / 3.0f; };
    auto yOf = [&](float db) { return eqPlot_.y + eqPlot_.h * (db + 15.0f) / 30.0f; };

    // Live spectrum behind the curve (fast attack, slow fall)
    if (engine_) {
        float db[kSpecPts];
        computeSpectrumDb(engine_->analyzerData(), engine_->analyzerPos(), kAnalyzerSize, engine_->sampleRate(), db, kSpecPts);
        for (int j = 0; j < kSpecPts; ++j) {
            eqSpec_[j] = std::max(db[j], eqSpec_[j] - 1.8f);
            const float x0 = eqPlot_.x + eqPlot_.w * j / kSpecPts, x1 = eqPlot_.x + eqPlot_.w * (j + 1) / kSpecPts;
            const float h = std::clamp((eqSpec_[j] + 90.0f) / 84.0f, 0.0f, 1.0f) * (eqPlot_.h - 4.0f);
            c.fillRect({x0, eqPlot_.y + 2.0f, x1 - x0 + 0.5f, h}, kLearn.withAlpha(0.17f));
        }
    }

    // Band responses and the sum
    wurli::Biquad bq[4];
    bool active[4];
    for (int b = 0; b < 4; ++b) { setupEqBand(bq[b], b, pv, 48000.0); active[b] = std::fabs(eqGainDb(pv[kEqGainId[b]])) > 0.05f; }
    constexpr int kPts = 260;
    float px = 0, py = 0, bx[4] = {}, by[4] = {};
    const float y0 = yOf(0.0f);
    for (int i = 0; i <= kPts; ++i) {
        const float f = 20.0f * std::pow(1000.0f, static_cast<float>(i) / kPts);
        const float x = eqPlot_.x + eqPlot_.w * i / kPts;
        float total = 0.0f;
        for (int b = 0; b < 4; ++b) {
            const float db = active[b] ? 20.0f * std::log10(static_cast<float>(bq[b].magnitude(f, 48000.0)) + 1e-9f) : 0.0f;
            total += db;
            const float y = yOf(std::clamp(db, -15.0f, 15.0f));
            if (i > 0 && (active[b] || b == eqSel_)) c.strokeLine(bx[b], by[b], x, y, kBandColor[b].withAlpha(b == eqSel_ ? 0.55f : 0.28f), 1.2f);
            bx[b] = x; by[b] = y;
        }
        const float y = yOf(std::clamp(total, -15.0f, 15.0f));
        c.fillRect({x, std::min(y, y0), 1.2f, std::fabs(y - y0)}, kAccent.withAlpha(0.13f));
        if (i > 0) c.strokeLine(px, py, x, y, kTextPrimary, 2.4f);
        px = x; py = y;
    }

    // Draggable nodes
    for (int b = 0; b < 4; ++b) {
        const float cx = xOf(eqBandFreqHz(b, pv[kEqFreqId[b]])), cy = yOf(std::clamp(eqGainDb(pv[kEqGainId[b]]), -15.0f, 15.0f));
        eqNodes_[b] = {cx - 14.0f, cy - 14.0f, 28.0f, 28.0f};
        const bool sel = b == eqSel_;
        if (sel) c.glowCircle(cx, cy, 8.0f, 12.0f, kBandColor[b].withAlpha(0.7f));
        c.fillCircle(cx, cy, sel ? 8.0f : 6.5f, kBandColor[b]);
        c.strokeCircle(cx, cy, sel ? 8.0f : 6.5f, kBlack.withAlpha(0.5f), 1.0f);
        char n[4];
        std::snprintf(n, sizeof(n), "%d", b + 1);
        drawCentered(c, n, {cx - 8.0f, cy - 8.0f, 16.0f, 16.0f}, kCcTag, kBlack);
    }
    // Readout for the selected band
    {
        const int b = eqSel_;
        char buf[96], fb[24];
        formatParamDisplay(kEqFreqId[b], pv[kEqFreqId[b]], fb, sizeof(fb));
        const bool shelf = kEqShelfId[b] < kNumParams && stepIndex(pv[kEqShelfId[b]], 1) == 1;
        const char* nm[4] = {"LOW", "LOW MID", "HIGH MID", "HIGH"};
        std::snprintf(buf, sizeof(buf), "%s %s   %s   %+.1f dB   Q %.2f", nm[b], shelf ? "SHELF" : "BELL", fb, eqGainDb(pv[kEqGainId[b]]), eqQ(pv[kEqQId[b]]));
        const float tw = c.textWidth(buf, kKnobValue);
        c.drawText(buf, card.maxX() - 70.0f - tw, card.maxY() - 22.0f, kKnobValue, kBandColor[b]);
        c.drawText("Drag the points. Scroll over one for Q. Double-click to reset a band.", card.x + 150.0f, card.maxY() - 22.0f, kLinkSub, kTextDim);
    }

    // Band cards
    const float gap = 12.0f, w = (area.w - 3.0f * gap) / 4.0f;
    const char* titles[4] = {"BAND 1  LOW", "BAND 2  LOW MID", "BAND 3  HIGH MID", "BAND 4  HIGH"};
    for (int b = 0; b < 4; ++b) {
        const Rect bc{area.x + b * (w + gap), area.y, w, area.h - 338.0f - 8.0f};
        drawCard(c, bc, titles[b]);
        c.fillRect({bc.x + 12.0f, bc.maxY() - 19.0f, 2.0f, 9.0f}, kBandColor[b]);
        if (kEqShelfId[b] < kNumParams) addStepper(c, {bc.x + 12.0f, bc.maxY() - 56.0f, w - 24.0f, 24.0f}, kEqShelfId[b]);
        else drawCentered(c, "Bell", {bc.x + 12.0f, bc.maxY() - 56.0f, w - 24.0f, 24.0f}, kKnobLabel, kTextDim);
        const uint32_t ids[3] = {kEqFreqId[b], kEqGainId[b], kEqQId[b]};
        for (int k = 0; k < 3; ++k) modKnobs_.push_back({ids[k], {bc.x + 4.0f + (w - 8.0f) / 3.0f * k, bc.y + 10.0f, (w - 8.0f) / 3.0f, 77.0f}, 17.0f, k == 1});
    }
}

// ---- Dynamics: compressor and limiter ------------------------------------------------------------
void Editor::drawLabDynamics(Canvas& c, const Rect& area) {
    const ScopeSnapshot* sc = engine_ ? &engine_->getScopeSnapshot() : nullptr;
    auto P = [&](uint32_t id) { return engine_ ? engine_->getParamNormalized(id) : kParamMetadata[id].defaultValue; };
    const float thr = compThreshDb(P(kParamCompThresh)), ratio = compRatio(P(kParamCompRatio)), knee = compKneeDb(P(kParamCompKnee));
    const bool autoGain = stepIndex(P(kParamCompAuto), 1) == 1;
    const float makeup = compMakeupDb(P(kParamCompMakeup)) + (autoGain ? -thr * (1.0f - 1.0f / ratio) * 0.5f : 0.0f);
    const float mix = P(kParamCompAmount);

    const float topH = 232.0f;
    const Rect curve{area.x, area.maxY() - topH, 330.0f, topH};
    drawCard(c, curve, "TRANSFER CURVE");
    const float side = curve.h - 50.0f;
    const Rect plot{curve.x + 18.0f, curve.y + 14.0f, side, side};
    c.fillRoundRect(plot, 6.0f, kInsetBg);
    c.strokeRoundRect(plot, 6.0f, kPanelBorder, 1.0f);
    for (int g = -60; g <= 0; g += 12) {
        const float t = (g + 60.0f) / 60.0f;
        c.fillRect({plot.x + plot.w * t - 0.5f, plot.y + 1.0f, 1.0f, plot.h - 2.0f}, kHairline.withAlpha(0.7f));
        c.fillRect({plot.x + 1.0f, plot.y + plot.h * t - 0.5f, plot.w - 2.0f, 1.0f}, kHairline.withAlpha(0.7f));
    }
    auto X = [&](float db) { return plot.x + plot.w * std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f); };
    auto Y = [&](float db) { return plot.y + plot.h * std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f); };
    c.strokeLine(X(-60.0f), Y(-60.0f), X(0.0f), Y(0.0f), kTextDim.withAlpha(0.6f), 1.0f);
    c.strokeLine(X(thr), plot.y + 1.0f, X(thr), plot.maxY() - 1.0f, kLearn.withAlpha(0.5f), 1.0f); // threshold marker
    float px = 0, py = 0;
    for (int i = 0; i <= 90; ++i) {
        const float in = -60.0f + 60.0f * i / 90.0f;
        const float out = in + (mix > 0.001f ? mix * (compStaticGrDb(in - thr, ratio, knee) + makeup) : 0.0f);
        if (i > 0) c.strokeLine(px, py, X(in), Y(out), kAccent, 2.4f);
        px = X(in); py = Y(out);
    }
    if (sc && mix > 0.001f && sc->compLevelDb > -60.0f) {
        const float in = sc->compLevelDb;
        const float out = in + sc->gainReductionDb + makeup;
        c.glowCircle(X(in), Y(out), 4.0f, 6.0f, kLearn.withAlpha(0.8f));
        c.fillCircle(X(in), Y(out), 4.0f, kLearn);
    }
    c.drawText("out", plot.x + 5.0f, plot.maxY() - 15.0f, kLinkSub, kTextDim);
    c.drawText("in", plot.maxX() - 14.0f, plot.y + 3.0f, kLinkSub, kTextDim);
    // The threshold, and the ratio at the top end, can be dragged. The curve they shape is drawn
    // faintly while the mix keeps it from being heard in full
    if (mix < 0.999f) {
        for (int i = 1; i <= 90; ++i) {
            const auto at = [&](int k) { const float in = -60.0f + 60.0f * static_cast<float>(k) / 90.0f; return in + compStaticGrDb(in - thr, ratio, knee); };
            c.strokeLine(X(-60.0f + 60.0f * static_cast<float>(i - 1) / 90.0f), Y(at(i - 1)), X(-60.0f + 60.0f * static_cast<float>(i) / 90.0f), Y(at(i)), kAccent.withAlpha(0.35f), 1.2f);
        }
    }
    const float perDb = plot.w / 60.0f;
    addPad(c, plot, X(thr), Y(thr), kParamCompThresh, [plot, perDb](float x) { return ((x - plot.x) / perDb - 20.0f) / 40.0f; }, kNumParams, {}, "Drag sideways for the Threshold.");
    addPad(c, plot, plot.maxX(), Y(thr - thr / ratio), kNumParams, {}, kParamCompRatio, [plot, perDb, thr](float y) {
        const float out = (y - plot.y) / perDb - 60.0f, rise = std::max(out - thr, -thr / 20.0f);
        return thr > -0.5f ? 0.0f : std::log(std::max(1.0f, -thr / std::max(rise, 0.01f))) / std::log(20.0f);
    }, "Drag up or down for the Ratio.");
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.1f dB", sc ? std::min(sc->gainReductionDb, 0.0f) + 0.0f : 0.0f);
    if (std::strcmp(buf, "-0.0 dB") == 0) std::snprintf(buf, sizeof(buf), "0.0 dB");
    c.drawText("GAIN REDUCTION", plot.maxX() + 18.0f, plot.maxY() - 18.0f, kPanelTitle, kTextDim);
    c.drawText(buf, plot.maxX() + 18.0f, plot.maxY() - 38.0f, kModalTitle, kAccent);
    std::snprintf(buf, sizeof(buf), "%.1f dB", sc ? sc->limiterReductionDb : 0.0f);
    if (std::strcmp(buf, "-0.0 dB") == 0) std::snprintf(buf, sizeof(buf), "0.0 dB");
    c.drawText("LIMITER", plot.maxX() + 18.0f, plot.maxY() - 68.0f, kPanelTitle, kTextDim);
    c.drawText(buf, plot.maxX() + 18.0f, plot.maxY() - 86.0f, kKnobValue, kTextMuted);
    if (mix <= 0.001f || effectOff(kParamCompAmount)) {
        float ny = plot.y + 48.0f;
        for (const auto& line : wrap(c, effectOff(kParamCompAmount) ? "The compressor is switched off." : "Turn up Mix to hear the compressor.", curve.maxX() - plot.maxX() - 32.0f, kLinkSub)) {
            c.drawText(line, plot.maxX() + 18.0f, ny, kLinkSub, kTextMuted);
            ny -= c.lineHeight(kLinkSub) + 1.0f;
        }
    }

    // Gain-reduction history
    const Rect hist{curve.maxX() + 12.0f, curve.y, area.w - curve.w - 12.0f, topH};
    drawCard(c, hist, "GAIN REDUCTION HISTORY  (about 2 s)");
    const Rect hp{hist.x + 14.0f, hist.y + 14.0f, hist.w - 28.0f, hist.h - 50.0f};
    c.fillRoundRect(hp, 6.0f, kInsetBg);
    c.strokeRoundRect(hp, 6.0f, kPanelBorder, 1.0f);
    for (int g = 0; g <= 18; g += 6) {
        const float y = hp.maxY() - hp.h * g / 24.0f;
        c.fillRect({hp.x + 1.0f, y - 0.5f, hp.w - 2.0f, 1.0f}, kHairline.withAlpha(0.7f));
        char b[8];
        std::snprintf(b, sizeof(b), g == 0 ? "0" : "-%d", g);
        c.drawText(b, hp.x + 4.0f, y - 11.0f, kLinkSub, kTextDim);
    }
    if (sc) {
        float lx = 0, ly = 0;
        for (int i = 0; i < kGrHistory; ++i) {
            const float v = sc->grHistory[(sc->grPos + static_cast<uint32_t>(i)) % kGrHistory];
            const float x = hp.x + hp.w * i / (kGrHistory - 1), y = hp.maxY() - hp.h * std::clamp(-v / 24.0f, 0.0f, 1.0f);
            c.fillRect({x, y, hp.w / kGrHistory + 0.6f, hp.maxY() - y}, kAccent.withAlpha(0.20f));
            if (i > 0) c.strokeLine(lx, ly, x, y, kAccent, 1.8f);
            lx = x; ly = y;
        }
    }

    // Compressor controls
    const float rowH = 150.0f;
    const Rect comp{area.x, area.maxY() - topH - 8.0f - rowH, area.w, rowH};
    drawCard(c, comp, "COMPRESSOR");
    addToggle(c, {comp.maxX() - 12.0f - 44.0f, comp.maxY() - 25.0f, 44.0f, 18.0f}, kParamCompOn);
    const uint32_t ids[8] = {kParamCompThresh, kParamCompRatio, kParamCompAttack, kParamCompRelease, kParamCompKnee, kParamCompMakeup, kParamCompHpf, kParamCompAmount};
    const float cw = 84.0f;
    for (int i = 0; i < 8; ++i) modKnobs_.push_back({ids[i], {comp.x + 10.0f + cw * i, comp.y + 8.0f, cw - 6.0f, 89.0f}, 23.0f, false});
    const float sx = comp.x + 10.0f + cw * 8.0f + 10.0f, sw = comp.maxX() - sx - 14.0f;
    c.drawText("DETECTOR", sx, comp.maxY() - 52.0f, kPanelTitle, kTextDim);
    addStepper(c, {sx, comp.maxY() - 80.0f, sw, 24.0f}, kParamCompDetect);
    c.drawText("AUTO GAIN", sx, comp.maxY() - 100.0f, kPanelTitle, kTextDim);
    addStepper(c, {sx, comp.maxY() - 128.0f, sw, 24.0f}, kParamCompAuto);

    // Limiter
    const Rect lim{area.x, area.y, area.w, area.h - topH - 8.0f - rowH - 8.0f};
    drawCard(c, lim, "OUTPUT LIMITER");
    c.drawText("State", lim.x + 20.0f, lim.maxY() - 60.0f, kKnobLabel, kTextMuted);
    addStepper(c, {lim.x + 70.0f, lim.maxY() - 66.0f, 120.0f, 26.0f}, kParamLimOn);
    modKnobs_.push_back({kParamLimCeil, {lim.x + 220.0f, lim.y + 8.0f, 90.0f, 73.0f}, 15.0f, false});
    c.drawText("A fast peak limiter after the master volume: nothing leaves above the ceiling.", lim.x + 340.0f, lim.y + 44.0f, kAboutBody, kTextDim);
    c.drawText("The compressor Mix knob blends compressed and dry signal (parallel compression).", lim.x + 340.0f, lim.y + 28.0f, kAboutBody, kTextDim);
}

// ---- Macros: partial map of the resonator ------------------------------------------------------
void Editor::drawPartialMap(Canvas& c, const Rect& card) {
    drawCard(c, card, "PARTIAL MAP  (illustrative)");
    const Rect plot{card.x + 14.0f, card.y + 28.0f, card.w - 28.0f, card.h - 62.0f};
    c.fillRoundRect(plot, 6.0f, kInsetBg);
    c.strokeRoundRect(plot, 6.0f, kPanelBorder, 1.0f);
    if (!engine_) return;
    auto P = [&](uint32_t id) { return engine_->getParamNormalized(id); };
    const float mat = P(kParamMaterial), bell = std::min(1.0f, P(kParamTineBell) + materialBellLift(mat)), tb = P(kParamToneBarCoupling);
    const float stretch = materialBellStretch(mat), chime = materialChimeMul(mat);
    // ratio, relative level, ring time (s)
    const float base = tineBaseT60(P(kParamTineDecay)) * materialDecayMul(mat);
    const float parts[5][3] = {
        {1.0f, 1.0f, base},
        {2.0f, 0.02f + 0.35f * tb, base * (0.45f + 0.45f * tb)},
        {3.0f, 0.02f + 0.25f * tb, base * (0.30f + 0.35f * tb)},
        {6.27f * stretch, std::min(1.0f, bell * (0.15f + 0.22f * bell) * 20.0f * chime), (0.025f + 0.6f * bell * bell) * materialBellDecayMul(mat)},
        {17.55f * stretch, std::min(1.0f, bell * 0.12f * 10.0f * chime), (0.01f + 0.065f * bell) * materialBellDecayMul(mat)}};
    float topLevel = 1e-4f;
    for (const auto& pt : parts) topLevel = std::max(topLevel, pt[1]);
    for (int i = 0; i < 5; ++i) {
        const float x = plot.x + plot.w * (0.07f + 0.86f * std::log10(parts[i][0] * 1.0f) / 1.3f);
        const float db = 20.0f * std::log10((parts[i][1] + 1e-4f) / topLevel);
        const float h = std::clamp((db + 36.0f) / 36.0f, 0.02f, 1.0f) * (plot.h - 22.0f);
        const float ring = std::clamp(std::log10(parts[i][2] * 20.0f + 1.0f) / 2.2f, 0.12f, 1.0f); // brighter = rings longer
        c.fillRoundRect({x - 7.0f, plot.y + 14.0f, 14.0f, h}, 3.0f, kAccent.withAlpha(0.25f + 0.75f * ring));
        char b[16];
        std::snprintf(b, sizeof(b), "x%.1f", parts[i][0]);
        c.drawText(b, x - c.textWidth(b, kLinkSub) * 0.5f, plot.y + 2.0f, kLinkSub, kTextMuted);
    }
    c.drawText("height = level (36 dB range), brightness = ring time", card.x + 16.0f, card.y + 10.0f, kLinkSub, kTextDim);
}


void Editor::openList(uint32_t id, const Rect& anchor) {
    listOpen_ = true;
    listParam_ = id;
    listAnchor_ = anchor;
    const int n = kParamMetadata[id].steps + 1;
    listRows_ = std::min(n, 12);
    listCols_ = (n + listRows_ - 1) / listRows_;
}

void Editor::drawList(Canvas& c) {
    const int steps = kParamMetadata[listParam_].steps, n = steps + 1;
    const float cur = engine_ ? engine_->getParamNormalized(listParam_) : 0.0f;
    const int curIdx = stepIndex(cur, steps);
    std::vector<std::string> items(n);
    float colW = std::max(listAnchor_.w, 110.0f);
    for (int i = 0; i < n; ++i) {
        char b[64];
        formatParamDisplay(listParam_, static_cast<float>(i) / steps, b, sizeof(b));
        items[i] = b;
        colW = std::max(colW, c.textWidth(items[i], kListItem) + 34.0f);
    }
    listColW_ = colW;
    const float itemH = 24.0f, w = listCols_ * colW + 8.0f, h = listRows_ * itemH + 8.0f;
    float x = std::min(listAnchor_.x, kEditorWidth - w - 8.0f);
    float y = listAnchor_.y - h - 3.0f;
    if (y < 6.0f) y = std::min(listAnchor_.maxY() + 3.0f, kEditorHeight - h - 6.0f);
    listRect_ = {std::max(8.0f, x), y, w, h};
    c.shadowRoundRect(listRect_, 8.0f, 14.0f, -6.0f, kBlack.withAlpha(0.7f));
    c.fillRoundRect(listRect_, 8.0f, kPanelBg);
    c.strokeRoundRect(listRect_, 8.0f, kAccent.withAlpha(0.6f), 1.0f);
    for (int i = 0; i < n; ++i) {
        const int col = i / listRows_, row = i % listRows_;
        const Rect r{listRect_.x + 4.0f + col * colW, listRect_.maxY() - 4.0f - (row + 1) * itemH, colW, itemH};
        const bool on = i == curIdx;
        if (on || r.contains(mouseX_, mouseY_)) c.fillRoundRect(r.inset(2.0f, 1.0f), 4.0f, kAccent.withAlpha(on ? 0.20f : 0.12f));
        c.drawText(items[i], r.x + 14.0f, r.y + 6.0f, on ? kListItemOn : kListItem, on ? kAccent : kTextPrimary);
        if (col > 0 && row == 0) c.fillRect({r.x - 1.0f, listRect_.y + 6.0f, 1.0f, listRect_.h - 12.0f}, kHairline);
    }
}

bool Editor::mouseDownList(float x, float y) {
    if (listRect_.contains(x, y)) {
        const int col = static_cast<int>((x - listRect_.x - 4.0f) / listColW_);
        const int row = static_cast<int>((listRect_.maxY() - 4.0f - y) / 24.0f);
        const int idx = col * listRows_ + row;
        const int steps = kParamMetadata[listParam_].steps;
        if (col >= 0 && row >= 0 && row < listRows_ && idx >= 0 && idx <= steps) {
            if (engine_) engine_->pushUndoState(kParamMetadata[listParam_].name);
            setParam(listParam_, static_cast<float>(idx) / static_cast<float>(steps));
        }
    }
    listOpen_ = false;
    return true;
}

// ---- Space page buttons: the user's own cabinet ---------------------------------------------
bool Editor::mouseDownSpace(float x, float y) {
    if (!engine_) return false;
    if (irLoad_.contains(x, y) && host_.chooseImpulseFile) {
        const std::string path = host_.chooseImpulseFile();
        if (path.empty()) return true;
        irError_.clear();
        std::string why;
        if (engine_->loadCabinet(path, why)) setParam(kParamCabIrOn, 1.0f);
        else irError_ = "Could not use that file: " + why;
        return true;
    }
    if (irRemove_.contains(x, y) && engine_->getCabinet()) {
        std::string ignored;
        engine_->loadCabinet("", ignored);
        irError_.clear();
        return true;
    }
    return false;
}

// ---- Keys: which keyboard, how it is played, and every key's own voicing --------------------
void Editor::drawLabKeys(Canvas& c, const Rect& area) {
    const Rect touch{area.x, area.maxY() - 134.0f, area.w, 134.0f};
    drawCard(c, touch, "TOUCH & ACTION");
    const bool learning = engine_ && engine_->isLearningVelocity();
    velLearn_ = {touch.x + 18.0f, touch.maxY() - 64.0f, 150.0f, 26.0f};
    modalButton(c, velLearn_, learning ? "Done" : "Learn my keyboard", learning);
    std::string note = velMessage_;
    if (learning) {
        note = "Play one note as softly as you can, then as hard as you can.";
        if (engine_->learntVelocityHigh() > 0) note += "  Heard " + std::to_string(engine_->learntVelocityLow()) + " to " + std::to_string(engine_->learntVelocityHigh()) + ".";
    } else if (note.empty()) {
        note = "Fits the hammers to what your keyboard sends, soft to hard.";
    }
    {
        float ty = velLearn_.y - 16.0f;
        for (const auto& line : wrap(c, note, 250.0f, kLinkSub)) {
            c.drawText(line, velLearn_.x, ty, kLinkSub, learning ? kTextPrimary : kTextDim);
            ty -= c.lineHeight(kLinkSub) + 1.0f;
        }
    }
    const uint32_t ids[6] = {kParamVelLow, kParamVelHigh, kParamKeyNoise, kParamDamperNoise, kParamPedalNoise, kParamMechMain};
    const float left = touch.x + 296.0f, kw = (touch.maxX() - 12.0f - left) / 6.0f;
    for (int i = 0; i < 6; ++i) modKnobs_.push_back({ids[i], {left + kw * static_cast<float>(i), touch.y + 27.0f, kw, 81.0f}, 19.0f, false});
    c.drawText("The action has an output of its own too (VST3, CLAP): To Amp 0 % leaves it only there.", left + 14.0f, touch.y + 9.0f, kLinkSub, kTextDim);

    // Every key by itself
    const Rect bench{area.x, area.y, area.w, area.h - touch.h - 8.0f};
    drawCard(c, bench, "KEY BY KEY");
    static const char* names[4] = {"Level", "Tuning", "Decay", "Tone"};
    for (int i = 0; i < 4; ++i) {
        keyTabs_[i] = {bench.x + 130.0f + 78.0f * static_cast<float>(i), bench.maxY() - 32.0f, 74.0f, 24.0f};
        const bool on = keyField_ == i;
        c.fillRoundRect(keyTabs_[i], 5.0f, on ? kAccent : kInsetBg);
        c.strokeRoundRect(keyTabs_[i], 5.0f, on ? kAccent : kPanelBorder, 1.0f);
        drawCentered(c, names[i], keyTabs_[i], on ? kSegmentOn : kSegment, on ? kHeaderBg : kTextMuted);
    }
    keyReset_ = {bench.maxX() - 118.0f, bench.maxY() - 32.0f, 104.0f, 24.0f};
    modalButton(c, keyReset_, "Reset this row", false);
    keyPlot_ = {bench.x + 14.0f, bench.y + 28.0f, bench.w - 28.0f, bench.h - 28.0f - 42.0f};
    c.fillRoundRect(keyPlot_, 6.0f, kInsetBg);
    c.strokeRoundRect(keyPlot_, 6.0f, kPanelBorder, 1.0f);
    constexpr int kFirst = KeyVoicing::kLow, kCount = KeyVoicing::kHigh - KeyVoicing::kLow + 1;
    const float bw = keyPlot_.w / static_cast<float>(kCount), mid = keyPlot_.midY(), span = keyPlot_.h * 0.5f - 10.0f;
    c.fillRect({keyPlot_.x + 1.0f, mid - 0.5f, keyPlot_.w - 2.0f, 1.0f}, kTextDim.withAlpha(0.7f));
    for (int i = 0; i < kCount; ++i) {
        const int n = kFirst + i;
        const float x = keyPlot_.x + bw * static_cast<float>(i);
        if (n % 12 == 0) {
            c.fillRect({x, keyPlot_.y + 1.0f, 1.0f, keyPlot_.h - 2.0f}, kHairline);
            const std::string name = "C" + std::to_string(n / 12 - 1);
            if (n < 108) c.drawText(name, x + 3.0f, keyPlot_.y + 3.0f, kLinkSub, kTextDim);
        }
        const float v = engine_ ? engine_->getKeyVoicing().get(keyField_, n) : 0.0f, h = span * v;
        const bool hot = painting_ && paintNote_ == n;
        c.fillRoundRect({x + bw * 0.18f, std::min(mid, mid + h), bw * 0.64f, std::max(1.5f, std::fabs(h))}, 1.5f, hot ? kLearn : kAccent);
        c.fillRoundRect({x + bw * 0.10f, mid + h - 2.0f, bw * 0.80f, 4.0f}, 2.0f, hot ? kLearn : kTextPrimary.withAlpha(0.8f));
    }
    char top[24], bottom[24], shown[64] = "";
    KeyVoicing::format(keyField_, 1.0f, top, sizeof(top));
    KeyVoicing::format(keyField_, -1.0f, bottom, sizeof(bottom));
    c.drawText(top, keyPlot_.x + 5.0f, keyPlot_.maxY() - 13.0f, kLinkSub, kTextDim);
    c.drawText(bottom, keyPlot_.x + 5.0f, keyPlot_.y + 16.0f, kLinkSub, kTextDim);
    if (paintNote_ >= 0 && engine_) {
        static const char* noteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        char value[24];
        KeyVoicing::format(keyField_, engine_->getKeyVoicing().get(keyField_, paintNote_), value, sizeof(value));
        std::snprintf(shown, sizeof(shown), "%s%d   %s", noteNames[paintNote_ % 12], paintNote_ / 12 - 1, value);
        c.drawText(shown, keyTabs_[3].maxX() + 20.0f, bench.maxY() - 25.0f, kKnobLabel, kTextPrimary);
    }
    c.drawText("Drag across the keys to draw. Shift-drag puts keys back. Heard from the next note, and saved with the project.", bench.x + 18.0f, bench.y + 11.0f, kLinkSub, kTextDim);
}

void Editor::paintKeys(float x, float y) {
    if (!engine_ || keyPlot_.w <= 0.0f) return;
    constexpr int kFirst = KeyVoicing::kLow, kCount = KeyVoicing::kHigh - KeyVoicing::kLow + 1;
    const int n = kFirst + std::clamp(static_cast<int>((x - keyPlot_.x) / keyPlot_.w * static_cast<float>(kCount)), 0, kCount - 1);
    float v = std::clamp((y - keyPlot_.midY()) / (keyPlot_.h * 0.5f - 10.0f), -1.0f, 1.0f);
    if (paintZero_ || std::fabs(v) < 0.025f) v = 0.0f;
    // Fill in the keys a quick drag jumped over
    const int from = paintNote_ >= 0 ? paintNote_ : n, steps = std::abs(n - from);
    for (int i = 0; i <= steps; ++i) {
        const float t = steps == 0 ? 1.0f : static_cast<float>(i) / static_cast<float>(steps);
        engine_->getKeyVoicing().set(keyField_, from + (n > from ? i : -i), paintZero_ ? 0.0f : paintValue_ + t * (v - paintValue_));
    }
    paintNote_ = n;
    paintValue_ = v;
    forceRedraw_ = true;
}

bool Editor::mouseDownKeys(float x, float y, bool toZero) {
    if (!engine_) return false;
    for (int i = 0; i < 4; ++i) if (keyTabs_[i].contains(x, y)) { keyField_ = i; return true; }
    if (keyReset_.contains(x, y)) { engine_->getKeyVoicing().reset(keyField_); paintNote_ = -1; return true; }
    if (keyPlot_.contains(x, y)) {
        painting_ = true;
        paintZero_ = toZero;
        paintNote_ = -1;
        paintKeys(x, y);
        return true;
    }
    if (velLearn_.contains(x, y)) {
        if (!engine_->isLearningVelocity()) {
            velMessage_.clear();
            engine_->startVelocityLearn();
            return true;
        }
        float low = 0.0f, high = 1.0f;
        if (engine_->finishVelocityLearn(low, high)) {
            engine_->pushUndoState("Velocity");
            setParam(kParamVelLow, low);
            setParam(kParamVelHigh, high);
            velMessage_ = "Set. Your softest touch now plays the softest note, and your hardest the loudest.";
        } else {
            velMessage_ = "Not changed: it needs a clearly soft and a clearly hard note.";
        }
        return true;
    }
    return false;
}

// ---- Play: tuning (Scala microtuning), playing realism, polyphony and the editor ------------
void Editor::refreshTunings() {
    tunings_ = availableTunings();
    forceRedraw_ = true;
}

void Editor::selectTuning(int index) {
    if (!engine_ || tunings_.empty()) return;
    const int n = static_cast<int>(tunings_.size());
    index = ((index % n) + n) % n;
    tuningError_.clear();
    if (!applyTuning(engine_->getTuning(), tunings_[static_cast<size_t>(index)], &tuningError_)) {
        tuningError_ = tunings_[static_cast<size_t>(index)].name + ": " + tuningError_;
    }
    forceRedraw_ = true;
}

void Editor::drawLabPlay(Canvas& c, const Rect& area) {
    if (tunings_.empty()) refreshTunings();
    auto caption = [&](const char* s, float x, float y) { c.drawText(s, x, y, kPanelTitle, kTextDim); };
    auto chevron = [&](const Rect& r, float dx) {
        c.strokeLine(r.midX() - dx, r.midY() + 3.5f, r.midX(), r.midY(), kTextMuted, 1.4f);
        c.strokeLine(r.midX(), r.midY(), r.midX() - dx, r.midY() - 3.5f, kTextMuted, 1.4f);
    };

    // --- Tuning -------------------------------------------------------------------------------
    const Rect tune{area.x, area.y, 430.0f, area.h};
    drawCard(c, tune, "TUNING");
    const std::string current = engine_ ? engine_->getTuning().name() : "12-TET";
    caption("SCALE (SCALA .SCL)", tune.x + 18.0f, tune.maxY() - 48.0f);
    tunePrev_ = {tune.x + 16.0f, tune.maxY() - 82.0f, 28.0f, 28.0f};
    tuneNext_ = {tune.maxX() - 44.0f, tunePrev_.y, 28.0f, 28.0f};
    tuneBox_ = {tunePrev_.maxX() + 4.0f, tunePrev_.y, tuneNext_.x - tunePrev_.maxX() - 8.0f, 28.0f};
    for (const Rect* r : {&tunePrev_, &tuneNext_, &tuneBox_}) {
        c.fillRoundRect(*r, 5.0f, kInsetBg);
        c.strokeRoundRect(*r, 5.0f, kPanelBorder, 1.0f);
    }
    chevron(tunePrev_, -3.0f);
    chevron(tuneNext_, 3.0f);
    const std::string shown = current == "12-TET" ? "12-TET (equal temperament)" : current;
    drawCentered(c, ellipsize(c, shown, tuneBox_.w - 16.0f, kStripOptionOn), tuneBox_, kStripOptionOn, kTextPrimary);

    tuneLoad_ = {tune.x + 16.0f, tune.maxY() - 120.0f, 128.0f, 28.0f};
    tuneFolder_ = {tuneLoad_.maxX() + 8.0f, tuneLoad_.y, 128.0f, 28.0f};
    modalButton(c, tuneLoad_, "Load .scl...", false, static_cast<bool>(host_.chooseTuningFile));
    modalButton(c, tuneFolder_, "Tunings Folder", false, static_cast<bool>(host_.openUrl));
    if (!tuningError_.empty()) {
        c.drawText(ellipsize(c, tuningError_, tune.w - 36.0f, kLinkSub), tune.x + 18.0f, tuneLoad_.y - 16.0f, kLinkSub, kAccent);
    }

    // Deviation of one octave (C4..B4) from equal temperament, in cents
    const Rect plot{tune.x + 16.0f, tune.y + 118.0f, tune.w - 32.0f, tuneLoad_.y - 30.0f - (tune.y + 118.0f)};
    c.fillRoundRect(plot, 6.0f, kInsetBg);
    c.strokeRoundRect(plot, 6.0f, kPanelBorder, 1.0f);
    const float mid = plot.midY(), span = plot.h * 0.5f - 18.0f;
    c.fillRect({plot.x + 1.0f, mid - 0.5f, plot.w - 2.0f, 1.0f}, kTextDim.withAlpha(0.7f));
    for (float ct : {-50.0f, 50.0f}) {
        const float yy = mid + span * ct / 50.0f;
        c.fillRect({plot.x + 1.0f, yy - 0.5f, plot.w - 2.0f, 1.0f}, kHairline.withAlpha(0.7f));
        c.drawText(ct > 0 ? "+50 c" : "-50 c", plot.x + 4.0f, ct > 0 ? yy - 12.0f : yy + 2.0f, kLinkSub, kTextDim);
    }
    static const char* noteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const float bw = (plot.w - 50.0f) / 12.0f;
    tunePlot_ = plot;
    tuneBarX0_ = plot.x + 44.0f;
    tuneBarW_ = bw;
    tuneMid_ = mid;
    tuneSpan_ = span;
    for (int k = 0; k < 12; ++k) {
        const float bx = plot.x + 44.0f + bw * k;
        float cents = 0.0f;
        const bool mapped = !engine_ || engine_->getTuning().centsFor(60 + k, cents);
        drawCentered(c, noteNames[k], {bx, plot.y + 4.0f, bw, 12.0f}, kLinkSub, kTextDim);
        if (!mapped) {
            drawCentered(c, "x", {bx, mid - 6.0f, bw, 12.0f}, kLinkSub, kTextDim);
            continue;
        }
        const float h = span * std::clamp(cents, -60.0f, 60.0f) / 50.0f;
        const bool dragging = tuneDragPc_ == k;
        c.fillRoundRect({bx + bw * 0.22f, std::min(mid, mid + h), bw * 0.56f, std::max(1.5f, std::fabs(h))}, 2.0f, dragging ? kLearn : kAccent);
        // Handle: drag it up or down to retune that note in every octave
        c.fillRoundRect({bx + bw * 0.12f, mid + h - 2.5f, bw * 0.76f, 5.0f}, 2.5f, dragging ? kLearn : kTextPrimary.withAlpha(0.85f));
        char b[12];
        std::snprintf(b, sizeof(b), "%+.0f", cents);
        drawCentered(c, b, {bx, plot.maxY() - 16.0f, bw, 12.0f}, kLinkSub, kTextMuted);
    }
    caption("CENTS FROM EQUAL TEMP.  DRAG A BAR FOR A CUSTOM SCALE", plot.x + 4.0f, plot.maxY() + 6.0f);

    // Concert pitch and transposition
    modKnobs_.push_back({kParamMasterTune, {tune.x + 16.0f, tune.y + 12.0f, 120.0f, 89.0f}, 22.0f, false});
    caption("TRANSPOSE", tune.x + 176.0f, tune.y + 76.0f);
    addStepper(c, {tune.x + 176.0f, tune.y + 44.0f, 120.0f, 26.0f}, kParamTranspose);

    // --- Playing & realism ----------------------------------------------------------------------
    const float rx = area.x + 438.0f, rw = area.w - 438.0f;
    const Rect inst{rx, area.maxY() - 250.0f, rw, 250.0f};
    drawCard(c, inst, "PLAYING & REALISM");
    caption("POLYPHONY", inst.x + 18.0f, inst.maxY() - 48.0f);
    addStepper(c, {inst.x + 110.0f, inst.maxY() - 56.0f, 110.0f, 26.0f}, kParamPolyphony);
    const float kw = rw / 3.0f;
    const uint32_t ids[3] = {kParamCondition, kParamSympathetic, kParamStereoSpread};
    for (int i = 0; i < 3; ++i) modKnobs_.push_back({ids[i], {inst.x + kw * i + 8.0f, inst.y + 66.0f, kw - 16.0f, 89.0f}, 23.0f, false});
    float ty = inst.y + 46.0f;
    for (const auto& line : wrap(c, "Condition: per-key tuning, voicing and wear (strong above 60 %). Sympathetic: the other tines ring along, "
                                    "fully with the pedal down and lightly without it high on the knob. Key Spread: low keys left, high keys right.", rw - 36.0f, kLinkSub)) {
        c.drawText(line, inst.x + 18.0f, ty, kLinkSub, kTextDim);
        ty -= c.lineHeight(kLinkSub) + 1.0f;
    }

    // --- Editor and performance ------------------------------------------------------------------
    const Rect ed{rx, area.y, rw, area.h - 250.0f - 8.0f};
    drawCard(c, ed, "EDITOR & PERFORMANCE");
    caption("ZOOM", ed.x + 18.0f, ed.maxY() - 48.0f);
    zoomPrev_ = {ed.x + 110.0f, ed.maxY() - 56.0f, 26.0f, 26.0f};
    zoomNext_ = {ed.x + 194.0f, zoomPrev_.y, 26.0f, 26.0f};
    for (const Rect* r : {&zoomPrev_, &zoomNext_}) {
        c.fillRoundRect(*r, 5.0f, kInsetBg);
        c.strokeRoundRect(*r, 5.0f, kPanelBorder, 1.0f);
    }
    chevron(zoomPrev_, -3.0f);
    chevron(zoomNext_, 3.0f);
    char zb[16];
    std::snprintf(zb, sizeof(zb), "%.0f%%", zoom_ * 100.0f);
    drawCentered(c, zb, {zoomPrev_.maxX(), zoomPrev_.y, zoomNext_.x - zoomPrev_.maxX(), 26.0f}, kStripOptionOn,
                 host_.requestZoom ? kTextPrimary : kTextDim);
    if (engine_) {
        const ScopeSnapshot& sc = engine_->getScopeSnapshot();
        char b[64];
        std::snprintf(b, sizeof(b), "CPU %.1f%%   Voices %d / %d", sc.cpuLoad * 100.0f, sc.activeVoices, sc.polyphony);
        c.drawText(b, ed.x + 240.0f, ed.maxY() - 48.0f, kKnobLabel, kTextMuted);
    }
    // A/B compare
    caption("COMPARE", ed.x + 18.0f, ed.maxY() - 84.0f);
    abRects_[0] = {ed.x + 110.0f, ed.maxY() - 92.0f, 40.0f, 26.0f};
    abRects_[1] = {ed.x + 154.0f, abRects_[0].y, 40.0f, 26.0f};
    abRects_[2] = {ed.x + 204.0f, abRects_[0].y, 120.0f, 26.0f};
    for (int i = 0; i < 2; ++i) {
        const bool on = abSlot_ == i;
        c.fillRoundRect(abRects_[i], 5.0f, on ? kAccent : kInsetBg);
        c.strokeRoundRect(abRects_[i], 5.0f, on ? kAccent : kPanelBorder, 1.0f);
        drawCentered(c, i == 0 ? "A" : "B", abRects_[i], kSegmentOn, on ? kHeaderBg : kTextMuted);
    }
    modalButton(c, abRects_[2], abSlot_ == 0 ? "Copy A to B" : "Copy B to A", false);
    ty = ed.maxY() - 120.0f;
    for (const auto& line : wrap(c, "Pedals: the sustain pedal is continuous (half-pedalling lets the dampers graze), CC 66 is sostenuto, "
                                    "CC 67 the soft pedal. Release velocity sets how fast the dampers land. Microtuning also follows "
                                    "MIDI Tuning Standard SysEx; the tuning is saved with the project.", rw - 36.0f, kAboutBody)) {
        c.drawText(line, ed.x + 18.0f, ty, kAboutBody, kTextMuted);
        ty -= c.lineHeight(kAboutBody) + 2.0f;
    }
}

// Keeps the live settings in the current slot and brings in the other one (a slot never used
// starts as a copy of the current sound)
void Editor::switchAb(int slot) {
    if (!engine_ || slot == abSlot_) return;
    for (uint32_t p = 0; p < kNumParams; ++p) abStore_[abSlot_][p] = engine_->getParamNormalized(p);
    abValid_[abSlot_] = true;
    if (abValid_[slot]) {
        engine_->pushUndoState(slot == 0 ? "Compare A" : "Compare B");
        for (uint32_t p = 0; p < kNumParams; ++p) setParam(p, abStore_[slot][p]);
    } else {
        abStore_[slot] = abStore_[abSlot_];
        abValid_[slot] = true;
    }
    abSlot_ = slot;
    mixing_ = false;
    forceRedraw_ = true;
}

void Editor::setCustomTuningFromY(int pitchClass, float y) {
    if (!engine_ || pitchClass < 0 || pitchClass > 11) return;
    // Start from whatever the current tuning does in C4..B4, then move the one note
    float pc[12];
    for (int k = 0; k < 12; ++k) {
        float cents = 0.0f;
        pc[k] = engine_->getTuning().centsFor(60 + k, cents) ? std::clamp(cents, -50.0f, 50.0f) : 0.0f;
    }
    pc[pitchClass] = std::round(std::clamp((y - tuneMid_) / std::max(1.0f, tuneSpan_) * 50.0f, -50.0f, 50.0f));
    engine_->getTuning().setPitchClassOffsets(pc, "Custom");
    forceRedraw_ = true;
}

bool Editor::mouseDownPlay(float x, float y) {
    if (!engine_) return false;
    if (tunePlot_.contains(x, y) && x >= tuneBarX0_) {
        const int k = static_cast<int>((x - tuneBarX0_) / tuneBarW_);
        if (k >= 0 && k < 12) {
            tuneDragPc_ = k;
            tuningError_.clear();
            setCustomTuningFromY(k, y);
            return true;
        }
    }
    auto currentIndex = [&]() {
        const std::string name = engine_->getTuning().name();
        for (size_t i = 0; i < tunings_.size(); ++i) {
            if (tunings_[i].name == name || (name == "12-TET" && tunings_[i].scl.empty())) return static_cast<int>(i);
        }
        return -1;
    };
    if (tunePrev_.contains(x, y) || tuneNext_.contains(x, y) || tuneBox_.contains(x, y)) {
        refreshTunings();
        const int cur = currentIndex();
        const int dir = tunePrev_.contains(x, y) ? -1 : 1;
        selectTuning(cur < 0 ? (dir > 0 ? 0 : static_cast<int>(tunings_.size()) - 1) : cur + dir);
        return true;
    }
    if (tuneLoad_.contains(x, y) && host_.chooseTuningFile) {
        const std::string path = host_.chooseTuningFile();
        if (path.empty()) return true;
        TuningEntry e;
        tuningError_.clear();
        if (!loadTuningFile(path, e)) { tuningError_ = "Could not read " + path; return true; }
        if (!applyTuning(engine_->getTuning(), e, &tuningError_)) { tuningError_ = e.name + ": " + tuningError_; return true; }
        // Keep a copy in the Tunings folder so it stays in the list
        try {
            namespace fs = std::filesystem;
            const fs::path dir = userTuningsDirectory();
            fs::create_directories(dir);
            const fs::path src(path);
            if (src.parent_path() != dir) {
                fs::copy_file(src, dir / src.filename(), fs::copy_options::overwrite_existing);
                fs::path kbm = src;
                kbm.replace_extension(".kbm");
                if (fs::exists(kbm)) fs::copy_file(kbm, dir / kbm.filename(), fs::copy_options::overwrite_existing);
            }
        } catch (...) {
        }
        refreshTunings();
        return true;
    }
    if (tuneFolder_.contains(x, y) && host_.openUrl) {
        const std::string dir = userTuningsDirectory();
        try { std::filesystem::create_directories(dir); } catch (...) {}
        std::string url = "file://";
        for (char ch : dir) {
            if (ch == ' ') url += "%20";
            else if (ch == '\\') url += '/';
            else url += ch;
        }
        host_.openUrl(url);
        return true;
    }
    for (int i = 0; i < 2; ++i) {
        if (abRects_[i].contains(x, y)) { switchAb(i); return true; }
    }
    if (abRects_[2].contains(x, y)) {
        const int other = 1 - abSlot_;
        for (uint32_t p = 0; p < kNumParams; ++p) abStore_[other][p] = engine_->getParamNormalized(p);
        abValid_[other] = true;
        return true;
    }
    if ((zoomPrev_.contains(x, y) || zoomNext_.contains(x, y)) && host_.requestZoom) {
        const int n = static_cast<int>(sizeof(kZoomSteps) / sizeof(kZoomSteps[0]));
        int cur = 0;
        for (int i = 0; i < n; ++i) if (std::fabs(kZoomSteps[i] - zoom_) < std::fabs(kZoomSteps[cur] - zoom_)) cur = i;
        const int next = std::clamp(cur + (zoomPrev_.contains(x, y) ? -1 : 1), 0, n - 1);
        saveEditorZoom(kZoomSteps[next]);
        host_.requestZoom(kZoomSteps[next]);
        return true;
    }
    return false;
}

} // namespace phs::gui

namespace phs {

namespace {
std::string editorSettingsPath() { return (std::filesystem::path(userDataDirectory()) / "Editor.cfg").string(); }
} // namespace

float loadEditorZoom() {
    std::ifstream in(editorSettingsPath());
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("Zoom=", 0) == 0) {
            const float z = std::strtof(line.c_str() + 5, nullptr);
            if (z >= 0.5f && z <= 3.0f) return z;
        }
    }
    return 1.0f;
}

void saveEditorZoom(float zoom) {
    try {
        std::filesystem::create_directories(userDataDirectory());
        std::ofstream out(editorSettingsPath());
        out << "Zoom=" << zoom << "\n";
    } catch (...) {
    }
}

} // namespace phs
