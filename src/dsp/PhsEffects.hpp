#pragma once

#include "PhsParameters.hpp"
#include "wurli/WurliAmp.hpp"
#include "PhsCabinet.hpp"
#include "PhsReverb.hpp"
#include "PhsConvolver.hpp"
#include "PhsPedal.hpp"
#include <cmath>
#include <algorithm>
#include <array>
#include <vector>

namespace phs {

// Configures one band of the mastering EQ from the parameter array. Bands 0 and 3 can be shelves.
// Shared by the DSP and the editor's response curve.
inline void setupEqBand(wurli::Biquad& b, int band, const float* p, double fs) {
    const double f = std::min<double>(eqBandFreqHz(band, p[kEqFreqId[band]]), 0.45 * fs);
    const double gain = eqGainDb(p[kEqGainId[band]]);
    const double q = eqQ(p[kEqQId[band]]);
    const bool shelf = kEqShelfId[band] < kNumParams && stepIndex(p[kEqShelfId[band]], 1) == 1;
    if (shelf && band == 0) b.setLowShelf(f, q, gain, fs);
    else if (shelf) b.setHighShelf(f, q, gain, fs);
    else b.setPeaking(f, q, gain, fs);
}

// Level match: the 200A chain's plugin-level output against the suitcase chain
static constexpr float kAmp200AOutputTrim = 1.5f;

// Signal chain: envelope filter -> amp (Suitcase preamp + auto-pan, or the Wurlitzer
// 200A circuit with its LDR vibrato) -> cabinet -> tone stack -> phaser -> chorus ->
// echo -> reverb -> output.
class PhsEffectsChain {
public:
    void prepare(float sampleRate) {
        fs_ = std::max(8000.0f, sampleRate);
        dt_ = 1.0f / fs_;
        alphaLow_ = 1.0f - std::exp(-2.0f * 3.14159265f * 140.0f * dt_);
        alphaHigh_ = 1.0f - std::exp(-2.0f * 3.14159265f * 2800.0f * dt_);
        alphaRev_ = 1.0f - std::exp(-2.0f * 3.14159265f * 2000.0f * dt_);

        amp200A_.prepare(fs_);
        cabinet_.prepare(fs_);
        cabModel_.prepare(fs_);
        impulse_.prepare();
        pedal_.prepare(fs_);
        meterDecay_ = std::exp(-1.0f / (0.30f * fs_));
        // Spring tank: two springs of different length, 32-stage dispersive allpass each
        const int springBase[2] = {static_cast<int>(0.0331f * fs_), static_cast<int>(0.0413f * fs_)};
        for (int k = 0; k < 2; ++k) {
            springLen_[k] = std::max(64, springBase[k]);
            springBuf_[k].assign(springLen_[k], 0.0f);
        }

        // Echo: up to 1 s plus modulation headroom
        echoLen_ = static_cast<int>(1.1f * fs_) + 8;
        echoBufL_.assign(echoLen_, 0.0f);
        echoBufR_.assign(echoLen_, 0.0f);
        echoLpCoef_ = 1.0f - std::exp(-2.0f * 3.14159265f * 3200.0f * dt_);
        echoHpCoef_ = 1.0f - std::exp(-2.0f * 3.14159265f * 90.0f * dt_);
        echoTimeSlew_ = 1.0f - std::exp(-dt_ / 0.08f);
        wahAttack_ = 1.0f - std::exp(-dt_ / 0.002f);
        wahRelease_ = 1.0f - std::exp(-dt_ / 0.150f);
        rmsCoef_ = 1.0f - std::exp(-1.0f / (0.010f * fs_));
        sideEnvCoef_ = 1.0f - std::exp(-1.0f / (0.020f * fs_));
        limReleaseCoef_ = 1.0f - std::exp(-1.0f / (0.08f * fs_));

        preDelayL_.init(static_cast<int>(0.125f * fs_) + 4);
        preDelayR_.init(static_cast<int>(0.125f * fs_) + 4);
        studioHall_.prepare(fs_);
        plate_.prepare(fs_);
        bbdCoef_ = 1.0f - std::exp(-6.2831853f * 9000.0f / fs_);

        // Initialize BBD Chorus delay buffer (~50 ms max)
        const size_t chorusLen = static_cast<size_t>(0.06f * fs_) + 16;
        chorusBufL_.assign(chorusLen, 0.0f);
        chorusBufR_.assign(chorusLen, 0.0f);
        chorusWriteIdx_ = 0;

        // Initialize Stereo Reverb delay lines (scaled to sample rate)
        const float srScale = fs_ / 44100.0f;
        const int combBase[4] = {1116, 1356, 1491, 1617};
        const int apBase[2] = {225, 556};
        for (int i = 0; i < 4; ++i) {
            combLenL_[i] = std::max(64, static_cast<int>(combBase[i] * srScale));
            combLenR_[i] = std::max(64, static_cast<int>((combBase[i] + 23) * srScale));
            combBufL_[i].assign(combLenL_[i], 0.0f);
            combBufR_[i].assign(combLenR_[i], 0.0f);
            combIdxL_[i] = 0;
            combIdxR_[i] = 0;
            combFilterL_[i] = 0.0f;
            combFilterR_[i] = 0.0f;
        }
        for (int i = 0; i < 2; ++i) {
            apLenL_[i] = std::max(32, static_cast<int>(apBase[i] * srScale));
            apLenR_[i] = std::max(32, static_cast<int>((apBase[i] + 19) * srScale));
            apBufL_[i].assign(apLenL_[i], 0.0f);
            apBufR_[i].assign(apLenR_[i], 0.0f);
            apIdxL_[i] = 0;
            apIdxR_[i] = 0;
        }

        reset();
    }

