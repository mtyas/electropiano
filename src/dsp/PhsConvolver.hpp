#pragma once

// Impulse-response cabinets: a WAV reader, a resampler and a convolver without latency (the first
// 128 taps run directly, the rest in 128-sample FFT blocks).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace phs {

// std::isfinite is folded away under -ffast-math, so look at the bits
inline bool isFiniteValue(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    return (bits & 0x7F800000u) != 0x7F800000u;
}

struct ImpulseResponse {
    std::string name;
    double sampleRate = 48000.0;
    std::vector<float> samples; // mono, at most kMaxSeconds
    static constexpr double kMaxSeconds = 0.5;

    // Reads a WAV file (8 to 32-bit, integer or float). Empty pointer and a message if it can't
    static std::shared_ptr<ImpulseResponse> fromWav(const std::vector<uint8_t>& d, const std::string& name, std::string& error) {
        const auto u16 = [&](size_t i) { return static_cast<uint32_t>(d[i] | d[i + 1] << 8); };
        const auto u32 = [&](size_t i) { return u16(i) | u16(i + 2) << 16; };
        if (d.size() < 44 || std::memcmp(d.data(), "RIFF", 4) != 0 || std::memcmp(d.data() + 8, "WAVE", 4) != 0) { error = "not a WAV file"; return {}; }
        uint32_t format = 0, channels = 0, rate = 0, bits = 0;
        size_t data = 0, length = 0;
        for (size_t at = 12; at + 8 <= d.size();) {
            const size_t size = u32(at + 4), body = at + 8;
            if (std::memcmp(&d[at], "fmt ", 4) == 0 && size >= 16 && body + size <= d.size()) {
                format = u16(body);
                channels = u16(body + 2);
                rate = u32(body + 4);
                bits = u16(body + 14);
                if (format == 0xFFFE && size >= 26) format = u16(body + 24);
            } else if (std::memcmp(&d[at], "data", 4) == 0) {
                data = body;
                length = std::min(size, d.size() - body);
                break;
            }
            if (size > d.size()) break;
            at = body + size + (size & 1);
        }
        const bool floating = format == 3 && bits == 32, integer = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
        if (data == 0 || channels == 0 || channels > 64 || rate < 4000 || rate > 768000 || (!floating && !integer)) { error = "unsupported WAV format"; return {}; }
        const size_t width = bits / 8, frame = width * channels;
        const size_t frames = length / frame;
        std::vector<float> mono(frames);
        for (size_t f = 0; f < frames; ++f) {
            double sum = 0.0;
            for (uint32_t c = 0; c < channels; ++c) {
                const size_t i = data + f * frame + c * width;
                double v;
                if (floating) { const uint32_t raw = u32(i); float x; std::memcpy(&x, &raw, 4); v = isFiniteValue(x) ? x : 0.0; }
                else if (bits == 8) v = (static_cast<int>(d[i]) - 128) / 128.0;
                else if (bits == 16) v = static_cast<int16_t>(u16(i)) / 32768.0;
                else if (bits == 24) v = static_cast<int32_t>(static_cast<uint32_t>(d[i]) << 8 | static_cast<uint32_t>(d[i + 1]) << 16 | static_cast<uint32_t>(d[i + 2]) << 24) / 2147483648.0;
                else v = static_cast<int32_t>(u32(i)) / 2147483648.0;
                sum += v;
            }
            mono[f] = static_cast<float>(sum / channels);
        }
        return fromSamples(std::move(mono), rate, name, error);
    }

    static std::shared_ptr<ImpulseResponse> fromSamples(std::vector<float> x, double rate, const std::string& name, std::string& error) {
        float peak = 0.0f;
        for (float v : x) peak = std::max(peak, std::fabs(v));
        if (peak < 1.0e-6f) { error = "the file is silent"; return {}; }
        // Silence before the sound would only be latency
        size_t start = 0;
        while (start < x.size() && std::fabs(x[start]) < peak * 0.002f) ++start;
        start = start > 4 ? start - 4 : 0;
        x.erase(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(start));
        const size_t most = static_cast<size_t>(kMaxSeconds * rate);
        if (x.size() > most) {
            x.resize(most);
            const size_t fade = most / 5;
            for (size_t i = 0; i < fade; ++i) x[most - 1 - i] *= static_cast<float>(i) / static_cast<float>(fade);
        }
        auto ir = std::make_shared<ImpulseResponse>();
        ir->name = name;
        ir->sampleRate = rate;
        ir->samples = std::move(x);
        return ir;
    }

