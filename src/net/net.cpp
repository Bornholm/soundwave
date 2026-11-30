#include "net/net.h"

#include "net/sock.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace net {

namespace {

const uint32_t kMagic = 0x43474141u; // "AAGC" : immunité aux armes après un coup
constexpr double kTimeout = 5.0;      // secondes sans nouvelles avant de couper

enum Type : uint8_t {
    kDiscover = 1,
    kAnnounce,
    kJoin,
    kLobby,
    kStart,
    kInput,
    kSnapshot,
    kLeave,
};

// Format des paquets. Structures compactes à champs de taille fixe : les deux
// cibles sont petit-boutistes, donc la mémoire part telle quelle sur le fil.
#pragma pack(push, 1)
struct Header {
    uint32_t magic = kMagic;
    uint8_t type = 0;
};
struct WireRacer {
    char name[20];
    int8_t ship;
    int8_t profile;
};
struct WireConfig {
    int8_t track;
    int8_t ownClock;
    int8_t racerCount;
    uint8_t gridStart;
    WireRacer racers[sim::kMaxVehicles];
};
struct AnnouncePacket {
    Header h;
    char name[20];
    uint8_t players;
    int8_t track;
    uint8_t racing;
};
struct JoinPacket {
    Header h;
    char name[20];
    int8_t ship;
    uint64_t songReady;
};
struct LobbyPacket {
    Header h;
    WireConfig config;
    int8_t yourSlot;
    uint8_t racing;
    uint64_t songId;
    int8_t cup;
    uint8_t cupDone;
    uint8_t cupCount;
    char cupNames[sim::kMaxVehicles][20];
    uint8_t cupPoints[sim::kMaxVehicles];
    uint8_t cupGained[sim::kMaxVehicles];
};
struct StartPacket {
    Header h;
    WireConfig config;
    int8_t yourSlot;
};
struct WireInput {
    float steer;
    uint8_t flags; // bit 0 bonus, 1 vrille à gauche, 2 vrille à droite
};
// Les dernières commandes du client, de la plus récente (seq) à la plus
// ancienne : une commande perdue arrive avec le paquet suivant.
constexpr int kInputRepeat = 8;
struct InputPacket {
    Header h;
    uint32_t seq;
    WireInput inputs[kInputRepeat];
};
struct WireVehicle {
    float dist, lateral, lateralVel, speed, roll, finishTime, shieldTime, turboTime, stunTime, airTime;
    float rollTime, rollCooldown, immuneTime;
    uint8_t item;
    uint8_t flags; // bit 0 turbo, 1 frottement, 2 arrivé, 3 bouton tenu, 4 boîte franchie, 5 et 6 départ turbo, 7 vrille tenue
    int8_t rollDir;
};
struct WireMissile {
    uint8_t active; // bit 0 actif, bits 1 et 2 nature, voir sim::MissileKind
    uint8_t owner;
    uint8_t struck;
    float dist, lateral, speed, life;
};
struct SnapshotPacket {
    Header h;
    uint32_t tick;
    uint32_t ackSeq;
    float countdown;
    float raceTime;
    double time;
    uint8_t count;
    WireVehicle vehicles[sim::kMaxVehicles];
    WireInput inputs[sim::kMaxVehicles];
    WireMissile missiles[sim::kMaxMissiles];
};
#pragma pack(pop)

WireInput packInput(const sim::Input& in) {
    WireInput w;
    w.steer = in.steer;
    w.flags = static_cast<uint8_t>((in.use ? 1 : 0) | (in.roll < 0 ? 2 : 0) | (in.roll > 0 ? 4 : 0));
    return w;
}

sim::Input unpackInput(const WireInput& w) {
    sim::Input in;
    in.steer = std::clamp(w.steer, -1.0f, 1.0f);
    in.use = w.flags & 1;
    in.roll = static_cast<int8_t>((w.flags & 4 ? 1 : 0) - (w.flags & 2 ? 1 : 0));
    return in;
}

WireConfig packConfig(const sim::RaceConfig& c) {
    WireConfig w{};
    w.track = static_cast<int8_t>(c.track);
    w.ownClock = c.ownClock ? 1 : 0;
    w.racerCount = static_cast<int8_t>(c.racerCount);
    // Bit 0 : départ arrêté. Bits 1 et 2 : difficulté, comptée depuis
    // difficile pour qu'un hôte d'une version antérieure donne difficile.
    w.gridStart = static_cast<uint8_t>((c.gridStart ? 1 : 0) | ((2 - std::clamp(c.difficulty, 0, 2)) << 1));
    for (int i = 0; i < sim::kMaxVehicles; i++) {
        std::memcpy(w.racers[i].name, c.racers[i].name, sizeof(w.racers[i].name));
        w.racers[i].ship = static_cast<int8_t>(c.racers[i].ship);
        w.racers[i].profile = static_cast<int8_t>(c.racers[i].profile);
    }
    return w;
}

// Les valeurs reçues du réseau sont bornées avant usage.
sim::RaceConfig unpackConfig(const WireConfig& w) {
    sim::RaceConfig c;
    c.track = std::clamp<int>(w.track, 0, sim::kSongSlots - 1);
    c.ownClock = w.ownClock != 0;
    c.racerCount = std::clamp<int>(w.racerCount, 0, sim::kMaxVehicles);
    c.gridStart = (w.gridStart & 1) != 0;
    c.difficulty = 2 - std::clamp((w.gridStart >> 1) & 3, 0, 2);
    for (int i = 0; i < sim::kMaxVehicles; i++) {
        std::memcpy(c.racers[i].name, w.racers[i].name, sizeof(c.racers[i].name));
        c.racers[i].name[sizeof(c.racers[i].name) - 1] = '\0';
        c.racers[i].ship = std::clamp<int>(w.racers[i].ship, 0, sim::kShipCount - 1);
        c.racers[i].profile = std::clamp<int>(w.racers[i].profile, sim::kHuman,
                                              sim::kProfileCount - 1);
    }
    return c;
}

void copyName(char* dst, const char* src) {
    std::snprintf(dst, 20, "%s", src);
}

} // namespace