    void reset() {
        lowStateL_ = 0.0f;
        lowStateR_ = 0.0f;
        highStateL_ = 0.0f;
        highStateR_ = 0.0f;
        preampXPrev_ = 0.0f;
        revLpState_ = 0.0f;

        tremPhase_ = 0.0f;
        phaserPhase_ = 0.0f;
        chorusPhase_ = 0.0f;
        phaserFbL_ = 0.0f;
        phaserFbR_ = 0.0f;
        ctrlCountdown_ = 0;
        lfoPrimed_ = false;
        toneBassParam_ = -1.0f;
        toneTrebleParam_ = -1.0f;
        compAttackParam_ = compReleaseParam_ = compHpfParam_ = limCeilParam_ = echoTimeParam_ = -1.0f;
        sideGainIn_ = sideGainOut_ = 0.0f;
        preDelayL_.clear();
        preDelayR_.clear();
        studioHall_.reset();
        plate_.reset();
        bbdLpL_ = bbdLpR_ = 0.0f;
        phaserStateL_.fill(0.0f);
        phaserStateR_.fill(0.0f);

        amp200A_.reset();
        for (int k = 0; k < 2; ++k) {
            std::fill(springBuf_[k].begin(), springBuf_[k].end(), 0.0f);
            springIdx_[k] = 0;
            springLp_[k] = springHp_[k] = 0.0f;
            for (auto& st : springAp_[k]) st = {0.0f, 0.0f};
        }
        meterL_ = meterR_ = satIn_ = satOut_ = 0.0f;
        compGrDb_ = 0.0f;
        cabModel_.reset();
        impulse_.reset();
        pedal_.reset();
        eqKey_ = -1.0f;
        for (auto& ch : eqBq_) for (auto& b : ch) b.reset();
        for (auto& a : eqActive_) a = false;
        scLpL_ = scLpR_ = rmsState_ = compGr_ = 0.0f;
        limGain_ = 1.0f;
        os1_.reset();
        os2_.reset();
        osStep_ = -1;
        cabinet_.reset();
        std::fill(echoBufL_.begin(), echoBufL_.end(), 0.0f);
        std::fill(echoBufR_.begin(), echoBufR_.end(), 0.0f);
        echoWrite_ = 0;
        echoTime_ = -1.0f;
        echoLpL_ = echoLpR_ = echoHpL_ = echoHpR_ = 0.0f;
        echoWowPhase_ = 0.0f;
        wahEnv_ = 0.0f;
        wahLow_ = wahBand_ = 0.0f;
        wahCounter_ = 0;
        std::fill(chorusBufL_.begin(), chorusBufL_.end(), 0.0f);
        std::fill(chorusBufR_.begin(), chorusBufR_.end(), 0.0f);
        for (int i = 0; i < 4; ++i) {
            std::fill(combBufL_[i].begin(), combBufL_[i].end(), 0.0f);
            std::fill(combBufR_[i].begin(), combBufR_[i].end(), 0.0f);
            combFilterL_[i] = 0.0f;
            combFilterR_[i] = 0.0f;
        }
        for (int i = 0; i < 2; ++i) {
            std::fill(apBufL_[i].begin(), apBufL_[i].end(), 0.0f);
            std::fill(apBufR_[i].begin(), apBufR_[i].end(), 0.0f);
        }
    }

    // Output meters (peak with a ~300 ms fall), compressor gain reduction in dB (<= 0) and the
    // amp stage's recent input / output peaks, for the editor
    float meterL() const { return meterL_; }
    float meterR() const { return meterR_; }
    // Where the moving effects are right now, for the editor's pictures
    float filterHz() const { return std::atan(wahG_) / (3.14159265f * dt_); }
    float phaserHz(bool right) const { return phaserCenter_ * std::exp2(0.5f * phaserDepth_ * std::sin(6.2831853f * (phaserPhase_ + (right ? phaserSpread_ : 0.0f)))); }
    float chorusPhase() const { return chorusPhase_; }
    float gainReductionDb() const { return compGrDb_; }
    float compLevelDb() const { return compLevelDb_; }
    float limiterReductionDb() const { return 20.0f * std::log10(limGain_ + 1e-9f); }
    float ampInLevel() const { return satIn_; }
    float ampOutLevel() const { return satOut_; }
    // The suitcase preamp's static transfer curve (what the editor plots)
    static float suitcaseTransfer(float x, float driveParam) {
        const float g = 1.0f + 6.5f * driveParam * driveParam;
        return suitcaseShape(x, driveParam, g) / std::sqrt(1.0f + 0.45f * (g - 1.0f));
    }

    // Offline bounce: the highest-quality paths regardless of the Quality setting
    void setOfflineRendering(bool offline) { offline_ = offline; }

    // Host tempo for the synced tremolo / phaser / echo (the engine updates it every block)
    void setTempo(float bpm) { bpm_ = std::clamp(bpm, 20.0f, 400.0f); }

    // The user's own cabinet (an impulse response prepared for this sample rate), from any other thread
    Convolver& impulse() { return impulse_; }
    const Convolver& impulse() const { return impulse_; }

    void processStereoSample(float monoIn, const float* params, float modWheel, float& outL, float& outR) {
        processStereoSample(monoIn, 0.0f, params, modWheel, outL, outR);
    }

