#pragma once

// A stomp box in front of the amp: overdrive, fuzz, or a wah worked by hand (or by a pedal).
// The two distortions run 4x oversampled.

#include "PhsParameters.hpp"
#include "wurli/WurliAmp.hpp"
#include <algorithm>
#include <cmath>

namespace phs {

class StompBox {
public:
    void prepare(float fs) {
        fs_ = fs;
        reset();
    }
    void reset() {
        outer_.reset();
        inner_.reset();
        low_ = dc_ = dcIn_ = tone_ = wahLow_ = wahBand_ = 0.0f;
        amountNow_ = toneNow_ = -1.0f;
    }

    float process(float x, int type, float amount, float tone, float level) {
        if (type != type_) { reset(); type_ = type; }
        if (amount != amountNow_ || tone != toneNow_) design(amount, tone);
        float y;
        if (type == kPedalWah) {
            // Resonant band-pass over a little of the dry sound, as the inductor wahs do
            const float v3 = x - wahLow_, v1 = a1_ * wahBand_ + g_ * a1_ * v3, v2 = wahLow_ + g_ * v1;
            wahBand_ = 2.0f * v1 - wahBand_;
            wahLow_ = 2.0f * v2 - wahLow_;
            y = 1.7f * v1 * std::sqrt(k_) * 1.6f + 0.35f * v2;
        } else {
            // The mid push: only what lies above the corner reaches the clipping stage in full
            low_ += lowCoef_ * (x - low_);
            const float bright = type == kPedalFuzz ? x - 0.4f * low_ : x - 0.85f * low_;
            double u0, u1, v0, v1;
            outer_.upsample(static_cast<double>(bright * gain_), u0, u1);
            inner_.upsample(u0, v0, v1);
            const double a = inner_.downsample(shape(static_cast<float>(v0)), shape(static_cast<float>(v1)));
            inner_.upsample(u1, v0, v1);
            const double b = inner_.downsample(shape(static_cast<float>(v0)), shape(static_cast<float>(v1)));
            const float clipped = static_cast<float>(outer_.downsample(a, b));
            const float noDc = clipped - dcIn_ + 0.9985f * dc_;
            dcIn_ = clipped;
            dc_ = noDc;
            y = noDc * trim_ + (type == kPedalFuzz ? 0.0f : 0.55f * low_);
            tone_ += toneCoef_ * (y - tone_);
            y = tone_;
        }
        return y * pedalLevelGain(level);
    }

private:
    float shape(float v) const {
        if (type_ == kPedalFuzz) {
            // Two transistors with little headroom: lopsided and close to square
            const float w = v + 0.22f;
            return (w >= 0.0f ? w / (0.18f + w) : w / (0.34f - w)) - 0.55f;
        }
        return v / std::sqrt(1.0f + v * v) + 0.04f * v * v / (1.0f + v * v);
    }
    void design(float amount, float tone) {
        amountNow_ = amount;
        toneNow_ = tone;
        if (type_ == kPedalWah) {
            const float f = std::min(wahPedalHz(amount), 0.4f * fs_);
            g_ = std::tan(3.14159265f * f / fs_);
            k_ = 1.0f / (2.0f + 7.0f * tone);
            a1_ = 1.0f / (1.0f + g_ * (g_ + k_));
            return;
        }
        const bool fuzz = type_ == kPedalFuzz;
        gain_ = fuzz ? 3.0f * std::pow(60.0f, amount) : 1.2f * std::pow(45.0f, amount);
        trim_ = fuzz ? 0.17f - 0.04f * amount : 0.44f - 0.24f * std::sqrt(amount);
        lowCoef_ = 1.0f - std::exp(-6.2831853f * (fuzz ? 90.0f : 650.0f) / fs_);
        toneCoef_ = 1.0f - std::exp(-6.2831853f * std::min(700.0f * std::pow(14.0f, tone), 0.45f * fs_) / fs_);
    }

    wurli::Oversampler outer_, inner_;
    int type_ = 0;
    float fs_ = 48000.0f, gain_ = 1.0f, trim_ = 1.0f, lowCoef_ = 0.1f, toneCoef_ = 0.5f;
    float low_ = 0.0f, dc_ = 0.0f, dcIn_ = 0.0f, tone_ = 0.0f, wahLow_ = 0.0f, wahBand_ = 0.0f;
    float g_ = 0.1f, k_ = 0.5f, a1_ = 1.0f, amountNow_ = -1.0f, toneNow_ = -1.0f;
};

} // namespace phs