void formatIp(uint32_t ip, char* out, int size) {
    in_addr addr;
    addr.s_addr = ip;
    std::snprintf(out, static_cast<size_t>(size), "%s", inet_ntoa(addr));
}

uint32_t parseIp(const char* text) {
    in_addr addr;
    return inet_pton(AF_INET, text, &addr) == 1 ? addr.s_addr : 0;
}

static int openSocket(uint16_t port) {
    int s = sock::open(SOCK_DGRAM);
    if (s < 0) return -1;
    sock::option(s, SOL_SOCKET, SO_BROADCAST, 1);
    sock::option(s, SOL_SOCKET, SO_REUSEADDR, 1);
    sock::setNonBlocking(s);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        sock::close(s);
        return -1;
    }
    return s;
}

bool Net::host(const char* name, int ship, uint16_t port) {
    close();
    sock = openSocket(port);
    if (sock < 0) return false;
    role = Role::Host;
    racing = false;
    lobby = sim::RaceConfig{};
    lobby.racerCount = 1;
    copyName(lobby.racers[0].name, name);
    lobby.racers[0].ship = ship;
    lobby.racers[0].profile = sim::kHuman;
    for (Peer& p : peers) p = Peer{};
    songId = 0;
    // Sans ce port TCP, les clients ne pourront pas recevoir le morceau.
    if (!share.serve(port)) {
        close();
        return false;
    }
    role = Role::Host;
    return true;
}

