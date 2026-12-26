// The editor's pictures that can be dragged, the display of modulation, the help under the
// mouse and typing a value.

#include "PhsEditor.hpp"
#include "PhsHelp.hpp"
#include "PhsTheme.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>

namespace phs::gui {

namespace {
double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// The reverse of value = low * ratio^norm
float unPow(float value, float low, float ratio) { return std::log(std::max(value, 1.0e-6f) / low) / std::log(ratio); }
constexpr double kDoubleClick = 0.35;
} // namespace

// =============================================================================
// Points that can be dragged
// =============================================================================
void Editor::drawPlot(Canvas& c, const Rect& r) const {
    c.fillRoundRect(r, 5.0f, kInsetBg);
    c.strokeRoundRect(r, 5.0f, kPanelBorder, 1.0f);
}

void Editor::addPad(Canvas& c, const Rect& hit, float hx, float hy, uint32_t idX, ToNorm normX, uint32_t idY, ToNorm normY, const char* help) {
    const int index = static_cast<int>(pads_.size());
    const bool held = draggedPad_ == index;
    const bool over = held || (draggedPad_ < 0 && tip_.param == kNumParams && tip_.text == help && hit.contains(mouseX_, mouseY_));
    if (over) c.glowCircle(hx, hy, 5.0f, 8.0f, kAccent.withAlpha(0.6f));
    c.fillCircle(hx, hy, over ? 5.5f : 4.5f, held ? kTextPrimary : kAccent);
    c.strokeCircle(hx, hy, over ? 5.5f : 4.5f, kBlack.withAlpha(0.55f), 1.0f);
    pads_.push_back({hit, hx, hy, idX, idY, std::move(normX), std::move(normY), help});
}

// The nearest point among the pictures under the mouse
int Editor::padAt(float x, float y) const {
    int best = -1;
    float bestDistance = 1.0e9f;
    for (size_t i = 0; i < pads_.size(); ++i) {
        if (!pads_[i].hit.contains(x, y)) continue;
        const float dx = pads_[i].hx - x, dy = pads_[i].hy - y, d = dx * dx + dy * dy;
        if (d < bestDistance) { bestDistance = d; best = static_cast<int>(i); }
    }
    return best;
}

bool Editor::mouseDownPads(float x, float y, bool fine, double timeSec) {
    const int i = padAt(x, y);
    if (i < 0) return false;
    const Pad& p = pads_[static_cast<size_t>(i)];
    if (engine_) engine_->pushUndoState(kParamMetadata[p.idX < kNumParams ? p.idX : p.idY].name);
    const int key = 9000 + i;
    if (lastClickedKnob_ == key && timeSec - lastClickTime_ < kDoubleClick) {
        for (uint32_t id : {p.idX, p.idY}) if (id < kNumParams) setParam(id, kParamMetadata[id].defaultValue);
        lastClickTime_ = -1.0;
        return true;
    }
    lastClickTime_ = timeSec;
    lastClickedKnob_ = key;
    draggedPad_ = i;
    padFromX_ = p.hx;
    padFromY_ = p.hy;
    padMouseX_ = x;
    padMouseY_ = y;
    fineDrag_ = fine;
    return true;
}

void Editor::dragPad(float x, float y) {
    if (draggedPad_ < 0 || draggedPad_ >= static_cast<int>(pads_.size())) return;
    const Pad p = pads_[static_cast<size_t>(draggedPad_)];
    const float speed = fineDrag_ ? 0.2f : 1.0f;
    if (p.idX < kNumParams && x != padMouseX_) setParam(p.idX, std::clamp(p.normX(padFromX_ + (x - padMouseX_) * speed), 0.0f, 1.0f));
    if (p.idY < kNumParams && y != padMouseY_) setParam(p.idY, std::clamp(p.normY(padFromY_ + (y - padMouseY_) * speed), 0.0f, 1.0f));
}

// =============================================================================
// FX page
// =============================================================================
namespace {
// A frequency on a picture from 20 Hz to 20 kHz
float freqX(const Rect& r, float hz) { return r.x + r.w * std::clamp(std::log10(std::max(hz, 1.0f) / 20.0f) / 3.0f, 0.0f, 1.0f); }
float xFreq(const Rect& r, float x) { return 20.0f * std::pow(1000.0f, (x - r.x) / r.w); }

void drawFrequencyLines(Canvas& c, const Rect& r) {
    for (float hz : {100.0f, 1000.0f, 10000.0f}) {
        const float x = freqX(r, hz);
        c.fillRect({x - 0.5f, r.y + 1.0f, 1.0f, r.h - 2.0f}, kHairline.withAlpha(0.7f));
        c.drawText(hz < 1000.0f ? "100" : hz < 10000.0f ? "1k" : "10k", x + 3.0f, r.y + 1.0f, kLinkSub, kTextDim);
    }
}

// A response in dB, from -24 (bottom) to +18 (top)
template <class F>
void drawResponse(Canvas& c, const Rect& r, Color col, float width, F&& db) {
    constexpr int kPoints = 120;
    float px = 0.0f, py = 0.0f;
    for (int i = 0; i <= kPoints; ++i) {
        const float x = r.x + 1.0f + (r.w - 2.0f) * static_cast<float>(i) / kPoints;
        const float y = r.y + 2.0f + (r.h - 4.0f) * (std::clamp(db(xFreq(r, x)), -24.0f, 18.0f) + 24.0f) / 42.0f;
        if (i > 0) c.strokeLine(px, py, x, y, col, width);
        px = x;
        py = y;
    }
}
} // namespace

void Editor::drawPedalView(Canvas& c, const Rect& r) {
    drawPlot(c, r);
    const int type = stepIndex(norm(kParamPedalType), 3);
    const float amount = norm(kParamPedalAmount), tone = norm(kParamPedalTone);
    if (type == kPedalOff) {
        drawCentered(c, "No pedal", r, kAboutBody, kTextDim);
        return;
    }
    if (type == kPedalWah) {
        drawFrequencyLines(c, r);
        const float f0 = wahPedalHz(amount), k = 1.0f / (2.0f + 7.0f * tone);
        drawResponse(c, r, kAccent, 2.0f, [&](float f) {
            const float w = f / f0;
            const std::complex<float> d(1.0f - w * w, k * w);
            return 20.0f * std::log10(std::abs((std::complex<float>(0.0f, w) * 2.72f * std::sqrt(k) + 0.35f) / d) + 1.0e-5f);
        });
        const float y0 = r.y + r.h * 0.35f, y1 = r.maxY() - 12.0f;
        addPad(c, r, freqX(r, f0), y0 + (y1 - y0) * tone, kParamPedalAmount, [r](float x) { return unPow(xFreq(r, x), 380.0f, 6.0f); },
               kParamPedalTone, [y0, y1](float y) { return (y - y0) / (y1 - y0); }, "Drag sideways to rock the pedal, up for a sharper wah.");
        return;
    }
    // How the pedal bends a wave: what goes in along the picture, what comes out up it
    const bool fuzz = type == kPedalFuzz;
    const float gain = fuzz ? 3.0f * std::pow(60.0f, amount) : 1.2f * std::pow(45.0f, amount);
    const auto shape = [&](float v) {
        v *= gain * 0.25f;
        if (fuzz) { const float w = v + 0.22f; return (w >= 0.0f ? w / (0.18f + w) : w / (0.34f - w)) - 0.55f; }
        return v / std::sqrt(1.0f + v * v) + 0.04f * v * v / (1.0f + v * v);
    };
    c.fillRect({r.x + 2.0f, r.midY() - 0.5f, r.w - 4.0f, 1.0f}, kHairline);
    for (int pass = 0; pass < 2; ++pass) { // a clean wave behind, then what the pedal makes of it
        float px = 0.0f, py = 0.0f;
        for (int i = 0; i <= 120; ++i) {
            const float t = static_cast<float>(i) / 120.0f, in = std::sin(2.0f * 6.2831853f * t);
            const float x = r.x + 2.0f + (r.w - 4.0f) * t, y = r.midY() + (pass == 0 ? in * 0.6f : shape(in) * 0.8f) * (r.h * 0.5f - 5.0f);
            if (i > 0) c.strokeLine(px, py, x, y, pass == 0 ? kTextDim.withAlpha(0.6f) : kAccent, pass == 0 ? 1.0f : 2.0f);
            px = x;
            py = y;
        }
    }
    const float x0 = r.x + 10.0f, x1 = r.maxX() - 10.0f, y0 = r.y + 9.0f, y1 = r.maxY() - 9.0f;
    addPad(c, r, x0 + (x1 - x0) * tone, y0 + (y1 - y0) * amount, kParamPedalTone, [x0, x1](float x) { return (x - x0) / (x1 - x0); },
           kParamPedalAmount, [y0, y1](float y) { return (y - y0) / (y1 - y0); }, "Drag up for more drive, right for a brighter tone.");
}

void Editor::drawFilterView(Canvas& c, const Rect& r) {
    drawPlot(c, r);
    drawFrequencyLines(c, r);
    const int mode = stepIndex(norm(kParamWahMode), 3);
    const float amount = norm(kParamWahAmount), reso = norm(kParamWahReso), k = 1.0f / wahQ(reso);
    const float base = wahBaseHz(norm(kParamWahFreq)), range = 2.0f + 2.8f * amount;
    const auto response = [&](float centre, float mix) {
        return [=](float f) {
            const float w = f / centre;
            const std::complex<float> d(1.0f - w * w, k * w), low = 1.0f / d, band = std::complex<float>(0.0f, w) / d;
            const std::complex<float> wet = mode == 1 ? low * std::min(1.0f, 2.0f * std::sqrt(k)) : mode == 2 ? band * 3.0f * std::sqrt(k)
                                          : mode == 3 ? 1.0f - k * band - low : 0.7f * low + 1.1f * band;
            return 20.0f * std::log10(std::abs(1.0f + mix * (wet - 1.0f)) + 1.0e-5f);
        };
    };
    // The way the filter can go, faint, and where it is right now
    const float open = std::min(base * std::pow(2.0f, range), 18000.0f);
    c.fillRect({freqX(r, base), r.y + 1.0f, freqX(r, open) - freqX(r, base), r.h - 2.0f}, kAccent.withAlpha(0.07f));
    const bool live = amount > 0.001f && !effectOff(kParamWahAmount) && engine_;
    const float now = live ? std::clamp(engine_->getScopeSnapshot().filterHz, 20.0f, 20000.0f) : base;
    drawResponse(c, r, kAccent.withAlpha(live ? 1.0f : 0.45f), 2.0f, response(now, live ? amount : 1.0f));
    if (live) c.fillRect({freqX(r, now) - 0.5f, r.y + 2.0f, 1.0f, r.h - 4.0f}, kLearn.withAlpha(0.8f));
    const float y0 = r.y + r.h * 0.30f, y1 = r.maxY() - 10.0f;
    addPad(c, r, freqX(r, base), y0 + (y1 - y0) * reso, kParamWahFreq, [r](float x) { return std::log2(xFreq(r, x) / 60.0f) / 5.0f; },
           kParamWahReso, [y0, y1](float y) { return (y - y0) / (y1 - y0); }, "Drag sideways for Freq, up for Resonance. The shade is how far playing can sweep it.");
}

void Editor::drawPhaserView(Canvas& c, const Rect& r) {
    drawPlot(c, r);
    drawFrequencyLines(c, r);
    const float mix = norm(kParamPhaserMix), centre = phaserCenterHz(norm(kParamPhaserCenter)), depth = norm(kParamPhaserDepth);
    const float fb = phaserFeedback(norm(kParamPhaserFeedback)), half = std::pow(2.0f, 0.5f * phaserDepthOct(depth));
    const int stages = phaserStages(norm(kParamPhaserStages));
    c.fillRect({freqX(r, centre / half), r.y + 1.0f, freqX(r, centre * half) - freqX(r, centre / half), r.h - 2.0f}, kAccent.withAlpha(0.07f));
    const bool live = mix > 0.001f && !effectOff(kParamPhaserMix) && engine_;
    const auto response = [&](float at) {
        return [=](float f) {
            const float turn = 2.0f * std::atan(f / at) * static_cast<float>(stages);
            const std::complex<float> all = std::polar(1.0f, -turn), wet = all / (1.0f - 0.9f * fb * all);
            const float m = live ? 0.5f * mix : 0.5f;
            return 20.0f * std::log10(std::abs((1.0f - m) + m * wet) + 1.0e-5f);
        };
    };
    if (live) {
        const ScopeSnapshot& sc = engine_->getScopeSnapshot();
        drawResponse(c, r, kLearn.withAlpha(0.45f), 1.2f, response(std::max(20.0f, sc.phaserHz[1])));
        drawResponse(c, r, kAccent, 2.0f, response(std::max(20.0f, sc.phaserHz[0])));
    } else {
        drawResponse(c, r, kAccent.withAlpha(0.45f), 2.0f, response(centre));
    }
    const float y0 = r.y + 14.0f, y1 = r.maxY() - 10.0f;
    addPad(c, r, freqX(r, centre), y0 + (y1 - y0) * depth, kParamPhaserCenter, [r](float x) { return std::log2(xFreq(r, x) / 100.0f) / 6.0f; },
           kParamPhaserDepth, [y0, y1](float y) { return (y - y0) / (y1 - y0); }, "Drag sideways for Center, up for Depth. The shade is how far the notches travel.");
}

void Editor::drawChorusView(Canvas& c, const Rect& r) {
    drawPlot(c, r);
    // The delay of every voice over one turn of the chorus, 0 to 30 ms
    const bool tri = stepIndex(norm(kParamChorusMode), 1) == 1;
    const float delay = chorusDelayMs(norm(kParamChorusDelay)), depth = 2.0f * norm(kParamChorusDepth), rate = norm(kParamChorusRate);
    const auto yOf = [&](float ms) { return r.y + 4.0f + (r.h - 8.0f) * std::clamp(ms / 30.0f, 0.0f, 1.0f); };
    const auto at = [&](int voice, float ph) {
        if (tri) return std::max(0.5f, delay - 1.5f) + 5.0f * depth * (0.5f + 0.5f * std::sin(6.2831853f * (ph + static_cast<float>(voice) / 3.0f)));
        return delay + static_cast<float>(voice) + 4.5f * depth * (0.5f + 0.5f * (voice == 0 ? std::sin(6.2831853f * ph) : std::cos(6.2831853f * ph)));
    };
    for (float ms : {10.0f, 20.0f}) {
        c.fillRect({r.x + 1.0f, yOf(ms) - 0.5f, r.w - 2.0f, 1.0f}, kHairline.withAlpha(0.7f));
        c.drawText(ms < 15.0f ? "10 ms" : "20 ms", r.maxX() - 30.0f, yOf(ms) + 1.0f, kLinkSub, kTextDim);
    }
    const bool live = norm(kParamChorusMix) > 0.001f && !effectOff(kParamChorusMix) && engine_;
    const float now = live ? engine_->getScopeSnapshot().chorusPhase : 0.0f;
    for (int v = 0; v < (tri ? 3 : 2); ++v) {
        const Color col = (v == 0 ? kAccent : v == 1 ? kTextMuted : kTextDim).withAlpha(live ? 1.0f : 0.5f);
        float px = 0.0f, py = 0.0f;
        for (int i = 0; i <= 72; ++i) {
            const float t = static_cast<float>(i) / 72.0f, x = r.x + 2.0f + (r.w - 4.0f) * t, y = yOf(at(v, t));
            if (i > 0) c.strokeLine(px, py, x, y, col, 1.6f);
            px = x;
            py = y;
        }
        if (live) c.fillCircle(r.x + 2.0f + (r.w - 4.0f) * now, yOf(at(v, now)), 3.0f, kLearn);
    }
    const float x0 = r.x + 10.0f, x1 = r.maxX() - 10.0f;
    addPad(c, r, x0 + (x1 - x0) * rate, yOf(delay), kParamChorusRate, [x0, x1](float x) { return (x - x0) / (x1 - x0); },
           kParamChorusDelay, [r](float y) { return ((y - r.y - 4.0f) / (r.h - 8.0f) * 30.0f - 2.0f) / 18.0f; }, "Drag sideways for Rate, up for a longer Delay.");
}

// =============================================================================
// Space page
// =============================================================================
void Editor::drawMicView(Canvas& c, const Rect& r, bool enabled) {
    drawPlot(c, r);
    c.save();
    if (!enabled) c.setAlpha(0.35f);
    // The speaker from the side: the box, the cone and its dust cap
    const float cy = r.midY(), half = std::min(r.h * 0.5f - 26.0f, 84.0f), back = r.x + 12.0f, front = r.x + 40.0f;
    c.fillRect({r.x + 1.0f, cy - half - 8.0f, 9.0f, 2.0f * half + 16.0f}, kPanelBorder);
    for (float side : {-1.0f, 1.0f}) {
        c.strokeLine(back, cy + side * half * 0.22f, front, cy + side * half, kTextMuted, 2.0f);
        c.strokeLine(front, cy + side * half, front, cy + side * (half + 8.0f), kTextMuted, 2.0f);
    }
    c.strokeArc(back - 2.0f, cy, half * 0.24f, kPi * 0.42f, -kPi * 0.42f, kTextMuted, 2.0f);
    c.fillRect({front + 6.0f, cy - 0.5f, r.maxX() - front - 14.0f, 1.0f}, kHairline);
    const float x0 = front + 16.0f, x1 = r.maxX() - 24.0f;
    const float mic = norm(kParamCabMic), dist = norm(kParamCabDistance), mx = x0 + (x1 - x0) * dist, my = cy + half * 0.95f * mic;
    c.strokeLine(mx, my, front - 26.0f * (1.0f - mic) + 2.0f, my, kAccent.withAlpha(0.35f), 1.0f);
    c.strokeLine(mx + 5.0f, my, mx + 20.0f, my, kTextMuted, 4.0f);
    drawCentered(c, "centre", {r.maxX() - 46.0f, cy - 14.0f, 40.0f, 12.0f}, kLinkSub, kTextDim);
    drawCentered(c, "edge", {r.maxX() - 46.0f, cy + half - 2.0f, 40.0f, 12.0f}, kLinkSub, kTextDim);
    if (enabled) {
        addPad(c, r, mx, my, kParamCabDistance, [x0, x1](float x) { return (x - x0) / (x1 - x0); },
               kParamCabMic, [cy, half](float y) { return (y - cy) / (half * 0.95f); }, "Drag the microphone: sideways for the distance, up towards the cone's edge.");
    } else {
        c.fillCircle(mx, my, 4.5f, kTextMuted);
    }
    c.restore();
}

void Editor::drawReverbView(Canvas& c, const Rect& r) {
    drawPlot(c, r);
    // Level over time: the gap, then the ring dying away (its exact length depends on the type)
    const float mix = norm(kParamReverbMix), decay = norm(kParamReverbDecay), gap = norm(kParamReverbPreDelay);
    const float x0 = r.x + 8.0f, gapW = r.w * 0.22f, xs = x0 + gapW * gap, y0 = r.y + 5.0f, h = r.h - 14.0f, top = y0 + h * std::sqrt(mix);
    const float tail0 = r.w * 0.16f, tailW = r.w - gapW - 16.0f - tail0, xe = xs + tail0 + tailW * decay;
    const Color col = kAccent.withAlpha(effectOff(kParamReverbMix) ? 0.4f : 1.0f);
    float px = xs, py = top;
    for (int i = 1; i <= 48; ++i) {
        const float t = static_cast<float>(i) / 48.0f, x = xs + (xe - xs) * t, y = y0 + (top - y0) * std::exp(-4.5f * t);
        c.fillRect({px, y0, x - px + 0.3f, std::max(0.0f, y - y0)}, col.withAlpha(0.16f));
        c.strokeLine(px, py, x, y, col, 1.8f);
        px = x;
        py = y;
    }
    c.strokeLine(xs, y0, xs, top, col, 1.8f);
    addPad(c, r, xs, top, kParamReverbPreDelay, [x0, gapW](float x) { return (x - x0) / gapW; },
           kParamReverbMix, [y0, h](float y) { const float v = std::max(0.0f, (y - y0) / h); return v * v; }, "Drag sideways for Pre-Delay, up for Mix.");
    addPad(c, r, xe, y0 + (top - y0) * 0.011f, kParamReverbDecay, [xs, tail0, tailW](float x) { return (x - xs - tail0) / tailW; },
           kNumParams, {}, "Drag sideways for Decay.");
}

void Editor::drawEchoView(Canvas& c, const Rect& r) {
    drawPlot(c, r);
    const float mix = norm(kParamDelayMix), fb = norm(kParamDelayFeedback);
    const bool synced = stepIndex(norm(kParamEchoSync), 7) != 0;
    // The note, then its echoes, over two seconds
    const float time = delayTimeSec(norm(kParamDelayTime));
    const float x0 = r.x + 10.0f, w = r.w - 20.0f, y0 = r.y + 5.0f, h = r.h - 14.0f, perSecond = w / 2.0f;
    const Color col = kAccent.withAlpha(effectOff(kParamDelayMix) ? 0.4f : 1.0f);
    c.strokeLine(x0, y0, x0, y0 + h, kTextMuted, 2.0f);
    float level = std::sqrt(mix);
    for (int i = 1; i <= 50; ++i) {
        const float x = x0 + perSecond * time * static_cast<float>(i);
        if (x > r.maxX() - 6.0f || level < 0.01f) break;
        c.strokeLine(x, y0, x, y0 + h * level, col.withAlpha(col.a * (i == 1 ? 1.0f : 0.65f)), 2.0f);
        level *= std::sqrt(fb * 0.95f);
    }
    if (synced) drawCentered(c, "tempo sets the time", {r.x, r.maxY() - 15.0f, r.w, 12.0f}, kLinkSub, kTextDim);
    const float hx = x0 + perSecond * time, first = std::sqrt(mix);
    addPad(c, r, hx, y0 + h * first, synced ? kNumParams : static_cast<uint32_t>(kParamDelayTime),
           [x0, perSecond](float x) { return unPow((x - x0) / perSecond, 0.04f, 25.0f); },
           kParamDelayMix, [y0, h](float y) { const float v = std::max(0.0f, (y - y0) / h); return v * v; }, "Drag sideways for Time, up for Mix.");
    if (mix > 0.02f && hx + perSecond * time < r.maxX() - 4.0f)
        addPad(c, r, hx + perSecond * time, y0 + h * first * std::sqrt(fb * 0.95f), kNumParams, {},
               kParamDelayFeedback, [y0, h, first](float y) { const float v = std::max(0.0f, (y - y0) / (h * first)); return v * v / 0.95f; }, "Drag up for more Repeats.");
}

// =============================================================================
// Modulation
// =============================================================================
void Editor::readModulation() {
    std::fill(std::begin(modOn_), std::end(modOn_), false);
    if (!engine_) return;
    const ScopeSnapshot& sc = engine_->getScopeSnapshot();
    const float scale = easyModScale(norm(kParamEasyMod));
    for (int i = 0; i < kNumModSlots; ++i) {
        const uint32_t base = kFirstModSlotParam + static_cast<uint32_t>(i) * 3;
        const int source = stepIndex(norm(base), kNumModSources - 1);
        const uint32_t target = modDestParam(norm(base + 1));
        const float amount = modAmount(norm(base + 2)) * scale;
        if (source == kSrcNone || target >= kNumParams || std::fabs(amount) < 0.002f) continue;
        if (!modOn_[target]) modDelta_[target] = modUp_[target] = modDown_[target] = 0.0f;
        modOn_[target] = true;
        modDelta_[target] += sc.slotMod[i];
        const bool bothWays = source == kSrcLfo1 || source == kSrcLfo2 || source == kSrcRandom;
        if (bothWays || amount > 0.0f) modUp_[target] += std::fabs(amount);
        if (bothWays || amount < 0.0f) modDown_[target] += std::fabs(amount);
    }
}

// How a knob looks beyond its own setting: the place of its modulation, and the mouse on it
int Editor::knobLook(uint32_t id) const {
    const int place = modOn_[id] ? 1000 + static_cast<int>(std::lround(std::clamp(effParams_[id] + modDelta_[id], 0.0f, 1.0f) * 200.0f)) : 0;
    return place * 2 + (tip_.param == id ? 1 : 0);
}

std::string Editor::modulationText(uint32_t id) const {
    std::string out;
    for (int i = 0; i < kNumModSlots; ++i) {
        const uint32_t base = kFirstModSlotParam + static_cast<uint32_t>(i) * 3;
        const int source = stepIndex(norm(base), kNumModSources - 1);
        if (source == kSrcNone || modDestParam(norm(base + 1)) != id) continue;
        char b[64];
        std::snprintf(b, sizeof(b), "%s%s %+.0f%%", out.empty() ? "Moved by " : ", ", kModSourceNames[source], modAmount(norm(base + 2)) * 100.0f);
        out += b;
    }
    return out;
}

void Editor::assignModulation(uint32_t id, int source) {
    int target = -1, slot = -1;
    for (int i = 1; i < kNumModDests; ++i) if (kModDestParam[i] == id) target = i;
    for (int i = kNumModSlots - 1; i >= 0; --i) if (stepIndex(norm(kFirstModSlotParam + static_cast<uint32_t>(i) * 3), kNumModSources - 1) == kSrcNone) slot = i;
    if (target < 0 || slot < 0) return;
    if (engine_) engine_->pushUndoState("Modulation");
    const uint32_t base = kFirstModSlotParam + static_cast<uint32_t>(slot) * 3;
    setParam(base + 1, static_cast<float>(target) / static_cast<float>(kNumModDests - 1));
    setParam(base + 2, 0.625f); // +25%
    setParam(base, static_cast<float>(source) / static_cast<float>(kNumModSources - 1));
}

void Editor::removeModulation(uint32_t id) {
    if (engine_) engine_->pushUndoState("Modulation");
    for (int i = 0; i < kNumModSlots; ++i) {
        const uint32_t base = kFirstModSlotParam + static_cast<uint32_t>(i) * 3;
        if (modDestParam(norm(base + 1)) == id && norm(base) > 0.0f) setParam(base, 0.0f);
    }
}

// =============================================================================
// Help under the mouse
// =============================================================================
bool Editor::tipAt(float x, float y, Tip& out) const {
    const auto of = [&](uint32_t id, const Rect& r, bool knob) {
        out = {r, kParamMetadata[id].name, helpFor(id), id};
        const std::string moved = modulationText(id);
        if (!moved.empty()) out.text += "\n" + moved;
        if (knob) out.text += "\nClick the value to type. Right-click for more.";
        return true;
    };
    for (const auto& k : easyKnobs_) if (k.rect.contains(x, y)) return of(k.paramId, k.rect, true);
    const struct { const Rect& r; const char* title; const char* text; } places[] = {
        {undoBtn_, "Undo", "Takes back the last change."}, {redoBtn_, "Redo", "Brings the change back."},
        {midiBtn_, "MIDI learn", "Click, then turn a knob here and one on your controller."},
        {aboutBtn_, "About", "Version, credits and links."}, {presetBox_, "Presets", "Opens the browser. Type there to search."},
        {pedal_, "Sustain", "The sustain pedal. Click to hold or let go."},
        {pitchWheel_, "Pitch", "Drag to bend. It springs back when you let go."}, {modWheel_, "Modulation", "Adds tremolo, and moves what the Mod page points it at."}};
    for (const auto& p : places) if (p.r.contains(x, y)) { out = {p.r, p.title, p.text, kNumParams}; return true; }
    static const char* about[kNumKinds] = {
        "Tines struck by hammers, in front of magnetic pickups. Mk I, Mk II, Mk V, each with or without the Dyno-My-Piano rebuild.",
        "The 200A: steel reeds between charged plates, its own amplifier and vibrato.",
        "Strings struck by rubber tangents, with two pickups and the filter rockers.",
        "Short strings, leather hammers and piezo pickups: the touring grand of the late seventies.",
        "Reeds pulled by sticky pads.",
        "Put one together: a tine or a reed, on either pickup, into either amplifier."};
    for (int i = 0; i < kNumKinds; ++i)
        if (instrumentTiles_[i].contains(x, y)) { out = {instrumentTiles_[i], kKindNames[i], std::string(about[i]) + "\nChanges the instrument and its amplifier. Knobs and effects stay.", kNumParams}; return true; }
    if (saveBtn_.contains(x, y)) { out = {saveBtn_, "Save", "Keeps the sound as one of your own presets.", kNumParams}; return true; }
    for (const auto& t : page_ == kPageSound ? panelToggles_ : toggles_) if (t.rect.contains(x, y)) return of(t.paramId, t.rect, false);
    if (page_ == kPageSound) {
        for (const auto& ch : choices_) if (ch.rect.contains(x, y)) return of(ch.param, ch.rect, false);
        for (const auto& p : panels_) if (p.page != 0 && p.title.contains(x, y)) { out = {p.title, "More", "Opens the page with all of this effect's settings.", kNumParams}; return true; }
        if (noteView_.contains(x, y)) { out = {noteView_, "One note", "Middle C of the instrument as you have set it, before pedals, amplifier and effects.", kNumParams}; return true; }
        for (const auto& k : knobs_) if (k.rect.contains(x, y)) return of(k.paramId, k.rect, true);
        return false;
    }
    for (const auto& s : modSteppers_) if (s.rect.contains(x, y)) return of(s.paramId, s.rect, false);
    for (const auto& s : modSliders_) if (s.rect.contains(x, y)) return of(s.paramId, s.rect, true);
    for (const auto& k : modKnobs_) if (k.rect.contains(x, y)) return of(k.paramId, k.rect, true);
    const int pad = padAt(x, y);
    if (pad >= 0) {
        const Pad& p = pads_[static_cast<size_t>(pad)];
        out = {{p.hx - 7.0f, p.hy - 7.0f, 14.0f, 14.0f}, "Picture", p.help, kNumParams};
        return true;
    }
    return false;
}

void Editor::hideTip() {
    if (tipShown_) forceRedraw_ = true;
    tipShown_ = tipReady_ = false;
}

void Editor::mouseMove(float x, float y) {
    mouseX_ = x;
    mouseY_ = y;
    if (menuOpen_ || listOpen_) { forceRedraw_ = true; return; } // the line under the mouse lights up
    Tip t;
    const bool any = !browserOpen_ && !saveOpen_ && !aboutOpen_ && typingParam_ == kNumParams && tipAt(x, y, t);
    if (any && t.param == tip_.param && t.text == tip_.text) {
        if (tipReady_ && !tipShown_) tipSince_ = nowSeconds(); // wait for the mouse to rest
        return;
    }
    if (tip_.param == kNumParams && !tip_.text.empty() && page_ != kPageSound) forceRedraw_ = true; // a point stops glowing
    hideTip();
    tip_ = any ? t : Tip{};
    if (any && t.param == kNumParams) forceRedraw_ = true;
    tipReady_ = any;
    tipSince_ = nowSeconds();
}

void Editor::mouseLeave() {
    mouseX_ = mouseY_ = -1.0f;
    if (menuOpen_ || listOpen_ || !tip_.text.empty()) forceRedraw_ = true;
    hideTip();
    tip_ = {};
}

void Editor::drawTip(Canvas& c) {
    if (!tipShown_ || tip_.text.empty()) return;
    std::string title = tip_.title;
    if (tip_.param < kNumParams) title += "   " + valueText(tip_.param, norm(tip_.param), stages());
    const auto lines = wrap(c, tip_.text, 236.0f, kAboutBody);
    const float lineH = c.lineHeight(kAboutBody) + 1.0f;
    float w = c.textWidth(title, kAboutHead);
    for (const auto& l : lines) w = std::max(w, c.textWidth(l, kAboutBody));
    Rect r{0.0f, 0.0f, w + 24.0f, 30.0f + lineH * static_cast<float>(lines.size()) + 4.0f};
    r.x = std::clamp(tip_.anchor.midX() - r.w * 0.5f, 8.0f, kEditorWidth - r.w - 8.0f);
    r.y = tip_.anchor.y - r.h - 6.0f;
    if (r.y < 8.0f) r.y = std::min(tip_.anchor.maxY() + 6.0f, kEditorHeight - r.h - 8.0f);
    c.shadowRoundRect(r, 7.0f, 10.0f, -4.0f, kBlack.withAlpha(0.65f));
    c.fillRoundRect(r, 7.0f, kPanelTop);
    c.strokeRoundRect(r, 7.0f, kTextDim.withAlpha(0.6f), 1.0f);
    c.drawText(title, r.x + 12.0f, r.maxY() - 23.0f, kAboutHead, kTextPrimary);
    float y = r.maxY() - 27.0f - lineH;
    for (const auto& l : lines) {
        c.drawText(l, r.x + 12.0f, y, kAboutBody, kTextMuted);
        y -= lineH;
    }
}

// =============================================================================
// Typing a value
// =============================================================================
Rect Editor::valueRect(uint32_t id) const {
    const auto within = [&](const std::vector<Knob>& list) -> const Knob* {
        for (const auto& k : list) if (k.paramId == id) return &k;
        return nullptr;
    };
    const Knob* k = within(easyKnobs_);
    if (!k) k = within(page_ == kPageSound ? knobs_ : modKnobs_);
    if (k) return {k->rect.midX() - 34.0f, k->rect.y - 3.0f, 68.0f, 20.0f};
    if (page_ != kPageSound) for (const auto& s : modSliders_) if (s.paramId == id) return {s.rect.maxX() - 58.0f, s.rect.midY() - 10.0f, 62.0f, 20.0f};
    return {0.0f, 0.0f, 0.0f, 0.0f};
}

void Editor::startTyping(uint32_t id, const Rect& where) {
    if (id >= kNumParams || where.w <= 0.0f || knobInactive(id, stages())) return;
    typingParam_ = id;
    typingRect_ = where;
    typingText_ = valueText(id, norm(id), stages());
    typingFresh_ = true; // the first key replaces the old value
    hideTip();
    forceRedraw_ = true;
}

// Some knobs show another unit with another instrument: those are found by what they would show
bool Editor::parseValue(uint32_t id, const std::string& text, float& out) const {
    const Stages s = stages();
    char plain[64];
    formatParamDisplay(id, 0.37f, plain, sizeof(plain));
    if (valueText(id, 0.37f, s) == plain) return parseParamText(id, text.c_str(), out);
    double wanted = 0.0, best = 1.0e30;
    if (!readDisplayNumber(text.c_str(), wanted)) return false;
    for (int i = 0; i <= 2000; ++i) {
        double shown = 0.0;
        const float n = static_cast<float>(i) / 2000.0f;
        if (!readDisplayNumber(valueText(id, n, s).c_str(), shown)) continue;
        if (std::fabs(shown - wanted) < best) { best = std::fabs(shown - wanted); out = n; }
    }
    return best < 1.0e29;
}

void Editor::finishTyping(bool keep) {
    const uint32_t id = typingParam_;
    typingParam_ = kNumParams;
    forceRedraw_ = true;
    float v = 0.0f;
    if (!keep || typingFresh_ || id >= kNumParams || !parseValue(id, typingText_, v)) return;
    if (engine_) engine_->pushUndoState(kParamMetadata[id].name);
    setParam(id, std::clamp(v, 0.0f, 1.0f));
}

void Editor::drawTyping(Canvas& c) {
    if (typingParam_ >= kNumParams) return;
    c.fillRoundRect(typingRect_, 4.0f, kInsetBg);
    c.strokeRoundRect(typingRect_, 4.0f, kAccent, 1.0f);
    const std::string shown = typingText_.empty() ? " " : typingText_;
    const float w = c.textWidth(shown, kKnobValue);
    if (typingFresh_) c.fillRoundRect({typingRect_.midX() - w * 0.5f - 3.0f, typingRect_.y + 3.0f, w + 6.0f, typingRect_.h - 6.0f}, 2.0f, kAccent.withAlpha(0.30f));
    drawCentered(c, shown, typingRect_, kKnobValue, kTextPrimary);
    if (!typingFresh_) c.fillRect({typingRect_.midX() + (typingText_.empty() ? 0.0f : w * 0.5f) + 1.0f, typingRect_.y + 4.0f, 1.0f, typingRect_.h - 8.0f}, kAccent);
}

// The wheels beside the keyboard send what a real one would
void Editor::setWheel(int wheel, float y) {
    const Rect& r = wheel == 0 ? pitchWheel_ : modWheel_;
    const float v = std::clamp((y - r.y - 21.0f) / (r.h - 28.0f), 0.0f, 1.0f);
    if (wheel == 0) {
        const int bend = std::clamp(static_cast<int>(std::lround(v * 16383.0f)), 0, 16383);
        sendMidi(0xE0, static_cast<uint8_t>(bend & 127), static_cast<uint8_t>(bend >> 7));
    } else {
        sendMidi(0xB0, 1, static_cast<uint8_t>(std::lround(v * 127.0f)));
    }
}

// One undo step for each turn of the mouse wheel over a control, not one for every click of it
void Editor::noteScroll(uint32_t id) {
    const double now = nowSeconds();
    if (engine_ && (id != scrolled_ || now - scrolledAt_ > 0.8)) engine_->pushUndoState(kParamMetadata[id].name);
    scrolled_ = id;
    scrolledAt_ = now;
}

} // namespace phs::gui
