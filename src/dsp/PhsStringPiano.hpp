#pragma once

// The keyboards that are neither tines nor Wurlitzer reeds: Clavinet, electric grand and Pianet.
// Each note is a bank of damped modes driven by the key's own action:
//
//   Clavinet        a rubber tangent hits the string and becomes its end, so every partial starts
//                   at once; two magnetic pickups, in or out of phase, then the rocker filters.
//   Electric grand  a leather hammer strikes one or two short, stiff strings near one end; piezo
//                   pickups sit under the bridge.
//   Pianet          a sticky pad pulls a reed aside and lets it go; the pickup's curve makes most
//                   of the overtones.
//
// Everything linear after the string (pickup position, rocker filters, bridge) is folded into the
// weight of each mode, so it costs nothing while the note sounds.

#include "PhsParameters.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace phs {

struct StringSettings {
    float hardness = 0.5f, decay = 0.65f, bright = 0.55f, detune = 0.55f, cushion = 0.35f, strike = 0.3f, mute = 0.0f;
    float material = 0.0f;
    int pickups = 0;     // clavPickupNames
    int rocker = 0;      // clavToneNames
    float decayMul = 1.0f;
};

class StringBank {
public:
    static constexpr int kMaxModes = 64;

    void reset() {
        re_.fill(0.0f);
        im_.fill(0.0f);
        count_ = 0;
        pulseLeft_ = 0;
        energy_ = 0.0f;
    }

    // keepState: the string is still moving and is hit again
    void noteOn(int instrument, int note, float f0, float velocity, float fs, const StringSettings& s, bool keepState) {
        if (!keepState || instrument != instrument_) reset();
        instrument_ = instrument;
        fs_ = fs;
        note_ = note;
        settings_ = s;
        velocity_ = velocity;
        design(f0);
        clock_ = 0;
        if (!keepState) weight_ = target_;
        // The blow: a raised-cosine push. Soft playing and soft hammers stay longer on the string
        const float key = std::clamp((static_cast<float>(note) - 28.0f) / 72.0f, 0.0f, 1.0f);
        float ms = 1.0f;
        if (instrument == kInstClavinet) ms = 0.62f * std::pow(0.30f, 0.75f * velocity + 0.5f * (s.hardness - 0.48f)) * (1.0f - 0.35f * key);
        else if (instrument == kInstGrand) ms = 2.6f * std::pow(0.28f, 0.60f * velocity + 0.9f * (s.hardness - 0.48f)) * std::pow(0.30f, key);
        pulseLength_ = std::max(2, static_cast<int>(ms * 0.001f * fs));
        if (instrument == kInstPianet) {
            // Let go from rest: the displacement appears at once and swings back
            const float pull = 0.35f + 0.65f * velocity;
            for (int k = 0; k < count_; ++k) re_[k] += drive_[k] * pull * (k == 0 ? 1.0f : 0.4f + 0.6f * velocity);
            pulseLeft_ = 0;
        } else {
            pulseLeft_ = pulseLength_;
        }
        pulseGain_ = 2.0f / static_cast<float>(pulseLength_) * velocity;
        attack_ = instrument == kInstPianet ? 0.0f : 1.0f;
        attackStep_ = 1.0f / std::max(1.0f, 0.0012f * fs);
    }

    // The tangent leaves a Clavinet string, or a pad lands back on a Pianet reed: a small knock
    void release(float velocity) {
        if (instrument_ != kInstClavinet) return;
        pulseLength_ = pulseLeft_ = std::max(2, static_cast<int>(0.0009f * fs_));
        pulseGain_ = -0.35f / static_cast<float>(pulseLength_) * (0.4f + 0.6f * velocity);
    }

    // Bends only move the frequencies: cheap enough to follow a finger
    void setFrequency(float f0) {
        const float ratio = f0 / designedAt_;
        for (int k = 0; k < designed_; ++k) {
            const float f = freq_[k] * ratio;
            const float w = 6.2831853f * f / fs_, r = f < 0.47f * fs_ ? radius_[k] : 0.0f;
            cos_[k] = r * std::cos(w);
            sin_[k] = r * std::sin(w);
        }
    }
    void setSettings(const StringSettings& s, float f0) { settings_ = s; design(f0); }