bool Net::client(const char* name, int ship) {
    close();
    sock = openSocket(0); // port choisi par le système
    if (sock < 0) return false;
    role = Role::Client;
    copyName(myName, name);
    myShip = ship;
    joined = false;
    mySlot = -1;
    foundCount = 0;
    startPending = false;
    hostInLobby = true;
    hostSongId = 0;
    songReady = 0;
    return true;
}

void Net::close() {
    if (sock >= 0) {
        Header leave;
        leave.type = kLeave;
        if (role == Role::Client && joined) send(hostIp, hostPort, &leave, sizeof(leave));
        if (role == Role::Host)
            for (const Peer& p : peers)
                if (p.active) send(p.ip, p.port, &leave, sizeof(leave));
        sock::close(sock);
    }
    sock = -1;
    outbox_.clear();
    share.close();
    role = Role::Off;
    joined = false;
    racing = false;
}

int Net::peerCount() const {
    int count = 0;
    for (const Peer& p : peers) count += p.active;
    return count;
}

int Net::peersReady() const {
    int count = 0;
    for (const Peer& p : peers) count += p.active && songId != 0 && p.songReady == songId;
    return count;
}

void Net::offerSong(uint64_t id, std::shared_ptr<const std::vector<uint8_t>> data) {
    songId = id;
    share.offer(id, std::move(data));
    if (role == Role::Host) hostSendLobby();
}

bool Net::connected() const {
    if (role == Role::Host) return true;
    return role == Role::Client && joined && now - lastHeard < kTimeout;
}

void Net::send(uint32_t ip, uint16_t port, const void* data, int size) {
    if (sock < 0) return;
    if (dropRate > 0.0f) {
        dropState = dropState * 1664525u + 1013904223u;
        if (static_cast<float>(dropState >> 8) / 16777216.0f < dropRate) return;
    }
    if (lagDelay > 0.0 || lagJitter > 0.0 || lagBurst > 0.0) {
        dropState = dropState * 1664525u + 1013904223u;
        double at = now + lagDelay + lagJitter * (static_cast<double>(dropState >> 8) / 16777216.0);
        if (lagBurst > 0.0) at = std::ceil(at / lagBurst) * lagBurst; // rafale suivante
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        outbox_.push_back({at, ip, port, std::vector<uint8_t>(bytes, bytes + size)});
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ip;
    addr.sin_port = port;
    sock::sendTo(sock, data, static_cast<size_t>(size), addr);
}

void Net::flushOutbox() {
    if (outbox_.empty()) return;
    // Dans l'ordre d'arrivée prévu : la gigue peut inverser deux envois.
    std::stable_sort(outbox_.begin(), outbox_.end(), [](const Delayed& a, const Delayed& b) { return a.at < b.at; });
    size_t sent = 0;
    for (; sent < outbox_.size() && outbox_[sent].at <= now; sent++) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = outbox_[sent].ip;
        addr.sin_port = outbox_[sent].port;
        sock::sendTo(sock, outbox_[sent].data.data(), outbox_[sent].data.size(), addr);
    }
    outbox_.erase(outbox_.begin(), outbox_.begin() + static_cast<long>(sent));
}

void Net::discover(uint16_t port) {
    Header h;
    h.type = kDiscover;
    // Diffusion sur le réseau local : générale, et vers chaque sous-réseau,
    // que bien des points d'accès et des téléphones laissent passer quand ils
    // jettent la première. Plus la machine elle-même, pour jouer à deux
    // instances sur le même poste.
    send(htonl(INADDR_BROADCAST), htons(port), &h, sizeof(h));
    for (uint32_t address : sock::broadcastAddresses()) send(address, htons(port), &h, sizeof(h));
    send(htonl(INADDR_LOOPBACK), htons(port), &h, sizeof(h));
}

void Net::join(uint32_t ip, uint16_t port) {
    hostIp = ip;
    hostPort = htons(port);
    joined = false;
    mySlot = -1;
    lastHeard = now;
    lastJoinSend = -1.0;
    seq = 0;
    lastSnapshotTick = 0;
}