    // sideIn: the keyboard's stereo spread (each voice times its pan position). The amp and
    // cabinet are one mono circuit, so the side signal skips them and follows their gain instead.
    void processStereoSample(float monoIn, float sideIn, const float* params, float modWheel, float& outL, float& outR) {
        const int modelType = std::clamp(static_cast<int>(std::round(params[kParamModelType] * 3.0f)), 0, 3);

        const bool amp200A = stepIndex(params[kParamAmpType], 1) == 1;

        // =========================================================================
        // 1. Envelope filter (auto-wah): resonant state-variable filter swept by the
        //    playing dynamics, in front of the amp like a pedal
        // =========================================================================
        float x = monoIn;
        // A stomp box comes first, straight after the instrument
        const int pedal = stepIndex(params[kParamPedalType], 3);
        if (pedal != kPedalOff) x = pedal_.process(x, pedal, params[kParamPedalAmount], params[kParamPedalTone], params[kParamPedalLevel]);
        const float wahAmount = switchOn(params[kParamWahOn]) ? params[kParamWahAmount] : 0.0f;
        if (wahAmount > 0.001f) {
            if (params[kParamWahRelease] != wahReleaseParam_) {
                wahReleaseParam_ = params[kParamWahRelease];
                wahRelease_ = 1.0f - std::exp(-dt_ / (0.001f * wahReleaseMs(wahReleaseParam_)));
            }
            const float level = std::fabs(x);
            wahEnv_ += (level > wahEnv_ ? wahAttack_ : wahRelease_) * (level - wahEnv_);
            if ((wahCounter_++ & 7) == 0) {
                const float drive = wahEnv_ * 4.0f * std::pow(2.0f, params[kParamWahSens] * 6.0f - 1.0f);
                const float sweep = std::clamp(drive / (1.0f + drive), 0.0f, 1.0f);
                const float range = 2.0f + 2.8f * wahAmount; // octaves
                // Up: rests at the base frequency and opens with the playing; down: the reverse
                const float oct = stepIndex(params[kParamWahDir], 1) == 1 ? (1.0f - sweep) * range : sweep * range;
                const float fc = std::min(wahBaseHz(params[kParamWahFreq]) * std::pow(2.0f, oct), 0.40f * fs_);
                wahG_ = std::tan(3.14159265f * fc * dt_);
            }
            const float k = 1.0f / wahQ(params[kParamWahReso]);
            const float a1 = 1.0f / (1.0f + wahG_ * (wahG_ + k));
            const float v3 = x - wahLow_;
            const float v1 = a1 * wahBand_ + wahG_ * a1 * v3;
            const float v2 = wahLow_ + wahG_ * v1;
            wahBand_ = 2.0f * v1 - wahBand_;
            wahLow_ = 2.0f * v2 - wahLow_;
            // The band output peaks at Q, so the single modes are levelled against it
            float wet;
            switch (stepIndex(params[kParamWahMode], 3)) {
                case 1: wet = v2 * std::min(1.0f, 2.0f * std::sqrt(k)); break;   // low-pass
                case 2: wet = 3.0f * std::sqrt(k) * v1; break;                   // band-pass (peak 3 sqrt(Q), as loud as classic)
                case 3: wet = x - k * v1 - v2; break;                            // high-pass
                default: wet = 0.7f * v2 + 1.1f * v1; break;                     // classic
            }
            x = x + wahAmount * (wet - x);
        }

        // =========================================================================
        // 2. Amp stage
        // =========================================================================
        float ampOut;
        if (amp200A) {
            // Wurlitzer 200A: pickup volts into the DK preamp, LDR vibrato inside its
            // feedback loop, volume pot, power amp (OpenWurli). Drive = the volume pot.
            amp200A_.setVolume(wurliVolumePot(params[kParamPreampDrive]));
            amp200A_.setTremoloDepth(switchOn(params[kParamTremOn]) ? std::clamp(params[kParamTremoloDepth] + 0.75f * modWheel, 0.0f, 1.0f) : 0.0f);
            amp200A_.setTremoloRateScale(syncedHz(tremoloRateHz(params[kParamTremoloRate]), params[kParamTremSync], bpm_) / wurli::Tremolo::kNaturalRateHz);
            ampOut = static_cast<float>(amp200A_.process(x / (kVoiceUnitsPerVolt * kVoiceMixGain))) * kAmp200AOutputTrim;
        } else {
            // Suitcase / stage preamp: smooth tube-JFET saturation with 2nd-harmonic bloom,
            // run 2x / 4x oversampled (Quality) so the saturation does not fold back as aliasing
            // An offline bounce always takes the 4x path
            ampOut = processSuitcasePreamp(x, params[kParamPreampDrive], offline_ ? 2 : stepIndex(params[kParamQuality], 2));
        }

        // Speaker cabinet (OpenWurli speaker model; 0 = flat DI)
        const int cabType = stepIndex(params[kParamCabType], 9);
        if (impulse_.isReady() && switchOn(params[kParamCabIrOn])) {
            ampOut = impulse_.process(ampOut);
        } else if (cabType == 0) {
            cabinet_.setCharacter(params[kParamCabinet]);
            ampOut = static_cast<float>(cabinet_.process(ampOut));
        } else {
            // A miked cabinet is always in the signal; the Cabinet knob becomes its drive
            cabModel_.configure(cabType, params[kParamCabMic], params[kParamCabDistance], params[kParamCabRoom], params[kParamCabinet]);
            ampOut = cabModel_.process(ampOut);
        }

        // =========================================================================
        // 3. Passive Baxandall Bass & Treble Tone Stack (+/- 16 dB at 140 Hz / 2.8 kHz)
        // =========================================================================
        if (params[kParamBassBoost] != toneBassParam_) {
            toneBassParam_ = params[kParamBassBoost];
            bassGain_ = std::pow(10.0f, eqDb(toneBassParam_) / 20.0f) - 1.0f;
        }
        if (params[kParamTrebleBoost] != toneTrebleParam_) {
            toneTrebleParam_ = params[kParamTrebleBoost];
            trebleGain_ = std::pow(10.0f, eqDb(toneTrebleParam_) / 20.0f) - 1.0f;
        }
        lowStateL_ += alphaLow_ * (ampOut - lowStateL_);
        highStateL_ += alphaHigh_ * (ampOut - highStateL_);
        const float highBand = ampOut - highStateL_;

        float sigL = ampOut + bassGain_ * lowStateL_ + trebleGain_ * highBand;

        float sigR = sigL;
        if (sideIn != 0.0f || sideGainIn_ > 1e-9f) {
            // Side level tracks the amp + cabinet + tone gain (their envelopes, ~20 ms)
            sideGainIn_ += sideEnvCoef_ * (std::fabs(monoIn) - sideGainIn_);
            sideGainOut_ += sideEnvCoef_ * (std::fabs(sigL) - sideGainOut_);
            const float g = std::min(8.0f, sideGainOut_ / (sideGainIn_ + 1e-6f));
            const float side = sideIn * g;
            sigL -= side;
            sigR += side;
        }

        // Control-rate LFOs: the transcendental maths behind every modulator is evaluated
        // once per kCtrlRate samples and linearly ramped, which is inaudible at <12 Hz rates.
        const float tremDepth = switchOn(params[kParamTremOn]) ? std::clamp(params[kParamTremoloDepth] + 0.75f * modWheel, 0.0f, 1.0f) : 0.0f;
        if (ctrlCountdown_ == 0) {
            updateControlRateLfos(params, modelType, tremDepth);
        }
        --ctrlCountdown_;
        for (int i = 0; i < kNumLfoOutputs; ++i) {
            lfoCur_[i] += lfoInc_[i];
        }

        // =========================================================================
        // 3. 4-Stage Optical All-Pass Phaser
        // =========================================================================
        const float phaserMix = switchOn(params[kParamPhaserOn]) ? params[kParamPhaserMix] : 0.0f;
        if (phaserMix > 0.001f) {
            const float aL = lfoCur_[kLfoPhaserAL];
            const float aR = lfoCur_[kLfoPhaserAR];
            const float fb = phaserFeedback(params[kParamPhaserFeedback]);
            const int stages = phaserStages(params[kParamPhaserStages]);

            float yL = sigL + fb * phaserFbL_;
            float yR = sigR + fb * phaserFbR_;

            for (int s = 0; s < stages; ++s) {
                const float nextL = aL * yL + phaserStateL_[s];
                phaserStateL_[s] = yL - aL * nextL;
                yL = nextL;

                const float nextR = aR * yR + phaserStateR_[s];
                phaserStateR_[s] = yR - aR * nextR;
                yR = nextR;
            }
            phaserFbL_ = std::tanh(yL);
            phaserFbR_ = std::tanh(yR);

            sigL = sigL * (1.0f - 0.5f * phaserMix) + yL * (0.5f * phaserMix);
            sigR = sigR * (1.0f - 0.5f * phaserMix) + yR * (0.5f * phaserMix);
        }

        // =========================================================================
        // 4. Suitcase Stereo Opto-Tremolo / Wurlitzer 200A Vibrato
        // =========================================================================
        if (!amp200A && tremDepth > 0.001f) {
            sigL *= lfoCur_[kLfoTremL];
            sigR *= lfoCur_[kLfoTremR];
        }

        // =========================================================================
        // 5. Vintage BBD Stereo Tri-Chorus (Dyno-My-Piano style)
        // =========================================================================
        const float chorusMix = switchOn(params[kParamChorusOn]) ? params[kParamChorusMix] : 0.0f;
        if (chorusMix > 0.001f && !chorusBufL_.empty()) {
            const size_t bufSize = chorusBufL_.size();
            chorusBufL_[chorusWriteIdx_] = sigL;
            chorusBufR_[chorusWriteIdx_] = sigR;

            float wetL, wetR;
            if (stepIndex(params[kParamChorusMode], 1) == 1) {
                // Tri-chorus: three BBD taps whose delays sweep 120 degrees apart, panned left /
                // centre / right, through the BBD's anti-alias low-pass
                const float t0 = readFractionalDelay(chorusBufL_, chorusWriteIdx_, lfoCur_[kLfoTri0]);
                const float t1 = 0.5f * (readFractionalDelay(chorusBufL_, chorusWriteIdx_, lfoCur_[kLfoTri1]) +
                                         readFractionalDelay(chorusBufR_, chorusWriteIdx_, lfoCur_[kLfoTri1]));
                const float t2 = readFractionalDelay(chorusBufR_, chorusWriteIdx_, lfoCur_[kLfoTri2]);
                bbdLpL_ += bbdCoef_ * (0.75f * (t0 + 0.55f * t1) - bbdLpL_);
                bbdLpR_ += bbdCoef_ * (0.75f * (t2 + 0.55f * t1) - bbdLpR_);
                wetL = bbdLpL_;
                wetR = bbdLpR_;
            } else {
                wetL = readFractionalDelay(chorusBufL_, chorusWriteIdx_, lfoCur_[kLfoChorusDL]);
                wetR = readFractionalDelay(chorusBufR_, chorusWriteIdx_, lfoCur_[kLfoChorusDR]);
            }

            if (++chorusWriteIdx_ >= bufSize) chorusWriteIdx_ = 0;
            // Width: the wet signal's side part, 0 (mono) .. 2x
            const float width = 2.0f * params[kParamChorusWidth];
            const float wetMid = 0.5f * (wetL + wetR), wetSide = 0.5f * (wetL - wetR) * width;
            wetL = wetMid + wetSide;
            wetR = wetMid - wetSide;

            sigL = sigL * (1.0f - 0.45f * chorusMix) + wetL * (0.55f * chorusMix);
            sigR = sigR * (1.0f - 0.45f * chorusMix) + wetR * (0.55f * chorusMix);
        }

        // =========================================================================
        // 6. Tape / BBD echo: filtered, saturating feedback with ping-pong spread
        // =========================================================================
        const float echoMix = switchOn(params[kParamEchoOn]) ? params[kParamDelayMix] : 0.0f;
        if (echoMix > 0.001f) {
            if (params[kParamDelayTime] != echoTimeParam_ || params[kParamEchoSync] != echoSyncParam_ || bpm_ != echoBpm_) {
                echoTimeParam_ = params[kParamDelayTime];
                echoSyncParam_ = params[kParamEchoSync];
                echoBpm_ = bpm_;
                echoTarget_ =syncedSeconds(delayTimeSec(params[kParamDelayTime]), params[kParamEchoSync], bpm_) * fs_;
            }
            const float target = echoTarget_;
            if (echoTime_ < 0.0f) echoTime_ = target;
            echoTime_ += echoTimeSlew_ * (target - echoTime_); // glides like a tape speed change
            echoWowPhase_ += 0.55f * dt_;
            if (echoWowPhase_ >= 1.0f) echoWowPhase_ -= 1.0f;
            const float wow = 0.0006f * fs_ * std::sin(6.2831853f * echoWowPhase_);
            const float dl = std::clamp(echoTime_ + wow, 4.0f, static_cast<float>(echoLen_ - 4));
            const float dr = std::clamp(echoTime_ * 1.012f - wow, 4.0f, static_cast<float>(echoLen_ - 4));
            const float tapL = readDelay(echoBufL_, echoWrite_, dl);
            const float tapR = readDelay(echoBufR_, echoWrite_, dr);
            const float fb = params[kParamDelayFeedback] * 0.95f;
            // tone-shaped, gently saturated repeats with a little cross-feed
            echoLpL_ += echoLpCoef_ * (tapL - echoLpL_);
            echoLpR_ += echoLpCoef_ * (tapR - echoLpR_);
            echoHpL_ += echoHpCoef_ * (echoLpL_ - echoHpL_);
            echoHpR_ += echoHpCoef_ * (echoLpR_ - echoHpR_);
            const float repL = echoLpL_ - echoHpL_, repR = echoLpR_ - echoHpR_;
            echoBufL_[echoWrite_] = std::tanh(sigL + fb * (0.8f * repL + 0.2f * repR));
            echoBufR_[echoWrite_] = std::tanh(sigR + fb * (0.8f * repR + 0.2f * repL));
            if (++echoWrite_ >= echoLen_) echoWrite_ = 0;
            sigL += echoMix * tapL;
            sigR += echoMix * tapR;
        } else {
            echoTime_ = -1.0f;
        }

        // =========================================================================
        // 7. Stereo Spring / Hall Reverb
        // =========================================================================
        const float revMix = switchOn(params[kParamReverbOn]) ? params[kParamReverbMix] : 0.0f;
        const int revAlgo = reverbAlgo(params[kParamReverbType]);
        // Pre-delay (shared by every reverb); 0 ms reads the current sample
        float preL = sigL, preR = sigR;
        if (revMix > 0.001f) {
            preDelayL_.push(sigL);
            preDelayR_.push(sigR);
            const int pd = static_cast<int>(preDelayMs(params[kParamReverbPreDelay]) * 0.001f * fs_);
            if (pd > 0) {
                preL = preDelayL_.tap(pd + 1);
                preR = preDelayR_.tap(pd + 1);
            }
        }
        if (revMix > 0.001f && (revAlgo == kRevStudioHall || revAlgo == kRevPlate)) {
            float wl, wr;
            const float damping = 0.35f + 0.3f * (1.0f - params[kParamReverbDecay]);
            if (revAlgo == kRevStudioHall) studioHall_.process(preL * 0.5f, preR * 0.5f, params[kParamReverbDecay], damping, wl, wr);
            else plate_.process(preL * 0.5f, preR * 0.5f, params[kParamReverbDecay], damping, wl, wr);
            sigL = sigL * (1.0f - 0.40f * revMix) + wl * (0.85f * revMix);
            sigR = sigR * (1.0f - 0.40f * revMix) + wr * (0.85f * revMix);
        } else if (revMix > 0.001f && revAlgo == kRevSpring) {
            // Spring tank: dispersive allpass chains in feedback delay loops give the "boing" chirp
            const float g = 0.55f + 0.38f * params[kParamReverbDecay];
            const float in = (preL + preR) * 0.5f * 0.5f;
            float wet[2];
            for (int k = 0; k < 2; ++k) {
                float y = springBuf_[k][springIdx_[k]];
                for (auto& st : springAp_[k]) {
                    const float o = kSpringAllpass * y + st.x1 - kSpringAllpass * st.y1;
                    st.x1 = y;
                    st.y1 = o;
                    y = o;
                }
                springLp_[k] += 0.42f * (y - springLp_[k]);
                float w = in + g * springLp_[k];
                springHp_[k] += 0.003f * (w - springHp_[k]);
                w -= springHp_[k];
                springBuf_[k][springIdx_[k]] = std::tanh(w);
                if (++springIdx_[k] >= springLen_[k]) springIdx_[k] = 0;
                wet[k] = springLp_[k];
            }
            sigL = sigL * (1.0f - 0.30f * revMix) + wet[0] * (0.90f * revMix) + wet[1] * (0.25f * revMix);
            sigR = sigR * (1.0f - 0.30f * revMix) + wet[1] * (0.90f * revMix) + wet[0] * (0.25f * revMix);
        } else if (revMix > 0.001f) {
            const float revDecay = 0.35f + 0.58f * params[kParamReverbDecay];
            const float damp = 0.58f; // Warm high-frequency acoustic damping
            const float revInRaw = (preL + preR) * 0.15f;
            revLpState_ += alphaRev_ * (revInRaw - revLpState_);
            const float revInL = revLpState_;
            const float revInR = revLpState_;

            float sumL = 0.0f;
            float sumR = 0.0f;
            for (int i = 0; i < 4; ++i) {
                // Left Comb
                const float outCombL = combBufL_[i][combIdxL_[i]];
                combFilterL_[i] = outCombL * (1.0f - damp) + combFilterL_[i] * damp;
                combBufL_[i][combIdxL_[i]] = revInL + combFilterL_[i] * revDecay;
                if (++combIdxL_[i] >= combLenL_[i]) combIdxL_[i] = 0;
                sumL += outCombL;

                // Right Comb
                const float outCombR = combBufR_[i][combIdxR_[i]];
                combFilterR_[i] = outCombR * (1.0f - damp) + combFilterR_[i] * damp;
                combBufR_[i][combIdxR_[i]] = revInR + combFilterR_[i] * revDecay;
                if (++combIdxR_[i] >= combLenR_[i]) combIdxR_[i] = 0;
                sumR += outCombR;
            }

            sumL *= 0.25f;
            sumR *= 0.25f;

            // 2 Series All-pass diffusers per channel
            for (int i = 0; i < 2; ++i) {
                const float bufOutL = apBufL_[i][apIdxL_[i]];
                const float newL = -sumL + bufOutL;
                apBufL_[i][apIdxL_[i]] = sumL + bufOutL * 0.5f;
                if (++apIdxL_[i] >= apLenL_[i]) apIdxL_[i] = 0;
                sumL = newL;

                const float bufOutR = apBufR_[i][apIdxR_[i]];
                const float newR = -sumR + bufOutR;
                apBufR_[i][apIdxR_[i]] = sumR + bufOutR * 0.5f;
                if (++apIdxR_[i] >= apLenR_[i]) apIdxR_[i] = 0;
                sumR = newR;
            }

            sigL = sigL * (1.0f - 0.50f * revMix) + sumL * (0.65f * revMix);
            sigR = sigR * (1.0f - 0.50f * revMix) + sumR * (0.65f * revMix);
        }

        // Mastering EQ: four bands (low shelf / bell, two bells, high shelf / bell), stereo-linked
        {
            float key = 0.0f;
            for (int b = 0; b < 4; ++b) key += params[kEqFreqId[b]] * (3.1f + b) + params[kEqGainId[b]] * (7.3f + b) + params[kEqQId[b]] * (1.7f + b);
            key += params[kParamEqB1Shelf] * 11.0f + params[kParamEqB4Shelf] * 13.0f;
            const bool changed = key != eqKey_;
            eqKey_ = key;
            const bool eqOn = switchOn(params[kParamEqOn]);
            for (int b = 0; b < 4; ++b) {
                const bool active = eqOn && std::fabs(eqGainDb(params[kEqGainId[b]])) > 0.05f;
                if (changed) {
                    setupEqBand(eqBq_[0][b], b, params, fs_);
                    eqBq_[1][b].copyCoefficients(eqBq_[0][b]); // same coefficients, own state
                }
                if (active != eqActive_[b]) {
                    // A band switches in at ~0 dB, where it is near-transparent: start it from rest,
                    // not from whatever it held when it last switched out
                    eqActive_[b] = active;
                    eqBq_[0][b].reset();
                    eqBq_[1][b].reset();
                }
                if (active) {
                    sigL = static_cast<float>(eqBq_[0][b].process(sigL));
                    sigR = static_cast<float>(eqBq_[1][b].process(sigR));
                }
            }
        }

        // Bus compressor: stereo-linked, peak or RMS detector with a sidechain high-pass, soft knee,
        // attack / release, manual and automatic make-up, and a parallel mix
        const float compMix = switchOn(params[kParamCompOn]) ? params[kParamCompAmount] : 0.0f;
        if (compMix > 0.001f) {
            const float thr = compThreshDb(params[kParamCompThresh]);
            const float ratio = compRatio(params[kParamCompRatio]);
            const float knee = compKneeDb(params[kParamCompKnee]);
            // Time constants only change with their knobs
            if (params[kParamCompAttack] != compAttackParam_) {
                compAttackParam_ = params[kParamCompAttack];
                compAttackCoef_ = 1.0f - std::exp(-1.0f / (0.001f * compAttackMs(compAttackParam_) * fs_));
            }
            if (params[kParamCompRelease] != compReleaseParam_) {
                compReleaseParam_ = params[kParamCompRelease];
                compReleaseCoef_ = 1.0f - std::exp(-1.0f / (0.001f * compReleaseMs(compReleaseParam_) * fs_));
            }
            const float attack = compAttackCoef_, release = compReleaseCoef_;
            // Sidechain: high-pass the detector so bass does not pump the whole mix
            float dL = sigL, dR = sigR;
            if (params[kParamCompHpf] > 0.01f) {
                if (params[kParamCompHpf] != compHpfParam_) {
                    compHpfParam_ = params[kParamCompHpf];
                    compHpfCoef_ = std::exp(-6.2831853f * compHpfHz(compHpfParam_) / fs_);
                }
                const float a = compHpfCoef_;
                scLpL_ = (1.0f - a) * dL + a * scLpL_;
                scLpR_ = (1.0f - a) * dR + a * scLpR_;
                dL -= scLpL_;
                dR -= scLpR_;
            }
            float level;
            if (stepIndex(params[kParamCompDetect], 1) == 1) {
                const float e = 0.5f * (dL * dL + dR * dR);
                rmsState_ += rmsCoef_ * (e - rmsState_);
                level = std::sqrt(rmsState_);
            } else {
                level = std::max(std::fabs(dL), std::fabs(dR));
            }
            compLevelDb_ = 20.0f * std::log10(level + 1e-9f);
            const float over = compLevelDb_ - thr;
            const float grTarget = compStaticGrDb(over, ratio, knee);
            compGr_ += (grTarget < compGr_ ? attack : release) * (grTarget - compGr_);
            const float autoGain = stepIndex(params[kParamCompAuto], 1) ? -thr * (1.0f - 1.0f / ratio) * 0.5f : 0.0f;
            const float gain = dbToGain(compGr_ + autoGain + compMakeupDb(params[kParamCompMakeup]));
            sigL += compMix * (sigL * gain - sigL);
            sigR += compMix * (sigR * gain - sigR);
            compGrDb_ = compGr_;
        } else {
            compGr_ += 0.002f * (0.0f - compGr_);
            compGrDb_ = compGr_;
            compLevelDb_ = -90.0f;
            rmsState_ = 0.0f;
        }

        // Master output gain, then the limiter (instant attack, smooth release) and a gentle safety clipper
        const float masterGain = params[kParamMasterVolume] * 1.25f;
        sigL *= masterGain;
        sigR *= masterGain;
        if (stepIndex(params[kParamLimOn], 1) == 1) {
            if (params[kParamLimCeil] != limCeilParam_) {
                limCeilParam_ = params[kParamLimCeil];
                limCeilLin_ = dbToGain(limCeilDb(limCeilParam_));
            }
            const float ceilLin = limCeilLin_;
            const float peak = std::max(std::fabs(sigL), std::fabs(sigR));
            const float want = peak > ceilLin ? ceilLin / peak : 1.0f;
            limGain_ = want < limGain_ ? want : limGain_ + limReleaseCoef_ * (1.0f - limGain_);
            sigL *= limGain_;
            sigR *= limGain_;
        } else {
            limGain_ += 0.01f * (1.0f - limGain_);
        }
        outL = softLimit(sigL);
        outR = softLimit(sigR);
        meterL_ = std::max(std::fabs(outL), meterL_ * meterDecay_);
        meterR_ = std::max(std::fabs(outR), meterR_ * meterDecay_);
    }

private:
    static float suitcaseShape(float x, float driveParam, float driveGain) {
        const float xDriven = x * driveGain;
        const float x2 = xDriven * xDriven;
        const float asym = 0.12f * driveParam * (x2 / (1.0f + 0.6f * x2));
        return (xDriven + asym) / std::sqrt(1.0f + 0.75f * x2);
    }