    // damping: extra decay in 1/s, the same for every mode (the damper felt)
    float process(float damping) {
        float push = 0.0f;
        if (pulseLeft_ > 0) {
            const float at = static_cast<float>(pulseLength_ - pulseLeft_) + 0.5f;
            push = pulseGain_ * (0.5f - 0.5f * std::cos(6.2831853f * at / static_cast<float>(pulseLength_)));
            --pulseLeft_;
        }
        if (damping != dampingNow_) {
            dampingNow_ = damping;
            dampGain_ = std::exp(-damping / fs_);
        }
        const float g = dampGain_;
        float sum = 0.0f;
        const int n = count_;
        float* re = re_.data();
        float* im = im_.data();
        for (int k = 0; k < n; ++k) {
            const float r = re[k] + drive_[k] * push, i = im[k];
            re[k] = g * (cos_[k] * r - sin_[k] * i);
            im[k] = g * (sin_[k] * r + cos_[k] * i);
            weight_[k] += 0.004f * (target_[k] - weight_[k]); // knobs glide
            sum += weight_[k] * re[k];
        }
        if ((++clock_ & 255) == 0) trim();
        if (instrument_ == kInstPianet) {
            attack_ = std::min(1.0f, attack_ + attackStep_);
            // The reed swings past the tip of the magnet, which sits off to one side: loud notes run over
            // the top of the field and fold, soft ones stay on its slope and are nearly pure
            const float d = (1.8f * sum - 0.42f) * pickupSharp_;
            return attack_ * 0.66f * (1.0f / (1.0f + d * d) - pickupRest_);
        }
        return sum;
    }

    float energy() const { return energy_; }
    bool isSilent() const { return pulseLeft_ == 0 && clock_ > 1024 && energy_ < 1.0e-9f; }

    // Damper speed in 1/s for a released key
    float damperRate() const {
        const float soft = std::pow(2.0f, (0.35f - settings_.cushion) * 2.0f);
        switch (instrument_) {
            case kInstClavinet: return 95.0f * soft;
            case kInstGrand: return note_ >= 92 ? 0.0f : (38.0f + 0.5f * static_cast<float>(note_)) * soft; // the top strings have no dampers
            default: return 60.0f * soft;
        }
    }

private:
    static float shelf(float f, float at, float gainDb) {
        const float r = f / at, w = r * r / (1.0f + r * r);
        return std::pow(10.0f, gainDb * w * 0.05f);
    }
    static float bell(float f, float at, float width, float gainDb) {
        const float o = std::log2(std::max(1.0f, f) / at) / width;
        return std::pow(10.0f, gainDb * std::exp(-o * o) * 0.05f);
    }
    static float highpass(float f, float at) { const float r = f / at; return r / std::sqrt(1.0f + r * r); }
    static float lowpass(float f, float at) { const float r = f / at; return 1.0f / std::sqrt(1.0f + r * r); }