void Net::setShip(int ship) {
    myShip = ship;
    if (role == Role::Host) lobby.racers[0].ship = ship;
    lastJoinSend = -1.0; // renvoie la demande tout de suite
}

int Net::addPeer(uint32_t ip, uint16_t port, const char* name, int ship) {
    for (Peer& p : peers)
        if (p.active && p.ip == ip && p.port == port) {
            lobby.racers[p.slot].ship = std::clamp(ship, 0, sim::kShipCount - 1);
            p.lastHeard = now;
            return p.slot;
        }
    if (racing || lobby.racerCount >= sim::kMaxVehicles) return -1;
    for (Peer& p : peers) {
        if (p.active) continue;
        p = Peer{};
        p.active = true;
        p.ip = ip;
        p.port = port;
        p.slot = lobby.racerCount++;
        p.lastHeard = now;
        sim::RacerSetup& racer = lobby.racers[p.slot];
        copyName(racer.name, name);
        // Deux joueurs du même nom seraient confondus au classement d'une
        // coupe : le nouveau venu reçoit un numéro.
        for (int suffix = 2; suffix < 10; suffix++) {
            bool taken = false;
            for (int i = 0; i < p.slot; i++) taken = taken || !std::strcmp(lobby.racers[i].name, racer.name);
            if (!taken) break;
            std::snprintf(racer.name, sizeof(racer.name), "%.17s %d", name, suffix);
        }
        racer.ship = std::clamp(ship, 0, sim::kShipCount - 1);
        racer.profile = sim::kHuman;
        return p.slot;
    }
    return -1;
}

void Net::hostSendLobby() {
    LobbyPacket packet{};
    packet.h = Header{};
    packet.h.type = kLobby;
    packet.config = packConfig(lobby);
    packet.racing = racing;
    packet.songId = songId;
    packet.cup = static_cast<int8_t>(cup.cup);
    packet.cupDone = static_cast<uint8_t>(cup.done);
    packet.cupCount = static_cast<uint8_t>(cup.count);
    std::memcpy(packet.cupNames, cup.names, sizeof(packet.cupNames));
    std::memcpy(packet.cupPoints, cup.points, sizeof(packet.cupPoints));
    std::memcpy(packet.cupGained, cup.gained, sizeof(packet.cupGained));
    for (const Peer& p : peers) {
        if (!p.active) continue;
        packet.yourSlot = static_cast<int8_t>(p.slot);
        send(p.ip, p.port, &packet, sizeof(packet));
    }
}

void Net::hostStart(const sim::RaceConfig& config) {
    racing = true;
    StartPacket packet{};
    packet.h = Header{};
    packet.h.type = kStart;
    packet.config = packConfig(config);
    for (Peer& p : peers) {
        if (!p.active) continue;
        p.lastSeq = 0;
        p.highest = 0;
        p.fresh = true;
        p.filling = true;
        p.target = 2;
        p.calm = 0;
        p.applied = sim::Input{};
        // Le client repart de la commande 1 : rien de la course précédente
        // ne doit passer pour une commande de celle-ci.
        std::fill(std::begin(p.inputSeq), std::end(p.inputSeq), 0u);
        packet.yourSlot = static_cast<int8_t>(p.slot);
        // Trois envois : UDP ne garantit pas l'arrivée, et les instantanés qui
        // suivent déclenchent de toute façon le démarrage chez un retardataire.
        for (int i = 0; i < 3; i++) send(p.ip, p.port, &packet, sizeof(packet));
    }
}