    float processSuitcasePreamp(float x, float driveParam, int qualityStep) {
        const float driveGain = 1.0f + 6.5f * driveParam * driveParam;
        const float norm = 1.0f / std::sqrt(1.0f + 0.45f * (driveGain - 1.0f));
        satIn_ = std::max(std::fabs(x), satIn_ * meterDecay_);
        if (qualityStep != osStep_) {
            osStep_ = qualityStep;
            os1_.reset();
            os2_.reset();
        }
        if (qualityStep == 0) {
            const float y0 = suitcaseShape(x, driveParam, driveGain) * norm;
            satOut_ = std::max(std::fabs(y0), satOut_ * meterDecay_);
            return y0;
        }

        double u0, u1;
        os1_.upsample(x, u0, u1);
        double y;
        if (qualityStep == 1) {
            y = os1_.downsample(suitcaseShape(static_cast<float>(u0), driveParam, driveGain),
                                suitcaseShape(static_cast<float>(u1), driveParam, driveGain));
        } else {
            double a0, a1, b0, b1;
            os2_.upsample(u0, a0, a1);
            const double ya = os2_.downsample(suitcaseShape(static_cast<float>(a0), driveParam, driveGain),
                                              suitcaseShape(static_cast<float>(a1), driveParam, driveGain));
            os2_.upsample(u1, b0, b1);
            const double yb = os2_.downsample(suitcaseShape(static_cast<float>(b0), driveParam, driveGain),
                                              suitcaseShape(static_cast<float>(b1), driveParam, driveGain));
            y = os1_.downsample(ya, yb);
        }
        satOut_ = std::max(std::fabs(static_cast<float>(y) * norm), satOut_ * meterDecay_);
        return static_cast<float>(y) * norm;
    }