    void design(float f0) {
        f0 = std::max(5.0f, f0);
        const StringSettings& s = settings_;
        const float key = std::clamp((static_cast<float>(note_) - 28.0f) / 72.0f, 0.0f, 1.0f);
        const float slow = std::pow(2.0f, (s.decay - 0.65f) * 4.0f) * s.decayMul * materialDecayMul(s.material);
        const float stretch = materialBellStretch(s.material);
        const float air = (s.bright - 0.55f) * 2.0f; // -1.1 .. 0.9
        int n = 0;
        const auto add = [&](float f, float t60, float drive, float weight) {
            if (n >= kMaxModes || f >= 0.45f * fs_ || f < 5.0f) return false;
            const float w = 6.2831853f * f / fs_, r = std::exp(-6.9078f / (std::max(0.004f, t60) * fs_));
            cos_[n] = r * std::cos(w);
            sin_[n] = r * std::sin(w);
            drive_[n] = drive;
            target_[n] = weight;
            freq_[n] = f;
            radius_[n] = r;
            ++n;
            return true;
        };
        if (instrument_ == kInstClavinet) {
            const float stiff = (0.9e-5f + 9.0e-5f * key * key) * stretch * stretch;
            const float ring = (7.5f * std::pow(0.16f, key)) * slow;
            const float neck = 0.235f, bridge = 0.085f;
            for (int k = 1; k <= kMaxModes; ++k) {
                const float kf = static_cast<float>(k), f = f0 * kf * std::sqrt(1.0f + stiff * kf * kf) / std::sqrt(1.0f + stiff);
                float t60 = ring / (1.0f + 0.055f * kf + 0.0016f * kf * kf);
                t60 /= 1.0f + s.mute * s.mute * (18.0f + 9.0f * kf); // the mute slider presses felt on the strings
                const float a = std::sin(3.14159265f * kf * neck), b = std::sin(3.14159265f * kf * bridge);
                float w = s.pickups == 0 ? a : s.pickups == 1 ? 1.35f * b : s.pickups == 2 ? 0.75f * (a + b) : 0.95f * (a - b);
                switch (s.rocker) {
                    case 1: w *= 1.9f * highpass(f, 2600.0f) * highpass(f, 700.0f); break;           // Brilliant
                    case 2: w *= 1.35f * highpass(f, 900.0f); break;                                  // Treble
                    case 3: w *= 1.15f * highpass(f, 180.0f) * lowpass(f, 2100.0f); break;            // Medium
                    case 4: w *= 1.1f * lowpass(f, 750.0f) * lowpass(f, 2600.0f); break;              // Soft
                    default: break;
                }
                w *= lowpass(f, 7200.0f) * bell(f, 3300.0f, 0.9f, 3.0f) * shelf(f, 1800.0f, 9.0f * air);
                if (!add(f, t60, 1.0f, 0.42f * w)) break;
            }
        } else if (instrument_ == kInstGrand) {
            // Short strings: far stiffer than a grand's, most of all at both ends
            const float stiff = (3.4e-4f * std::pow(2.0f, (key - 0.28f) * (key < 0.28f ? -2.2f : 6.4f))) * stretch * stretch;
            const float ring = 14.0f * std::pow(0.11f, key) * slow;
            const float strike = 0.085f + 0.13f * s.strike;
            const bool pair = note_ >= 45;
            const float mistuned = (0.15f + 2.4f * s.detune * s.detune) * 0.00057779f; // cents between the two strings, as a ratio
            for (int k = 1; k <= kMaxModes; ++k) {
                const float kf = static_cast<float>(k), f = f0 * kf * std::sqrt((1.0f + stiff * kf * kf) / (1.0f + stiff));
                float t60 = ring / (1.0f + 0.030f * kf + 0.0055f * kf * kf);
                t60 /= 1.0f + s.mute * s.mute * (10.0f + 5.0f * kf);
                const float shape = std::sin(3.14159265f * kf * strike);
                const float w = 1.15f * highpass(f, 95.0f) * bell(f, 480.0f, 0.9f, -4.5f) * bell(f, 2300.0f, 1.1f, 6.0f) * lowpass(f, 6500.0f)
                              * shelf(f, 1500.0f, 10.0f * air) / std::pow(kf, 0.22f);
                if (pair) {
                    if (!add(f * (1.0f - 0.5f * mistuned), t60, shape, 0.68f * w)) break;
                    if (!add(f * (1.0f + 0.5f * mistuned), t60 * 2.3f, shape, 0.32f * w)) break; // the pair's slower second decay
                } else if (!add(f, t60 * 1.3f, shape, w)) {
                    break;
                }
            }
        } else {
            pickupSharp_ = 1.9f * std::exp2(0.9f * air);
            pickupRest_ = 1.0f / (1.0f + 0.42f * 0.42f * pickupSharp_ * pickupSharp_);
            const float ring = 5.2f * std::pow(0.20f, key) * slow / (1.0f + 30.0f * s.mute * s.mute);
            add(f0, ring, 0.50f, 1.0f);
            add(f0 * 6.27f * stretch, ring * 0.10f, 0.050f * std::exp2(2.2f * air), 1.0f);
            add(f0 * 17.55f * stretch, ring * 0.03f, 0.018f * std::exp2(2.2f * air), 1.0f);
        }
        for (int k = n; k < count_; ++k) re_[k] = im_[k] = 0.0f;
        designed_ = n;
        count_ = n;
        designedAt_ = f0;
    }

    // The highest modes die first; leave them out once they are gone
    void trim() {
        float e = 0.0f;
        for (int k = 0; k < count_; ++k) e += re_[k] * re_[k] + im_[k] * im_[k];
        energy_ = e;
        if (pulseLeft_ > 0) return;
        while (count_ > 1 && re_[count_ - 1] * re_[count_ - 1] + im_[count_ - 1] * im_[count_ - 1] < 1.0e-14f) --count_;
    }

    int instrument_ = 0, note_ = 60, count_ = 0, designed_ = 0;
    int pulseLength_ = 1, pulseLeft_ = 0;
    uint32_t clock_ = 0;
    float fs_ = 48000.0f, velocity_ = 0.0f, pulseGain_ = 0.0f, energy_ = 0.0f, attack_ = 1.0f, attackStep_ = 0.01f;
    float dampingNow_ = 0.0f, dampGain_ = 1.0f;
    StringSettings settings_;
    alignas(32) std::array<float, kMaxModes> re_{}, im_{}, cos_{}, sin_{}, drive_{}, weight_{}, target_{}, freq_{}, radius_{};
    float designedAt_ = 440.0f, pickupSharp_ = 1.9f, pickupRest_ = 0.6f;
};

} // namespace phs
