#pragma once

#include "PhsParameters.hpp"
#include "PhsVoice.hpp"
#include "PhsEffects.hpp"
#include "PhsPresetManager.hpp"
#include "PhsTuning.hpp"
#include "PhsSympathetic.hpp"
#include "PhsKeyVoicing.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <array>
#include <vector>
#include <string>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <type_traits>
#include <chrono>
#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#define PHS_FTZ_SSE 1
#elif (defined(__aarch64__) || defined(__arm64__)) && (defined(__GNUC__) || defined(__clang__))
#define PHS_FTZ_ARM64 1
#endif

namespace phs {

// Flushes denormals to zero while the engine renders, then restores the host's setting.
// Decaying resonator, filter and reverb tails otherwise sink into the denormal range, where
// x86 CPUs take ~100x longer per operation (a release tail can spike the audio thread).
class ScopedFlushDenormals {
public:
    ScopedFlushDenormals() {
#if defined(PHS_FTZ_SSE)
        saved_ = _mm_getcsr();
        _mm_setcsr(saved_ | 0x8040u); // FTZ | DAZ
#elif defined(PHS_FTZ_ARM64)
        uint64_t fpcr;
        __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
        saved_ = fpcr;
        __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr | (1ull << 24))); // FZ
#endif
    }
    ~ScopedFlushDenormals() {
#if defined(PHS_FTZ_SSE)
        _mm_setcsr(static_cast<unsigned int>(saved_));
#elif defined(PHS_FTZ_ARM64)
        __asm__ __volatile__("msr fpcr, %0" : : "r"(saved_));
#endif
    }
    ScopedFlushDenormals(const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator=(const ScopedFlushDenormals&) = delete;

private:
    uint64_t saved_ = 0;
};

static constexpr int kMaxVoices = 64;
static constexpr int kScopeRingSize = 512;
static constexpr int kAnalyzerSize = 4096;  // output ring for the spectrum analyser
static constexpr int kGrHistory = 192;       // compressor gain-reduction history (about 2 s)
static constexpr uint32_t kGuiMidiRing = 512; // power of two: bursts of MPE pitch bends must not be dropped

struct GuiMidiEvent {
    uint8_t status;
    uint8_t data1;
    uint8_t data2;
};

struct ScopeSnapshot {
    double totalHamiltonian = 0.0;
    double dissipatedPower = 0.0;
    float tipDisplacement = 0.0f;
    float tipVelocity = 0.0f;
    float hammerCompression = 0.0f;
    int activeVoices = 0;
    int polyphony = 32;                      // voice limit in force
    float cpuLoad = 0.0f;                    // share of the real-time budget used (smoothed, 1 = 100%)
    float hammerHold = 0.0f;                 // felt compression, held briefly so the contact is visible
    float ampIn = 0.0f, ampOut = 0.0f;       // amp stage peaks (for the saturation view)
    float meterL = 0.0f, meterR = 0.0f;      // output peak meters
    float gainReductionDb = 0.0f;            // bus compressor (<= 0)
    float compLevelDb = -90.0f;              // compressor detector level
    float limiterReductionDb = 0.0f;
    std::array<float, kGrHistory> grHistory{};
    uint32_t grPos = 0;
    std::array<float, kScopeRingSize> waveL{};
    std::array<float, kScopeRingSize> waveR{};
    std::array<float, kScopeRingSize> phaseW{};
    std::array<float, kScopeRingSize> phaseV{};
    uint32_t writePos = 0;
    // Modulation, for the Mod page: each LFO's phase (0..1) and value (-1..1), and what each
    // matrix slot is adding to its target right now (normalised, after Easy Mod)
    float lfoPhase[2]{}, lfoValue[2]{};
    float slotMod[kNumModSlots]{};
    float filterHz = 0.0f, phaserHz[2]{}, chorusPhase = 0.0f; // where the moving effects are (FX page)
    float pitchBend = 0.0f, modWheel = 0.0f;                  // the wheels: -1..1 and 0..1
};

static_assert(std::is_trivially_copyable<ScopeSnapshot>::value, "the scope is published with memcpy");

struct UndoStep {
    std::string label;
    int presetIdx = 0;
    std::array<float, kNumParams> params{};
};

class PhsSynthEngine {
public:
    PhsSynthEngine() {
        for (int i = 0; i < 128; ++i) {
            ccToParam_[i].store(-1, std::memory_order_relaxed);
        }
        for (uint32_t i = 0; i < kNumParams; ++i) {
            paramToCc_[i].store(-1, std::memory_order_relaxed);
        }
        // Useful factory MIDI CC defaults
        paramToCc_[kParamPreampDrive].store(71, std::memory_order_relaxed); // Resonance/Drive
        ccToParam_[71].store(static_cast<int16_t>(kParamPreampDrive), std::memory_order_relaxed);
        paramToCc_[kParamPickupDistance].store(74, std::memory_order_relaxed); // Brightness/Distance
        ccToParam_[74].store(static_cast<int16_t>(kParamPickupDistance), std::memory_order_relaxed);
        paramToCc_[kParamTremoloDepth].store(91, std::memory_order_relaxed); // Effects 1
        ccToParam_[91].store(static_cast<int16_t>(kParamTremoloDepth), std::memory_order_relaxed);
        paramToCc_[kParamChorusMix].store(93, std::memory_order_relaxed); // Chorus
        ccToParam_[93].store(static_cast<int16_t>(kParamChorusMix), std::memory_order_relaxed);
        paramToCc_[kParamReverbMix].store(92, std::memory_order_relaxed); // Reverb
        ccToParam_[92].store(static_cast<int16_t>(kParamReverbMix), std::memory_order_relaxed);

        loadPreset(0, false);
        for (uint32_t i = 0; i < kNumParams; ++i) {
            smoothedParams_[i] = targetParams_[i].load(std::memory_order_relaxed);
        }
        prepare(48000.0f);
    }

    void prepare(float sampleRate) {
        fs_ = std::max(8000.0f, sampleRate);
        smoothAlpha_ = 1.0f - std::exp(-1.0f / (0.008f * fs_)); // 8ms parameter smoothing
        for (auto& v : voices_) {
            v.prepare(fs_);
        }
        effects_.prepare(fs_);
        publishCabinet();
        symp_.prepare(fs_);
        sympKeyTune_ = -1.0f;
        sustainLevel_ = 0.0f;
        sostenutoDown_ = softPedal_ = false;
        modWheel_ = 0.0f;
        resetExpression();
        envFollow_ = 0.0f;
        envAttack_ = 1.0f - std::exp(-1.0f / (0.005f * fs_));
        envRelease_ = 1.0f - std::exp(-1.0f / (0.120f * fs_));
        fadeStep_ = 1.0f / (0.004f * fs_);
        fadeGain_.fill(0.0f);
        silentSamples_ = 0;
        pedalNoiseLeft_ = 0;
    }

    void reset() {
        for (auto& v : voices_) {
            v.reset();
        }
        fadeGain_.fill(0.0f);
        effects_.reset();
        symp_.reset();
        sustainLevel_ = 0.0f;
        sostenutoDown_ = softPedal_ = false;
        resetExpression();
        activeNoteMaskLow_.store(0, std::memory_order_relaxed);
        activeNoteMaskHigh_.store(0, std::memory_order_relaxed);
        silentSamples_ = 0;
    }

    PhsPresetManager& getPresetManager() { return presetManager_; }
    const PhsPresetManager& getPresetManager() const { return presetManager_; }

    void loadPreset(int presetIdx, bool pushUndo = true) {
        const auto* preset = presetManager_.getPreset(presetIdx);
        if (!preset) return;

        if (pushUndo) {
            pushUndoState("Preset: " + preset->name);
        }

        currentPreset_.store(presetIdx, std::memory_order_relaxed);
        for (uint32_t i = 0; i < kNumParams; ++i) {
            targetParams_[i].store(preset->values[i], std::memory_order_relaxed);
        }
        snapRequested_.store(true, std::memory_order_release); // a new preset jumps, it does not glide
    }