    static constexpr int kCtrlRate = 16;
    enum LfoOutput { kLfoPhaserAL, kLfoPhaserAR, kLfoTremL, kLfoTremR, kLfoChorusDL, kLfoChorusDR,
                     kLfoTri0, kLfoTri1, kLfoTri2, kNumLfoOutputs };

    // Advances every modulator by one control period and sets per-sample ramps toward
    // the values at the end of that period.
    void updateControlRateLfos(const float* params, int modelType, float tremDepth) {
        if (!lfoPrimed_) {
            evalLfoOutputs(modelType, tremDepth, lfoCur_.data());
            lfoPrimed_ = true;
        }

        const float period = static_cast<float>(kCtrlRate) * dt_;
        phaserPhase_ += syncedHz(phaserRateHz(params[kParamPhaserRate]), params[kParamPhaserSync], bpm_) * period;
        if (phaserPhase_ >= 1.0f) phaserPhase_ -= 1.0f;
        phaserCenter_ = phaserCenterHz(params[kParamPhaserCenter]);
        phaserDepth_ = phaserDepthOct(params[kParamPhaserDepth]);
        phaserSpread_ = 0.5f * params[kParamPhaserSpread];
        chorusDepth_ = 2.0f * params[kParamChorusDepth];
        chorusBaseMs_ = chorusDelayMs(params[kParamChorusDelay]);
        tremPhase_ += syncedHz(tremoloRateHz(params[kParamTremoloRate]), params[kParamTremSync], bpm_) * period;
        if (tremPhase_ >= 1.0f) tremPhase_ -= 1.0f;
        chorusPhase_ += chorusRateHz(params[kParamChorusRate]) * period;
        if (chorusPhase_ >= 1.0f) chorusPhase_ -= 1.0f;

        float target[kNumLfoOutputs];
        evalLfoOutputs(modelType, tremDepth, target);

        const float invCtrl = 1.0f / static_cast<float>(kCtrlRate);
        for (int i = 0; i < kNumLfoOutputs; ++i) {
            lfoInc_[i] = (target[i] - lfoCur_[i]) * invCtrl;
        }
        ctrlCountdown_ = kCtrlRate;
    }

