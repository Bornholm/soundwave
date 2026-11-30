#include "game/online.h"

#include "core/json.h"
#include "core/log.h"
#include "sim/replay.h"
#include "sim/sha256.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

#ifndef SOUNDWAVE_SERVER_URL
#define SOUNDWAVE_SERVER_URL "https://soundwave.dev.lookingfora.name"
#endif
#ifndef SOUNDWAVE_VERSION
#define SOUNDWAVE_VERSION "dev"
#endif

namespace game {

namespace {

constexpr const char* kServer = SOUNDWAVE_SERVER_URL;
constexpr double kRetryDelay = 60.0; // secondes avant de réessayer après une panne
constexpr size_t kMaxQueue = 50;     // au-delà, les plus anciennes sont abandonnées

const char* platformName() {
#if defined(__ANDROID__)
    return "android";
#elif defined(_WIN32)
    return "windows";
#else
    return "linux";
#endif
}

std::vector<uint8_t> loadFile(const std::string& path) {
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return {};
    std::vector<uint8_t> out(static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
    SDL_free(data);
    return out;
}

bool saveFile(const std::string& path, const void* data, size_t size) {
    return SDL_SaveFile(path.c_str(), data, size);
}

std::string hex(const uint8_t* data, size_t size) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; i++) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

// Paramètre d'URL, encodé.
std::string base64(const std::vector<uint8_t>& data) {
    static const char* const kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        const uint32_t n = (uint32_t(data[i]) << 16) | (i + 1 < data.size() ? uint32_t(data[i + 1]) << 8 : 0) |
                           (i + 2 < data.size() ? uint32_t(data[i + 2]) : 0);
        out += kAlphabet[(n >> 18) & 63];
        out += kAlphabet[(n >> 12) & 63];
        out += i + 1 < data.size() ? kAlphabet[(n >> 6) & 63] : '=';
        out += i + 2 < data.size() ? kAlphabet[n & 63] : '=';
    }
    return out;
}

// Empreinte acoustique telle que le serveur la lit : petit-boutiste.
std::vector<uint8_t> fingerprintBytes(const std::vector<uint32_t>& fingerprint) {
    std::vector<uint8_t> out;
    out.reserve(fingerprint.size() * 4);
    for (uint32_t v : fingerprint)
        for (int b = 0; b < 4; b++) out.push_back(static_cast<uint8_t>(v >> (8 * b)));
    return out;
}

std::string urlEncode(const std::string& s) {
    std::string out;
    for (const unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

OnlineEntry readEntry(const core::Json& j) {
    OnlineEntry e;
    e.position = j["position"].asInt();
    e.name = j["name"].asString();
    e.country = j["country"].asString();
    e.ship = j["ship"].asInt();
    e.score = j["score"].asInt();
    e.time = static_cast<float>(j["time"].asNumber());
    return e;
}

} // namespace

std::string Online::songHash(const std::vector<uint8_t>& partition) {
    const auto sum = sim::sha256(partition.data(), partition.size());
    return hex(sum.data(), sum.size());
}

void Online::init() {
    char* pref = SDL_GetPrefPath("soundwave", "soundwave");
    if (!pref) return;
    dir_ = pref;
    SDL_free(pref);
    const std::vector<uint8_t> known = loadFile(dir_ + "songs.json");
    const core::Json list = core::Json::parse(std::string(known.begin(), known.end()));
    for (size_t i = 0; i < list.size(); i++) {
        SongEntry e;
        e.hash = list[i]["hash"].asString();
        e.title = list[i]["title"].asString();
        e.duration = static_cast<float>(list[i]["duration"].asNumber());
        const bool known = std::any_of(mySongs_.begin(), mySongs_.end(), [&](const SongEntry& o) { return o.hash == e.hash; });
        if (e.hash.size() == 64 && !known) mySongs_.push_back(std::move(e));
    }
    const std::vector<uint8_t> saved = loadFile(dir_ + "online.json");
    bool ok = false;
    const core::Json j = core::Json::parse(std::string(saved.begin(), saved.end()), &ok);
    if (ok) {
        token_ = j["token"].asString();
        publish = j["publish"].asBool(true);
        hideInvite = j["hideInvite"].asBool(false);
        if (j.has("player")) {
            const core::Json& p = j["player"];
            player_.id = p["id"].asInt64();
            player_.name = p["name"].asString();
            player_.country = p["country"].asString();
            player_.continent = p["continent"].asString();
            player_.deletionCode = p["deletionCode"].asString();
        }
    }
    // File des courses à envoyer, de la plus ancienne à la plus récente.
    const std::string queueDir = dir_ + "pending/";
    SDL_CreateDirectory(queueDir.c_str());
    int count = 0;
    char** files = SDL_GlobDirectory(queueDir.c_str(), "*.swrp", 0, &count);
    std::vector<std::string> names;
    for (int i = 0; files && i < count; i++) names.emplace_back(files[i]);
    SDL_free(files);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        Pending p;
        p.file = name.substr(0, name.size() - 5);
        p.journal = loadFile(queueDir + name);
        p.partition = loadFile(queueDir + p.file + ".bin");
        const std::vector<uint8_t> title = loadFile(queueDir + p.file + ".txt");
        p.title.assign(title.begin(), title.end());
        p.fingerprint = loadFile(queueDir + p.file + ".fp");
        if (!p.journal.empty()) queue_.push_back(std::move(p));
    }
    if (!queue_.empty()) logInfo("Classement : %d course(s) en attente d'envoi", static_cast<int>(queue_.size()));
}

void Online::saveSession() const {
    if (dir_.empty()) return;
    std::string json = "{\"token\":" + core::Json::quote(token_) + ",\"publish\":" + (publish ? "true" : "false") +
                       ",\"hideInvite\":" + (hideInvite ? "true" : "false");
    if (!token_.empty()) {
        json += ",\"player\":{\"id\":" + std::to_string(player_.id) + ",\"name\":" + core::Json::quote(player_.name) +
                ",\"country\":" + core::Json::quote(player_.country) + ",\"continent\":" + core::Json::quote(player_.continent) +
                ",\"deletionCode\":" + core::Json::quote(player_.deletionCode) + "}";
    }
    json += "}";
    saveFile(dir_ + "online.json", json.data(), json.size());
}

void Online::saveSettings() const { saveSession(); }

core::HttpRequest Online::request(const char* method, const std::string& path) const {
    core::HttpRequest req;
    req.method = method;
    req.url = std::string(kServer) + path;
    if (!token_.empty()) req.headers.emplace_back("Authorization", "Bearer " + token_);
    req.headers.emplace_back("X-Soundwave-Platform", platformName());
    req.headers.emplace_back("X-Soundwave-Version", SOUNDWAVE_VERSION);
    return req;
}

void Online::readPlayer(const std::string& json) {
    const core::Json p = core::Json::parse(json);
    player_.id = p["id"].asInt64();
    player_.name = p["name"].asString();
    player_.country = p["country"].asString();
    player_.continent = p["continent"].asString();
    player_.deletionCode = p["deletionCode"].asString();
}

// --- Session et profil

void Online::signIn(const std::string& idToken) {
    openSession("/v1/auth/token", "{\"idToken\":" + core::Json::quote(idToken) + "}");
}

void Online::signInWithCode(const std::string& code, const std::string& verifier, const std::string& redirectUri) {
    openSession("/v1/auth/code", "{\"code\":" + core::Json::quote(code) + ",\"verifier\":" + core::Json::quote(verifier) +
                                            ",\"redirectUri\":" + core::Json::quote(redirectUri) + "}");
}

void Online::openSession(const char* path, const std::string& body) {
    if (busy_ != Busy::None) return;
    busy_ = Busy::SignIn;
    error_.clear();
    core::HttpRequest req = request("POST", path);
    req.headers.emplace_back("Content-Type", "application/json");
    req.body.assign(body.begin(), body.end());
    http_.send(req, [this](const core::HttpResponse& res) {
        busy_ = Busy::None;
        const core::Json j = core::Json::parse(res.text());
        if (!res.ok()) {
            const std::string code = j["code"].asString();
            error_ = res.status == 0 ? "Serveur injoignable" : code == "banned" ? "Compte suspendu" : "Connexion refusée";
            logWarn("Classement : connexion refusée (%d) %s", res.status, error_.c_str());
            return;
        }
        token_ = j["token"].asString();
        const core::Json& p = j["player"];
        player_.id = p["id"].asInt64();
        player_.name = p["name"].asString();
        player_.country = p["country"].asString();
        player_.continent = p["continent"].asString();
        player_.deletionCode = p["deletionCode"].asString();
        saveSession();
        logInfo("Classement : connecté en tant que %s", player_.name.c_str());
    });
}

void Online::signOut() {
    token_.clear();
    player_ = {};
    saveSession();
}

void Online::saveProfile(const std::string& name, const std::string& country) {
    if (busy_ != Busy::None || !signedIn()) return;
    busy_ = Busy::Profile;
    error_.clear();
    core::HttpRequest req = request("PATCH", "/v1/me");
    req.headers.emplace_back("Content-Type", "application/json");
    const std::string body = "{\"name\":" + core::Json::quote(name) + ",\"country\":" + core::Json::quote(country) + "}";
    req.body.assign(body.begin(), body.end());
    http_.send(req, [this](const core::HttpResponse& res) {
        busy_ = Busy::None;
        if (!res.ok()) {
            const std::string code = core::Json::parse(res.text())["code"].asString();
            error_ = code == "name_taken"      ? "Pseudo déjà pris"
                     : code == "invalid_name"  ? "Pseudo de 3 à 16 caractères"
                     : res.status == 0         ? "Serveur injoignable"
                                               : "Profil refusé";
            return;
        }
        readPlayer(res.text());
        saveSession();
    });
}

void Online::deleteAccount() {
    if (busy_ != Busy::None || !signedIn()) return;
    busy_ = Busy::Delete;
    error_.clear();
    http_.send(request("DELETE", "/v1/me"), [this](const core::HttpResponse& res) {
        busy_ = Busy::None;
        if (res.status == 204 || res.status == 401) {
            signOut();
            return;
        }
        error_ = res.status == 0 ? "Serveur injoignable" : "Suppression impossible";
    });
}

// --- Configuration de la connexion

void Online::requestAuthConfig() {
    if (authConfig_.state == AuthConfig::Loading || authConfig_.state == AuthConfig::Ready) return;
    authConfig_.state = AuthConfig::Loading;
    http_.send(request("GET", "/v1/auth/config"), [this](const core::HttpResponse& res) {
        bool ok = false;
        const core::Json j = core::Json::parse(res.text(), &ok);
        if (!res.ok() || !ok) {
            authConfig_.state = AuthConfig::Failed;
            return;
        }
        authConfig_ = AuthConfig{};
        authConfig_.state = AuthConfig::Ready;
        authConfig_.name = j["name"].asString();
        const core::Json& d = j["desktop"];
        authConfig_.desktop = !d["clientId"].asString().empty() && !d["authorizationEndpoint"].asString().empty();
        authConfig_.signIn.authorizationEndpoint = d["authorizationEndpoint"].asString();
        authConfig_.signIn.clientId = d["clientId"].asString();
        if (!d["scope"].asString().empty()) authConfig_.signIn.scope = d["scope"].asString();
        authConfig_.androidClientId = j["android"]["serverClientId"].asString();
        authConfig_.signIn.serverClientId = authConfig_.androidClientId;
    });
}

// --- Classements

void Online::requestBoard(const BoardQuery& query) {
    if (board_.query == query && board_.loading) return;
    // Même classement, autre page : le total reste, la pagination ne
    // disparaît pas pendant le chargement.
    BoardQuery same = board_.query;
    same.offset = query.offset;
    const int total = same == query ? board_.total : 0;
    board_ = BoardView{};
    board_.total = total;
    board_.query = query;
    board_.loading = true;
    const int serial = ++boardSerial_;
    // Le classement des règles de cette version du jeu.
    std::string path = "/v1/boards/" + query.song + "?rules=" + std::to_string(sim::kRulesVersion) + "&difficulty=" + std::to_string(query.difficulty) +
                       "&ship=" + std::to_string(query.ship) + "&offset=" + std::to_string(query.offset) + "&limit=10";
    if (!query.country.empty()) path += "&country=" + urlEncode(query.country);
    else if (!query.continent.empty()) path += "&continent=" + urlEncode(query.continent);
    http_.send(request("GET", path), [this, serial](const core::HttpResponse& res) {
        if (serial != boardSerial_) return; // une demande plus récente l'a remplacée
        board_.loading = false;
        bool ok = false;
        const core::Json j = core::Json::parse(res.text(), &ok);
        if (!res.ok() || !ok) {
            board_.failed = true;
            // Nouvelle tentative seulement pour un échec passager.
            board_.retry = !ok || res.status == 0 || res.status == 429 || res.status >= 500;
            return;
        }
        board_.total = j["total"].asInt();
        for (size_t i = 0; i < j["entries"].size(); i++) board_.entries.push_back(readEntry(j["entries"][i]));
        if (j.has("me")) {
            board_.hasMe = true;
            board_.me = readEntry(j["me"]);
        }
    });
}

// --- Morceaux du joueur

void Online::requestStats(const std::vector<std::string>& hashes) {
    if (hashes.empty()) return;
    std::string body = "{\"hashes\":[";
    for (size_t i = 0; i < hashes.size() && i < 200; i++) body += (i ? "," : "") + core::Json::quote(hashes[i]);
    body += "]}";
    core::HttpRequest req = request("POST", "/v1/songs/stats");
    req.headers.emplace_back("Content-Type", "application/json");
    req.body.assign(body.begin(), body.end());
    statsFailed_ = false;
    http_.send(req, [this](const core::HttpResponse& res) {
        bool ok = false;
        const core::Json j = core::Json::parse(res.text(), &ok);
        if (!res.ok() || !ok) {
            // Seul un échec passager vaut une nouvelle tentative : réseau,
            // trop de demandes, panne du serveur. Un refus ne changerait pas.
            // Une réponse illisible l'est aussi, sans doute tronquée en route.
            statsFailed_ = !ok || res.status == 0 || res.status == 429 || res.status >= 500;
            return;
        }
        const core::Json& stats = j["stats"];
        for (size_t i = 0; i < stats.size(); i++) {
            SongEntry& e = stats_[stats[i]["hash"].asString()];
            e.players = stats[i]["players"].asInt();
            e.lastRun = stats[i]["lastRun"].asInt64();
        }
    });
}

void Online::requestSongs(const std::string& search, const char* sort, bool ascending, int offset, int limit) {
    const int previousTotal = songList_.search == search ? songList_.total : 0;
    songList_ = SongList{};
    songList_.total = previousTotal; // jusqu'à la réponse : la pagination reste
    songList_.search = search;
    songList_.offset = offset;
    songList_.loading = true;
    const int serial = ++songSerial_;
    const std::string path = "/v1/songs?q=" + urlEncode(search) + "&sort=" + sort + "&order=" + (ascending ? "asc" : "desc") +
                             "&offset=" + std::to_string(offset) + "&limit=" + std::to_string(limit);
    http_.send(request("GET", path), [this, serial](const core::HttpResponse& res) {
        if (serial != songSerial_) return; // une recherche plus récente l'a remplacée
        songList_.loading = false;
        bool ok = false;
        const core::Json j = core::Json::parse(res.text(), &ok);
        if (!res.ok() || !ok) {
            songList_.failed = true;
            return;
        }
        songList_.total = j["total"].asInt();
        const core::Json& songs = j["songs"];
        for (size_t i = 0; i < songs.size(); i++) {
            SongEntry e;
            e.hash = songs[i]["hash"].asString();
            e.title = songs[i]["title"].asString();
            e.duration = static_cast<float>(songs[i]["duration"].asNumber());
            e.players = songs[i]["players"].asInt();
            e.lastRun = songs[i]["lastRun"].asInt64();
            if (e.hash.size() == 64) songList_.songs.push_back(std::move(e));
        }
    });
}

void Online::rememberSong(const SongEntry& song) {
    if (song.hash.size() != 64 || song.builtin >= 0) return;
    for (size_t i = 0; i < mySongs_.size(); i++)
        if (mySongs_[i].hash == song.hash) {
            mySongs_.erase(mySongs_.begin() + static_cast<long>(i));
            break;
        }
    SongEntry kept = song;
    kept.players = 0;
    mySongs_.insert(mySongs_.begin(), kept);
    constexpr size_t kMaxSongs = 200;
    if (mySongs_.size() > kMaxSongs) mySongs_.resize(kMaxSongs);
    saveMySongs();
}

void Online::saveMySongs() const {
    if (dir_.empty()) return;
    std::string json = "[";
    for (size_t i = 0; i < mySongs_.size(); i++) {
        const SongEntry& e = mySongs_[i];
        json += (i ? ",{" : "{") + std::string("\"hash\":") + core::Json::quote(e.hash) + ",\"title\":" + core::Json::quote(e.title) +
                ",\"duration\":" + std::to_string(e.duration) + "}";
    }
    json += "]";
    saveFile(dir_ + "songs.json", json.data(), json.size());
}

// --- Courses

// --- Partition de référence des morceaux du joueur

void Online::matchSong(const std::string& localHash, const std::vector<uint32_t>& fingerprint, float duration) {
    if (!signedIn() || fingerprint.empty()) return;
    reference_ = SongReference{};
    reference_.state = SongReference::Searching;
    reference_.localHash = localHash;
    core::HttpRequest req = request("POST", "/v1/songs/match");
    req.headers.emplace_back("Content-Type", "application/json");
    const std::string body = "{\"fingerprint\":\"" + base64(fingerprintBytes(fingerprint)) + "\",\"duration\":" + std::to_string(duration) + "}";
    req.body.assign(body.begin(), body.end());
    http_.send(req, [this, localHash](const core::HttpResponse& res) {
        if (reference_.localHash != localHash) return; // un autre morceau a été chargé depuis
        if (res.status == 404) {
            reference_.state = SongReference::Unknown; // sa partition deviendra la référence
            return;
        }
        bool ok = false;
        const core::Json j = core::Json::parse(res.text(), &ok);
        if (!res.ok() || !ok) {
            reference_.state = SongReference::Failed;
            return;
        }
        fetchReference(localHash, j);
    });
}

void Online::fetchReference(const std::string& localHash, const core::Json& ref) {
    const std::string hash = ref["hash"].asString(), title = ref["title"].asString();
    if (hash.size() != 64) {
        reference_.state = SongReference::Failed;
        return;
    }
    reference_.localHash = localHash;
    reference_.state = SongReference::Searching;
    http_.send(request("GET", "/v1/songs/" + hash + "/partition"), [this, localHash, hash, title](const core::HttpResponse& res) {
        if (reference_.localHash != localHash) return;
        // La partition doit être celle qu'annonce son empreinte.
        if (!res.ok() || songHash(res.body) != hash) {
            reference_.state = SongReference::Failed;
            return;
        }
        reference_.state = SongReference::Ready;
        reference_.hash = hash;
        reference_.title = title;
        reference_.partition = res.body;
    });
}

void Online::submit(const std::vector<uint8_t>& journal, const std::vector<uint8_t>& partition, const std::string& title,
                    const std::vector<uint32_t>& fingerprint) {
    if (dir_.empty() || journal.empty()) return;
    for (Pending& p : queue_) p.latest = false;
    Pending p;
    char name[32];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(SDL_GetTicksNS()));
    p.file = name;
    p.journal = journal;
    p.partition = partition;
    p.title = title;
    p.fingerprint = fingerprintBytes(fingerprint);
    p.latest = true;
    const std::string base = dir_ + "pending/" + p.file;
    saveFile(base + ".swrp", journal.data(), journal.size());
    if (!partition.empty()) saveFile(base + ".bin", partition.data(), partition.size());
    if (!title.empty()) saveFile(base + ".txt", title.data(), title.size());
    if (!p.fingerprint.empty()) saveFile(base + ".fp", p.fingerprint.data(), p.fingerprint.size());
    queue_.push_back(std::move(p));
    while (queue_.size() > kMaxQueue) dropFirst();
    submit_ = SubmitStatus{};
    submit_.state = SubmitStatus::Pending;
    retryAt_ = 0.0;
}

