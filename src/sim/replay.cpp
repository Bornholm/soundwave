#include "sim/replay.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sim {

namespace {

// Format, petit-boutiste :
//   "SWRP", version du format (u16), version des règles (u16)
//   SHA-256 de la partition (32 octets)
//   circuit (i16), difficulté, départ arrêté, horloge par joueur,
//   nombre de concurrents, vaisseau local (u8 chacun)
//   par concurrent : vaisseau (u8), personnalité (i8, -1 pour un joueur)
//   nombre de pas (u32)
//   plages de commandes identiques : longueur (varint), direction (i8),
//   drapeaux (u8 : 1 bonus, 2 vrille à gauche, 4 vrille à droite)
constexpr uint16_t kFormat = 1;
constexpr uint32_t kMaxTicks = 60u * 60u * 20u; // vingt minutes

int8_t steerCode(float steer) { return static_cast<int8_t>(std::lround(std::clamp(steer, -1.0f, 1.0f) * 127.0f)); }

uint8_t flagsOf(const Input& in) {
    return static_cast<uint8_t>((in.use ? 1 : 0) | (in.roll < 0 ? 2 : 0) | (in.roll > 0 ? 4 : 0));
}

Input inputOf(int8_t steer, uint8_t flags) {
    Input in;
    in.steer = static_cast<float>(steer) / 127.0f;
    in.use = (flags & 1) != 0;
    in.roll = static_cast<int8_t>((flags & 2) ? -1 : (flags & 4) ? 1 : 0);
    return in;
}

struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;
    uint8_t u8() {
        if (p >= end) {
            ok = false;
            return 0;
        }
        return *p++;
    }
    uint16_t u16() { return static_cast<uint16_t>(u8() | u8() << 8); }
    uint32_t u32() { return static_cast<uint32_t>(u16()) | static_cast<uint32_t>(u16()) << 16; }
    uint32_t varint() {
        uint32_t v = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            const uint8_t b = u8();
            v |= static_cast<uint32_t>(b & 0x7F) << shift;
            if (!(b & 0x80)) return v;
        }
        ok = false;
        return 0;
    }
};

} // namespace

RacerSetup opponentSetup(int playerShip, int index, int personality) {
    RacerSetup ai;
    ai.ship = (playerShip + 1 + index) % kShipCount;
    ai.profile = personality == 0 ? index % kProfileCount : personality - 1;
    return ai;
}

bool isRanked(const RaceConfig& config, int localIndex) {
    if (localIndex != 0 || !config.gridStart || config.ownClock || config.racerCount != 1 + kRankedOpponents ||
        config.racers[0].profile != kHuman)
        return false;
    for (int i = 0; i < kRankedOpponents; i++) {
        const RacerSetup want = opponentSetup(config.racers[0].ship, i, 0);
        const RacerSetup& got = config.racers[1 + i];
        if (got.ship != want.ship || got.profile != want.profile) return false;
    }
    return true;
}

Input Replay::quantize(const Input& in) {
    return inputOf(steerCode(in.steer), flagsOf(in));
}

std::vector<uint8_t> Replay::encode() const {
    std::vector<uint8_t> out;
    auto u8 = [&](unsigned v) { out.push_back(static_cast<uint8_t>(v)); };
    auto u16 = [&](unsigned v) { u8(v & 0xFF), u8(v >> 8); };
    auto u32 = [&](uint32_t v) { u16(v & 0xFFFF), u16(v >> 16); };
    auto varint = [&](uint32_t v) {
        while (v >= 0x80) u8((v & 0x7F) | 0x80), v >>= 7;
        u8(v);
    };
    out.insert(out.end(), {'S', 'W', 'R', 'P'});
    u16(kFormat);
    u16(static_cast<unsigned>(rules));
    out.insert(out.end(), partition.begin(), partition.end());
    u16(static_cast<uint16_t>(static_cast<int16_t>(config.track)));
    u8(static_cast<unsigned>(config.difficulty));
    u8(config.gridStart ? 1 : 0);
    u8(config.ownClock ? 1 : 0);
    u8(static_cast<unsigned>(config.racerCount));
    u8(static_cast<unsigned>(localIndex));
    for (int i = 0; i < config.racerCount; i++) {
        u8(static_cast<unsigned>(config.racers[i].ship));
        u8(static_cast<uint8_t>(static_cast<int8_t>(config.racers[i].profile)));
    }
    u32(static_cast<uint32_t>(inputs.size()));
    for (size_t i = 0; i < inputs.size();) {
        const int8_t steer = steerCode(inputs[i].steer);
        const uint8_t flags = flagsOf(inputs[i]);
        size_t run = 1;
        while (i + run < inputs.size() && steerCode(inputs[i + run].steer) == steer && flagsOf(inputs[i + run]) == flags) run++;
        varint(static_cast<uint32_t>(run));
        u8(static_cast<uint8_t>(steer));
        u8(flags);
        i += run;
    }
    return out;
}

bool Replay::decode(const uint8_t* data, size_t size) {
    Reader r{data, data + size};
    if (size < 4 || std::memcmp(data, "SWRP", 4) != 0) return false;
    r.p += 4;
    if (r.u16() != kFormat) return false;
    rules = r.u16();
    for (uint8_t& b : partition) b = r.u8();
    config = RaceConfig{};
    config.track = static_cast<int16_t>(r.u16());
    config.difficulty = r.u8();
    config.gridStart = r.u8() != 0;
    config.ownClock = r.u8() != 0;
    config.racerCount = r.u8();
    localIndex = r.u8();
    if (!r.ok || config.track < 0 || config.track > kCustomTrack || config.difficulty > 2 || config.racerCount < 1 ||
        config.racerCount > kMaxVehicles || localIndex >= config.racerCount)
        return false;
    for (int i = 0; i < config.racerCount; i++) {
        config.racers[i].ship = r.u8();
        config.racers[i].profile = static_cast<int8_t>(r.u8());
        if (config.racers[i].ship >= kShipCount || config.racers[i].profile >= kProfileCount ||
            config.racers[i].profile < kHuman)
            return false;
    }
    // Une course solo : un seul joueur, le vaisseau local.
    for (int i = 0; i < config.racerCount; i++)
        if ((config.racers[i].profile == kHuman) != (i == localIndex)) return false;
    const uint32_t ticks = r.u32();
    if (!r.ok || ticks > kMaxTicks) return false;
    inputs.clear();
    inputs.reserve(ticks);
    while (inputs.size() < ticks) {
        const uint32_t run = r.varint();
        const int8_t steer = static_cast<int8_t>(r.u8());
        const uint8_t flags = r.u8();
        if (!r.ok || run == 0 || run > ticks - inputs.size() || steer < -127 || (flags & ~7u) || (flags & 6) == 6) return false;
        inputs.insert(inputs.end(), run, inputOf(steer, flags));
    }
    return r.p == r.end;
}

} // namespace sim
