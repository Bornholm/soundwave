// Essai de déterminisme : la même course doit donner exactement le même
// résultat sur toutes les plateformes, pour que le serveur puisse rejouer les
// courses envoyées au classement.
//
//   determinism morceau.ogg [partition.bin]
//
// Analyse le morceau (ou reprend une partition déjà empaquetée, pour isoler la
// simulation de l'analyse), génère la piste, fait courir quatre IA jusqu'à
// l'arrivée et affiche des empreintes de chaque étape.
#include "music/analysis.h"
#include "sim/content.h"
#include "sim/generate.h"
#include "sim/session.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include <stb_vorbis.c>

namespace {

struct Hash {
    uint64_t h = 1469598103934665603ull;
    void bytes(const void* p, size_t n) {
        const unsigned char* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    }
    void f(float v) { bytes(&v, sizeof v); }
};

std::vector<unsigned char> readFile(const char* path) {
    std::vector<unsigned char> out;
    std::FILE* file = std::fopen(path, "rb");
    if (!file) return out;
    unsigned char chunk[65536];
    for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, file)) > 0;) out.insert(out.end(), chunk, chunk + n);
    std::fclose(file);
    return out;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage : determinism morceau.ogg [partition.bin]\n");
        return 2;
    }
    music::Partition partition;
    if (argc >= 3 && std::strcmp(argv[2], "-") != 0) {
        const std::vector<unsigned char> packed = readFile(argv[2]);
        if (!music::unpack(packed.data(), packed.size(), partition)) {
            std::fprintf(stderr, "partition illisible\n");
            return 1;
        }
    } else {
        int channels = 0, rate = 0;
        short* pcm = nullptr;
        const std::vector<unsigned char> ogg = readFile(argv[1]);
        const int frames = stb_vorbis_decode_memory(ogg.data(), static_cast<int>(ogg.size()), &channels, &rate, &pcm);
        if (frames <= 0) {
            std::fprintf(stderr, "morceau illisible\n");
            return 1;
        }
        std::vector<float> mono(static_cast<size_t>(frames));
        for (int i = 0; i < frames; i++) {
            float sum = 0.0f;
            for (int c = 0; c < channels; c++) sum += pcm[i * channels + c] / 32768.0f;
            mono[static_cast<size_t>(i)] = sum / static_cast<float>(channels);
        }
        std::free(pcm);
        partition = music::analyze(mono.data(), mono.size(), rate);
    }
    const std::vector<unsigned char> packed = music::pack(partition);
    Hash ph;
    ph.bytes(packed.data(), packed.size());
    std::printf("partition %016llx (%zu octets, %zu temps)\n", static_cast<unsigned long long>(ph.h), packed.size(),
                partition.beats.size());
    if (argc >= 4) {
        std::FILE* out = std::fopen(argv[3], "wb");
        if (out) {
            std::fwrite(packed.data(), 1, packed.size(), out);
            std::fclose(out);
        }
    }

    sim::setSong(sim::kCustomTrack, partition);
    sim::RaceConfig config;
    config.track = sim::kCustomTrack;
    config.racerCount = 4;
    config.difficulty = 2;
    for (int i = 0; i < 4; i++) {
        config.racers[i].ship = i % sim::kShipCount;
        config.racers[i].profile = i % sim::kProfileCount;
    }
    sim::Session session;
    session.autopilot = true;
    session.start(config, 0);

    Hash th;
    for (const sim::TrackFrame& f : session.track.frames) {
        th.f(f.pos.x);
        th.f(f.pos.y);
        th.f(f.pos.z);
        th.f(f.up.x);
        th.f(f.up.y);
        th.f(f.up.z);
        th.f(f.curvature);
    }
    for (const sim::Feature& f : session.track.features) {
        th.f(f.dist);
        th.f(f.lateral);
    }
    std::printf("piste     %016llx (%zu points, %zu éléments)\n", static_cast<unsigned long long>(th.h),
                session.track.frames.size(), session.track.features.size());
    {
        // Détail, pour trouver d'où vient un écart.
        Hash pos, up, curv, feat;
        int first = -1;
        for (size_t i = 0; i < session.track.frames.size(); i++) {
            const sim::TrackFrame& f = session.track.frames[i];
            const uint64_t before = pos.h;
            pos.f(f.pos.x), pos.f(f.pos.y), pos.f(f.pos.z);
            up.f(f.up.x), up.f(f.up.y), up.f(f.up.z);
            curv.f(f.curvature);
            (void)before;
            if (first < 0 && i > 0 && std::getenv("DET_DUMP")) {
                if (static_cast<int>(i) == std::atoi(std::getenv("DET_DUMP")))
                    std::printf("  point %zu : %.9g %.9g %.9g\n", i, f.pos.x, f.pos.y, f.pos.z);
            }
        }
        for (const sim::Feature& f : session.track.features) {
            feat.f(f.dist), feat.f(f.lateral);
            if (std::getenv("DET_FEATURES"))
                std::printf("  élément %d %.9g %.9g %.9g %.9g\n", static_cast<int>(f.type), f.dist, f.length, f.lateral, f.halfWidth);
        }
        std::printf("  positions %016llx  normales %016llx  courbure %016llx  éléments %016llx\n",
                    static_cast<unsigned long long>(pos.h), static_cast<unsigned long long>(up.h),
                    static_cast<unsigned long long>(curv.h), static_cast<unsigned long long>(feat.h));
    }

    Hash wh;
    const int limit = static_cast<int>((session.track.duration + 60.0f) / sim::kFixedDt);
    int tick = 0;
    for (; tick < limit; tick++) {
        session.tick(sim::Input{});
        for (int i = 0; i < session.world.count; i++) {
            const sim::Vehicle& v = session.world.vehicles[i];
            wh.f(v.dist);
            wh.f(v.lateral);
            wh.f(v.speed);
        }
        if (tick % 1200 == 0) std::printf("  pas %6d  %016llx\n", tick, static_cast<unsigned long long>(wh.h));
        bool done = true;
        for (int i = 0; i < session.world.count; i++) done = done && session.world.vehicles[i].finished;
        if (done) break;
    }
    std::printf("course    %016llx (%d pas)\n", static_cast<unsigned long long>(wh.h), tick);
    for (int i = 0; i < session.world.count; i++)
        std::printf("  vaisseau %d : arrivée %.6f s\n", i, static_cast<double>(session.world.vehicles[i].finishTime));
    return 0;
}