    void evalLfoOutputs(int modelType, float tremDepth, float* out) const {
        // Phaser all-pass coefficients
        {
            // The sweep spans phaserDepth_ octaves around the centre; the right side runs
            // phaserSpread_ of a cycle behind the left
            const float lfoL = std::sin(6.2831853f * phaserPhase_);
            const float lfoR = std::sin(6.2831853f * (phaserPhase_ + phaserSpread_));
            const float fL = phaserCenter_ * std::exp2(0.5f * phaserDepth_ * lfoL);
            const float fR = phaserCenter_ * std::exp2(0.5f * phaserDepth_ * lfoR);
            const float tL = std::tan(3.14159265f * std::min(fL, 0.4f * fs_) * dt_);
            const float tR = std::tan(3.14159265f * std::min(fR, 0.4f * fs_) * dt_);
            out[kLfoPhaserAL] = (1.0f - tL) / (1.0f + tL);
            out[kLfoPhaserAR] = (1.0f - tR) / (1.0f + tR);
        }

        // Tremolo / auto-pan gains
        if (modelType == 2) {
            // Wurlitzer 200A Opto/Twin-Diode Vibrato (primarily mono amplitude modulation + subtle stereo width)
            const float sL = std::sin(6.2831853f * tremPhase_);
            const float sR = std::sin(6.2831853f * (tremPhase_ + 0.08f));
            // Asymmetric optical lamp curve
            out[kLfoTremL] = 1.0f - tremDepth * 0.68f * (0.5f + 0.5f * std::tanh(1.5f * sL));
            out[kLfoTremR] = 1.0f - tremDepth * 0.68f * (0.5f + 0.5f * std::tanh(1.5f * sR));
        } else {
            // Rhodes Suitcase Stereo Auto-Pan with incandescent bulb thermal filament lag
            const float sL = std::sin(6.2831853f * tremPhase_);
            out[kLfoTremL] = 1.0f - tremDepth * 0.82f * (0.5f + 0.5f * std::tanh(1.8f * sL));
            out[kLfoTremR] = 1.0f - tremDepth * 0.82f * (0.5f + 0.5f * std::tanh(-1.8f * sL));
        }

        // BBD chorus delay times (in samples)
        const float modL = 0.5f + 0.5f * std::sin(6.2831853f * chorusPhase_);
        const float modR = 0.5f + 0.5f * std::cos(6.2831853f * chorusPhase_);
        // Base delay and depth from the knobs (at their defaults: 7.5 / 8.5 ms + 4.5 ms dual,
        // 6 ms + 5 ms tri), kept inside the 60 ms line
        const float maxMs = 55.0f;
        out[kLfoChorusDL] = std::min(maxMs, chorusBaseMs_ + 4.5f * chorusDepth_ * modL) * 0.001f * fs_;
        out[kLfoChorusDR] = std::min(maxMs, chorusBaseMs_ + 1.0f + 4.5f * chorusDepth_ * modR) * 0.001f * fs_;
        for (int k = 0; k < 3; ++k) {
            const float mk = 0.5f + 0.5f * std::sin(6.2831853f * (chorusPhase_ + k / 3.0f));
            out[kLfoTri0 + k] = std::min(maxMs, std::max(0.5f, chorusBaseMs_ - 1.5f) + 5.0f * chorusDepth_ * mk) * 0.001f * fs_;
        }
    }