void Net::hostFeed(sim::Session& session) {
    constexpr int kMaxTarget = 12; // deux dixièmes de seconde
    for (Peer& p : peers) {
        if (!p.active || p.slot >= sim::kMaxVehicles || p.fresh) continue;
        const uint32_t next = p.lastSeq + 1;
        const int backlog = static_cast<int>(p.highest - p.lastSeq);
        if (backlog <= 0) {
            // Plus rien d'avance : la commande précédente tient lieu, et le
            // tampon grandit pour la prochaine rafale.
            if (!p.filling) p.target = std::min(p.target + 1, kMaxTarget);
            p.starved++;
            p.filling = true;
            p.calm = 0;
        } else if (p.filling && backlog < p.target) {
            // Le tampon se remplit : on attend encore.
        } else {
            p.filling = false;
            uint32_t seq = next;
            // Chaque commande sautée décale la course du client d'un pas : on
            // n'en saute jamais plus d'une à la fois, et seulement quand le
            // tampon garde nettement plus d'avance qu'il n'en faut.
            if (backlog > p.target + 6) {
                seq++; // surplus soudain : on rattrape d'un pas à chaque pas
                p.skipped++;
            }
            const int i = static_cast<int>(seq % kHistory);
            if (p.inputSeq[i] == seq) p.applied = p.inputs[i]; // perdue : la précédente tient lieu
            p.lastSeq = seq;
            // Réseau régulier : si le tampon n'est jamais descendu sous deux
            // commandes d'avance en cinq secondes, il rétrécit d'une.
            const int left = static_cast<int>(p.highest - p.lastSeq);
            p.minBacklog = p.calm == 0 ? left : std::min(p.minBacklog, left);
            if (++p.calm > 300) {
                if (p.minBacklog >= 2 && p.target > 1) {
                    p.target--;
                    p.lastSeq++;
                    const int j = static_cast<int>(p.lastSeq % kHistory);
                    if (p.inputSeq[j] == p.lastSeq) p.applied = p.inputs[j];
                    p.skipped++;
                }
                p.calm = 0;
            }
        }
        session.remoteInputs[p.slot] = p.applied;
    }
}

void Net::hostBackToLobby() {
    racing = false;
    hostSendLobby();
}

void Net::hostSendSnapshot(const sim::Session& session) {
    const sim::World& w = session.world;
    SnapshotPacket packet{};
    packet.h = Header{};
    packet.h.type = kSnapshot;
    packet.tick = w.tick;
    packet.countdown = w.countdown;
    packet.raceTime = w.raceTime;
    packet.time = w.time;
    packet.count = static_cast<uint8_t>(w.count);
    for (int i = 0; i < w.count; i++) {
        const sim::Vehicle& v = w.vehicles[i];
        WireVehicle& o = packet.vehicles[i];
        o.dist = v.dist;
        o.lateral = v.lateral;
        o.lateralVel = v.lateralVel;
        o.speed = v.speed;
        o.roll = v.roll;
        o.finishTime = v.finishTime;
        o.shieldTime = v.shieldTime;
        o.turboTime = v.turboTime;
        o.stunTime = v.stunTime;
        o.airTime = v.airTime;
        o.rollTime = v.rollTime;
        o.rollCooldown = v.rollCooldown;
        o.immuneTime = v.immuneTime;
        o.rollDir = v.rollDir;
        o.item = static_cast<uint8_t>(v.item);
        o.flags = static_cast<uint8_t>((v.boosting ? 1 : 0) | (v.scraping ? 2 : 0) | (v.finished ? 4 : 0) |
                                       (v.useHeld ? 8 : 0) | (v.boxHit ? 16 : 0) | ((v.startBoost & 3) << 5) |
                                       (v.rollHeld ? 128 : 0));
        packet.inputs[i] = packInput(session.lastInputs[i]);
    }
    for (int i = 0; i < sim::kMaxMissiles; i++) {
        const sim::Missile& m = w.missiles[i];
        packet.missiles[i] = {static_cast<uint8_t>((m.active ? 1 : 0) | (static_cast<int>(m.kind) << 1)), static_cast<uint8_t>(m.owner),
                              m.struck, m.dist, m.lateral, m.speed, m.life};
    }
    for (const Peer& p : peers) {
        if (!p.active) continue;
        packet.ackSeq = p.lastSeq;
        send(p.ip, p.port, &packet, sizeof(packet));
    }
}

