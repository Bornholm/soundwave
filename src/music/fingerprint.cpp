#include "music/fingerprint.h"

#include <chromaprint.h>

#include <algorithm>
#include <bit>
#include <cmath>

namespace music {

namespace {

constexpr int kRate = 11025; // fréquence qu'attend Chromaprint

// Rééchantillonne à 11 025 Hz avec un filtre passe-bas (sinus cardinal
// fenêtré de Blackman, coupure à 5 kHz) : sans lui, les aigus se replieraient
// dans les fréquences qu'analyse l'empreinte.
std::vector<int16_t> resample(const float* in, size_t count, int sampleRate) {
    const double ratio = static_cast<double>(sampleRate) / kRate;
    const size_t limit = static_cast<size_t>(kFingerprintSeconds * static_cast<float>(sampleRate));
    count = std::min(count, limit);
    const size_t outCount = static_cast<size_t>(static_cast<double>(count) / ratio);
    std::vector<int16_t> out(outCount);
    const double cutoff = std::min(5000.0, 0.45 * sampleRate) / sampleRate; // en cycles par échantillon d'entrée
    const int half = static_cast<int>(std::ceil(6.0 * std::max(1.0, ratio)));
    const double pi = 3.14159265358979323846;
    // Noyau tabulé sur une grille fine, pour ne pas recalculer sinus et
    // fenêtre à chaque produit.
    constexpr int kSteps = 64;
    std::vector<float> kernel(static_cast<size_t>(half * kSteps * 2 + 2));
    for (size_t k = 0; k < kernel.size(); k++) {
        const double d = static_cast<double>(k) / kSteps - half;
        const double x = 2.0 * cutoff * d;
        const double sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(pi * x) / (pi * x);
        const double w = 0.42 + 0.5 * std::cos(pi * d / half) + 0.08 * std::cos(2.0 * pi * d / half);
        kernel[k] = static_cast<float>(2.0 * cutoff * sinc * (std::abs(d) <= half ? w : 0.0));
    }
    for (size_t i = 0; i < outCount; i++) {
        const double t = static_cast<double>(i) * ratio;
        const long center = static_cast<long>(t);
        float sum = 0.0f;
        for (long j = center - half + 1; j <= center + half; j++) {
            if (j < 0 || j >= static_cast<long>(count)) continue;
            const double pos = (static_cast<double>(j) - t + half) * kSteps;
            const size_t k = static_cast<size_t>(std::lround(pos));
            if (k < kernel.size()) sum += in[j] * kernel[k];
        }
        out[i] = static_cast<int16_t>(std::lround(std::clamp(sum, -1.0f, 1.0f) * 32767.0f));
    }
    return out;
}

} // namespace

std::vector<uint32_t> fingerprint(const float* mono, size_t count, int sampleRate) {
    std::vector<uint32_t> result;
    if (sampleRate <= 0 || count == 0) return result;
    const std::vector<int16_t> pcm = resample(mono, count, sampleRate);
    ChromaprintContext* ctx = chromaprint_new(CHROMAPRINT_ALGORITHM_DEFAULT);
    if (!ctx) return result;
    if (chromaprint_start(ctx, kRate, 1) && chromaprint_feed(ctx, pcm.data(), static_cast<int>(pcm.size())) &&
        chromaprint_finish(ctx)) {
        uint32_t* raw = nullptr;
        int size = 0;
        if (chromaprint_get_raw_fingerprint(ctx, &raw, &size) && raw) {
            result.assign(raw, raw + size);
            chromaprint_dealloc(raw);
        }
    }
    chromaprint_free(ctx);
    return result;
}

float fingerprintDistance(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    constexpr int kMaxShift = 80;     // environ 10 s
    constexpr size_t kMinOverlap = 100; // environ 12 s
    float best = 1.0f;
    for (int shift = -kMaxShift; shift <= kMaxShift; shift++) {
        const size_t ia = static_cast<size_t>(std::max(0, shift)), ib = static_cast<size_t>(std::max(0, -shift));
        if (ia >= a.size() || ib >= b.size()) continue;
        const size_t n = std::min(a.size() - ia, b.size() - ib);
        if (n < kMinOverlap) continue;
        long bits = 0;
        for (size_t i = 0; i < n; i++) bits += std::popcount(a[ia + i] ^ b[ib + i]);
        best = std::min(best, static_cast<float>(bits) / static_cast<float>(32 * n));
    }
    return best;
}

} // namespace music