    static inline float evalPreampAntideriv(float x) {
        // Antiderivative of tanh(x) + 0.12 * x / (1 + x^2)^2
        // int tanh(x) dx = log(cosh(x)), which is |x| + log(1 + exp(-2|x|)) - log(2)
        const float ax = std::fabs(x);
        const float logCosh = ax + std::log(1.0f + std::exp(-2.0f * ax)) - 0.69314718f;
        const float asymTerm = -0.06f / (1.0f + x * x);
        return logCosh + asymTerm;
    }

    static inline float dbToGain(float db) { return std::exp(db * 0.115129255f); } // 10^(dB/20)

    static inline float softLimit(float x) {
        if (x > 2.5f) return 1.0f;
        if (x < -2.5f) return -1.0f;
        return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
    }

    static inline float readDelay(const std::vector<float>& buf, int writeIdx, float delaySamples) {
        const int n = static_cast<int>(buf.size());
        float pos = static_cast<float>(writeIdx) - delaySamples;
        if (pos < 0.0f) pos += static_cast<float>(n);
        int i0 = static_cast<int>(pos);
        const float frac = pos - static_cast<float>(i0);
        if (i0 >= n) i0 -= n;
        const int i1 = (i0 + 1 < n) ? i0 + 1 : 0;
        return buf[i0] + frac * (buf[i1] - buf[i0]);
    }

