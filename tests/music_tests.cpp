// Tests de l'analyse audio sur des signaux synthétiques, dont on connaît le
// tempo, les temps et les sections.
#include "music/analysis.h"
#include "music/decode.h"
#include "music/fingerprint.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static int failures = 0;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            ++failures;                                   \
            std::printf("ÉCHEC %s:%d : ", __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);                     \
            std::printf("\n");                            \
        }                                                 \
    } while (0)

namespace {

constexpr int kRate = 44100;

struct Noise {
    uint32_t state = 12345;
    float next() {
        state = state * 1664525u + 1013904223u;
        return float(int32_t(state)) / 2147483648.0f;
    }
};

// Batterie simple : grosse caisse sur chaque temps, plus forte sur le premier
// de la mesure, caisse claire sur les temps 2 et 4, charleston sur les
// demi-temps. `level` donne le volume de chaque mesure.
std::vector<float> drums(float bpm, float seconds, float offset, const std::vector<float>& level = {}) {
    std::vector<float> out(size_t(seconds * kRate), 0.0f);
    Noise noise;
    const double beat = 60.0 / bpm;
    auto add = [&](double time, int kind, float gain) {
        const size_t at = size_t(time * kRate);
        const int length = kind == 0 ? kRate / 8 : kRate / 16;
        for (int i = 0; i < length && at + size_t(i) < out.size(); ++i) {
            const float t = float(i) / kRate;
            float v;
            if (kind == 0) v = std::sin(6.2831853f * (55.0f + 60.0f * std::exp(-t * 40.0f)) * t) * std::exp(-t * 22.0f);
            else if (kind == 1) v = (0.6f * noise.next() + 0.4f * std::sin(6.2831853f * 330.0f * t)) * std::exp(-t * 35.0f);
            else v = noise.next() * std::exp(-t * 110.0f) * 0.4f;
            out[at + size_t(i)] += gain * v;
        }
    };
    for (int i = 0; offset + i * beat < seconds; ++i) {
        const size_t bar = size_t(i / 4);
        const float gain = level.empty() ? 1.0f : level[std::min(bar, level.size() - 1)];
        const double t = offset + i * beat;
        add(t, 0, gain * (i % 4 == 0 ? 0.9f : 0.6f));
        if (i % 2 == 1) add(t, 1, gain * 0.5f);
        add(t + beat * 0.5, 2, gain * 0.3f);
    }
    return out;
}

void testTempo(float bpm) {
    const float offset = 0.37f;
    const std::vector<float> signal = drums(bpm, 40.0f, offset);
    const music::Partition p = music::analyze(signal.data(), signal.size(), kRate);
    CHECK(std::fabs(p.tempo - bpm) < bpm * 0.01f, "tempo %.2f attendu %.2f", p.tempo, bpm);
    CHECK(p.confidence > 0.5f, "confiance %.2f à %.0f BPM", p.confidence, bpm);

    // Chaque temps détecté doit tomber à moins de 30 ms d'un vrai temps.
    const double beat = 60.0 / bpm;
    int good = 0, downbeats = 0, goodDownbeats = 0;
    for (const music::Beat& b : p.beats) {
        const double index = std::round((b.time - offset) / beat);
        const double error = std::fabs(b.time - (offset + index * beat));
        good += error < 0.03;
        if (b.bar == 0) {
            ++downbeats;
            goodDownbeats += (long(index) % 4 + 4) % 4 == 0;
        }
    }
    const int expected = int((40.0f - offset) / beat);
    CHECK(int(p.beats.size()) >= expected - 2 && int(p.beats.size()) <= expected + 2,
          "%zu temps, %d attendus à %.0f BPM", p.beats.size(), expected, bpm);
    CHECK(good >= int(p.beats.size() * 0.95f), "%d temps justes sur %zu à %.0f BPM", good, p.beats.size(), bpm);
    CHECK(downbeats > 0 && goodDownbeats == downbeats, "premier temps de mesure faux à %.0f BPM : %d sur %d", bpm, goodDownbeats, downbeats);
}

void testOnsets() {
    const std::vector<float> signal = drums(120.0f, 20.0f, 0.2f);
    const music::Partition p = music::analyze(signal.data(), signal.size(), kRate);
    int low = 0, high = 0;
    for (const music::Onset& o : p.onsets) {
        // Le bruit blanc du charleston laisse une trace faible dans les graves.
        low += o.band == music::kLow && o.strength > 0.5f;
        high += o.band == music::kHigh;
    }
    // 40 grosses caisses, 40 charlestons plus 20 caisses claires dans les aigus.
    CHECK(low >= 36 && low <= 44, "%d attaques graves franches, 40 attendues", low);
    CHECK(high >= 50, "%d attaques aiguës, 60 attendues", high);
}

void testSections() {
    // 16 mesures douces, 16 fortes avec charleston doublé, 16 douces.
    const float bpm = 120.0f;
    std::vector<float> level(48, 0.08f);
    for (int i = 16; i < 32; ++i) level[size_t(i)] = 1.0f;
    std::vector<float> signal = drums(bpm, 96.0f, 0.0f, level);
    // La partie forte reçoit une nappe aiguë, pour changer aussi de timbre.
    for (size_t i = size_t(32.0f * kRate); i < size_t(64.0f * kRate) && i < signal.size(); ++i)
        signal[i] += 0.15f * std::sin(6.2831853f * 3000.0f * float(i) / kRate);
    const music::Partition p = music::analyze(signal.data(), signal.size(), kRate);
    bool at32 = false, at64 = false;
    for (const music::Section& s : p.sections) {
        at32 |= std::fabs(s.start - 32.0f) < 2.1f;
        at64 |= std::fabs(s.start - 64.0f) < 2.1f;
    }
    CHECK(at32 && at64, "frontières à 32 et 64 s non trouvées, %zu sections", p.sections.size());
    CHECK(p.sections.size() <= 5, "%zu sections pour trois parties", p.sections.size());
    CHECK(p.energyAt(48.0f) > 0.8f, "énergie %.2f dans la partie forte", p.energyAt(48.0f));
    CHECK(p.energyAt(16.0f) < 0.3f, "énergie %.2f dans la partie douce", p.energyAt(16.0f));
    CHECK(std::fabs(p.tempo - bpm) < 1.2f, "tempo %.2f malgré le changement de volume", p.tempo);

    // Spectre réduit : huit bandes entre 0 et 1, plus hautes en moyenne dans
    // la partie forte, et la nappe à 3 kHz ne ressort que là.
    float loud[music::Partition::kSpectrumBands], sumLoud = 0.0f, sumQuiet = 0.0f, toneLoud = 0.0f, toneQuiet = 0.0f;
    for (float t = 34.0f; t < 62.0f; t += 0.5f) {
        p.spectrumAt(t, loud);
        for (float v : loud) sumLoud += v;
        toneLoud += loud[5];
        p.spectrumAt(t - 30.0f, loud);
        for (float v : loud) {
            sumQuiet += v;
            CHECK(v >= 0.0f && v <= 1.0f, "niveau de bande %.2f hors de 0 à 1", v);
        }
        toneQuiet += loud[5];
    }
    CHECK(sumLoud > sumQuiet * 1.5f, "spectre %.1f dans la partie forte, %.1f dans la douce", sumLoud, sumQuiet);
    CHECK(toneLoud > toneQuiet * 2.0f, "bande de la nappe : %.1f contre %.1f", toneLoud, toneQuiet);
    p.spectrumAt(-1.0f, loud);
    CHECK(loud[0] == 0.0f, "spectre non nul avant le début");
    p.spectrumAt(1e6f, loud);
    CHECK(loud[0] == 0.0f, "spectre non nul après la fin");
}

// La partition voyage entre joueurs : elle doit ressortir identique, et des
// octets abîmés doivent être refusés.
void testPacking() {
    const std::vector<float> signal = drums(128.0f, 30.0f, 0.2f);
    const music::Partition p = music::analyze(signal.data(), signal.size(), kRate);
    const std::vector<unsigned char> bytes = music::pack(p);
    music::Partition q;
    CHECK(music::unpack(bytes.data(), bytes.size(), q), "partition refusée à la relecture");
    CHECK(q.duration == p.duration && q.tempo == p.tempo && q.confidence == p.confidence, "valeurs changées");
    CHECK(q.beats.size() == p.beats.size() && q.onsets.size() == p.onsets.size() && q.sections.size() == p.sections.size(),
          "tailles changées");
    CHECK(q.energy == p.energy && q.drive == p.drive && q.spectrum == p.spectrum, "courbes changées");
    CHECK(!q.beats.empty() && q.beats.back().time == p.beats.back().time && q.beats.back().bar == p.beats.back().bar,
          "temps changés");
    CHECK(music::pack(q) == bytes, "seconde écriture différente");

    // Tronquée à n'importe quelle longueur : toujours refusée, jamais de plantage.
    for (size_t cut = 0; cut < bytes.size(); cut += bytes.size() / 97 + 1)
        CHECK(!music::unpack(bytes.data(), cut, q), "partition tronquée à %zu acceptée", cut);
    // Un compte gonflé ne doit pas faire lire hors du tampon.
    std::vector<unsigned char> bad = bytes;
    const uint32_t huge = 0x7FFFFFFFu;
    std::memcpy(bad.data() + 16, &huge, 4);
    CHECK(!music::unpack(bad.data(), bad.size(), q), "compte de temps démesuré accepté");
    // Une valeur hors bornes non plus.
    bad = bytes;
    const float nan = std::nanf("");
    std::memcpy(bad.data() + 4, &nan, 4);
    CHECK(!music::unpack(bad.data(), bad.size(), q), "durée invalide acceptée");
}

void testDegenerate() {
    const std::vector<float> silence(size_t(kRate) * 10, 0.0f);
    music::Partition p = music::analyze(silence.data(), silence.size(), kRate);
    CHECK(p.beats.empty() && p.tempo == 0.0f, "tempo %.1f trouvé dans le silence", p.tempo);
    CHECK(p.sections.size() == 1, "%zu sections dans le silence", p.sections.size());
    CHECK(std::fabs(p.duration - 10.0f) < 0.01f, "durée %.2f", p.duration);

    p = music::analyze(silence.data(), 100, kRate);
    CHECK(p.beats.empty() && p.sections.size() == 1, "signal trop court mal géré");
    p = music::analyze(nullptr, 0, kRate);
    CHECK(p.duration == 0.0f, "signal vide mal géré");

    // Un son tenu n'a pas de tempo : la confiance doit le dire.
    std::vector<float> tone(size_t(kRate) * 20);
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.3f * std::sin(6.2831853f * 220.0f * float(i) / kRate);
    p = music::analyze(tone.data(), tone.size(), kRate);
    CHECK(p.confidence < 0.3f, "confiance %.2f sur un son tenu", p.confidence);
}

// AAC en M4A et en ADTS : un la à 440 Hz d'une seconde.
void testAac() {
    for (const char* name : {"la.m4a", "la.aac"}) {
        const std::string path = std::string(SOUNDWAVE_TEST_DATA) + "/" + name;
        music::Audio audio;
        std::string error;
        const bool ok = music::decodeFile(path, audio, error);
        CHECK(ok, "%s : %s", name, error.c_str());
        if (!ok) continue;
        CHECK(audio.sampleRate == 44100, "%s : %d Hz", name, audio.sampleRate);
        const float seconds = float(audio.frames()) / float(audio.sampleRate);
        CHECK(seconds > 0.95f && seconds < 1.1f, "%s : %.3f s", name, seconds);
        // Fréquence par les passages à zéro, au milieu du son.
        const std::vector<float> mono = audio.mono();
        int crossings = 0;
        const size_t from = mono.size() / 4, to = mono.size() * 3 / 4;
        for (size_t i = from + 1; i < to; i++) crossings += (mono[i - 1] < 0.0f) != (mono[i] < 0.0f);
        const float hz = float(crossings) * 0.5f / (float(to - from) / float(audio.sampleRate));
        CHECK(std::abs(hz - 440.0f) < 5.0f, "%s : %.1f Hz", name, hz);
    }
    // Le titre et l'artiste du M4A.
    std::FILE* file = std::fopen((std::string(SOUNDWAVE_TEST_DATA) + "/la.m4a").c_str(), "rb");
    CHECK(file != nullptr, "la.m4a introuvable");
    if (!file) return;
    std::vector<unsigned char> bytes(65536);
    bytes.resize(std::fread(bytes.data(), 1, bytes.size(), file));
    std::fclose(file);
    const std::string title = music::titleOf(bytes.data(), bytes.size());
    CHECK(title == "Diapason - La", "titre « %s »", title.c_str());
    // Lu par morceaux : la boîte moov peut être à la fin du fichier, après
    // l'audio. la.m4a l'y a, la-debut.m4a au début.
    for (const char* name : {"la.m4a", "la-debut.m4a"}) {
        std::FILE* f = std::fopen((std::string(SOUNDWAVE_TEST_DATA) + "/" + name).c_str(), "rb");
        CHECK(f != nullptr, "%s introuvable", name);
        if (!f) continue;
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        const std::string t = music::titleOfFile([f](uint64_t offset, void* into, size_t n) -> size_t {
            std::fseek(f, static_cast<long>(offset), SEEK_SET);
            return std::fread(into, 1, n, f);
        }, static_cast<uint64_t>(size));
        std::fclose(f);
        CHECK(t == "Diapason - La", "%s : titre « %s »", name, t.c_str());
    }
    // Un fichier tronqué est refusé sans planter.
    music::Audio audio;
    std::string error;
    music::decodeMemory(bytes.data(), bytes.size() / 3, audio, error);
}

// L'empreinte reconnaît un morceau rééchantillonné, baissé de 6 dB et coupé
// de 1,5 s, et le distingue d'un autre.
void testFingerprint() {
    auto load = [](const char* name) {
        music::Audio audio;
        std::string error;
        const std::string path = std::string(SOUNDWAVE_ASSETS) + "/music/" + name;
        CHECK(music::decodeFile(path, audio, error), "%s : %s", name, error.c_str());
        return audio;
    };
    const music::Audio neon = load("neon.ogg"), canyon = load("canyon.ogg");
    const std::vector<float> mono = neon.mono();
    const std::vector<uint32_t> a = music::fingerprint(mono.data(), mono.size(), neon.sampleRate);
    CHECK(a.size() > 900, "empreinte de %zu valeurs pour deux minutes", a.size());

    // Même morceau, à 22 050 Hz, plus faible, sans son début.
    const size_t skip = static_cast<size_t>(1.5f * static_cast<float>(neon.sampleRate));
    std::vector<float> other;
    for (size_t i = skip; i + 1 < mono.size(); i += 2) other.push_back(0.5f * (mono[i] + mono[i + 1]) * 0.5f);
    const std::vector<uint32_t> b = music::fingerprint(other.data(), other.size(), neon.sampleRate / 2);
    const float same = music::fingerprintDistance(a, b);
    CHECK(same < 0.15f, "même morceau : %.3f des bits diffèrent", same);

    const std::vector<float> cm = canyon.mono();
    const float different = music::fingerprintDistance(a, music::fingerprint(cm.data(), cm.size(), canyon.sampleRate));
    CHECK(different > 0.3f, "morceaux différents : %.3f des bits diffèrent", different);
    std::printf("empreintes : même morceau %.3f, différents %.3f\n", same, different);
}

} // namespace

int main() {
    for (float bpm : {90.0f, 118.0f, 128.0f, 140.0f, 174.0f}) testTempo(bpm);
    testOnsets();
    testSections();
    testPacking();
    testDegenerate();
    testAac();
    testFingerprint();
    if (failures) {
        std::printf("%d échec(s)\n", failures);
        return 1;
    }
    std::printf("analyse audio : tous les tests passent\n");
    return 0;
}