    static std::shared_ptr<ImpulseResponse> fromFile(const std::string& path, std::string& error) {
        std::ifstream in(path, std::ios::binary);
        if (!in) { error = "can't open the file"; return {}; }
        in.seekg(0, std::ios::end);
        const auto size = static_cast<long long>(in.tellg());
        if (size <= 0 || size > (64ll << 20)) { error = "the file is too long for an impulse response"; return {}; }
        in.seekg(0);
        std::vector<uint8_t> d(static_cast<size_t>(size));
        in.read(reinterpret_cast<char*>(d.data()), static_cast<std::streamsize>(d.size()));
        const size_t slash = path.find_last_of("/\\");
        std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
        const size_t dot = name.find_last_of('.');
        if (dot != std::string::npos) name.resize(dot);
        return fromWav(d, name, error);
    }

    // For the project: rate, name length, name, 16-bit samples with their peak
    std::vector<uint8_t> toBytes() const {
        std::vector<uint8_t> out;
        const auto put = [&](const void* p, size_t n) { const auto* b = static_cast<const uint8_t*>(p); out.insert(out.end(), b, b + n); };
        float peak = 1.0e-6f;
        for (float v : samples) peak = std::max(peak, std::fabs(v));
        const uint32_t rate = static_cast<uint32_t>(sampleRate), nameLength = static_cast<uint32_t>(std::min<size_t>(name.size(), 200)), count = static_cast<uint32_t>(samples.size());
        put(&rate, 4); put(&peak, 4); put(&nameLength, 4); put(&count, 4);
        put(name.data(), nameLength);
        for (float v : samples) { const auto s = static_cast<int16_t>(std::lround(v / peak * 32767.0f)); put(&s, 2); }
        return out;
    }
    static std::shared_ptr<ImpulseResponse> fromBytes(const uint8_t* p, size_t size) {
        if (size < 16) return {};
        uint32_t rate, nameLength, count;
        float peak;
        std::memcpy(&rate, p, 4); std::memcpy(&peak, p + 4, 4); std::memcpy(&nameLength, p + 8, 4); std::memcpy(&count, p + 12, 4);
        if (rate < 4000 || rate > 768000 || !isFiniteValue(peak) || nameLength > 200 || count > 400000 || 16ull + nameLength + 2ull * count > size) return {};
        auto ir = std::make_shared<ImpulseResponse>();
        ir->sampleRate = rate;
        ir->name.assign(reinterpret_cast<const char*>(p + 16), nameLength);
        ir->samples.resize(count);
        for (uint32_t i = 0; i < count; ++i) { int16_t s; std::memcpy(&s, p + 16 + nameLength + 2 * i, 2); ir->samples[i] = static_cast<float>(s) / 32767.0f * peak; }
        return ir;
    }

    std::vector<float> resampled(double rate) const {
        const double ratio = sampleRate / rate;
        if (std::fabs(ratio - 1.0) < 1.0e-9) return samples;
        const double cut = std::min(1.0, 1.0 / ratio) * 0.96;
        const int reach = static_cast<int>(std::ceil(24.0 / cut));
        const auto size = static_cast<long long>(samples.size());
        std::vector<float> out(static_cast<size_t>(std::max(1.0, std::floor(static_cast<double>(samples.size()) / ratio))));
        for (size_t i = 0; i < out.size(); ++i) {
            const double pos = static_cast<double>(i) * ratio;
            const auto c = static_cast<long long>(std::floor(pos));
            double sum = 0.0;
            for (long long k = std::max(0ll, c - reach + 1); k <= std::min(size - 1, c + reach); ++k) {
                const double x = pos - static_cast<double>(k), a = 3.14159265358979 * x * cut, w = 0.5 + 0.5 * std::cos(3.14159265358979 * std::min(1.0, std::fabs(x) / reach));
                sum += samples[static_cast<size_t>(k)] * w * cut * (std::fabs(a) < 1.0e-9 ? 1.0 : std::sin(a) / a);
            }
            out[i] = static_cast<float>(sum);
        }
        return out;
    }
};