    // The preset the settings came from, when the list has changed around it (-1: none)
    void setCurrentPreset(int presetIdx) { currentPreset_.store(presetIdx, std::memory_order_relaxed); }

    int getCurrentPreset() const {
        return currentPreset_.load(std::memory_order_relaxed);
    }

    void setParamNormalized(uint32_t id, float normVal) {
        if (id < kNumParams) {
            normVal = std::clamp(normVal, 0.0f, 1.0f);
            targetParams_[id].store(normVal, std::memory_order_relaxed);
        }
    }

    // Host-side modulation (CLAP parameter modulation): a non-destructive offset added to the knob
    void setHostModulation(uint32_t id, float amount) {
        if (id >= kNumParams) return;
        hostMod_[id] = amount;
        bool any = false;
        for (float m : hostMod_) any = any || m != 0.0f;
        hostModActive_ = any;
    }

    float getParamNormalized(uint32_t id) const {
        if (id < kNumParams) {
            return targetParams_[id].load(std::memory_order_relaxed);
        }
        return 0.0f;
    }

    // =========================================================================
    // UNDO / REDO HISTORY SYSTEM
    // =========================================================================
    void pushUndoState(const std::string& label = "Edit") {
        UndoStep step;
        step.label = label;
        step.presetIdx = currentPreset_.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < kNumParams; ++i) {
            step.params[i] = targetParams_[i].load(std::memory_order_relaxed);
        }

        if (!undoStack_.empty()) {
            bool identical = true;
            for (uint32_t i = 0; i < kNumParams; ++i) {
                if (std::fabs(undoStack_.back().params[i] - step.params[i]) > 1e-4f) {
                    identical = false;
                    break;
                }
            }
            if (identical) return;
        }