    static inline float readFractionalDelay(const std::vector<float>& buf, size_t writeIdx, float delaySamples) {
        const size_t N = buf.size();
        float readPos = static_cast<float>(writeIdx) - delaySamples;
        if (readPos < 0.0f) readPos += static_cast<float>(N);
        size_t idx0 = static_cast<size_t>(readPos);
        const float frac = readPos - static_cast<float>(idx0);
        if (idx0 >= N) idx0 -= N;
        const size_t idx1 = (idx0 + 1 < N) ? idx0 + 1 : 0;
        return buf[idx0] * (1.0f - frac) + buf[idx1] * frac;
    }

    float fs_ = 48000.0f;
    float dt_ = 1.0f / 48000.0f;
    float alphaLow_ = 0.0f;
    float alphaHigh_ = 0.0f;
    float alphaRev_ = 0.0f;

    float toneBassParam_ = -1.0f;
    float toneTrebleParam_ = -1.0f;
    float bassGain_ = 0.0f;
    float trebleGain_ = 0.0f;

    int ctrlCountdown_ = 0;
    bool lfoPrimed_ = false;
    std::array<float, kNumLfoOutputs> lfoCur_{};
    std::array<float, kNumLfoOutputs> lfoInc_{};

    float meterL_ = 0.0f, meterR_ = 0.0f, meterDecay_ = 0.9999f;
    float satIn_ = 0.0f, satOut_ = 0.0f;
    float compGrDb_ = 0.0f;
    CabinetModel cabModel_;
    wurli::Biquad eqBq_[2][4];
    float eqKey_ = -1.0f;
    bool eqActive_[4] = {};
    float scLpL_ = 0.0f, scLpR_ = 0.0f, rmsState_ = 0.0f, compGr_ = 0.0f, compLevelDb_ = -90.0f;
    float limGain_ = 1.0f;
    // Cached coefficients, recomputed when their knob moves
    float rmsCoef_ = 0.0f, limReleaseCoef_ = 0.0f;
    float sideEnvCoef_ = 0.0f, sideGainIn_ = 0.0f, sideGainOut_ = 0.0f;
    bool offline_ = false;
    rvb::Delay preDelayL_, preDelayR_;
    StudioHall studioHall_;
    PlateReverb plate_;
    float bbdCoef_ = 1.0f, bbdLpL_ = 0.0f, bbdLpR_ = 0.0f;
    float compAttackParam_ = -1.0f, compAttackCoef_ = 0.0f, compReleaseParam_ = -1.0f, compReleaseCoef_ = 0.0f;
    float compHpfParam_ = -1.0f, compHpfCoef_ = 0.0f, limCeilParam_ = -1.0f, limCeilLin_ = 1.0f;
    float echoTimeParam_ = -1.0f, echoSyncParam_ = -1.0f, echoBpm_ = -1.0f, echoTarget_ = 0.0f;

    static constexpr int kSpringStages = 32;
    static constexpr float kSpringAllpass = 0.70f;
    struct ApState { float x1, y1; };
    std::vector<float> springBuf_[2];
    int springLen_[2]{64, 64}, springIdx_[2]{};
    std::array<ApState, kSpringStages> springAp_[2]{};
    float springLp_[2]{}, springHp_[2]{};

    float bpm_ = 120.0f;
    wurli::Oversampler os1_, os2_;
    int osStep_ = -1;

    wurli::Amp200A amp200A_;
    wurli::Speaker cabinet_;
    Convolver impulse_;
    StompBox pedal_;

    std::vector<float> echoBufL_, echoBufR_;
    int echoLen_ = 0, echoWrite_ = 0;
    float echoTime_ = -1.0f, echoTimeSlew_ = 0.0f, echoWowPhase_ = 0.0f;
    float echoLpCoef_ = 0.0f, echoHpCoef_ = 0.0f;
    float echoLpL_ = 0.0f, echoLpR_ = 0.0f, echoHpL_ = 0.0f, echoHpR_ = 0.0f;

    float wahEnv_ = 0.0f, wahAttack_ = 0.0f, wahRelease_ = 0.0f, wahG_ = 0.1f;
    float wahLow_ = 0.0f, wahBand_ = 0.0f;
    uint32_t wahCounter_ = 0;

    float lowStateL_ = 0.0f;
    float lowStateR_ = 0.0f;
    float highStateL_ = 0.0f;
    float highStateR_ = 0.0f;
    float preampXPrev_ = 0.0f;
    float revLpState_ = 0.0f;

    float tremPhase_ = 0.0f;
    float phaserPhase_ = 0.0f;
    float chorusPhase_ = 0.0f;
    float phaserCenter_ = 709.9f, phaserDepth_ = 3.13f, phaserSpread_ = 0.18f;
    float chorusDepth_ = 1.0f, chorusBaseMs_ = 7.5f;
    float wahReleaseParam_ = -1.0f;
    float phaserFbL_ = 0.0f;
    float phaserFbR_ = 0.0f;
    std::array<float, 12> phaserStateL_{};
    std::array<float, 12> phaserStateR_{};

    std::vector<float> chorusBufL_;
    std::vector<float> chorusBufR_;
    size_t chorusWriteIdx_ = 0;

    std::array<std::vector<float>, 4> combBufL_;
    std::array<std::vector<float>, 4> combBufR_;
    std::array<int, 4> combLenL_{};
    std::array<int, 4> combLenR_{};
    std::array<int, 4> combIdxL_{};
    std::array<int, 4> combIdxR_{};
    std::array<float, 4> combFilterL_{};
    std::array<float, 4> combFilterR_{};

    std::array<std::vector<float>, 2> apBufL_;
    std::array<std::vector<float>, 2> apBufR_;
    std::array<int, 2> apLenL_{};
    std::array<int, 2> apLenR_{};
    std::array<int, 2> apIdxL_{};
    std::array<int, 2> apIdxR_{};
};

} // namespace phs