void Net::reconcile(sim::Session& session, const void* data) {
    const SnapshotPacket& s = *static_cast<const SnapshotPacket*>(data);
    sim::World& w = session.world;
    const sim::World predicted = w;

    w.tick = s.tick;
    w.countdown = s.countdown;
    w.raceTime = s.raceTime;
    w.time = s.time;
    w.count = std::min<int>(s.count, sim::kMaxVehicles);
    for (int i = 0; i < w.count; i++) {
        const WireVehicle& o = s.vehicles[i];
        sim::Vehicle& v = w.vehicles[i];
        v.dist = o.dist;
        v.lateral = o.lateral;
        v.lateralVel = o.lateralVel;
        v.speed = o.speed;
        v.roll = o.roll;
        v.finishTime = o.finishTime;
        v.shieldTime = o.shieldTime;
        v.turboTime = o.turboTime;
        v.stunTime = o.stunTime;
        v.airTime = o.airTime;
        v.rollTime = o.rollTime;
        v.rollCooldown = o.rollCooldown;
        v.immuneTime = o.immuneTime;
        v.rollDir = static_cast<int8_t>(std::clamp<int>(o.rollDir, -1, 1));
        v.item = o.item < static_cast<uint8_t>(sim::Item::Count) ? static_cast<sim::Item>(o.item) : sim::Item::None;
        v.boosting = o.flags & 1;
        v.scraping = o.flags & 2;
        v.finished = o.flags & 4;
        v.useHeld = o.flags & 8;
        v.boxHit = o.flags & 16;
        v.startBoost = (o.flags >> 5) & 3;
        v.rollHeld = o.flags & 128;
        if (i != session.localIndex) session.remoteInputs[i] = unpackInput(s.inputs[i]);
    }
    for (int i = 0; i < sim::kMaxMissiles; i++) {
        const WireMissile& m = s.missiles[i];
        w.missiles[i].active = m.active & 1;
        w.missiles[i].kind = static_cast<sim::MissileKind>(std::min((m.active >> 1) & 3, 2));
        w.missiles[i].owner = std::min<int>(m.owner, sim::kMaxVehicles - 1);
        w.missiles[i].dist = m.dist;
        w.missiles[i].lateral = m.lateral;
        w.missiles[i].speed = m.speed;
        w.missiles[i].life = m.life;
        w.missiles[i].struck = m.struck;
    }

    // Rejoue les commandes locales que l'hôte n'avait pas encore reçues.
    uint32_t pending = seq - s.ackSeq;
    session.previous = w;
    if (pending < static_cast<uint32_t>(kHistory)) {
        for (uint32_t k = s.ackSeq + 1; k <= seq; k++) session.tick(history[k % kHistory]);
    }

    for (int i = 0; i < w.count; i++) {
        corrDist[i] = predicted.vehicles[i].dist - w.vehicles[i].dist;
        corrLateral[i] = predicted.vehicles[i].lateral - w.vehicles[i].lateral;
    }
    corrected = true;
}

void Net::clientTick(sim::Session& session, const sim::Input& local) {
    seq++;
    history[seq % kHistory] = local;
    InputPacket packet{};
    packet.h = Header{};
    packet.h.type = kInput;
    packet.seq = seq;
    for (int k = 0; k < kInputRepeat; k++) {
        // Avant la première commande de la course : une commande neutre.
        packet.inputs[k] = static_cast<uint32_t>(k) < seq ? packInput(history[(seq - static_cast<uint32_t>(k)) % kHistory]) : WireInput{};
    }
    send(hostIp, hostPort, &packet, sizeof(packet));
    session.tick(local);
}