        undoStack_.push_back(step);
        if (undoStack_.size() > 64) {
            undoStack_.erase(undoStack_.begin());
        }
        redoStack_.clear();
    }

    bool canUndo() const { return !undoStack_.empty(); }
    bool canRedo() const { return !redoStack_.empty(); }

    bool undo() {
        if (undoStack_.empty()) return false;

        UndoStep current;
        current.label = "Current";
        current.presetIdx = currentPreset_.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < kNumParams; ++i) {
            current.params[i] = targetParams_[i].load(std::memory_order_relaxed);
        }
        redoStack_.push_back(current);

        UndoStep prev = undoStack_.back();
        undoStack_.pop_back();

        currentPreset_.store(prev.presetIdx, std::memory_order_relaxed);
        for (uint32_t i = 0; i < kNumParams; ++i) {
            targetParams_[i].store(prev.params[i], std::memory_order_relaxed);
        }
        snapRequested_.store(true, std::memory_order_release);
        return true;
    }

    bool redo() {
        if (redoStack_.empty()) return false;

        UndoStep current;
        current.label = "Current";
        current.presetIdx = currentPreset_.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < kNumParams; ++i) {
            current.params[i] = targetParams_[i].load(std::memory_order_relaxed);
        }
        undoStack_.push_back(current);

        UndoStep next = redoStack_.back();
        redoStack_.pop_back();

        currentPreset_.store(next.presetIdx, std::memory_order_relaxed);
        for (uint32_t i = 0; i < kNumParams; ++i) {
            targetParams_[i].store(next.params[i], std::memory_order_relaxed);
        }
        snapRequested_.store(true, std::memory_order_release);
        return true;
    }

    // =========================================================================
    // MIDI LEARN SYSTEM
    // =========================================================================
    void startMidiLearn(int32_t paramId) {
        if (paramId >= 0 && paramId < static_cast<int32_t>(kNumParams)) {
            learningParamId_.store(paramId, std::memory_order_relaxed);
        }
    }

    void stopMidiLearn() {
        learningParamId_.store(-1, std::memory_order_relaxed);
    }

    int32_t getLearningParamId() const {
        return learningParamId_.load(std::memory_order_relaxed);
    }

    void clearMidiMapping(uint32_t paramId) {
        if (paramId < kNumParams) {
            int8_t cc = paramToCc_[paramId].load(std::memory_order_relaxed);
            if (cc >= 0) {
                ccToParam_[static_cast<uint8_t>(cc)].store(-1, std::memory_order_relaxed);
            }
            paramToCc_[paramId].store(-1, std::memory_order_relaxed);
        }
    }

    int8_t getParamCc(uint32_t paramId) const {
        if (paramId < kNumParams) {
            return paramToCc_[paramId].load(std::memory_order_relaxed);
        }
        return -1;
    }

    // Queue a MIDI event from GUI (lock-free SPSC ring buffer)
    void pushGuiMidiEvent(uint8_t status, uint8_t data1, uint8_t data2) {
        const uint32_t w = guiMidiWrite_.load(std::memory_order_relaxed);
        const uint32_t nextW = (w + 1) & (kGuiMidiRing - 1);
        if (nextW != guiMidiRead_.load(std::memory_order_acquire)) {
            guiMidiRing_[w] = {status, data1, data2};
            guiMidiWrite_.store(nextW, std::memory_order_release);
        }
    }

    void setSustain(bool active) { setSustainLevel(active ? 1.0f : 0.0f); }
    bool isSustainActive() const { return sustainLevel_ >= 0.5f; }

    // Continuous sustain pedal (CC64 as a position, 0..1): half-way lets the dampers graze the
    // strings, as half-pedalling does on the instrument
    void setSustainLevel(float level) {
        const float before = sustainLevel_;
        sustainLevel_ = std::clamp(level, 0.0f, 1.0f);
        // The pedal meets its stop, or the dampers drop back
        if ((before < 0.5f) != (sustainLevel_ < 0.5f) && targetParams_[kParamPedalNoise].load(std::memory_order_relaxed) > 0.001f) {
            pedalNoiseDown_ = sustainLevel_ >= 0.5f;
            pedalNoiseLeft_ = pedalNoiseLength_ = static_cast<int>((pedalNoiseDown_ ? 0.16f : 0.11f) * fs_);
            silentSamples_ = 0;
        }
        updateReleasedDampers();
    }

    // Per-key voicing; heard from the next note on each key
    KeyVoicing& getKeyVoicing() { return keyVoicing_; }
    const KeyVoicing& getKeyVoicing() const { return keyVoicing_; }

    // The user's own cabinet: an impulse response in a WAV file, saved with the project. Not from
    // the audio thread. An empty path takes it away again
    bool loadCabinet(const std::string& path, std::string& error) {
        if (path.empty()) { setCabinet({}); return true; }
        auto ir = ImpulseResponse::fromFile(path, error);
        if (!ir) return false;
        setCabinet(std::move(ir));
        return true;
    }
    void setCabinet(std::shared_ptr<const ImpulseResponse> ir) {
        {
            const std::lock_guard<std::mutex> hold(cabinetMutex_);
            cabinetIr_ = std::move(ir);
        }
        publishCabinet();
        cabinetGeneration_.fetch_add(1, std::memory_order_relaxed);
    }
    std::shared_ptr<const ImpulseResponse> getCabinet() const {
        const std::lock_guard<std::mutex> hold(cabinetMutex_);
        return cabinetIr_;
    }
    uint32_t cabinetGeneration() const { return cabinetGeneration_.load(std::memory_order_relaxed); }

    // Velocity calibration: play softly and hard while it listens, then take the range it heard
    void startVelocityLearn() {
        velLearnLow_.store(128, std::memory_order_relaxed);
        velLearnHigh_.store(0, std::memory_order_relaxed);
        velLearning_.store(true, std::memory_order_release);
    }
    bool isLearningVelocity() const { return velLearning_.load(std::memory_order_relaxed); }
    int learntVelocityLow() const { return velLearnLow_.load(std::memory_order_relaxed); }
    int learntVelocityHigh() const { return velLearnHigh_.load(std::memory_order_relaxed); }
    // False when what was played was too even to tell soft from hard
    bool finishVelocityLearn(float& low, float& high) {
        velLearning_.store(false, std::memory_order_relaxed);
        const int lo = learntVelocityLow(), hi = learntVelocityHigh();
        if (hi - lo < 20) return false;
        low = static_cast<float>(lo) / 127.0f;
        high = static_cast<float>(hi) / 127.0f;
        return true;
    }

    // Microtuning (Scala .scl / .kbm, MIDI Tuning Standard)
    TuningTable& getTuning() { return tuning_; }
    const TuningTable& getTuning() const { return tuning_; }
    // MIDI SysEx from the host (F0 .. F7); tuning messages retune following notes
    void handleSysEx(const uint8_t* data, size_t size) { tuning_.handleSysEx(data, size); }

    // Host tempo for the synced LFOs, tremolo, phaser and echo
    void setTempo(float bpm) {
        if (isFiniteValue(bpm) && bpm > 0.0f) {
            bpm_ = std::clamp(bpm, 20.0f, 400.0f);
            effects_.setTempo(bpm_);
        }
    }

    // status carries the MIDI channel in its low nibble. For channel pressure (0xD0) data1 is the pressure.
    void handleMidiEvent(uint8_t status, uint8_t data1, uint8_t data2) {
        const uint8_t msg = status & 0xF0;
        const int channel = status & 0x0F;
        if (msg == 0x90 && data2 > 0) {
            const float vel = static_cast<float>(data2) / 127.0f;
            noteOn(static_cast<int>(data1), vel, channel);
        } else if (msg == 0x80 || (msg == 0x90 && data2 == 0)) {
            // Release velocity: 0x80 carries it (64 = not sent); note-on at zero velocity has none
            const float relVel = (msg == 0x80 && data2 != 64 && data2 > 0) ? static_cast<float>(data2) / 127.0f : 0.5f;
            noteOff(static_cast<int>(data1), channel, relVel);
        } else if (msg == 0xE0) {
            const int v14 = (data1 & 0x7F) | ((data2 & 0x7F) << 7);
            setChannelBend(channel, static_cast<float>(v14 - 8192) / 8192.0f);
        } else if (msg == 0xD0) {
            setChannelPressure(channel, static_cast<float>(data1 & 0x7F) / 127.0f);
        } else if (msg == 0xA0) {
            setPolyPressure(static_cast<int>(data1 & 0x7F), static_cast<float>(data2 & 0x7F) / 127.0f);
        } else if (msg == 0xB0) {
            if (data1 == 64) {
                setSustainLevel(static_cast<float>(data2) / 127.0f);
            } else if (data1 == 66) {
                // Sostenuto: holds the dampers off the notes whose keys are down right now
                const bool down = data2 >= 64;
                if (down != sostenutoDown_) {
                    sostenutoDown_ = down;
                    for (auto& v : voices_) {
                        if (!v.isActive()) continue;
                        if (down) v.setSostenutoHeld(v.isKeyDown());
                    }
                    if (!down) {
                        updateReleasedDampers();
                        for (auto& v : voices_) v.setSostenutoHeld(false);
                    }
                }
            } else if (data1 == 67) {
                softPedal_ = data2 >= 64; // soft pedal: lighter, softer strikes while held
            } else if (data1 == 1) {
                modWheel_ = static_cast<float>(data2) / 127.0f;
            } else if (data1 == 120 || data1 == 123) {
                for (auto& v : voices_) {
                    v.reset();
                }
                fadeGain_.fill(0.0f);
                sostenutoDown_ = softPedal_ = false;
            }

            // MPE: CC74 on a member channel is that note's slide, not the global brightness mapping
            if (data1 == 74 && mpeEnabled() && channel != 0) {
                setChannelSlide(channel, static_cast<float>(data2) / 127.0f);
                return;
            }

            // Handle MIDI Learn or Mapped Controller
            const int32_t learning = learningParamId_.load(std::memory_order_relaxed);
            if (learning >= 0 && learning < static_cast<int32_t>(kNumParams)) {
                if (data1 != 64 && data1 != 66 && data1 != 67 && data1 != 120 && data1 != 123) {
                    const int prevParam = ccToParam_[data1].load(std::memory_order_relaxed);
                    if (prevParam >= 0 && prevParam < static_cast<int>(kNumParams)) {
                        paramToCc_[prevParam].store(-1, std::memory_order_relaxed);
                    }
                    const int8_t prevCc = paramToCc_[learning].load(std::memory_order_relaxed);
                    if (prevCc >= 0) {
                        ccToParam_[static_cast<uint8_t>(prevCc)].store(-1, std::memory_order_relaxed);
                    }
                    paramToCc_[learning].store(static_cast<int8_t>(data1), std::memory_order_relaxed);
                    ccToParam_[data1].store(static_cast<int16_t>(learning), std::memory_order_relaxed);
                    learningParamId_.store(-1, std::memory_order_relaxed);
                }
            } else {
                const int mappedParam = ccToParam_[data1].load(std::memory_order_relaxed);
                if (mappedParam >= 0 && mappedParam < static_cast<int>(kNumParams)) {
                    setParamNormalized(static_cast<uint32_t>(mappedParam), static_cast<float>(data2) / 127.0f);
                }
            }
        }
    }

    // ---- Per-note expression ------------------------------------------------
    bool mpeEnabled() const { return stepIndex(targetParams_[kParamMpeMode].load(std::memory_order_relaxed), 1) == 1; }

    // Pitch bend. MPE: channel 0 (the master) bends every note by +-2 semitones and each member
    // channel bends only its own note by the Bend Range. Otherwise any channel is a global wheel.
    void setChannelBend(int channel, float norm) {
        if (mpeEnabled()) chBend_[channel & 15] = norm;
        else globalBend_ = norm;
        refreshExpression();
    }
    void setChannelPressure(int channel, float norm) {
        if (mpeEnabled()) chPressure_[channel & 15] = norm;
        else globalPressure_ = norm;
        refreshExpression();
    }
    void setChannelSlide(int channel, float norm) {
        chSlide_[channel & 15] = norm;
        refreshExpression();
    }
    void setPolyPressure(int note, float norm) {
        polyPressure_[note & 127] = norm;
        refreshExpression();
    }
    // CLAP / host note expressions, addressed by key: tuning in semitones, pressure and brightness 0..1
    void setNoteTuning(int note, float semitones) { noteTuning_[note & 127] = semitones; refreshExpression(); }
    void setNotePressure(int note, float norm) { polyPressure_[note & 127] = norm; refreshExpression(); }
    void setNoteBrightness(int note, float norm) { noteBrightness_[note & 127] = norm; refreshExpression(); }

    void noteOn(int midiNote, float velocity, int channel = 0) {
        if (midiNote < 0 || midiNote > 127) return;
        const int ch = mpeEnabled() ? (channel & 15) : 0;
        // Transpose moves the note that sounds; the key still identifies it for its note-off
        const int sounding = std::clamp(midiNote + transposeSemis(targetParams_[kParamTranspose].load(std::memory_order_relaxed)), 0, 127);
        float tuningCents = 0.0f;
        if (!tuning_.centsFor(sounding, tuningCents)) return; // a key the keyboard mapping leaves out
        if (velLearning_.load(std::memory_order_relaxed)) {
            const int v = static_cast<int>(std::lround(velocity * 127.0f));
            if (v < velLearnLow_.load(std::memory_order_relaxed)) velLearnLow_.store(v, std::memory_order_relaxed);
            if (v > velLearnHigh_.load(std::memory_order_relaxed)) velLearnHigh_.store(v, std::memory_order_relaxed);
        }
        velocity = calibrateVelocity(velocity, targetParams_[kParamVelLow].load(std::memory_order_relaxed), targetParams_[kParamVelHigh].load(std::memory_order_relaxed));
        if (softPedal_) velocity *= 0.62f;

        // Modulation sources that depend on the note: refresh them before the voice reads its parameters
        lastVelocity_ = velocity;
        lastKey_ = static_cast<float>(midiNote - 21) / 87.0f;
        randomValue_ = nextRandom();
        noteTuning_[midiNote] = 0.0f;
        noteBrightness_[midiNote] = -1.0f;
        polyPressure_[midiNote] = 0.0f;

        // The strike reads the knobs' target values. While other notes sound, the running smoothing is
        // left alone so a knob being swept keeps gliding instead of jumping on every new note; with
        // nothing sounding there is nothing to glide, and the smoothing catches up at once.
        float noteParams[kNumParams];
        for (uint32_t i = 0; i < kNumParams; ++i) noteParams[i] = targetParams_[i].load(std::memory_order_relaxed);
        bool anySounding = false;
        for (const auto& v : voices_) anySounding = anySounding || v.isActive();
        if (!anySounding) std::memcpy(smoothedParams_.data(), noteParams, sizeof(noteParams));
        if (softPedal_) noteParams[kParamHammerHardness] = std::max(0.0f, noteParams[kParamHammerHardness] - 0.15f);
        applyModulation(noteParams);
        if (hostModActive_) {
            for (uint32_t i = 0; i < kNumParams; ++i) {
                if (hostMod_[i] != 0.0f) noteParams[i] = std::clamp(noteParams[i] + hostMod_[i], 0.0f, 1.0f);
            }
        }

        const KeyValues keyValues = keyVoicing_.at(midiNote);
        const ExprValues ex = expressionFor(ch, midiNote);
        auto start = [&](PhsVoice& v, bool restrike) {
            v.setTuningCents(tuningCents);
            v.setKeyValues(keyValues);
            v.noteOn(sounding, velocity, noteParams, ch, ex.bend, ex.pressure, ex.slide, restrike);
            v.setKey(midiNote);
        };
        const int polyphony = std::min(kMaxVoices, polyphonyVoices(noteParams[kParamPolyphony]));

        // 1. This note already sounds on this channel: re-strike it. A tine is hit while it still
        //    rings; anything else hands its sound to a fade-out voice and starts afresh.
        for (auto& v : voices_) {
            if (v.isActive() && v.getMidiNote() == midiNote && v.getChannel() == ch) {
                const bool inPlace = v.canRestrikeInPlace(sounding, noteParams);
                if (!inPlace) fadeOut(v);
                start(v, inPlace);
                return;
            }
        }

        // 2. Find an idle voice within the polyphony
        for (int i = 0; i < polyphony; ++i) {
            if (!voices_[i].isActive()) {
                start(voices_[i], false);
                return;
            }
        }

        // 3. Steal lowest-energy voice
        int stealIdx = 0;
        double minScore = 1e30;
        for (int i = 0; i < polyphony; ++i) {
            const double energy = voices_[i].getTelemetry().totalHamiltonian;
            const double score = (voices_[i].isReleasing() ? 0.1 : 1.0) * energy;
            if (score < minScore) {
                minScore = score;
                stealIdx = i;
            }
        }
        fadeOut(voices_[stealIdx]); // the stolen note fades out over a few ms instead of being cut
        start(voices_[stealIdx], false);
    }

    // releaseVelocity 0..1: how fast the key came up (0.5 when the controller does not send it)
    void noteOff(int midiNote, int channel = 0, float releaseVelocity = 0.5f) {
        const int ch = mpeEnabled() ? (channel & 15) : 0;
        for (auto& v : voices_) {
            if (v.isActive() && v.getMidiNote() == midiNote && v.getChannel() == ch) {
                v.noteOff(damperDepthFor(v), releaseVelocity);
            }
        }
    }

    // Hosts report offline bounces; the engine then uses its highest-quality processing
    void setOfflineRendering(bool offline) { offline_ = offline; effects_.setOfflineRendering(offline); }
    bool isOfflineRendering() const { return offline_; }

    // Separate outputs for hosts that ask for them; any pointer may be null
    struct ExtraOutputs {
        float* direct[2] = {nullptr, nullptr};     // the pickups, before pedals, amp and effects
        float* mechanics[2] = {nullptr, nullptr};  // the action: keys, dampers, pedal
        ExtraOutputs at(int offset) const {
            ExtraOutputs o = *this;
            for (float** p : {&o.direct[0], &o.direct[1], &o.mechanics[0], &o.mechanics[1]}) if (*p) *p += offset;
            return o;
        }
    };

    void processBlock(float* outL, float* outR, int numSamples) { processBlock(outL, outR, numSamples, ExtraOutputs{}); }

    void processBlock(float* outL, float* outR, int numSamples, const ExtraOutputs& extra) {
        const ScopedFlushDenormals ftz;
        const BlockTimer timer(*this, numSamples);
        // Drain any GUI MIDI events first
        uint32_t r = guiMidiRead_.load(std::memory_order_relaxed);
        const uint32_t w = guiMidiWrite_.load(std::memory_order_acquire);
        while (r != w) {
            const auto ev = guiMidiRing_[r];
            handleMidiEvent(ev.status, ev.data1, ev.data2);
            r = (r + 1) & (kGuiMidiRing - 1);
        }
        guiMidiRead_.store(r, std::memory_order_release);
        effects_.impulse().update();

        // Fetch target parameters
        float targets[kNumParams];
        for (uint32_t p = 0; p < kNumParams; ++p) {
            targets[p] = targetParams_[p].load(std::memory_order_relaxed);
        }
        smoothedParams_[kParamModelType] = targets[kParamModelType];
        // Undo / redo / a loaded state jump straight to their values (requested from other threads)
        if (snapRequested_.exchange(false, std::memory_order_acquire)) {
            for (uint32_t p = 0; p < kNumParams; ++p) smoothedParams_[p] = targets[p];
        }
        // Only parameters still gliding toward their target are smoothed per sample; the rest are
        // snapped once within 1e-6 (for most of a session nothing is moving at all)
        uint16_t moving[kNumParams];
        int numMoving = 0;
        for (uint32_t p = 1; p < kNumParams; ++p) {
            if (std::fabs(targets[p] - smoothedParams_[p]) > 1e-6f) moving[numMoving++] = static_cast<uint16_t>(p);
            else smoothedParams_[p] = targets[p];
        }
        // Idle: no voice is sounding and the output has been silent for a second, so every tail
        // has died away. The chain is paused (its state is silent) until the next note.
        bool anyVoice = false;
        for (const auto& v : voices_) anyVoice = anyVoice || v.isActive();
        for (float g : fadeGain_) anyVoice = anyVoice || g > 0.0f;
        anyVoice = anyVoice || symp_.isRinging() || pedalNoiseLeft_ > 0;
        if (!anyVoice && silentSamples_ >= static_cast<uint32_t>(fs_)) {
            if (numMoving > 0) for (uint32_t p = 1; p < kNumParams; ++p) smoothedParams_[p] = targets[p];
            for (int s = 0; s < numSamples; ++s) {
                if (outL) outL[s] = 0.0f;
                if (outR) outR[s] = 0.0f;
                for (float* p : {extra.direct[0], extra.direct[1], extra.mechanics[0], extra.mechanics[1]}) if (p) p[s] = 0.0f;
                analyzer_[analyzerPos_++ & (kAnalyzerSize - 1)] = 0.0f;
            }
            scope_.activeVoices = 0;
            scope_.meterL = scope_.meterR = scope_.ampIn = scope_.ampOut = 0.0f;
            // Nothing sounds, but the Mod page still shows the LFOs running
            prepareModulationBlock(targets);
            for (int i = 0; i < 2; ++i) {
                lfoPhase_[i] += lfoInc_[i] * static_cast<float>(numSamples);
                lfoPhase_[i] -= std::floor(lfoPhase_[i]);
            }
            publishModulation();
            activeNoteMaskLow_.store(0, std::memory_order_relaxed);
            activeNoteMaskHigh_.store(0, std::memory_order_relaxed);
            publishScope();
            return;
        }

        prepareModulationBlock(targets);
        easyActive_ = false;
        for (uint32_t id : {kParamEasyDecay, kParamEasyTone, kParamEasyDrive, kParamEasyMod}) {
            easyActive_ = easyActive_ || std::fabs(targets[id] - 0.5f) > 1e-4f || std::fabs(smoothedParams_[id] - 0.5f) > 1e-4f;
        }
        // Pitch-bend range or MPE mode may have changed: keep the sounding notes in step
        refreshExpression();

        // Keyboard spread and sympathetic resonance, set up once per block
        const float spread = targets[kParamStereoSpread] * 0.75f;
        auto panOf = [spread](int note) { return spread * std::clamp((static_cast<float>(note) - 64.0f) / 40.0f, -1.0f, 1.0f); };
        // Easy Decay adds sympathetic ring too
        float sympAmount = targets[kParamSympathetic];
        if (easyActive_) {
            float easy[kNumParams];
            std::memcpy(easy, targets, sizeof(easy));
            applyEasyControls(easy);
            sympAmount = easy[kParamSympathetic];
        }
        const bool sympOn = sympAmount > 0.001f;
        float panByNote[128];
        for (int n = 0; n < 128; ++n) panByNote[n] = panOf(n);
        if (sympOn) {
            bool soundingNote[128] = {};
            updateSympatheticTuning(targets);
            // Pedal down: every damper lifts. Pedal up: the knob still lets the harp ring a
            // little (the dampers only lightly touch), so the effect is there without a pedal
            symp_.setDampers(pedalDamperDepth() < 0.1f ? 1.0 : 0.45 * sympAmount * sympAmount);
            for (const auto& v : voices_) if (v.isActive()) soundingNote[v.getSoundingNote() & 127] = true;
            symp_.setBlockRouting(soundingNote, panByNote);
        }

        double blockH = 0.0;
        double blockDiss = 0.0;
        float leadW = 0.0f;
        float leadV = 0.0f;
        float leadXi = 0.0f;
        int activeCount = 0;
        float blockPeak = 0.0f;
        uint64_t maskLow = 0;
        uint64_t maskHigh = 0;

        for (int s = 0; s < numSamples; ++s) {
            for (int k = 0; k < numMoving; ++k) {
                const uint16_t p = moving[k];
                smoothedParams_[p] += smoothAlpha_ * (targets[p] - smoothedParams_[p]);
            }

            // The energy / hammer read-outs are only published for the block's last sample
            const bool lastSample = s == numSamples - 1;
            float voiceSum = 0.0f, sideSum = 0.0f, mechSum = 0.0f, mechSide = 0.0f;
            double sampleH = 0.0;
            double sampleDiss = 0.0;
            float newestW = 0.0f;
            float newestV = 0.0f;
            float maxXi = 0.0f;
            uint64_t minAge = UINT64_MAX;
            const PhsVoice* newest = nullptr;
            int countThisSample = 0;

            const float* liveParams = smoothedParams_.data();
            advanceModulation(); // always, so the Mod page shows the LFOs running
            if (modActive_ || hostModActive_ || easyActive_) {
                std::memcpy(modParams_, smoothedParams_.data(), sizeof(modParams_));
                if (easyActive_) applyEasyControls(modParams_);
                applyModulation(modParams_);
                if (hostModActive_) {
                    for (uint32_t i = 0; i < kNumParams; ++i) {
                        if (hostMod_[i] != 0.0f) modParams_[i] = std::clamp(modParams_[i] + hostMod_[i], 0.0f, 1.0f);
                    }
                }
                liveParams = modParams_;
            }

            for (int vIdx = 0; vIdx < kMaxVoices; ++vIdx) {
                auto& v = voices_[vIdx];
                if (!v.isActive()) continue;

                const float y = v.processSample(liveParams);
                voiceSum += y;
                sideSum += panByNote[v.getSoundingNote() & 127] * y;
                mechSum += v.mechanical();
                mechSide += panByNote[v.getSoundingNote() & 127] * v.mechanical();
                if (!v.isActive()) continue;

                ++countThisSample;
                const int note = v.getMidiNote();
                if (note >= 0 && note < 64) {
                    maskLow |= (1ULL << note);
                } else if (note >= 64 && note < 128) {
                    maskHigh |= (1ULL << (note - 64));
                }

                if (v.getAge() < minAge) {
                    minAge = v.getAge();
                    newest = &v;
                }
                if (lastSample) {
                    const auto& tel = v.getTelemetry();
                    sampleH += tel.totalHamiltonian;
                    sampleDiss += tel.dissipatedPower;
                    maxXi = std::max(maxXi, tel.hammerCompression);
                }
            }
            for (int k = 0; k < kFadeVoices; ++k) {
                if (fadeGain_[k] <= 0.0f) continue;
                const float y = fadeGain_[k] * fadeVoices_[k].processSample(liveParams);
                voiceSum += y;
                sideSum += panByNote[fadeVoices_[k].getSoundingNote() & 127] * y;
                fadeGain_[k] -= fadeStep_;
                if (!fadeVoices_[k].isActive()) fadeGain_[k] = 0.0f;
            }
            if (newest) {
                newestW = newest->getTelemetry().tipDisplacement;
                newestV = newest->getTelemetry().tipVelocity;
            }

            if (pedalNoiseLeft_ > 0) {
                const float y = pedalNoise(liveParams[kParamPedalNoise]);
                mechSum += y;
                voiceSum += y * liveParams[kParamMechMain];
            }
            if (extra.mechanics[0]) extra.mechanics[0][s] = (mechSum - mechSide) * kVoiceMixGain;
            if (extra.mechanics[1]) extra.mechanics[1][s] = (mechSum + mechSide) * kVoiceMixGain;

            float left = 0.0f;
            float right = 0.0f;
            if (sympOn && symp_.isActive()) {
                float sympSide = 0.0f;
                const float symp = symp_.process(voiceSum, sympSide);
                // Gentle low on the knob (the factory presets sit at 20 %), strong at the top
                const float g = kSympatheticGain * sympAmount * (1.0f + 7.0f * sympAmount * sympAmount);
                voiceSum += g * symp;
                sideSum += g * sympSide;
            }
            if (extra.direct[0]) extra.direct[0][s] = (voiceSum - sideSum) * kVoiceMixGain;
            if (extra.direct[1]) extra.direct[1][s] = (voiceSum + sideSum) * kVoiceMixGain;
            effects_.processStereoSample(voiceSum * kVoiceMixGain, sideSum * kVoiceMixGain, liveParams, modWheel_, left, right);
            {
                const float level = std::fabs(left) + std::fabs(right);
                envFollow_ += (level > envFollow_ ? envAttack_ : envRelease_) * (level - envFollow_);
            }

            if (outL) outL[s] = left;
            if (outR) outR[s] = right;
            blockPeak = std::max(blockPeak, std::max(std::fabs(left), std::fabs(right)));

            analyzer_[analyzerPos_ & (kAnalyzerSize - 1)] = 0.5f * (left + right);
            ++analyzerPos_;
            if ((++grCounter_ & 511) == 0) {
                scope_.grHistory[scope_.grPos % kGrHistory] = effects_.gainReductionDb() + effects_.limiterReductionDb();
                scope_.grPos = (scope_.grPos + 1) % kGrHistory;
            }

            if ((scopeSampleCounter_++ & 1) == 0) {
                const uint32_t pos = scope_.writePos % kScopeRingSize;
                scope_.waveL[pos] = left;
                scope_.waveR[pos] = right;
                scope_.phaseW[pos] = newestW;
                scope_.phaseV[pos] = newestV;
                scope_.writePos = (pos + 1) % kScopeRingSize;
            }

            blockH = sampleH;
            blockDiss = sampleDiss;
            leadW = newestW;
            leadV = newestV;
            leadXi = maxXi;
            activeCount = countThisSample;
        }

        scope_.totalHamiltonian = blockH;
        scope_.dissipatedPower = blockDiss;
        scope_.tipDisplacement = leadW;
        scope_.tipVelocity = leadV;
        scope_.hammerCompression = leadXi;
        hammerHold_ = std::max(leadXi, hammerHold_ * 0.85f);
        scope_.hammerHold = hammerHold_;
        scope_.activeVoices = activeCount;
        scope_.polyphony = polyphonyVoices(targets[kParamPolyphony]);
        scope_.ampIn = effects_.ampInLevel();
        scope_.ampOut = effects_.ampOutLevel();
        scope_.meterL = effects_.meterL();
        scope_.meterR = effects_.meterR();
        scope_.gainReductionDb = effects_.gainReductionDb();
        scope_.compLevelDb = effects_.compLevelDb();
        scope_.limiterReductionDb = effects_.limiterReductionDb();
        activeNoteMaskLow_.store(maskLow, std::memory_order_relaxed);
        activeNoteMaskHigh_.store(maskHigh, std::memory_order_relaxed);
        publishModulation();
        publishScope();
        // -100 dBFS with nothing sounding counts toward going idle
        silentSamples_ = (activeCount == 0 && blockPeak < 1e-5f) ? silentSamples_ + static_cast<uint32_t>(numSamples) : 0;
    }

    // True while the engine is idle and skipping its processing (for hosts that can sleep a plugin)
    bool isIdle() const { return silentSamples_ >= static_cast<uint32_t>(fs_); }

    bool isNoteActive(int midiNote) const {
        if (midiNote >= 0 && midiNote < 64) {
            return (activeNoteMaskLow_.load(std::memory_order_relaxed) & (1ULL << midiNote)) != 0;
        } else if (midiNote >= 64 && midiNote < 128) {
            return (activeNoteMaskHigh_.load(std::memory_order_relaxed) & (1ULL << (midiNote - 64))) != 0;
        }
        return false;
    }

    // UI thread: a consistent copy of the latest published snapshot (seqlock; the audio thread
    // never waits). The reference stays valid until the next call.
    const ScopeSnapshot& getScopeSnapshot() const {
        for (int attempt = 0; attempt < 8; ++attempt) {
            const uint32_t s1 = scopeSeq_.load(std::memory_order_acquire);
            if (s1 & 1u) continue;
            std::memcpy(&uiScope_, &scopePublished_, sizeof(ScopeSnapshot));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (scopeSeq_.load(std::memory_order_relaxed) == s1) break;
        }
        return uiScope_;
    }
    // Recent output (mono) for the spectrum analyser: kAnalyzerSize samples ending at analyzerPos()
    const float* analyzerData() const { return analyzer_.data(); }
    uint32_t analyzerPos() const { return analyzerPos_; }
    float sampleRate() const { return fs_; }

    // =========================================================================
    // STATE
    // 'PHSE', version, preset index, parameter count, the parameters, their MIDI controllers (one
    // byte each), then chunks of four letters, a byte count and the bytes: NAME (the preset's), TUNE (tuning), KEYS
    // (per-key voicing), CABI (own cabinet). Unknown chunks are skipped; parameters a state does
    // not have take their defaults. Version 7 (before 0.85) had a fixed count and only TUNE.
    // =========================================================================
    static constexpr uint32_t kStateMagic = 0x50485345; // 'PHSE'
    static constexpr uint32_t kStateVersion = 8;

    std::vector<uint8_t> saveState() {
        std::vector<uint8_t> out;
        const auto put = [&out](const void* p, size_t n) { const auto* b = static_cast<const uint8_t*>(p); out.insert(out.end(), b, b + n); };
        const uint32_t head[4] = {kStateMagic, kStateVersion, static_cast<uint32_t>(currentPreset_.load(std::memory_order_relaxed)), kNumParams};
        put(head, sizeof(head));
        for (uint32_t i = 0; i < kNumParams; ++i) { const float v = targetParams_[i].load(std::memory_order_relaxed); put(&v, 4); }
        for (uint32_t i = 0; i < kNumParams; ++i) { const int8_t c = paramToCc_[i].load(std::memory_order_relaxed); put(&c, 1); }
        const auto chunk = [&](const char* tag, const void* p, size_t n) {
            const uint32_t length = static_cast<uint32_t>(n);
            put(tag, 4);
            put(&length, 4);
            put(p, n);
        };
        if (const auto* preset = presetManager_.getPreset(getCurrentPreset())) chunk("NAME", preset->name.data(), preset->name.size());
        const std::string tune = tuning_.serialize(), keys = keyVoicing_.serialize();
        chunk("TUNE", tune.data(), tune.size());
        if (!keys.empty()) chunk("KEYS", keys.data(), keys.size());
        if (const auto ir = getCabinet()) {
            const std::vector<uint8_t> bytes = ir->toBytes();
            chunk("CABI", bytes.data(), bytes.size());
        }
        return out;
    }

    // Loads a state written by saveState(), or by a version from 0.8x with the fixed layout.
    // Anything else (another format or a damaged block) is refused and the current settings stay.
    bool setState(const void* data, size_t size) {
        if (!data || size < 16) return false;
        const auto* bytes = static_cast<const uint8_t*>(data);
        uint32_t head[4];
        std::memcpy(head, bytes, sizeof(head));
        if (head[0] != kStateMagic) return false;
        uint32_t count;
        size_t at, end; // where the parameters start, and the chunks
        if (head[1] == kStateVersion) {
            count = head[3];
            at = 16;
            if (count == 0 || count > 4096) return false;
            end = at + count * 5u;
        } else if (head[1] == 7) {
            count = kNumParamsV7;
            at = 12;
            end = at + count * 5u + 64u; // 64 reserved bytes
        } else {
            return false;
        }
        if (size < end) return false;

        // Projects from before 0.86 only have the preset's number, and the user's own came in no order at all
        int preset = static_cast<int>(head[2]);
        const bool ownPreset = preset >= kFactoryPresetsBefore086;
        if (preset < 0 || ownPreset) preset = -1;
        for (auto& c : ccToParam_) c.store(-1, std::memory_order_relaxed);
        for (uint32_t i = 0; i < kNumParams; ++i) {
            float v = kParamMetadata[i].defaultValue;
            int8_t cc = -1;
            if (i < count) {
                std::memcpy(&v, bytes + at + 4u * i, 4);
                std::memcpy(&cc, bytes + at + 4u * count + i, 1);
            }
            targetParams_[i].store(isFiniteValue(v) ? std::clamp(v, 0.0f, 1.0f) : kParamMetadata[i].defaultValue, std::memory_order_relaxed);
            paramToCc_[i].store(cc, std::memory_order_relaxed);
            if (cc >= 0) ccToParam_[static_cast<uint8_t>(cc)].store(static_cast<int16_t>(i), std::memory_order_relaxed);
        }
        snapRequested_.store(true, std::memory_order_release);

        // The user's own preset is known again by its settings
        if (ownPreset) {
            const auto& all = presetManager_.getPresets();
            for (size_t p = kExpandedFactoryPresets.size(); p < all.size() && preset < 0; ++p) {
                bool same = true;
                for (uint32_t i = 0; i < kNumParams && same; ++i) same = std::fabs(all[p].values[i] - targetParams_[i].load(std::memory_order_relaxed)) < 1e-4f;
                if (same) preset = static_cast<int>(p);
            }
        }

        // What a state does not mention goes back to its beginning
        bool tuned = false, voiced = false;
        std::shared_ptr<const ImpulseResponse> cabinet;
        for (at = end; at + 8 <= size;) {
            uint32_t length = 0;
            std::memcpy(&length, bytes + at + 4, 4);
            const uint8_t* body = bytes + at + 8;
            if (length > size - at - 8) break;
            const std::string text(reinterpret_cast<const char*>(body), length);
            if (std::memcmp(bytes + at, "NAME", 4) == 0) preset = presetManager_.indexOf(text);
            else if (std::memcmp(bytes + at, "TUNE", 4) == 0) tuned = tuning_.deserialize(text);
            else if (std::memcmp(bytes + at, "KEYS", 4) == 0) { keyVoicing_.deserialize(text); voiced = true; }
            else if (std::memcmp(bytes + at, "CABI", 4) == 0) cabinet = ImpulseResponse::fromBytes(body, length);
            at += 8u + length;
        }
        currentPreset_.store(preset, std::memory_order_relaxed);
        if (!tuned) tuning_.resetToEqual();
        if (!voiced) keyVoicing_.resetAll();
        if (cabinet || getCabinet()) setCabinet(std::move(cabinet));
        return true;
    }