void Online::dropFirst() {
    if (queue_.empty()) return;
    const std::string base = dir_ + "pending/" + queue_.front().file;
    SDL_RemovePath((base + ".swrp").c_str());
    SDL_RemovePath((base + ".bin").c_str());
    SDL_RemovePath((base + ".txt").c_str());
    SDL_RemovePath((base + ".fp").c_str());
    queue_.erase(queue_.begin());
}

void Online::sendNext() {
    if (sending_ || queue_.empty() || !signedIn() || now_ < retryAt_) return;
    sending_ = true;
    core::HttpRequest req = request("POST", "/v1/runs");
    req.headers.emplace_back("Content-Type", "application/octet-stream");
    req.body = queue_.front().journal;
    req.timeoutSeconds = 40; // le serveur rejoue la course
    http_.send(req, [this](const core::HttpResponse& res) {
        sending_ = false;
        if (queue_.empty()) return;
        Pending& first = queue_.front();
        const core::Json j = core::Json::parse(res.text());
        const std::string code = j["code"].asString();
        if (res.ok()) {
            if (first.latest) {
                submit_.state = SubmitStatus::Done;
                submit_.best = j["best"].asBool();
                submit_.position = j["position"].asInt();
            }
            logInfo("Classement : course acceptée, score %d, place %d", j["result"]["score"].asInt(), j["position"].asInt());
            dropFirst();
        } else if (res.status == 409 && code == "unknown_song" && !first.partition.empty() && !first.fingerprint.empty()) {
            // Le serveur ne connaît pas ce morceau du joueur : sa partition,
            // son empreinte acoustique et son titre d'abord, puis la course,
            // au tour suivant.
            sending_ = true;
            const std::string hash = songHash(first.partition);
            core::HttpRequest put = request("PUT", "/v1/songs/" + hash + "/partition");
            put.headers.emplace_back("Content-Type", "application/json");
            const std::string body = "{\"partition\":\"" + base64(first.partition) + "\",\"fingerprint\":\"" +
                                     base64(first.fingerprint) + "\",\"title\":" + core::Json::quote(first.title) + "}";
            put.body.assign(body.begin(), body.end());
            put.timeoutSeconds = 40;
            http_.send(put, [this](const core::HttpResponse& r) {
                sending_ = false;
                if (r.ok() || queue_.empty()) return;
                const core::Json answer = core::Json::parse(r.text());
                if (r.status == 409 && answer["code"].asString() == "reference_exists") {
                    // Ce morceau a déjà une partition de référence : cette
                    // course, faite sur une autre, ne compte pas. La suivante
                    // prendra la référence.
                    Pending& refused = queue_.front();
                    if (refused.latest) {
                        submit_.state = SubmitStatus::Reference;
                        fetchReference(songHash(refused.partition), answer["reference"]);
                    }
                    logInfo("Classement : ce morceau a déjà une partition de référence");
                    dropFirst();
                } else if (r.status == 0 || r.status == 429 || r.status >= 500) {
                    retryAt_ = now_ + kRetryDelay;
                } else {
                    logWarn("Classement : partition refusée (%d)", r.status);
                    dropFirst();
                }
            });
        } else if (res.status == 401) {
            // Session expirée ou compte supprimé ailleurs : la course attend
            // une nouvelle connexion.
            logWarn("Classement : session refusée, déconnexion");
            signOut();
        } else if (res.status == 0 || res.status == 429 || res.status >= 500) {
            retryAt_ = now_ + kRetryDelay;
        } else {
            // Refus définitif : journal invalide, course hors classement.
            if (first.latest) submit_.state = code == "unranked" ? SubmitStatus::Unranked : SubmitStatus::Rejected;
            logWarn("Classement : course refusée (%d %s)", res.status, code.c_str());
            dropFirst();
        }
    });
}

void Online::update(double now) {
    now_ = now;
    http_.poll();
    sendNext();
}

} // namespace game