// Response prepared for one sample rate; never changed once made
struct ConvolverKernel {
    static constexpr int kBlock = 128, kFft = 256;
    std::vector<float> head;                          // the first kBlock taps, reversed
    std::vector<std::complex<float>> parts;           // spectra of the later blocks, kBlock + 1 bins each
    int numParts = 0;

    static std::unique_ptr<ConvolverKernel> make(const ImpulseResponse& ir, double fs);
    static void fft(std::complex<float>* a, bool inverse);
};

inline void ConvolverKernel::fft(std::complex<float>* a, bool inverse) {
    static const std::vector<std::complex<float>> twiddles = [] {
        std::vector<std::complex<float>> t(kFft / 2);
        for (int i = 0; i < kFft / 2; ++i) t[static_cast<size_t>(i)] = {static_cast<float>(std::cos(6.283185307179586 * i / kFft)), static_cast<float>(-std::sin(6.283185307179586 * i / kFft))};
        return t;
    }();
    for (int i = 1, j = 0; i < kFft; ++i) {
        int bit = kFft >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= kFft; len <<= 1) {
        const int half = len / 2, step = kFft / len;
        for (int i = 0; i < kFft; i += len) {
            for (int k = 0; k < half; ++k) {
                const auto w = inverse ? std::conj(twiddles[static_cast<size_t>(k * step)]) : twiddles[static_cast<size_t>(k * step)];
                const auto b = a[i + k + half];
                const std::complex<float> v(b.real() * w.real() - b.imag() * w.imag(), b.real() * w.imag() + b.imag() * w.real());
                const auto u = a[i + k];
                a[i + k] = u + v;
                a[i + k + half] = u - v;
            }
        }
    }
}

inline std::unique_ptr<ConvolverKernel> ConvolverKernel::make(const ImpulseResponse& ir, double fs) {
    std::vector<float> h = ir.resampled(fs);
    // Level: as loud as no cabinet for a broad signal
    double energy = 0.0;
    for (float v : h) energy += static_cast<double>(v) * v;
    const float gain = static_cast<float>(1.0 / std::sqrt(std::max(1.0e-12, energy)));
    for (float& v : h) v *= gain;
    auto k = std::make_unique<ConvolverKernel>();
    k->head.assign(kBlock, 0.0f);
    for (int i = 0; i < kBlock && i < static_cast<int>(h.size()); ++i) k->head[static_cast<size_t>(kBlock - 1 - i)] = h[static_cast<size_t>(i)];
    const int rest = std::max(0, static_cast<int>(h.size()) - kBlock);
    k->numParts = (rest + kBlock - 1) / kBlock;
    k->parts.resize(static_cast<size_t>(k->numParts * (kBlock + 1)));
    std::vector<std::complex<float>> a(kFft);
    for (int p = 0; p < k->numParts; ++p) {
        std::fill(a.begin(), a.end(), std::complex<float>());
        for (int i = 0; i < kBlock; ++i) {
            const size_t at = static_cast<size_t>((p + 1) * kBlock + i);
            if (at < h.size()) a[static_cast<size_t>(i)] = h[at] / static_cast<float>(kFft);
        }
        fft(a.data(), false);
        std::copy_n(a.begin(), kBlock + 1, k->parts.begin() + p * (kBlock + 1));
    }
    return k;
}

class Convolver {
public:
    static constexpr int kBlock = ConvolverKernel::kBlock, kFft = ConvolverKernel::kFft;
    static constexpr int kMaxParts = 800; // 0.5 s at 192 kHz

    Convolver() { ConvolverKernel::fft(work_.data(), false); /* builds its table off the audio thread */ }

    // Any thread but the audio thread. An empty kernel turns the convolver off
    void publish(std::unique_ptr<ConvolverKernel> next) {
        std::unique_ptr<ConvolverKernel> old, unused; // freed outside the lock
        lock();
        old = std::move(retired_);
        unused = std::move(incoming_);
        incoming_ = std::move(next);
        fresh_ = true;
        unlock();
    }