private:
    // Measures one processBlock against the real time it covers (the editor's CPU read-out)
    struct BlockTimer {
        PhsSynthEngine& e;
        int n;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        BlockTimer(PhsSynthEngine& engine, int samples) : e(engine), n(samples) {}
        ~BlockTimer() {
            if (n <= 0) return;
            const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const float load = static_cast<float>(used * e.fs_ / n);
            // ~0.3 s smoothing, independent of the block size
            const float a = 1.0f - std::exp(-static_cast<float>(n) / (0.3f * e.fs_));
            e.cpuLoad_ += a * (load - e.cpuLoad_);
            e.scope_.cpuLoad = e.cpuLoad_;
        }
    };
    float cpuLoad_ = 0.0f;

    // Prepares the cabinet for the current sample rate and hands it to the audio thread
    void publishCabinet() {
        const auto ir = getCabinet();
        effects_.impulse().publish(ir ? ConvolverKernel::make(*ir, fs_) : nullptr);
    }

    // Down: a soft thud and the whole harp breathing. Up: the dampers dropping back together
    float pedalNoise(float level) {
        const float t = static_cast<float>(pedalNoiseLength_ - pedalNoiseLeft_) / fs_;
        const float left = static_cast<float>(pedalNoiseLeft_) / static_cast<float>(pedalNoiseLength_);
        --pedalNoiseLeft_;
        const float white = nextRandom() * 2.0f - 1.0f;
        pedalNoiseLow_ += (pedalNoiseDown_ ? 0.055f : 0.11f) * (white - pedalNoiseLow_);
        const float thud = std::exp(-t / 0.018f) * std::sin(kTwoPi * (pedalNoiseDown_ ? 68.0f : 95.0f) * t);
        return level * left * ((pedalNoiseDown_ ? 0.16f : 0.22f) * thud + 0.10f * left * pedalNoiseLow_);
    }

    // How far the dampers of released keys may close: the sustain pedal's position (fully up =
    // 0 .. half-pedal .. fully down = 1), or 0 for notes the sostenuto holds
    float pedalDamperDepth() const { return std::clamp((0.75f - sustainLevel_) / 0.6f, 0.0f, 1.0f); }
    float damperDepthFor(const PhsVoice& v) const {
        return (sostenutoDown_ && v.isSostenutoHeld()) ? 0.0f : pedalDamperDepth();
    }
    // The sympathetic bank follows the tuning (the harp's tines are tuned like the voices)
    void updateSympatheticTuning(const float* targets) {
        const uint32_t gen = tuning_.generation();
        if (targets[kParamMasterTune] == sympKeyTune_ && gen == sympTuningGen_) return;
        sympKeyTune_ = targets[kParamMasterTune];
        sympTuningGen_ = gen;
        const double tuneHz = masterTuneHz(targets[kParamMasterTune]);
        for (int n = SympatheticBank::kLowKey; n <= SympatheticBank::kHighKey; ++n) {
            float c = 0.0f;
            const bool mapped = tuning_.centsFor(n, c);
            symp_.setKeyFrequency(n, mapped ? tuneHz * std::pow(2.0, (n - 69) / 12.0 + c / 1200.0) : 0.0);
        }
    }

    void updateReleasedDampers() {
        for (auto& v : voices_) {
            if (v.isActive() && !v.isKeyDown()) v.setDamper(damperDepthFor(v));
        }
    }

    // Hands a sounding voice's state to a fade-out slot (the quietest one if all are busy)
    void fadeOut(const PhsVoice& v) {
        if (!v.isActive()) return;
        int slot = 0;
        for (int k = 1; k < kFadeVoices; ++k) if (fadeGain_[k] < fadeGain_[slot]) slot = k;
        fadeVoices_[slot] = v;
        fadeGain_[slot] = 1.0f;
    }

    void publishScope() {
        const uint32_t seq = scopeSeq_.load(std::memory_order_relaxed);
        scopeSeq_.store(seq + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&scopePublished_, &scope_, sizeof(ScopeSnapshot));
        scopeSeq_.store(seq + 2, std::memory_order_release);
    }

    // ---- Expression bookkeeping -------------------------------------------
    struct ExprValues { float bend = 0.0f, pressure = 0.0f, slide = 0.5f; };

    void resetExpression() {
        chBend_.fill(0.0f);
        chPressure_.fill(0.0f);
        chSlide_.fill(0.5f);
        polyPressure_.fill(0.0f);
        noteTuning_.fill(0.0f);
        noteBrightness_.fill(-1.0f);
        globalBend_ = globalPressure_ = 0.0f;
    }

    ExprValues expressionFor(int channel, int note) const {
        ExprValues e;
        const float range = static_cast<float>(bendRangeSemis(targetParams_[kParamBendRange].load(std::memory_order_relaxed)));
        if (mpeEnabled()) {
            e.bend = chBend_[0] * 2.0f + (channel != 0 ? chBend_[channel] * range : 0.0f);
            e.pressure = std::max(chPressure_[0], channel != 0 ? chPressure_[channel] : 0.0f);
            e.slide = channel != 0 ? chSlide_[channel] : 0.5f;
        } else {
            e.bend = globalBend_ * range;
            e.pressure = globalPressure_;
        }
        e.bend += noteTuning_[note];
        e.pressure = std::max(e.pressure, polyPressure_[note]);
        if (noteBrightness_[note] >= 0.0f) e.slide = noteBrightness_[note];
        return e;
    }

    void refreshExpression() {
        for (auto& v : voices_) {
            if (!v.isActive() || v.isReleasing()) continue;
            const ExprValues e = expressionFor(v.getChannel(), v.getMidiNote());
            v.setExpression(e.bend, e.pressure, e.slide);
        }
    }

    // ---- Modulation matrix ------------------------------------------------
    float nextRandom() {
        rng_ = rng_ * 1664525u + 1013904223u;
        return static_cast<float>(rng_ >> 8) * (1.0f / 16777216.0f);
    }

    // Reads the slot and LFO settings once per block
    void prepareModulationBlock(const float* targets) {
        numSlots_ = 0;
        for (int i = 0; i < kNumModSlots; ++i) {
            const uint32_t base = kFirstModSlotParam + static_cast<uint32_t>(i) * 3;
            const int src = stepIndex(targets[base], kNumModSources - 1);
            const uint32_t dst = modDestParam(targets[base + 1]);
            // Easy Mod scales every slot: 0 turns the matrix off, the centre leaves it as set
            const float amt = modAmount(targets[base + 2]) * easyModScale(targets[kParamEasyMod]);
            if (src == kSrcNone || dst >= kNumParams || std::fabs(amt) < 0.002f) continue;
            slotSrc_[numSlots_] = src;
            slotDst_[numSlots_] = dst;
            slotAmt_[numSlots_] = amt;
            slotIndex_[numSlots_] = i;
            ++numSlots_;
        }
        modActive_ = numSlots_ > 0;
        lfoShape_[0] = stepIndex(targets[kParamLfo1Shape], 4);
        lfoShape_[1] = stepIndex(targets[kParamLfo2Shape], 4);
        lfoInc_[0] = syncedHz(lfoRateHz(targets[kParamLfo1Rate]), targets[kParamLfo1Sync], bpm_) / fs_;
        lfoInc_[1] = syncedHz(lfoRateHz(targets[kParamLfo2Rate]), targets[kParamLfo2Sync], bpm_) / fs_;
    }

    void advanceModulation() {
        for (int i = 0; i < 2; ++i) {
            lfoPhase_[i] += lfoInc_[i];
            if (lfoPhase_[i] >= 1.0f) {
                lfoPhase_[i] -= std::floor(lfoPhase_[i]);
                lfoHold_[i] = nextRandom() * 2.0f - 1.0f;
            }
            const float ph = lfoPhase_[i];
            switch (lfoShape_[i]) {
                case 0: lfoValue_[i] = std::sin(kTwoPi * ph); break;
                case 1: lfoValue_[i] = 1.0f - 4.0f * std::fabs(ph - 0.5f); break;
                case 2: lfoValue_[i] = 2.0f * ph - 1.0f; break;
                case 3: lfoValue_[i] = ph < 0.5f ? 1.0f : -1.0f; break;
                default: lfoValue_[i] = lfoHold_[i]; break;
            }
        }
    }

    float sourceValue(int src) const {
        switch (src) {
            case kSrcLfo1: return lfoValue_[0];
            case kSrcLfo2: return lfoValue_[1];
            case kSrcModWheel: return modWheel_;
            case kSrcPressure: return aftertouchLevel();
            case kSrcVelocity: return lastVelocity_;
            case kSrcKey: return std::clamp(lastKey_, 0.0f, 1.0f);
            case kSrcEnvelope: return std::clamp(envFollow_ * 2.0f, 0.0f, 1.0f);
            case kSrcRandom: return randomValue_;
            default: return 0.0f;
        }
    }

    float aftertouchLevel() const {
        float p = globalPressure_;
        for (float c : chPressure_) p = std::max(p, c);
        return p;
    }

    void publishModulation() {
        for (int i = 0; i < 2; ++i) {
            scope_.lfoPhase[i] = lfoPhase_[i];
            scope_.lfoValue[i] = lfoValue_[i];
        }
        scope_.pitchBend = mpeEnabled() ? chBend_[0] : globalBend_;
        scope_.modWheel = modWheel_;
        scope_.filterHz = effects_.filterHz();
        scope_.phaserHz[0] = effects_.phaserHz(false);
        scope_.phaserHz[1] = effects_.phaserHz(true);
        scope_.chorusPhase = effects_.chorusPhase();
        for (float& v : scope_.slotMod) v = 0.0f;
        for (int i = 0; i < numSlots_; ++i) scope_.slotMod[slotIndex_[i]] = slotAmt_[i] * sourceValue(slotSrc_[i]);
    }

    // Adds every active slot (source x amount) to its destination, then clamps what it touched
    void applyModulation(float* p) const {
        if (!modActive_) return;
        float delta[kNumParams] = {};
        for (int i = 0; i < numSlots_; ++i) delta[slotDst_[i]] += slotAmt_[i] * sourceValue(slotSrc_[i]);
        for (int i = 0; i < numSlots_; ++i) {
            const uint32_t d = slotDst_[i];
            p[d] = std::clamp(p[d] + delta[d], 0.0f, 1.0f);
            delta[d] = 0.0f; // a target shared by several slots is applied once
        }
    }

    float fs_ = 48000.0f;
    float smoothAlpha_ = 0.005f;

    std::array<std::atomic<float>, kNumParams> targetParams_{};
    std::array<float, kNumParams> smoothedParams_{};
    std::atomic<int> currentPreset_{0};
    std::atomic<bool> snapRequested_{false};
    PhsPresetManager presetManager_;

    // Undo / Redo history
    std::vector<UndoStep> undoStack_;
    std::vector<UndoStep> redoStack_;

    // MIDI Learn
    std::atomic<int32_t> learningParamId_{-1};
    std::array<std::atomic<int8_t>, kNumParams> paramToCc_{};
    std::array<std::atomic<int16_t>, 128> ccToParam_{}; // parameter ids pass 127

    std::array<PhsVoice, kMaxVoices> voices_{};
    static constexpr int kFadeVoices = 4;
    std::array<PhsVoice, kFadeVoices> fadeVoices_{};
    std::array<float, kFadeVoices> fadeGain_{};
    float fadeStep_ = 1.0f / 192.0f;
    PhsEffectsChain effects_;

    float sustainLevel_ = 0.0f;
    bool sostenutoDown_ = false, softPedal_ = false;
    bool offline_ = false;
    TuningTable tuning_;
    KeyVoicing keyVoicing_;
    mutable std::mutex cabinetMutex_; // never taken on the audio thread
    std::shared_ptr<const ImpulseResponse> cabinetIr_;
    std::atomic<uint32_t> cabinetGeneration_{0};
    std::atomic<bool> velLearning_{false};
    std::atomic<int> velLearnLow_{128}, velLearnHigh_{0};
    int pedalNoiseLeft_ = 0, pedalNoiseLength_ = 1;
    bool pedalNoiseDown_ = true;
    float pedalNoiseLow_ = 0.0f;
    SympatheticBank symp_;
    float sympKeyTune_ = -1.0f;
    uint32_t sympTuningGen_ = 0;
    static constexpr float kSympatheticGain = 0.12f;
    float modWheel_ = 0.0f;
    float bpm_ = 120.0f;

    // Per-note expression
    std::array<float, 16> chBend_{}, chPressure_{}, chSlide_{};
    std::array<float, 128> polyPressure_{}, noteTuning_{}, noteBrightness_{};
    float globalBend_ = 0.0f, globalPressure_ = 0.0f;

    // Modulation matrix
    bool modActive_ = false;
    bool hostModActive_ = false;
    std::array<float, kNumParams> hostMod_{};
    int numSlots_ = 0;
    int slotSrc_[kNumModSlots]{};
    uint32_t slotDst_[kNumModSlots]{};
    float slotAmt_[kNumModSlots]{};
    int slotIndex_[kNumModSlots]{};
    bool easyActive_ = false;
    int lfoShape_[2]{};
    float lfoInc_[2]{}, lfoPhase_[2]{}, lfoValue_[2]{}, lfoHold_[2]{};
    float lastVelocity_ = 0.0f, lastKey_ = 0.5f, randomValue_ = 0.0f;
    float envFollow_ = 0.0f, envAttack_ = 0.01f, envRelease_ = 0.0001f;
    uint32_t rng_ = 0x2545F491u;
    float modParams_[kNumParams]{};

    std::array<GuiMidiEvent, kGuiMidiRing> guiMidiRing_{};
    std::atomic<uint32_t> guiMidiWrite_{0};
    std::atomic<uint32_t> guiMidiRead_{0};

    std::atomic<uint64_t> activeNoteMaskLow_{0};
    std::atomic<uint64_t> activeNoteMaskHigh_{0};
    uint32_t scopeSampleCounter_ = 0;
    uint32_t silentSamples_ = 0;
    float hammerHold_ = 0.0f;
    std::array<float, kAnalyzerSize> analyzer_{};
    uint32_t analyzerPos_ = 0, grCounter_ = 0;
    ScopeSnapshot scope_{};
    ScopeSnapshot scopePublished_{};
    mutable ScopeSnapshot uiScope_{};
    std::atomic<uint32_t> scopeSeq_{0};
};

} // namespace phs