void Net::poll(double time, sim::Session* session) {
    now = time;
    if (sock < 0) return;
    flushOutbox();
    share.pump();

    uint8_t buffer[1500];
    for (;;) {
        sockaddr_in from{};
        long n = sock::recvFrom(sock, buffer, sizeof(buffer), from);
        if (n < static_cast<long>(sizeof(Header))) break;
        Header h;
        std::memcpy(&h, buffer, sizeof(h));
        if (h.magic != kMagic) continue;
        uint32_t ip = from.sin_addr.s_addr;
        uint16_t port = from.sin_port;
        auto sized = [&](size_t size) { return static_cast<size_t>(n) >= size; };

        if (role == Role::Host) {
            Peer* peer = nullptr;
            for (Peer& p : peers)
                if (p.active && p.ip == ip && p.port == port) peer = &p;
            if (peer) peer->lastHeard = now;

            if (h.type == kDiscover) {
                AnnouncePacket a{};
                a.h = Header{};
                a.h.type = kAnnounce;
                copyName(a.name, lobby.racers[0].name);
                a.players = static_cast<uint8_t>(lobby.racerCount);
                a.track = static_cast<int8_t>(lobby.track);
                a.racing = racing;
                send(ip, port, &a, sizeof(a));
            } else if (h.type == kJoin && sized(sizeof(JoinPacket))) {
                JoinPacket j;
                std::memcpy(&j, buffer, sizeof(j));
                j.name[sizeof(j.name) - 1] = '\0';
                if (addPeer(ip, port, j.name, j.ship) >= 0) {
                    for (Peer& p : peers)
                        if (p.active && p.ip == ip && p.port == port) p.songReady = j.songReady;
                    hostSendLobby();
                }
            } else if (h.type == kInput && peer && session && sized(sizeof(InputPacket))) {
                InputPacket in;
                std::memcpy(&in, buffer, sizeof(in));
                // Première commande de la course : la lecture part de la plus
                // ancienne que porte le paquet.
                if (peer->fresh && in.seq > 0) {
                    peer->fresh = false;
                    peer->lastSeq = in.seq > static_cast<uint32_t>(kInputRepeat) ? in.seq - kInputRepeat : 0;
                    peer->highest = peer->lastSeq;
                }
                // Range chaque commande portée, sauf celles déjà appliquées ou
                // trop anciennes pour le tampon.
                for (int k = 0; k < kInputRepeat; k++) {
                    const uint32_t at = in.seq - static_cast<uint32_t>(k);
                    if (in.seq < static_cast<uint32_t>(k) || at <= peer->lastSeq || in.seq - at >= static_cast<uint32_t>(kHistory)) continue;
                    peer->inputs[at % kHistory] = unpackInput(in.inputs[k]);
                    peer->inputSeq[at % kHistory] = at;
                }
                // Un client très en avance (plus d'un tampon) repart de sa
                // commande la plus récente.
                if (in.seq > peer->lastSeq + static_cast<uint32_t>(kHistory) - 1) peer->lastSeq = in.seq - kInputRepeat;
                peer->highest = std::max(peer->highest, in.seq);
            } else if (h.type == kLeave && peer) {
                peer->lastHeard = -1e9; // traité comme un délai dépassé, plus bas
            }
        } else if (role == Role::Client) {
            if (h.type == kAnnounce && sized(sizeof(AnnouncePacket))) {
                AnnouncePacket a;
                std::memcpy(&a, buffer, sizeof(a));
                a.name[sizeof(a.name) - 1] = '\0';
                FoundHost* slot = nullptr;
                // Un hôte de la même machine répond deux fois, par la boucle locale
                // et par l'interface réseau : même nom et même port, une seule entrée.
                for (int i = 0; i < foundCount; i++)
                    if (found[i].port == ntohs(port) &&
                        (found[i].ip == ip || std::strcmp(found[i].name, a.name) == 0))
                        slot = &found[i];
                if (slot && slot->ip != ip && now - slot->seen < 2.0) continue;
                if (!slot && foundCount < kMaxFound) slot = &found[foundCount++];
                if (slot) {
                    copyName(slot->name, a.name);
                    slot->ip = ip;
                    slot->port = ntohs(port);
                    slot->players = a.players;
                    slot->track = a.track;
                    slot->racing = a.racing != 0;
                    slot->seen = now;
                }
                continue;
            }
            if (ip != hostIp || port != hostPort) continue;
            lastHeard = now;
            if (h.type == kLobby && sized(sizeof(LobbyPacket))) {
                LobbyPacket l;
                std::memcpy(&l, buffer, sizeof(l));
                lobby = unpackConfig(l.config);
                mySlot = l.yourSlot;
                joined = true;
                hostInLobby = l.racing == 0;
                hostSongId = l.songId;
                // Coupe : valeurs bornées, noms terminés.
                cup.cup = std::clamp<int>(l.cup, -1, sim::kCupCount - 1);
                cup.done = std::clamp<int>(l.cupDone, 0, sim::kCupRaces);
                cup.count = std::clamp<int>(l.cupCount, 0, sim::kMaxVehicles);
                std::memcpy(cup.names, l.cupNames, sizeof(cup.names));
                for (auto& name : cup.names) name[sizeof(name) - 1] = '\0';
                std::memcpy(cup.points, l.cupPoints, sizeof(cup.points));
                std::memcpy(cup.gained, l.cupGained, sizeof(cup.gained));
            } else if (h.type == kStart && sized(sizeof(StartPacket))) {
                StartPacket st;
                std::memcpy(&st, buffer, sizeof(st));
                // Un doublon de START ne relance pas une course déjà démarrée.
                if (hostInLobby || !session) {
                    startConfig = unpackConfig(st.config);
                    mySlot = st.yourSlot;
                    startPending = true;
                    hostInLobby = false;
                    seq = 0;
                    lastSnapshotTick = 0;
                }
            } else if (h.type == kSnapshot && session && sized(sizeof(SnapshotPacket))) {
                SnapshotPacket s;
                std::memcpy(&s, buffer, sizeof(s));
                if (s.tick > lastSnapshotTick && !startPending) {
                    lastSnapshotTick = s.tick;
                    reconcile(*session, &s);
                }
            } else if (h.type == kLeave) {
                joined = false;
                lastHeard = -1e9;
            }
        }
    }

    if (role == Role::Host) {
        // Joueurs muets depuis trop longtemps : hors du salon, ou confiés à
        // l'ordinateur si la course est lancée.
        for (Peer& p : peers) {
            if (!p.active || now - p.lastHeard < kTimeout) continue;
            p.active = false;
            if (racing) {
                if (session && p.slot < session->config.racerCount)
                    session->config.racers[p.slot].profile = 2;
            }
            if (!racing) {
                for (int i = p.slot; i + 1 < lobby.racerCount; i++)
                    lobby.racers[i] = lobby.racers[i + 1];
                lobby.racerCount--;
                for (Peer& other : peers)
                    if (other.active && other.slot > p.slot) other.slot--;
            }
        }
        if (now - lastLobbySend > 0.25) {
            lastLobbySend = now;
            hostSendLobby();
        }
    } else if (role == Role::Client && hostIp != 0) {
        // Demande d'entrée répétée tant que l'hôte n'a pas répondu, puis à
        // faible cadence pour signaler qu'on est toujours là.
        double period = joined ? 1.0 : 0.25;
        if (now - lastJoinSend > period) {
            lastJoinSend = now;
            JoinPacket j{};
            j.h = Header{};
            j.h.type = kJoin;
            copyName(j.name, myName);
            j.ship = static_cast<int8_t>(myShip);
            j.songReady = songReady;
            send(hostIp, hostPort, &j, sizeof(j));
        }
    }
}

} // namespace net