    // Audio thread, once per block
    void update() {
        if (lock_.test_and_set(std::memory_order_acquire)) return;
        if (fresh_) {
            retired_ = std::move(current_); // empty until now: publish() clears it
            current_ = std::move(incoming_);
            fresh_ = false;
            reset();
        }
        unlock();
    }
    bool isReady() const { return current_ != nullptr; }

    void reset() {
        history_.fill(0.0f);
        block_.fill(0.0f);
        tail_.fill(0.0f);
        overlap_.fill(0.0f);
        std::fill(spectra_.begin(), spectra_.end(), std::complex<float>());
        at_ = 0;
        newest_ = 0;
    }

    // Allocates for the longest response, so swapping one in later doesn't
    void prepare() { spectra_.assign(static_cast<size_t>(kMaxParts * (kBlock + 1)), {}); reset(); }

    float process(float x) {
        const ConvolverKernel& k = *current_;
        // Direct part: the last kBlock inputs, kept twice so they lie in one run
        history_[static_cast<size_t>(at_)] = history_[static_cast<size_t>(at_ + kBlock)] = x;
        const float* in = history_.data() + at_ + 1;
        const float* h = k.head.data();
        float y = 0.0f;
        for (int i = 0; i < kBlock; ++i) y += h[i] * in[i];
        y += tail_[static_cast<size_t>(at_)];
        block_[static_cast<size_t>(at_)] = x;
        if (++at_ >= kBlock) {
            at_ = 0;
            nextBlock(k);
        }
        return y;
    }

private:
    void nextBlock(const ConvolverKernel& k) {
        const int parts = std::min(k.numParts, kMaxParts);
        if (parts == 0) { tail_.fill(0.0f); return; }
        for (int i = 0; i < kBlock; ++i) { work_[static_cast<size_t>(i)] = block_[static_cast<size_t>(i)]; work_[static_cast<size_t>(i + kBlock)] = 0.0f; }
        ConvolverKernel::fft(work_.data(), false);
        newest_ = newest_ == 0 ? parts - 1 : newest_ - 1;
        if (newest_ >= parts) newest_ = 0;
        std::copy_n(work_.begin(), kBlock + 1, spectra_.begin() + newest_ * (kBlock + 1));
        sum_.fill({});
        for (int p = 0; p < parts; ++p) {
            int s = newest_ + p;
            if (s >= parts) s -= parts;
            const auto* a = reinterpret_cast<const float*>(&spectra_[static_cast<size_t>(s * (kBlock + 1))]);
            const auto* b = reinterpret_cast<const float*>(&k.parts[static_cast<size_t>(p * (kBlock + 1))]);
            auto* o = reinterpret_cast<float*>(sum_.data());
            for (int i = 0; i <= kBlock; ++i) {
                o[2 * i] += a[2 * i] * b[2 * i] - a[2 * i + 1] * b[2 * i + 1];
                o[2 * i + 1] += a[2 * i] * b[2 * i + 1] + a[2 * i + 1] * b[2 * i];
            }
        }
        std::copy_n(sum_.begin(), kBlock + 1, work_.begin());
        for (int i = 1; i < kBlock; ++i) work_[static_cast<size_t>(kFft - i)] = std::conj(work_[static_cast<size_t>(i)]);
        ConvolverKernel::fft(work_.data(), true);
        for (int i = 0; i < kBlock; ++i) {
            tail_[static_cast<size_t>(i)] = work_[static_cast<size_t>(i)].real() + overlap_[static_cast<size_t>(i)];
            overlap_[static_cast<size_t>(i)] = work_[static_cast<size_t>(i + kBlock)].real();
        }
    }

    void lock() { while (lock_.test_and_set(std::memory_order_acquire)) {} }
    void unlock() { lock_.clear(std::memory_order_release); }

    std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    std::unique_ptr<ConvolverKernel> incoming_, current_, retired_;
    bool fresh_ = false;
    std::array<float, 2 * kBlock + 1> history_{};
    std::array<float, kBlock> block_{}, tail_{}, overlap_{};
    std::array<std::complex<float>, kFft> work_{}, sum_{};
    std::vector<std::complex<float>> spectra_;
    int at_ = 0, newest_ = 0;
};

} // namespace phs
