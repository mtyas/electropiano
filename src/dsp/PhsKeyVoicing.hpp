#pragma once

// Per-key voicing: what a technician sets on each key of a real instrument. The editor writes it,
// the audio thread reads it when a note starts. Saved with the project.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace phs {

enum KeyField { kKeyLevel = 0, kKeyTune, kKeyDecay, kKeyTone, kNumKeyFields };

struct KeyValues {
    float levelDb = 0.0f, cents = 0.0f, decay = 0.0f, tone = 0.0f; // decay in octaves, tone -1 .. 1
};

class KeyVoicing {
public:
    static constexpr int kLow = 21, kHigh = 108;
    static constexpr float kRange[kNumKeyFields] = {12.0f, 50.0f, 2.0f, 1.0f};

    // value: -1 .. 1 of the field's range
    void set(int field, int note, float value) {
        if (field < 0 || field >= kNumKeyFields || note < 0 || note > 127) return;
        values_[static_cast<size_t>(field)][static_cast<size_t>(note)].store(std::clamp(value, -1.0f, 1.0f), std::memory_order_relaxed);
        generation_.fetch_add(1, std::memory_order_relaxed);
    }
    float get(int field, int note) const {
        return values_[static_cast<size_t>(field)][static_cast<size_t>(std::clamp(note, 0, 127))].load(std::memory_order_relaxed);
    }
    KeyValues at(int note) const {
        return {get(kKeyLevel, note) * kRange[kKeyLevel], get(kKeyTune, note) * kRange[kKeyTune], get(kKeyDecay, note) * kRange[kKeyDecay], get(kKeyTone, note)};
    }
    void reset(int field) { for (int n = 0; n < 128; ++n) set(field, n, 0.0f); }
    void resetAll() { for (int f = 0; f < kNumKeyFields; ++f) reset(f); }
    uint32_t generation() const { return generation_.load(std::memory_order_relaxed); }

    static void format(int field, float value, char* out, size_t size) {
        switch (field) {
            case kKeyLevel: std::snprintf(out, size, "%+.1f dB", value * kRange[kKeyLevel]); return;
            case kKeyTune: std::snprintf(out, size, "%+.0f cents", value * kRange[kKeyTune]); return;
            case kKeyDecay: std::snprintf(out, size, "x%.2f", std::exp2(value * kRange[kKeyDecay])); return;
            default: std::snprintf(out, size, "%+.0f%%", value * 100.0f); return;
        }
    }

    // One line per key that differs: note, then the four values in thousandths
    std::string serialize() const {
        std::string out;
        for (int n = 0; n < 128; ++n) {
            int v[kNumKeyFields];
            bool any = false;
            for (int f = 0; f < kNumKeyFields; ++f) { v[f] = static_cast<int>(std::lround(get(f, n) * 1000.0f)); any = any || v[f] != 0; }
            if (!any) continue;
            char line[64];
            std::snprintf(line, sizeof(line), "%d %d %d %d %d\n", n, v[0], v[1], v[2], v[3]);
            out += line;
        }
        return out;
    }
    void deserialize(const std::string& text) {
        resetAll();
        const char* p = text.c_str();
        while (*p != 0) {
            long v[1 + kNumKeyFields];
            char* end = nullptr;
            int got = 0;
            for (long& x : v) { x = std::strtol(p, &end, 10); if (end == p) break; p = end; ++got; }
            if (got < 1 + kNumKeyFields) break;
            if (v[0] >= 0 && v[0] < 128) for (int f = 0; f < kNumKeyFields; ++f) set(f, static_cast<int>(v[0]), static_cast<float>(v[1 + f]) * 0.001f);
            while (*p == '\n' || *p == '\r' || *p == ' ') ++p;
        }
    }

private:
    std::array<std::array<std::atomic<float>, 128>, kNumKeyFields> values_{};
    std::atomic<uint32_t> generation_{0};
};

} // namespace phs
