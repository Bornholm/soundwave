// Vérificateur du classement en ligne. Rejoue une course solo à partir de son
// journal et de la partition du morceau, puis écrit son résultat en JSON :
//
//   verify course.swrp partition.bin
//
// La simulation est déterministe au bit près sur toutes les plateformes : la
// course rejouée ici est exactement celle courue sur l'appareil du joueur, et
// le score recalculé est le seul que le serveur retient.
#include "game/tally.h"
#include "music/analysis.h"
#include "sim/generate.h"
#include "sim/replay.h"
#include "sim/sha256.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

std::vector<unsigned char> readFile(const char* path) {
    std::vector<unsigned char> out;
    std::FILE* file = std::fopen(path, "rb");
    if (!file) return out;
    unsigned char chunk[65536];
    for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, file)) > 0;) out.insert(out.end(), chunk, chunk + n);
    std::fclose(file);
    return out;
}

int fail(const char* reason) {
    std::printf("{\"ok\":false,\"error\":\"%s\"}\n", reason);
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    // Contrôle d'une partition envoyée par un joueur, avant de l'accepter.
    if (argc == 3 && std::string(argv[1]) == "--partition") {
        const std::vector<unsigned char> packed = readFile(argv[2]);
        music::Partition partition;
        if (packed.empty() || !music::unpack(packed.data(), packed.size(), partition)) return fail("partition illisible");
        if (partition.duration < 20.0f || partition.duration > 600.0f) return fail("durée hors limites");
        std::printf("{\"ok\":true,\"duration\":%.3f,\"tempo\":%.2f,\"beats\":%zu}\n",
                    static_cast<double>(partition.duration), static_cast<double>(partition.tempo), partition.beats.size());
        return 0;
    }
    if (argc != 3) {
        std::fprintf(stderr, "usage : verify course.swrp partition.bin\n        verify --partition partition.bin\n");
        return 2;
    }
    const std::vector<unsigned char> replayBytes = readFile(argv[1]);
    const std::vector<unsigned char> packed = readFile(argv[2]);
    sim::Replay replay;
    if (!replay.decode(replayBytes.data(), replayBytes.size())) return fail("journal illisible");
    if (replay.rules != sim::kRulesVersion) return fail("règles d'une autre version");
    if (sim::sha256(packed.data(), packed.size()) != replay.partition) return fail("partition différente");
    music::Partition partition;
    if (!music::unpack(packed.data(), packed.size(), partition)) return fail("partition illisible");

    sim::setSong(replay.config.track, partition);
    sim::Session session;
    session.start(replay.config, replay.localIndex);
    const int local = replay.localIndex;
    game::ScoreTally tally;
    for (const sim::Input& input : replay.inputs) {
        if (session.world.vehicles[local].finished) return fail("commandes après l'arrivée");
        session.tick(input);
        game::tallyTick(tally, session.previous, session.world, session.track, local);
    }
    const sim::Vehicle& me = session.world.vehicles[local];
    if (!me.finished) return fail("course inachevée");
    const int rank = sim::rankOf(session.world, local);
    const game::Score score = game::computeScore(tally, rank, session.world.count, replay.config.difficulty);
    std::printf("{\"ok\":true,\"ranked\":%s,\"rules\":%d,\"track\":%d,\"difficulty\":%d,\"ship\":%d,\"racers\":%d,\"rank\":%d,"
                "\"ticks\":%zu,\"time\":%.6f,\"score\":%d,\"grade\":\"%c\",\"place\":%d,\"tempo\":%d,\"clean\":%d,"
                "\"items\":%d,\"hits\":%d,\"pickups\":%d}\n",
                sim::isRanked(replay.config, local) ? "true" : "false", replay.rules, replay.config.track, replay.config.difficulty, replay.config.racers[local].ship,
                session.world.count, rank, replay.inputs.size(), static_cast<double>(me.finishTime), score.total,
                score.grade, score.place, score.tempo, score.clean, score.items, tally.hits, tally.pickups);
    return 0;
}
