#include "game/app.h"

#include "core/log.h"
#include "game/i18n.h"
#include "sim/generate.h"

#include <SDL3/SDL.h>

#include "net/sock.h"
#include <memory>
#include <vector>
#include <algorithm>
#include <mutex>
#include <string>
#include <cstdio>
#include <cmath>
#include <cstring>

#ifdef __ANDROID__
#include <jni.h>
#endif

namespace game {

namespace {

using gfx::Align;
using gfx::FontId;
using glm::vec2;
using glm::vec4;

const vec4 kWhite{1.0f, 1.0f, 1.0f, 1.0f};
const vec4 kCyan{0.25f, 0.92f, 1.0f, 1.0f};
const vec4 kQuiet{0.7f, 0.75f, 0.9f, 1.0f};
const vec4 kMagenta{1.0f, 0.28f, 0.86f, 1.0f};
const vec4 kYellow{1.0f, 0.80f, 0.25f, 1.0f};
const vec4 kDim{0.75f, 0.82f, 1.0f, 0.75f};

const char* const kAiNames[] = {"SynthFox", "KazeVR", "NovaBlade", "Vex", "Orbit", "Lumen", "Kyra"};
const char* const kPersonalityLabels[] = {"Variées", "Agressif", "Défensif", "Pilote",
                                          "Imprévisible"};

void clientTickThunk(void* user, Race& race, const sim::Input& local) {
    static_cast<net::Net*>(user)->clientTick(race, local);
}

void hostTickThunk(void* user, Race& race) { static_cast<net::Net*>(user)->hostFeed(race); }

// Android filtre les paquets diffusés tant qu'aucune application n'a pris un
// verrou multicast. Sans lui, un hôte sur téléphone reste invisible.
void acquireMulticastLock() {
#ifdef __ANDROID__
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    jmethodID method = env->GetMethodID(cls, "acquireMulticastLock", "()V");
    if (method) env->CallVoidMethod(activity, method);
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
#endif
}

// Android : verrou Wi-Fi « faible latence », pris pendant une partie en
// réseau, rendu en la quittant.
void setLowLatencyWifi(bool on) {
#ifdef __ANDROID__
    static bool held = false;
    if (held == on) return;
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    jmethodID method = env->GetMethodID(cls, "setLowLatencyWifi", "(Z)V");
    if (method) env->CallVoidMethod(activity, method, static_cast<jboolean>(on));
    // Noté seulement si l'appel a abouti : sinon, l'image suivante réessaie.
    if (env->ExceptionCheck()) env->ExceptionClear();
    else if (method) held = on;
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
#else
    (void)on;
#endif
}

} // namespace

namespace {

// Résultat du sélecteur de fichiers. Son rappel peut venir d'un autre fil.
std::mutex dialogMutex;
std::string dialogPath;
bool dialogDone = false;
bool dialogOpen = false;

void SDLCALL onSongChosen(void*, const char* const* files, int) {
    std::lock_guard<std::mutex> lock(dialogMutex);
    dialogPath = files && files[0] ? files[0] : "";
    dialogDone = true;
}

} // namespace

const char* App::songLabel(int index) const {
    if (index < sim::kTrackCount) return sim::trackInfo(index).name;
    const int entry = index - sim::kTrackCount;
    if (entry < static_cast<int>(songs.entries.size())) return songs.entries[static_cast<size_t>(entry)].name.c_str();
    return "Ouvrir un fichier...";
}

void App::later(std::function<void()> work) {
    if (!deferLoads) {
        work();
        return;
    }
    pending = std::move(work);
    pendingFrames = 0;
}

// Passe au morceau d'indice donné dans le sélecteur. Le libellé change tout
// de suite, le chargement se fait derrière l'écran de chargement.
void App::selectSong(int index) {
    songIndex = index;
    notice = "";
    if (index >= songChoices() - 1) return; // l'entrée « ouvrir » ne charge rien
    later([this, index] { selectSongNow(index); });
}

// Un morceau du joueur est décodé et analysé ici.
void App::selectSongNow(int index) {
    songIndex = index;
    notice = "";
    if (index < sim::kTrackCount) {
        track = index;
    } else if (index - sim::kTrackCount < static_cast<int>(songs.entries.size())) {
        if (!songs.load(index - sim::kTrackCount, music)) {
            notice = songs.error.c_str();
            return;
        }
        track = sim::kCustomTrack;
    } else {
        return; // l'entrée « ouvrir » ne change pas la piste de démonstration
    }
    startAttract();
    publishSong();
}

void App::openSongDialog() {
    // Les filtres doivent rester valides jusqu'au retour du sélecteur.
    static SDL_DialogFileFilter filters[2];
    filters[0] = {tr("Musique"), "mp3;ogg;flac;wav;m4a;aac"};
    filters[1] = {tr("Tous les fichiers"), "*"};
    {
        std::lock_guard<std::mutex> lock(dialogMutex);
        if (dialogOpen) return;
        dialogOpen = true;
        dialogDone = false;
    }
    notice = "";
    SDL_ShowOpenFileDialog(onSongChosen, nullptr, window, filters, 2, nullptr, false);
}

void App::pollSongDialog() {
    std::string path;
    {
        std::lock_guard<std::mutex> lock(dialogMutex);
        if (!dialogDone) return;
        dialogDone = false;
        dialogOpen = false;
        path = dialogPath;
    }
    if (path.empty()) return; // annulé
    if (screen == Screen::Songs) go(songReturn);
    later([this, path] { importSong(path); });
}

bool App::importSong(const std::string& path) {
    const int entry = songs.import(path);
    if (entry < 0) {
        notice = songs.error.c_str();
        return false;
    }
    selectSongNow(sim::kTrackCount + entry);
    return track == sim::kCustomTrack;
}

void App::publishSong() {
    if (net.role != net::Role::Host) return;
    net.lobby.track = track;
    auto bytes = std::make_shared<std::vector<unsigned char>>(songs.makePackage(track));
    if (bytes->empty()) {
        notice = songs.error.c_str();
        publishedSong = 0;
        net.offerSong(0, nullptr);
        return;
    }
    publishedSong = packageId(*bytes);
    net.offerSong(publishedSong, bytes);
}

void App::receiveSong() {
    songStatus[0] = '\0';
    if (net.role != net::Role::Client || !net.joined || net.hostSongId == 0) return;
    if (net.hostSongId == appliedSong) return;
    // Pendant une course, on ne touche pas au morceau en cours.
    if (inRace || pending) return;
    if (net.share.take(net.hostSongId)) {
        // Le décodage du morceau reçu se fait derrière l'écran de chargement.
        later([this] { installHostSong(); });
        return;
    }
    if (!net.share.fetching() || net.share.wantedId != net.hostSongId)
        net.share.fetch(net.hostIp, ntohs(net.hostPort), net.hostSongId);
    std::snprintf(songStatus, sizeof(songStatus), tr("Réception du morceau : %d %%"),
                  static_cast<int>(net.share.progress() * 100.0f));
}

void App::installHostSong() {
    {
        if (packageId(net.share.received) == net.hostSongId &&
            songs.applyPackage(net.share.received, music, hostSong)) {
            appliedSong = net.hostSongId;
            logInfo("Morceau de l'hôte reçu : %s, %zu octets, %zu éléments de piste", hostSong.name,
                    net.share.received.size(), hostSong.features.size());
            net.songReady = appliedSong;
            net.lastJoinSend = -1.0; // prévient l'hôte tout de suite
            track = hostSong.track;
            songIndex = track < sim::kTrackCount ? track : sim::kTrackCount;
            race.useFeatures = true;
            race.givenFeatures = hostSong.features;
            race.keepSong = true;
            startAttract();
        } else {
            notice = songs.error.empty() ? "Morceau reçu abîmé" : songs.error.c_str();
        }
        net.share.received.clear();
    }
}

bool App::useSongFile(const std::string& path) {
    const size_t cut = path.find_last_of("/\\");
    std::string name = cut == std::string::npos ? path : path.substr(cut + 1);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name.resize(dot);
    if (!songs.loadFile(path, name, music)) return false;
    track = sim::kCustomTrack;
    return true;
}

void App::publishLastRun() {
    if (lastRun.journal.empty() || lastRun.sent) return;
    // Connecté depuis l'écran d'arrivée : le morceau a été chargé sans empreinte.
    if (!lastRun.partition.empty() && lastRun.fingerprint.empty()) lastRun.fingerprint = songs.ensureFingerprint();
    online.submit(lastRun.journal, lastRun.partition, lastRun.title, lastRun.fingerprint);
    if (!lastRun.partition.empty()) {
        // Il rejoint « mes morceaux » de l'écran CLASSEMENT, tel qu'il était
        // à l'arrivée : le joueur a pu changer de morceau depuis.
        SongEntry mine = lastRun.song;
        mine.hash = Online::songHash(lastRun.partition);
        online.rememberSong(mine);
    }
    lastRun.sent = true;
}

void App::init(int startTrack) {
    songs.scan();
    track = std::clamp(startTrack, 0, sim::kSongSlots - 1);
    songIndex = track < sim::kTrackCount ? track : sim::kTrackCount;
    settings.load();
    records.load();
    online.init();
    setLang(settings.lang != Lang::Count ? settings.lang : systemLang());
    setButtonsSwapped(settings.swapButtons);
#if defined(SOUNDWAVE_UPDATE_CHECK) && defined(SOUNDWAVE_VERSION)
    if (settings.checkUpdates && !autoPlay) updates.start(SOUNDWAVE_VERSION);
#endif
    // Vaisseau de la dernière partie, sauf s'il est imposé au lancement.
    if (ship < 0) ship = settings.ship;
    ship = std::clamp(ship, 0, sim::kShipCount - 1);
    for (int i = 0; i < 3; i++)
        if (settings.keys[i] > 0) setKeyBinding(static_cast<Button>(i), settings.keys[i]);
    if (settings.name[0]) {
        std::snprintf(playerName, sizeof(playerName), "%s", settings.name);
    } else {
        // Pseudo par défaut, gardé ensuite : le joueur reste reconnaissable.
        std::snprintf(playerName, sizeof(playerName), "%s %02d", tr("Pilote"),
                      static_cast<int>(SDL_GetTicksNS() / 1000 % 90) + 10);
        std::snprintf(settings.name, sizeof(settings.name), "%s", playerName);
        settings.save();
    }
    if (deferLoads) {
        // Une image s'affiche tout de suite, le vrai chargement suit.
        race.initBlank();
        later([this] { startAttract(); });
    } else {
        startAttract();
    }
}

bool App::paused() const {
    return screen == Screen::Race && inRace && confirmQuit && net.role == net::Role::Off && !race.finished();
}

void App::go(Screen next) {
    // En revenant du choix du morceau, le classement garde ce choix ; venu
    // d'ailleurs, il montre le morceau choisi dans le jeu.
    if (next == Screen::Board && screen != Screen::BoardSongs) boardPick = SongEntry{};
    screen = next;
    screenSince = now;
    confirmQuit = false;
    confirmDelete = false;
    if (next == Screen::Board) boardRequested = false;
    if (next == Screen::Account) online.requestAuthConfig();
    ui.reset();
}

// Course de démonstration derrière les menus : le vaisseau choisi, filmé en
// orbite, sur le circuit choisi.
void App::startAttract() {
    RaceConfig config;
    config.track = track;
    config.gridStart = false;
    config.racerCount = 1;
    std::snprintf(config.racers[0].name, sizeof(config.racers[0].name), "%s", playerName);
    config.racers[0].ship = ship;
    config.racers[0].profile = 2;
    config = withOpponents(config, 3);
    // Démonstration sans combat : un bouclier ou une vrille cacherait le vaisseau.
    for (int i = 0; i < config.racerCount; i++) config.racers[i].profile = 2;
    race.clientTick = nullptr;
    race.hostTick = nullptr;
    race.init(config, 0);
    race.autopilot = true;
    race.orbit = true;
    race.showHud = false;
    race.synth = nullptr;
    inRace = false;
    if (synth) synth->setEngine(0.0f, false, false);
}

// Nouveau vaisseau choisi : la démonstration le prend en route, sans
// repartir de zéro, pour que le morceau ne recommence pas.
void App::changeAttractShip() {
    if (inRace || !race.orbit) {
        startAttract();
        return;
    }
    for (int i = 0; i < race.world.count; i++) {
        const int s = i == 0 ? ship : (ship + i) % sim::kShipCount;
        race.world.vehicles[i].ship = s;
        race.config.racers[i].ship = s;
    }
}

RaceConfig App::withOpponents(RaceConfig base, int count) const {
    int humans = base.racerCount;
    for (int i = 0; i < count && base.racerCount < sim::kMaxVehicles; i++) {
        RacerSetup& ai = base.racers[base.racerCount++];
        std::snprintf(ai.name, sizeof(ai.name), "%s", kAiNames[i % 7]);
        const RacerSetup setup = sim::opponentSetup(ship, i, personality);
        ai.ship = setup.ship;
        ai.profile = setup.profile;
    }
    base.difficulty = settings.difficulty;
    (void)humans;
    return base;
}

namespace {

// Nom de fichier d'un chemin : la clé d'un morceau du joueur.
std::string baseName(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

std::string App::songKey(int index) const {
    if (index < sim::kTrackCount) return "inclus:" + std::to_string(index);
    const int entry = index - sim::kTrackCount;
    if (entry < static_cast<int>(songs.entries.size())) return baseName(songs.entries[entry].path);
    return "";
}

std::string App::raceSongKey() const {
    if (track != sim::kCustomTrack) return "inclus:" + std::to_string(track);
    return baseName(songs.loadedPath);
}

void App::startQuickRace(const RaceConfig& config, bool autopilot) {
    track = config.track;
    scoreSaved = false;
    race.clientTick = nullptr;
    race.hostTick = nullptr;
    race.init(config, 0);
    race.autopilot = autopilot;
    race.orbit = false;
    race.showHud = true;
    race.synth = synth;
    inRace = true;
    // Fantôme du meilleur temps, en solo seulement : en réseau les autres
    // joueurs suffisent. Celui d'une autre piste du même nom est écarté.
    if (net.role == net::Role::Off && !autopilot && !autoPlay) {
        race.recordGhost = true;
        if (race.ghost.load(raceSongKey()) &&
            std::abs(race.ghost.trackLength - race.track.length) > 0.01f * race.track.length)
            race.ghost.clear();
        race.showGhost = settings.ghost;
    }
    go(Screen::Race);
}

void App::openTutorial(int page) {
    tutorialIndex = std::clamp(page, 0, kTutorialPages - 1);
    setupTutorialScene();
    go(Screen::Tutorial);
}

void App::setupTutorialScene() {
    const TutorialPage page = tutorialPage(tutorialIndex);
    RaceConfig config;
    config.track = track;
    config.gridStart = page.scene == TutorialScene::Countdown;
    config.racerCount = 1;
    std::snprintf(config.racers[0].name, sizeof(config.racers[0].name), "%s", playerName);
    config.racers[0].ship = ship;
    config.racers[0].profile = 2;
    const int kept = personality;
    personality = 0;
    config = withOpponents(config, 3);
    personality = kept;
    config.difficulty = 2;
    race.clientTick = nullptr;
    race.hostTick = nullptr;
    race.init(config, 0);
    race.autopilot = true;
    race.orbit = false;
    race.showHud = true;
    race.hudParts = page.hud;
    race.countdownY = 560.0f;
    // Les bips du compte à rebours seulement : le reste du temps, le thème joue seul.
    race.synth = page.scene == TutorialScene::Countdown || page.scene == TutorialScene::Dodge ? synth : nullptr;
    inRace = false;

    // La scène commence au quart du morceau, ou un peu avant l'élément de piste
    // qu'elle montre. On y arrive en jouant la course, l'ordinateur au volant.
    const sim::Track& t = race.track;
    float target = page.scene == TutorialScene::Countdown ? 0.0f : 0.22f * t.length;
    const sim::Feature* feature = nullptr;
    if (page.scene == TutorialScene::ItemBox || page.scene == TutorialScene::Barrier) {
        const sim::FeatureType type = page.scene == TutorialScene::ItemBox ? sim::FeatureType::ItemBox : sim::FeatureType::Barrier;
        for (const sim::Feature& f : t.features)
            if (f.type == type && f.dist > 0.15f * t.length) {
                feature = &f;
                break;
            }
        if (feature) target = feature->dist - 450.0f;
    }
    if (page.scene == TutorialScene::Dodge) {
        // Une portion sans barrière ni tremplin, pour que rien d'autre ne
        // vienne gêner l'esquive.
        auto clear = [&](float from) {
            for (const sim::Feature& f : t.features)
                if (f.type != sim::FeatureType::ItemBox && f.dist > from - 50.0f && f.dist < from + 900.0f) return false;
            return true;
        };
        while (target < 0.8f * t.length && !clear(target)) target += 100.0f;
    }
    sim::Vehicle& me = race.world.vehicles[0];
    if (page.scene != TutorialScene::Countdown)
        while (me.dist < target && race.world.raceTime < t.duration) race.tick({});
    // Face à l'élément, pour qu'on le voie arriver droit devant.
    if (feature) {
        me.lateral = std::clamp(feature->lateral, -t.halfWidth + 4.0f, t.halfWidth - 4.0f);
        me.lateralVel = 0.0f;
        me.item = sim::Item::None;
    }
    if (page.scene == TutorialScene::Dodge) {
        // Les autres partent devant, et un tir arrive droit sur le joueur.
        for (sim::Missile& m : race.world.missiles) m.active = false;
        for (int i = 1; i < race.world.count; i++) {
            sim::Vehicle& o = race.world.vehicles[i];
            o.dist = me.dist + 90.0f + 35.0f * static_cast<float>(i);
            o.lateral = (i % 2 ? -1.0f : 1.0f) * 0.5f * t.halfWidth;
            o.speed = me.speed;
            o.item = sim::Item::None; // ni mine ni onde sur le chemin du joueur
        }
        me.lateral = std::clamp(me.lateral, -0.4f * t.halfWidth, 0.4f * t.halfWidth);
        me.item = sim::Item::None;
        me.shieldTime = 0.0f;
        me.rollCooldown = 0.0f;
        sim::Missile& m = race.world.missiles[0];
        m = sim::Missile{};
        m.active = true;
        m.kind = sim::MissileKind::Shot;
        m.owner = 1;
        m.dist = me.dist - 330.0f;
        m.lateral = me.lateral;
        m.speed = me.speed + 170.0f;
        m.life = 4.5f;
    }
    race.previous = race.world;
    race.accumulator = 0.0f;
    if (page.ghost) {
        // Fantôme de démonstration : la suite de la même course, rejouée
        // un peu plus tôt et décalée sur le côté, pour qu'il reste en vue devant.
        sim::Session run = race;
        Ghost& g = race.ghost;
        g.clear();
        const float lead = 0.08f, until = race.world.raceTime + page.loop + 2.0f;
        const sim::Vehicle& v = run.world.vehicles[0];
        auto put = [&] {
            Ghost::Sample sample{v.dist, v.lateral, v.roll, sim::airHeight(v)};
            sample.lateral += sample.lateral > 0.0f ? -5.0f : 5.0f;
            while (static_cast<float>(g.samples.size()) * Ghost::kStep <= run.world.raceTime - lead + 1e-4f) g.samples.push_back(sample);
        };
        put();
        while (run.world.raceTime < until) {
            run.tick({});
            put();
        }
        g.ship = (ship + 1) % sim::kShipCount;
        g.finishTime = until;
        g.trackLength = t.length;
        race.showGhost = true;
    }
    tutorialSnap = race.world;
    tutorialEnd = race.world.raceTime + page.loop;
}

void App::demoGhost(float until) {
    RaceConfig config = race.config;
    config.racers[race.localIndex].ship = (config.racers[race.localIndex].ship + 1) % sim::kShipCount;
    sim::Session run;
    run.useFeatures = true;
    run.givenFeatures = race.track.features;
    run.start(config, race.localIndex);
    run.autopilot = true;
    Ghost ghost;
    const sim::Vehicle& v = run.world.vehicles[race.localIndex];
    while (!v.finished && run.world.raceTime < until) {
        run.tick({});
        ghost.record(v, run.world.raceTime);
    }
    ghost.finishTime = v.finished ? v.finishTime : run.world.raceTime;
    ghost.ship = v.ship;
    ghost.trackLength = run.track.length;
    race.ghost = ghost;
    race.showGhost = true;
}

void App::startSolo() {
    // Le morceau lancé passe en tête des derniers joués.
    if (track == sim::kCustomTrack && !songs.loadedPath.empty()) {
        const int entry = songs.markPlayed(songs.loadedPath);
        if (entry >= 0) songIndex = sim::kTrackCount + entry;
    }
    RaceConfig config;
    config.track = track;
    config.gridStart = true;
    config.racerCount = 1;
    std::snprintf(config.racers[0].name, sizeof(config.racers[0].name), "%s", playerName);
    config.racers[0].ship = ship;
    config.racers[0].profile = kHuman;
    startQuickRace(withOpponents(config, opponents), false);
}

// Coupe en solo : le joueur et cinq IA de caractères variés, les mêmes sur les trois courses.
void App::startCup(int cup) {
    cupRun = CupRun{};
    cupRun.active = true;
    cupRun.cup = std::clamp(cup, 0, sim::kCupCount - 1);
    RaceConfig config;
    config.gridStart = true;
    config.racerCount = 1;
    std::snprintf(config.racers[0].name, sizeof(config.racers[0].name), "%s", playerName);
    config.racers[0].ship = ship;
    config.racers[0].profile = kHuman;
    const int kept = personality;
    personality = 0;
    cupConfig = withOpponents(config, 5);
    personality = kept;
    startCupRace();
}

void App::startCupRace() {
    cupRun.counted = false;
    cupConfig.track = sim::cupTrack(cupRun.cup, cupRun.done);
    songIndex = cupConfig.track;
    race.keepSong = false;
    race.useFeatures = false;
    startQuickRace(cupConfig, false);
}

void App::awardCup() {
    if (!cupRun.active || cupRun.counted) return;
    cupRun.counted = true;
    for (int i = 0; i < race.world.count; i++)
        cupRun.award(race.config.racers[i].name, sim::cupPoints(sim::rankOf(race.world, i)));
    cupRun.done++;
    // Records de la coupe, en solo seulement : le score moyen, et la place
    // finale rangée à l'envers pour que le meilleur soit le plus grand.
    if (cupRun.finished() && net.role == net::Role::Off && cupRun.scored > 0) {
        const std::string key = "coupe:" + std::to_string(cupRun.cup);
        cupRun.newRecord = records.submit(key, cupRun.scoreSum / cupRun.scored);
        records.submit("coupe-place:" + std::to_string(cupRun.cup), 9 - cupRun.standingOf(playerName));
    }
}

void App::publishCup() {
    net::CupState& out = net.cup;
    out = net::CupState{};
    out.cup = lobbyCup;
    if (lobbyCup < 0 || !cupRun.active) return;
    out.done = cupRun.done;
    out.count = cupRun.count;
    for (int i = 0; i < cupRun.count; i++) {
        std::snprintf(out.names[i], sizeof(out.names[i]), "%s", cupRun.entries[i].name);
        out.points[i] = static_cast<uint8_t>(std::min(cupRun.entries[i].points, 255));
        out.gained[i] = static_cast<uint8_t>(std::min(cupRun.entries[i].gained, 255));
    }
}

void App::startHosted() {
    if (track == sim::kCustomTrack && !songs.loadedPath.empty()) {
        const int entry = songs.markPlayed(songs.loadedPath);
        if (entry >= 0) songIndex = sim::kTrackCount + entry;
    }
    // Coupe du salon : elle commence à la première course lancée.
    if (lobbyCup >= 0) {
        if (!cupRun.active || cupRun.cup != lobbyCup || cupRun.finished()) {
            cupRun = CupRun{};
            cupRun.active = true;
            cupRun.cup = lobbyCup;
        }
        cupRun.counted = false;
    } else {
        cupRun.active = false;
    }
    RaceConfig config = net.lobby;
    config.track = track;
    config.gridStart = true;
    int room = sim::kMaxVehicles - config.racerCount;
    config = withOpponents(config, std::min(opponents, room));
    net.hostStart(config);
    startQuickRace(config, false);
    race.hostTick = hostTickThunk;
    race.hostUser = &net;
    lastSnapshotTick = 0;
}

void App::leaveNetwork() {
    net.close();
    lobbyCup = -1;
    cupRun.active = false;
    publishedSong = 0;
    appliedSong = 0;
    race.useFeatures = false;
    race.keepSong = false;
    songStatus[0] = '\0';
    startAttract();
}

void App::update(double time, float dt, const Controls& controls, const UiInput& input,
                 glm::vec2 screenSize, const gfx::FontAtlas& fonts) {
    now = time;
    online.update(time);
    updateOnline();
    updateReference();
    race.lightDecor = settings.effectiveQuality() == 0;
    // Travail en attente : le message de chargement a eu une image pour
    // s'afficher, on peut bloquer.
    if (pending && pendingFrames++ >= 1) {
        std::function<void()> work = std::move(pending);
        pending = nullptr;
        work();
    }
    const bool busy = static_cast<bool>(pending);
    static const UiInput quiet{};
    pollSongDialog();
    race.statsLine = statsLine;
    // Thème dans les menus. En course, le morceau du circuit, calé sur le
    // temps de course : il démarre au signal du départ.
    if (music) {
        // À l'arrivée, le morceau s'efface devant la musique de fin.
        music->setDuck(screen == Screen::Race && race.finished() ? 0.0f : 1.0f);
        if (screen == Screen::Race) {
            // Horloge par joueur : le morceau avance avec le vaisseau, plus
            // vite quand il va vite, au ralenti quand il percute.
            const sim::Vehicle& player = race.world.vehicles[race.localIndex];
            // Instant du morceau, affiné entre deux pas de simulation. La
            // course n'a pas de pause : la musique tourne dès le départ. Il
            // ne faut surtout pas la dire arrêtée quand une image passe sans
            // pas de simulation, ce qui arrive une image sur deux à 120 Hz.
            const bool moving = race.world.countdown <= 0.0f && !paused();
            const double songTime = moving ? sim::songTime(race.world, race.track, player) + race.accumulator : -1.0;
            // Vitesse du morceau : 1 avec l'horloge commune, celle du vaisseau
            // rapportée à celle de la musique avec l'horloge par joueur.
            double speed = 1.0;
            if (race.world.ownClock) {
                const sim::TrackFrame f = race.track.at(player.dist);
                speed = player.speed / std::max(1.0f, f.pace) / std::max(0.5f, 1.0f - f.curvature * player.lateral);
            }
            music->sync(Music::kFirstTrack + race.config.track, songTime, moving, speed);
        } else if ((screen == Screen::Solo || screen == Screen::Lobby || screen == Screen::Songs) && !busy && race.songSerial != -2) {
            // Dans les réglages de partie, on entend le morceau choisi : il
            // suit la démonstration qui tourne derrière le menu.
            music->sync(Music::kFirstTrack + race.config.track, race.world.raceTime + race.accumulator, true);
        } else {
            music->play(Music::kTheme);
        }
    }
    // La démonstration derrière les menus repart quand son morceau est fini.
    if (screen != Screen::Race && !inRace && race.finished() && !busy) startAttract();

    // Réseau : lit les paquets, puis réagit aux changements d'état.
    if (net.role == net::Role::Host) publishCup();
    // Verrou Wi-Fi faible latence tant qu'une partie en réseau est ouverte.
    setLowLatencyWifi(net.role != net::Role::Off);
    net.poll(now, inRace ? &race : nullptr);
    if (net.role == net::Role::Client) {
        receiveSong();
        // Le départ attend que le morceau de l'hôte soit installé.
        if (net.startPending && (net.hostSongId == 0 || net.hostSongId == appliedSong) && !pending) {
            net.startPending = false;
            // La piste se construit derrière l'écran de chargement.
            later([this] {
                track = net.startConfig.track;
                race.init(net.startConfig, net.mySlot);
                // Coupe : le classement attendu après cette course.
                if (net.cup.cup >= 0) clientCupSeen = net.cup.done + 1;
                race.clientTick = clientTickThunk;
                race.clientUser = &net;
                race.autopilot = false;
                race.orbit = false;
                race.showHud = true;
                race.synth = synth;
                inRace = true;
                go(Screen::Race);
            });
        }
        if (inRace && net.corrected) {
            // L'écart de recalage est résorbé à l'affichage plutôt que montré d'un coup.
            for (int i = 0; i < race.world.count; i++) {
                race.smoothDist[i] += net.corrDist[i];
                race.smoothLateral[i] += net.corrLateral[i];
            }
        }
        net.corrected = false;
        if (inRace && net.hostInLobby && net.joined) {
            // L'hôte a quitté la course. En coupe, on passe par le classement.
            startAttract();
            go(net.cup.cup >= 0 ? Screen::CupTable : Screen::Lobby);
        }
        if ((screen == Screen::Lobby || inRace) && net.hostIp != 0 && !net.connected() &&
            now - net.lastHeard > 5.0) {
            leaveNetwork();
            notice = "Connexion à l'hôte perdue";
            go(Screen::Multi);
        }
        if (screen == Screen::Multi && now - lastDiscover > 1.0) {
            lastDiscover = now;
            // Android : sans ce verrou, le Wi-Fi en économie d'énergie peut
            // jeter les paquets diffusés, côté client aussi.
            acquireMulticastLock();
            net.discover();
        }
    }

    if (autoHostPlayers > 0 && net.role == net::Role::Host && screen == Screen::Lobby &&
        net.lobby.racerCount >= autoHostPlayers && publishedSong != 0 && net.peersReady() == net.peerCount())
        startHosted();
    if (autoJoin && screen == Screen::Multi && net.foundCount > 0) {
        net.join(net.found[0].ip, net.found[0].port);
        go(Screen::Lobby);
    }

    if (autoPlay && inRace && net.role != net::Role::Client) race.autopilot = true;
    // En pause, la course est figée : ni simulation, ni bruit de moteur.
    if (paused()) {
        if (synth) synth->setEngine(0.0f, false, false);
    } else if (screen == Screen::Tutorial && !pending) {
        // Scène du tutoriel : pilote automatique, au ralenti s'il le faut,
        // et en boucle.
        const TutorialPage page = tutorialPage(tutorialIndex);
        race.autopilot = true;
        // Démonstration de la vrille : elle part au bon moment, à coup sûr.
        if (page.scene == TutorialScene::Dodge) {
            const float threat = race.shotThreat();
            sim::Vehicle& me = race.world.vehicles[race.localIndex];
            if (threat >= 0.0f && threat <= kDodgeLead * 0.6f) sim::startRoll(me, me.lateral > 0.0f ? -1 : 1);
        }
        race.update(dt * page.slow, Controls{});
        if (race.world.raceTime >= tutorialEnd || race.finished()) {
            race.world = tutorialSnap;
            race.previous = tutorialSnap;
            race.accumulator = 0.0f;
            for (Race::Fx& f : race.fx) f.age = f.life;
            race.flash = 0.0f;
        }
    } else {
        race.update(dt, controls);
    }

    if (net.role == net::Role::Host && inRace) {
        // Un instantané tous les deux pas, soit trente par seconde.
        uint32_t tick = race.world.tick;
        if (tick != lastSnapshotTick && tick % 2 == 0) {
            lastSnapshotTick = tick;
            net.hostSendSnapshot(race);
        }
    }
    if (race.orbit) {
        race.orbitAngle += dt * 0.35f;
        // Le vaisseau se place là où le menu laisse de la place.
        glm::vec2 wanted = screen == Screen::Main ? glm::vec2(0.0f, 4.5f)
                           : (screen == Screen::Solo || screen == Screen::Lobby
                                  ? glm::vec2(7.0f, 3.0f)
                                  : glm::vec2(0.0f, 4.5f));
        race.orbitShift += (wanted - race.orbitShift) * std::min(1.0f, dt * 5.0f);
    }

    // Interface des menus, ou bandeau de fin de course.
    menuHud.begin(fonts, screenSize.x, screenSize.y);
    ui.begin(menuHud, busy ? quiet : input, static_cast<float>(now));
    if (screen == Screen::Race) {
        bool over = race.finished();
        // Le score d'une course en solo va aux records du morceau.
        if (race.scored && !scoreSaved) {
            scoreSaved = true;
            if (net.role == net::Role::Off && !race.autopilot) {
                // Classement en ligne : seule une course solo en configuration
                // standard compte. Elle part si le joueur est connecté, sinon
                // elle attend qu'il le fasse depuis l'écran d'arrivée.
                lastRun = RankedRun{};
                if (race.recordGhost && sim::isRanked(race.config, race.localIndex)) {
                    lastRun.journal = race.finishedReplay();
                    if (race.config.track == sim::kCustomTrack) {
                        lastRun.partition = music::pack(sim::song(sim::kCustomTrack));
                        lastRun.title = songs.loadedTitle;
                        lastRun.fingerprint = songs.loadedFingerprint;
                        lastRun.song = currentSong();
                    }
                    if (online.signedIn() && online.publish) publishLastRun();
                }
                const std::string key = raceSongKey();
                race.bestScore = records.get(key);
                race.newRecord = records.submit(key, race.score.total);
                // Meilleur temps : le relevé de la course devient le fantôme.
                if (race.recordGhost && race.recording.valid()) {
                    const bool had = race.ghost.valid();
                    race.bestTime = had ? race.ghost.finishTime : 0.0f;
                    if (!had || race.recording.finishTime < race.ghost.finishTime) {
                        race.newBestTime = had;
                        race.recording.save(key);
                    }
                }
            }
            // Coupe : le score du joueur entre dans sa note finale. Un client
            // tient ce compte lui-même, le classement lui vient de l'hôte.
            if (net.role == net::Role::Client) {
                if (net.cup.cup >= 0) {
                    if (!cupRun.active || cupRun.cup != net.cup.cup || net.cup.done == 0) cupRun = CupRun{};
                    cupRun.active = true;
                    cupRun.cup = net.cup.cup;
                    cupRun.scoreSum += race.score.total;
                    cupRun.scored++;
                }
            } else if (cupRun.active) {
                cupRun.scoreSum += race.score.total;
                cupRun.scored++;
                // En solo les points tombent à l'arrivée du joueur. L'hôte
                // attend de quitter la course, pour laisser arriver les autres.
                if (net.role == net::Role::Off) awardCup();
            }
        }
        auto abandon = [&] {
            cupRun.active = false;
            if (net.role != net::Role::Off) leaveNetwork();
            else startAttract();
            go(Screen::Main);
        };
        if (over) {
            if (net.role == net::Role::Off && !cupRun.active) drawArrivalOnline();
            const bool autoLeave = autoPlay && race.world.raceTime > race.world.vehicles[race.localIndex].finishTime + 3.0f;
            if (ui.button({800.0f, 606.0f}, {190.0f, 38.0f}, "CONTINUER", true, kYellow) || autoLeave) {
                if (net.role == net::Role::Host) {
                    const bool cup = cupRun.active;
                    awardCup();
                    publishCup();
                    net.hostBackToLobby();
                    // La course suivante de la coupe est proposée tout de suite,
                    // pour que les autres joueurs la reçoivent pendant le classement.
                    if (cup && !cupRun.finished()) selectSongNow(sim::cupTrack(cupRun.cup, cupRun.done));
                    else startAttract();
                    go(cup ? Screen::CupTable : Screen::Lobby);
                } else if (net.role == net::Role::Client) {
                    startAttract();
                    go(net.cup.cup >= 0 ? Screen::CupTable : Screen::Lobby);
                } else if (cupRun.active) {
                    // Le classement de la coupe s'affiche par-dessus la course finie.
                    race.showHud = false;
                    go(Screen::CupTable);
                } else {
                    startAttract();
                    go(Screen::Solo);
                }
            } else if (input.back) {
                abandon();
            }
        } else if (confirmQuit) {
            // En solo la course est en pause. En réseau elle continue
            // derrière : on ne peut pas la figer pour les autres.
            ui.panel({800.0f, 440.0f}, {340.0f, 130.0f});
            ui.text({800.0f, 392.0f}, paused() ? "PAUSE" : "QUITTER LA COURSE ?", 34.0f, vec4(1.0f));
            if (ui.button({650.0f, 490.0f}, {130.0f, 38.0f}, "REPRENDRE") || input.back) {
                confirmQuit = false;
                ui.reset();
            } else if (ui.button({950.0f, 490.0f}, {130.0f, 38.0f}, "QUITTER", true, kMagenta)) {
                abandon();
            }
        } else if ((menuHud.vAnchor = gfx::VAnchor::Top, ui.button({1225.0f, 62.0f}, {66.0f, 26.0f}, "MENU")) ||
                   input.back) {
            confirmQuit = true;
            ui.reset();
        }
    } else {
        drawMenus(screenSize);
    }
    if (pending) {
        menuHud.anchor = gfx::Anchor::Center;
        menuHud.vAnchor = gfx::VAnchor::Middle;
        ui.panel({800.0f, 450.0f}, {300.0f, 62.0f});
        ui.text({800.0f, 463.0f}, "CHARGEMENT...", 34.0f, kWhite, Align::Center, FontId::Bold);
    }
    ui.end();
}

void App::drawTutorial() {
    const TutorialPage page = tutorialPage(tutorialIndex);
    gfx::HudBatch& hud = menuHud;
    const bool listing = page.items || page.scoreTable;
    if (listing) ui.veil(0.55f);
    hud.anchor = gfx::Anchor::Center;
    hud.vAnchor = gfx::VAnchor::Top;

    // Encart du haut : titre, texte et navigation.
    float width = hud.textWidth(FontId::Bold, tr(page.title), 40.0f);
    for (const char* line : page.lines) width = std::max(width, hud.textWidth(FontId::Medium, line, 23.0f));
    const float hx = std::clamp(width * 0.5f + 50.0f, 440.0f, 740.0f);
    const vec2 center{800.0f, 222.0f};
    ui.panel(center, {hx, 128.0f});
    ui.text({800.0f, 144.0f}, page.title, 40.0f, kYellow, Align::Center, FontId::Bold);
    float y = 190.0f;
    for (const char* line : page.lines) {
        if (!line[0]) continue;
        hud.text(FontId::Medium, line, {800.0f, y}, 23.0f, kWhite, Align::Center);
        y += 34.0f;
    }
    // Points de page.
    for (int i = 0; i < kTutorialPages; i++) {
        const float x = 800.0f + (static_cast<float>(i) - (kTutorialPages - 1) * 0.5f) * 22.0f;
        hud.circle({x, 312.0f}, i == tutorialIndex ? 6.0f : 4.0f, i == tutorialIndex ? kYellow : vec4(1.0f, 1.0f, 1.0f, 0.35f), vec4(0.0f), 0.0f);
    }
    auto turn = [&](int page) {
        if (page < 0 || page >= kTutorialPages) return;
        tutorialIndex = page;
        setupTutorialScene();
        ui.reset();
    };
    auto leave = [&] {
        startAttract();
        go(Screen::Main);
    };
    // Suivant d'abord : c'est le bouton choisi par défaut au clavier.
    const bool last = tutorialIndex == kTutorialPages - 1;
    if (ui.button({center.x + hx - 130.0f, 312.0f}, {110.0f, 26.0f}, last ? "TERMINER" : "SUIVANT", true, kYellow)) {
        if (last) leave();
        else turn(tutorialIndex + 1);
        return;
    }
    if (ui.button({center.x - hx + 130.0f, 312.0f}, {110.0f, 26.0f}, "PRÉCÉDENT", tutorialIndex > 0, kQuiet)) {
        turn(tutorialIndex - 1);
        return;
    }
    // Fermer, en haut à gauche de l'écran, quelle que soit sa largeur.
    hud.anchor = gfx::Anchor::Left;
    const bool close = ui.button({110.0f, 40.0f}, {80.0f, 24.0f}, "FERMER", true, kQuiet);
    hud.anchor = gfx::Anchor::Center;
    if (close || ui.in.back) {
        leave();
        return;
    }
    // Les flèches tournent les pages.
    if (ui.in.right) {
        if (last) leave();
        else turn(tutorialIndex + 1);
        return;
    }
    if (ui.in.left) {
        turn(tutorialIndex - 1);
        return;
    }

    hud.vAnchor = gfx::VAnchor::Middle;
    if (page.items) {
        // Les six bonus, sur deux colonnes.
        for (int item = 1; item <= 6; item++) {
            const int k = item - 1;
            const vec2 c{k % 2 ? 1180.0f : 420.0f, 440.0f + 116.0f * static_cast<float>(k / 2)};
            const vec4 tint = itemColor(item);
            ui.panel(c, {360.0f, 48.0f});
            const vec2 chip = c + vec2(-250.0f, 0.0f);
            hud.roundRect(chip, {90.0f, 30.0f}, 12.0f, vec4(0.05f, 0.04f, 0.09f, 0.8f), tint, 3.0f);
            const char* name = tr(itemName(item));
            const float nameSize = std::min(26.0f, 26.0f * 160.0f / std::max(1.0f, hud.textWidth(FontId::Bold, name, 26.0f)));
            hud.text(FontId::Bold, name, chip + vec2(0.0f, 9.0f), nameSize, kWhite, Align::Center, 0.2f, vec4(glm::vec3(tint), 0.6f));
            const char* text = tr(itemDescription(item));
            const float size = std::min(20.0f, 20.0f * 470.0f / std::max(1.0f, hud.textWidth(FontId::Medium, text, 20.0f)));
            hud.text(FontId::Medium, text, c + vec2(-140.0f, 7.0f), size, kWhite, Align::Left);
        }
    }
    if (page.scoreTable) {
        // Barème : ce que vaut chaque part, puis les seuils des notes.
        static const char* const kParts[] = {"PLACE", "TEMPO", "PILOTAGE", "BONUS"};
        static const int kPoints[] = {4000, 3000, 2000, 1000};
        ui.panel({800.0f, 560.0f}, {440.0f, 190.0f});
        for (int i = 0; i < 4; i++) {
            const float ry = 430.0f + 46.0f * static_cast<float>(i);
            char pts[16];
            std::snprintf(pts, sizeof(pts), "%d %03d", kPoints[i] / 1000, kPoints[i] % 1000);
            ui.text({560.0f, ry}, kParts[i], 26.0f, kDim, Align::Left);
            ui.text({1040.0f, ry}, pts, 28.0f, kWhite, Align::Right, FontId::Bold);
        }
        static const char kGrades[] = {'S', 'A', 'B', 'C'};
        static const int kSteps[] = {9000, 7500, 6000, 4000};
        for (int i = 0; i < 4; i++) {
            const float x = 530.0f + 180.0f * static_cast<float>(i);
            const char letter[2] = {kGrades[i], '\0'};
            char at[16];
            std::snprintf(at, sizeof(at), "%d %03d", kSteps[i] / 1000, kSteps[i] % 1000);
            hud.text(FontId::Bold, letter, {x, 662.0f}, 40.0f, gradeColor(kGrades[i]), Align::Right);
            hud.text(FontId::Medium, at, {x + 12.0f, 656.0f}, 20.0f, kDim, Align::Left);
        }
    }
}

void App::drawShipCard(vec2 center) {
    const sim::ShipStats& stats = sim::shipStats(ship);
    ui.panel(center, {250.0f, 184.0f});
    ui.text(center + vec2(0.0f, -128.0f), stats.name, 40.0f, kWhite, Align::Center, FontId::Bold);
    ui.text(center + vec2(0.0f, -92.0f), stats.tagline, 19.0f, kDim);
    struct Row {
        const char* label;
        float value;
        float lo, hi;
    };
    const Row rows[] = {
        {"VITESSE", stats.topSpeed, 0.97f, 1.03f},
        {"REPRISE", stats.accel, 0.8f, 1.3f},
        {"MANIABILITÉ", stats.handling, 0.75f, 1.35f},
        {"ADHÉRENCE", stats.grip, 0.5f, 2.0f},
        {"SOLIDITÉ", stats.sturdy, 0.7f, 1.6f},
    };
    float y = center.y - 44.0f;
    for (const Row& row : rows) {
        ui.text({center.x - 228.0f, y + 7.0f}, row.label, 20.0f, kDim, Align::Left);
        float t = std::clamp((row.value - row.lo) / (row.hi - row.lo), 0.05f, 1.0f);
        const int cells = 10;
        for (int i = 0; i < cells; i++) {
            float x = center.x - 34.0f + 26.0f * static_cast<float>(i);
            bool on = static_cast<float>(i) < t * cells;
            menuHud.quad({x + 5.0f, y - 10.0f}, {x + 25.0f, y - 10.0f}, {x + 20.0f, y + 10.0f},
                         {x, y + 10.0f}, on ? kCyan : vec4(0.15f, 0.3f, 0.5f, 0.35f));
        }
        y += 42.0f;
    }
}

namespace {

// Coupe un texte UTF-8 à un nombre de caractères, sans casser un caractère.
std::string clip(const char* text, int maxChars) {
    int chars = 0;
    const char* p = text;
    for (; *p; p++) {
        if ((static_cast<unsigned char>(*p) & 0xC0) == 0x80) continue;
        if (chars == maxChars) break;
        chars++;
    }
    if (!*p) return text;
    return std::string(text, static_cast<size_t>(p - text)) + "...";
}

// Les lignes d'un menu : hauteur d'un pouce, et de quoi ne pas en toucher deux.
const float kRow = 96.0f;
const float kColumn = 360.0f; // demi-largeur de la colonne de réglages

} // namespace

void App::drawMenus(glm::vec2) {
    char buf[96];

    if (screen == Screen::Main) {
        ui.veil(0.30f);
        ui.title({800.0f, 240.0f}, "SOUNDWAVE", 150.0f);
        ui.text({800.0f, 318.0f}, "BRISEZ LE MUR DU SON", 26.0f, kCyan);
        if (ui.button({800.0f, 420.0f}, {280.0f, 44.0f}, "SOLO")) go(Screen::Solo);
        if (ui.button({800.0f, 522.0f}, {280.0f, 44.0f}, "COUPES", true, kYellow)) {
            notice = "";
            go(Screen::Cups);
        }
        if (ui.button({800.0f, 624.0f}, {280.0f, 44.0f}, "MULTIJOUEUR", true, kMagenta)) {
            notice = "";
            net.client(playerName, ship);
            lastDiscover = -10.0;
            go(Screen::Multi);
        }
        // Tutoriel : mis en avant tant qu'il n'a jamais été ouvert.
        if (ui.button({655.0f, 726.0f}, {135.0f, 38.0f}, "CLASSEMENT", true, kQuiet)) {
            go(Screen::Board);
            return;
        }
        if (ui.button({365.0f, 726.0f}, {135.0f, 38.0f}, "TUTORIEL", true, settings.tutorialSeen ? kQuiet : kCyan)) {
            if (!settings.tutorialSeen) {
                settings.tutorialSeen = true;
                settings.save();
            }
            openTutorial(0);
            return;
        }
        if (ui.button({945.0f, 726.0f}, {135.0f, 38.0f}, "OPTIONS", true, kQuiet)) go(Screen::Options);
        if (ui.button({1235.0f, 726.0f}, {135.0f, 38.0f}, "QUITTER", true, kQuiet)) quit = true;
        if (ui.in.back) quit = true;
        // Nouvelle version trouvée au démarrage : un lien vers sa page.
        if (const std::string latest = updates.available(); !latest.empty()) {
            std::snprintf(buf, sizeof(buf), tr("NOUVELLE VERSION %s"), latest.c_str());
            if (ui.button({800.0f, 812.0f}, {230.0f, 30.0f}, buf, true, kYellow))
                SDL_OpenURL(core::UpdateCheck::kReleasesUrl);
        }
#ifdef SOUNDWAVE_VERSION
        ui.text({1540.0f, 862.0f}, SOUNDWAVE_VERSION, 16.0f, vec4(1.0f, 1.0f, 1.0f, 0.45f), gfx::Align::Right);
#endif
        return;
    }
    ui.veil(0.58f);

    auto editName = [&](Screen from) {
        std::snprintf(nameDraft, sizeof(nameDraft), "%s", playerName);
        if (window) SDL_StartTextInput(window);
        nameReturn = from;
        go(Screen::Name);
    };

    if (screen == Screen::Tutorial) {
        drawTutorial();
        return;
    }

    if (screen == Screen::Account) {
        drawAccount();
        return;
    }
    if (screen == Screen::Board) {
        drawBoard();
        return;
    }
    if (screen == Screen::BoardSongs) {
        drawBoardSongs();
        return;
    }

    if (screen == Screen::Options) {
        ui.title({800.0f, 96.0f}, "OPTIONS", 64.0f);
        // Deux colonnes : le joueur à gauche, l'affichage et le système à droite.
        const float kHalf = 360.0f, left = 420.0f, right = 1180.0f, top = 250.0f;
        float y = top;
        // Premier choix : suivre la langue du système, affichée entre parenthèses.
        const bool autoLang = settings.lang == Lang::Count;
        char langLabel[48];
        std::snprintf(langLabel, sizeof(langLabel), "Auto (%s)", langName(lang()));
        if (int d = ui.selector({left, y}, kHalf, "LANGUE", autoLang ? langLabel : langName(lang())); d != 0) {
            // Ordre du sélecteur : automatique, puis chaque langue.
            const int count = static_cast<int>(Lang::Count) + 1;
            const int at = autoLang ? 0 : static_cast<int>(settings.lang) + 1;
            const int next = (at + d + count) % count;
            settings.lang = next == 0 ? Lang::Count : static_cast<Lang>(next - 1);
            setLang(next == 0 ? systemLang() : settings.lang);
            settings.save();
        }
        y += kRow;
        if (ui.link({left, y}, kHalf, "PSEUDO", playerName)) {
            editName(Screen::Options);
            return;
        }
        y += kRow;
        // Côté des boutons de direction, pour qui joue au doigt. Touches du
        // clavier, pour les autres.
        if (touchInterface()) {
            if (ui.selector({left, y}, kHalf, "DIRECTION", buttonsSwapped() ? "À droite" : "À gauche") != 0) {
                setButtonsSwapped(!buttonsSwapped());
                settings.swapButtons = buttonsSwapped();
                settings.save();
            }
        } else {
            char keys[64];
            std::snprintf(keys, sizeof(keys), "%s  %s  %s", keyBindingName(Button::Left),
                          keyBindingName(Button::Right), keyBindingName(Button::Use));
            if (ui.link({left, y}, kHalf, "CLAVIER", keys)) {
                keyCapture = -1;
                go(Screen::Keys);
                return;
            }
        }
        y += kRow;
        // Fantôme du meilleur temps, en course solo.
        if (ui.selector({left, y}, kHalf, "FANTÔME", settings.ghost ? "Affiché" : "Masqué") != 0) {
            settings.ghost = !settings.ghost;
            settings.save();
        }
        y += kRow;
        // Classement en ligne, facultatif.
        if (ui.link({left, y}, kHalf, "COMPTE", online.signedIn() ? online.player().name.c_str() : tr("Non connecté"))) {
            accountReturn = Screen::Options;
            go(Screen::Account);
            return;
        }
        float bottom = y + kRow;

        y = top;
        // Charge du rendu, pour les appareils modestes.
        static const char* const kQualities[] = {"Basse", "Moyenne", "Haute"};
        // Premier choix : automatique, avec le niveau retenu entre parenthèses.
        char qualityLabel[48];
        std::snprintf(qualityLabel, sizeof(qualityLabel), "Auto (%s)", tr(kQualities[settings.effectiveQuality()]));
        const char* qualityValue = settings.quality < 0 ? qualityLabel : kQualities[std::clamp(settings.quality, 0, 2)];
        if (int d = ui.selector({right, y}, kHalf, "QUALITÉ", qualityValue); d != 0) {
            // Ordre du sélecteur : automatique, basse, moyenne, haute.
            settings.quality = (settings.quality + 1 + d + 4) % 4 - 1;
            settings.save();
        }
        y += kRow;
        // Même principe : automatique d'abord, avec la cadence retenue.
        char cadenceLabel[48];
        std::snprintf(cadenceLabel, sizeof(cadenceLabel), "Auto (%s)", tr(settings.cap60() ? "60 images/s" : "Maximale"));
        const char* cadenceValue = settings.cadence < 0 ? cadenceLabel : settings.cadence == 1 ? "60 images/s" : "Maximale";
        if (int d = ui.selector({right, y}, kHalf, "CADENCE", cadenceValue); d != 0) {
            // Ordre du sélecteur : automatique, maximale, 60 images/s.
            settings.cadence = (settings.cadence + 1 + d + 3) % 3 - 1;
            settings.save();
        }
        y += kRow;
#ifdef SOUNDWAVE_UPDATE_CHECK
        // Recherche de nouvelle version au démarrage, auprès de GitHub.
        if (ui.selector({right, y}, kHalf, "MISES À JOUR", settings.checkUpdates ? "Vérifier" : "Ne pas vérifier") != 0) {
            settings.checkUpdates = !settings.checkUpdates;
            settings.save();
        }
        y += kRow;
#endif
        bottom = std::max(bottom, y + kRow);
        if (ui.button({800.0f, bottom + 14.0f}, {400.0f, 40.0f}, "RETOUR", true, kQuiet) || ui.in.back) go(Screen::Main);
        return;
    }

    if (screen == Screen::Keys) {
        ui.title({800.0f, 96.0f}, "CLAVIER", 64.0f);
        // Une commande attend sa touche : la prochaine touche enfoncée est la
        // sienne, sauf Échap qui annule. Cette frappe ne compte pas pour le menu.
        if (keyCapture >= 0 && ui.in.key != 0) {
            if (ui.in.key != SDL_SCANCODE_ESCAPE && ui.in.key != SDL_SCANCODE_AC_BACK) {
                setKeyBinding(static_cast<Button>(keyCapture), ui.in.key);
                for (int i = 0; i < 3; i++) settings.keys[i] = keyBinding(static_cast<Button>(i));
                settings.save();
            }
            keyCapture = -1;
            ui.in = UiInput{};
        }
        static const char* const kActions[] = {"GAUCHE", "DROITE", "BONUS"};
        float y = 270.0f;
        for (int i = 0; i < 3; i++) {
            const bool waiting = keyCapture == i;
            if (ui.link({800.0f, y}, 400.0f, kActions[i], waiting ? "Appuyez sur une touche" : keyBindingName(static_cast<Button>(i))))
                keyCapture = waiting ? -1 : i;
            y += kRow;
        }
        ui.text({800.0f, y - 6.0f}, "Les flèches et la barre d'espace restent actives", 20.0f, kQuiet);
        y += 58.0f;
        if (ui.button({590.0f, y}, {190.0f, 40.0f}, "PAR DÉFAUT", true, kQuiet)) {
            keyCapture = -1;
            for (int i = 0; i < 3; i++) setKeyBinding(static_cast<Button>(i), defaultKeyBinding(static_cast<Button>(i)));
            for (int& key : settings.keys) key = 0;
            settings.save();
        }
        if (ui.button({1010.0f, y}, {190.0f, 40.0f}, "RETOUR", true, kQuiet) || ui.in.back) {
            keyCapture = -1;
            go(Screen::Options);
        }
        return;
    }

    // Réglages communs au solo et au salon de l'hôte.
    auto raceSettings = [&](float x, float y, bool hostControls) {
        int d = 0;
        if (hostControls) {
            // En coupe, la ligne dit où on en est.
            char cupLabel[48] = "";
            if (net.role == net::Role::Host && lobbyCup >= 0)
                std::snprintf(cupLabel, sizeof(cupLabel), "%s %d/%d", tr(sim::cupInfo(lobbyCup).name + 6),
                              std::min(cupRun.active ? cupRun.done + 1 : 1, sim::kCupRaces), sim::kCupRaces);
            if (ui.link({x, y}, kColumn, cupLabel[0] ? "COUPE" : "MORCEAU",
                        cupLabel[0] ? cupLabel : clip(songLabel(songIndex), 20).c_str())) {
                songReturn = screen;
                if (songIndex < sim::kTrackCount) songsCup = songIndex / sim::kCupRaces;
                go(Screen::Songs);
            }
            y += kRow;
        }
        if ((d = ui.selector({x, y}, kColumn, "VAISSEAU", sim::shipStats(ship).name)) != 0) {
            ship = (ship + d + sim::kShipCount) % sim::kShipCount;
            settings.ship = ship;
            settings.save();
            if (net.role != net::Role::Off) net.setShip(ship);
            changeAttractShip();
        }
        y += kRow;
        if (!hostControls) return y;
        std::snprintf(buf, sizeof(buf), opponents == 0 ? "Aucune" : "%d", opponents);
        if ((d = ui.selector({x, y}, kColumn, "IA", buf)) != 0)
            opponents = (opponents + d + 8) % 8;
        y += kRow;
        if ((d = ui.selector({x, y}, kColumn, "CARACTÈRES", kPersonalityLabels[personality])) != 0)
            personality = (personality + d + 5) % 5;
        y += kRow;
        static const char* const kDifficulties[] = {"Facile", "Normale", "Difficile"};
        if ((d = ui.selector({x, y}, kColumn, "DIFFICULTÉ", kDifficulties[std::clamp(settings.difficulty, 0, 2)])) != 0) {
            settings.difficulty = (settings.difficulty + d + 3) % 3;
            settings.save();
        }
        return y + kRow;
    };

    if (screen == Screen::Cups) {
        ui.title({800.0f, 104.0f}, "COUPES", 60.0f);
        ui.text({800.0f, 148.0f}, "Trois courses, des points à chaque arrivée", 22.0f, kDim);
        static const char* const kDifficulties[] = {"Facile", "Normale", "Difficile"};
        for (int c = 0; c < sim::kCupCount; c++) {
            const sim::CupInfo& info = sim::cupInfo(c);
            const vec4 tint{info.color[0], info.color[1], info.color[2], 1.0f};
            const vec2 at{400.0f + 400.0f * static_cast<float>(c), 380.0f};
            const bool chosen = c == cupChoice;
            if (ui.button(at, {180.0f, 186.0f}, "", true, chosen ? kYellow : tint) && !chosen) {
                // Le décor derrière le menu passe à celui de la coupe.
                cupChoice = c;
                selectSong(sim::cupTrack(c, 0));
                return;
            }
            ui.text(at + vec2(0.0f, -128.0f), info.name, 32.0f, tint, Align::Center, FontId::Bold);
            ui.text(at + vec2(0.0f, -94.0f), info.style, 20.0f, kDim);
            for (int r = 0; r < sim::kCupRaces; r++)
                ui.text(at + vec2(0.0f, -42.0f + 32.0f * static_cast<float>(r)),
                        sim::trackInfo(sim::cupTrack(c, r)).name, 22.0f, vec4(1.0f));
            // Record de la coupe : la note du score moyen et la meilleure place.
            const int best = records.get("coupe:" + std::to_string(c));
            if (best > 0) {
                const char grade[2] = {gradeOf(best), '\0'};
                ui.text(at + vec2(-70.0f, 150.0f), grade, 70.0f, gradeColor(gradeOf(best)), Align::Center, FontId::Bold);
                char line[48];
                std::snprintf(line, sizeof(line), tr("Place %d"), 9 - records.get("coupe-place:" + std::to_string(c)));
                ui.text(at + vec2(50.0f, 124.0f), line, 22.0f, kYellow);
                std::snprintf(line, sizeof(line), "%d", best);
                ui.text(at + vec2(50.0f, 152.0f), line, 20.0f, kDim);
            } else {
                ui.text(at + vec2(0.0f, 140.0f), "Pas encore courue", 19.0f, kDim);
            }
        }
        int d = 0;
        if ((d = ui.selector({480.0f, 640.0f}, 310.0f, "VAISSEAU", sim::shipStats(ship).name)) != 0) {
            ship = (ship + d + sim::kShipCount) % sim::kShipCount;
            settings.ship = ship;
            settings.save();
            changeAttractShip();
        }
        if ((d = ui.selector({1120.0f, 640.0f}, 310.0f, "DIFFICULTÉ", kDifficulties[std::clamp(settings.difficulty, 0, 2)])) != 0) {
            settings.difficulty = (settings.difficulty + d + 3) % 3;
            settings.save();
        }
        if (ui.button({480.0f, 750.0f}, {310.0f, 40.0f}, "RETOUR", true, kQuiet) || ui.in.back) {
            go(Screen::Main);
            return;
        }
        if (ui.button({1120.0f, 750.0f}, {310.0f, 44.0f}, "LANCER LA COUPE", !pending, kYellow))
            later([this] { startCup(cupChoice); });
        return;
    }

    if (screen == Screen::CupTable) {
        // Le classement vient de la coupe locale, ou de l'hôte pour un client.
        const bool client = net.role == net::Role::Client, online = net.role != net::Role::Off;
        if (client && net.cup.cup < 0) {
            // L'hôte a clos la coupe.
            go(Screen::Lobby);
            return;
        }
        struct Row {
            const char* name;
            int points, gained;
        };
        Row rows[sim::kMaxVehicles];
        int count = 0, done = 0, cup = 0;
        if (client) {
            cup = net.cup.cup;
            done = net.cup.done;
            count = net.cup.count;
            for (int i = 0; i < count; i++) rows[i] = {net.cup.names[i], net.cup.points[i], net.cup.gained[i]};
        } else {
            cup = cupRun.cup;
            done = cupRun.done;
            count = cupRun.count;
            for (int i = 0; i < count; i++) rows[i] = {cupRun.entries[i].name, cupRun.entries[i].points, cupRun.entries[i].gained};
        }
        // Le nom sous lequel ce joueur court : en réseau, l'hôte a pu le numéroter.
        const char* myName = client && net.mySlot >= 0 && net.mySlot < net.lobby.racerCount
                                 ? net.lobby.racers[net.mySlot].name
                                 : playerName;
        // Du premier au dernier ; à égalité, l'ordre d'inscription.
        std::stable_sort(rows, rows + count, [](const Row& a, const Row& b) { return a.points > b.points; });
        // Un client peut arriver ici avant le classement de l'hôte.
        const bool waiting = client && done < clientCupSeen;
        const bool final = done >= sim::kCupRaces && !waiting;
        const sim::CupInfo& info = sim::cupInfo(cup);
        const vec4 tint{info.color[0], info.color[1], info.color[2], 1.0f};
        ui.title({800.0f, 96.0f}, info.name, 56.0f);
        char line[96];
        if (waiting) std::snprintf(line, sizeof(line), "%s", tr("En attente du classement de l'hôte"));
        else if (final) std::snprintf(line, sizeof(line), "%s", tr("CLASSEMENT FINAL"));
        else std::snprintf(line, sizeof(line), tr("APRÈS LA COURSE %d / %d"), done, sim::kCupRaces);
        ui.text({800.0f, 142.0f}, line, 24.0f, tint, Align::Center, FontId::Bold);
        const float step = count > 6 ? 52.0f : 62.0f;
        const float tableX = final ? 560.0f : 800.0f;
        const float half = step * 0.5f * static_cast<float>(std::max(count, 1));
        ui.panel({tableX, 196.0f + half}, {330.0f, half + 22.0f});
        int myRank = 0;
        for (int r = 0; r < count; r++) {
            const bool me = !std::strcmp(rows[r].name, myName);
            if (me) myRank = r + 1;
            const float y = 176.0f + step * static_cast<float>(r + 1);
            const vec4 color = me ? kYellow : vec4(1.0f);
            std::snprintf(line, sizeof(line), "%d", r + 1);
            ui.text({tableX - 290.0f, y}, line, 30.0f, color, Align::Left, FontId::Bold);
            ui.text({tableX - 230.0f, y}, clip(rows[r].name, 14).c_str(), 28.0f, color, Align::Left);
            std::snprintf(line, sizeof(line), "+%d", rows[r].gained);
            ui.text({tableX + 170.0f, y}, line, 24.0f, kDim, Align::Right);
            std::snprintf(line, sizeof(line), "%d", rows[r].points);
            ui.text({tableX + 290.0f, y}, line, 32.0f, color, Align::Right, FontId::Bold);
        }
        if (final) {
            // Bilan : la place, et la note du score moyen des courses courues.
            const int average = cupRun.scored > 0 ? cupRun.scoreSum / cupRun.scored : 0;
            const char grade[2] = {gradeOf(average), '\0'};
            ui.panel({1180.0f, 382.0f}, {230.0f, 186.0f});
            if (myRank > 0) {
                std::snprintf(line, sizeof(line), tr("PLACE %d / %d"), myRank, count);
                ui.text({1180.0f, 252.0f}, line, 30.0f, kYellow, Align::Center, FontId::Bold);
            }
            if (cupRun.scored > 0) {
                ui.text({1180.0f, 430.0f}, grade, 190.0f, gradeColor(gradeOf(average)), Align::Center, FontId::Bold);
                std::snprintf(line, sizeof(line), tr("SCORE MOYEN %d"), average);
                ui.text({1180.0f, 486.0f}, line, 24.0f, vec4(1.0f));
            }
            if (cupRun.newRecord) ui.text({1180.0f, 530.0f}, "NOUVEAU RECORD", 24.0f, kYellow, Align::Center, FontId::Bold);
        }
        const float buttonY = 310.0f + 2.0f * half;
        if (!final && !waiting) {
            std::snprintf(line, sizeof(line), "%s : %s", tr("COURSE SUIVANTE"),
                          tr(sim::trackInfo(sim::cupTrack(cup, std::min(done, sim::kCupRaces - 1))).name));
            ui.text({800.0f, buttonY - 52.0f}, line, 22.0f, kDim);
        }
        if (online) {
            // En réseau, tout le monde repasse par le salon : l'hôte y lance la suite.
            const bool autoLeave = autoPlay && !waiting && now - screenSince > (client ? 2.5 : 6.0);
            if (autoLeave) {
                for (int r = 0; r < count; r++)
                    logInfo("Coupe %d, après %d course(s) : %d. %s, %d points (+%d)", cup, done, r + 1, rows[r].name,
                            rows[r].points, rows[r].gained);
                if (final) quit = true;
            }
            if (ui.button({800.0f, buttonY}, {330.0f, 44.0f}, final ? "TERMINER" : "CONTINUER", true, kYellow) || ui.in.back || autoLeave) {
                if (final && !client) {
                    lobbyCup = -1;
                    cupRun.active = false;
                }
                go(Screen::Lobby);
            }
        } else if (final) {
            if (ui.button({800.0f, buttonY}, {330.0f, 44.0f}, "TERMINER", true, kYellow) || ui.in.back) {
                cupRun.active = false;
                startAttract();
                go(Screen::Cups);
            }
        } else if (ui.button({1010.0f, buttonY}, {190.0f, 44.0f}, "CONTINUER", !pending, kYellow)) {
            later([this] { startCupRace(); });
        } else if (ui.button({590.0f, buttonY}, {190.0f, 40.0f}, "ABANDONNER", true, kQuiet) || ui.in.back) {
            cupRun.active = false;
            startAttract();
            go(Screen::Cups);
        }
        return;
    }

    if (screen == Screen::Songs) {
        ui.title({800.0f, 110.0f}, "CHOISIR UN MORCEAU", 56.0f);
        const float left = 440.0f, right = 1160.0f;
        const vec2 half{330.0f, 38.0f};
        ui.text({left, 196.0f}, "INCLUS", 22.0f, kCyan, Align::Center, FontId::Bold);
        ui.text({right, 196.0f}, "RÉCENTS", 22.0f, kCyan, Align::Center, FontId::Bold);
        auto entry = [&](int index, vec2 at) {
            const bool current = index == songIndex;
            const bool chosen = ui.button(at, half, clip(songLabel(index), 24).c_str(), true, current ? kYellow : kCyan);
            // Meilleure note obtenue sur ce morceau, au bout de la ligne.
            if (const int best = records.get(songKey(index)); best > 0) {
                const char grade[2] = {gradeOf(best), '\0'};
                ui.text(at + vec2(half.x - 34.0f, 12.0f), grade, 34.0f, gradeColor(gradeOf(best)), Align::Center, FontId::Bold);
            }
            if (!chosen) return false;
            // Choisir un morceau seul annule la coupe du salon.
            lobbyCup = -1;
            cupRun.active = false;
            if (!current) selectSong(index);
            go(songReturn);
            return true;
        };
        // Les morceaux livrés se feuillettent coupe par coupe.
        if (int d = ui.selector({left, 262.0f}, 330.0f, "COUPE", sim::cupInfo(songsCup).name + 6); d != 0) // + 6 : sans le mot « Coupe »
            songsCup = (songsCup + d + sim::kCupCount) % sim::kCupCount;
        for (int i = 0; i < sim::kCupRaces; i++)
            if (entry(sim::cupTrack(songsCup, i), {left, 354.0f + 92.0f * static_cast<float>(i)})) return;
        if (ui.button({left, 354.0f + 92.0f * sim::kCupRaces + 10.0f}, half, "CHOISIR UN FICHIER", true, kMagenta))
            openSongDialog();
        if (ui.button({left, 354.0f + 92.0f * (sim::kCupRaces + 1) + 16.0f}, {330.0f, 36.0f}, "RETOUR", true, kQuiet) ||
            ui.in.back) {
            go(songReturn);
            return;
        }
        // Hôte : courir toute la coupe affichée plutôt qu'un seul morceau.
        if (songReturn == Screen::Lobby && net.role == net::Role::Host &&
            ui.button({right, 354.0f + 92.0f * (sim::kCupRaces + 1) + 16.0f}, {330.0f, 40.0f}, "COURIR LA COUPE", true, kYellow)) {
            lobbyCup = songsCup;
            cupRun.active = false;
            selectSong(sim::cupTrack(songsCup, 0));
            go(songReturn);
            return;
        }
        const int mine = static_cast<int>(songs.entries.size());
        for (int i = 0; i < mine; i++)
            if (entry(sim::kTrackCount + i, {right, 262.0f + 92.0f * static_cast<float>(i)})) return;
        if (mine == 0) {
            ui.panel({right, 400.0f}, {330.0f, 176.0f});
            ui.text({right, 396.0f}, "Vos morceaux apparaîtront ici", 22.0f, kDim);
            ui.text({right, 430.0f}, "MP3, Ogg, FLAC, WAV ou AAC", 19.0f, kDim);
        }
        return;
    }

    if (screen == Screen::Solo) {
        ui.title({800.0f, 110.0f}, "PARTIE SOLO", 60.0f);
        ui.text({800.0f, 152.0f}, sim::trackInfo(track).tagline, 22.0f, kDim);
        float y = raceSettings(470.0f, 236.0f, true);
        drawShipCard({1190.0f, 380.0f});
        if (ui.button({470.0f, y + 10.0f}, {kColumn, 46.0f}, "LANCER LA COURSE", true, kYellow))
            later([this] { startSolo(); });
        if (notice[0]) ui.text({1190.0f, 620.0f}, notice, 20.0f, kYellow);
        if (ui.button({470.0f, y + 112.0f}, {kColumn, 36.0f}, "RETOUR", true, kQuiet) || ui.in.back)
            go(Screen::Main);
        return;
    }

    if (screen == Screen::Multi) {
        ui.title({800.0f, 110.0f}, "MULTIJOUEUR", 60.0f);
        ui.text({800.0f, 152.0f}, "Tous les joueurs doivent être sur le même réseau Wi-Fi", 22.0f, kDim);
        if (ui.button({470.0f, 250.0f}, {kColumn, 44.0f}, "HÉBERGER UNE PARTIE", true, kYellow)) {
            if (net.host(playerName, ship)) {
                acquireMulticastLock();
                publishSong();
                notice = "";
                go(Screen::Lobby);
                return;
            }
            notice = "Port réseau indisponible : une partie est déjà hébergée ici";
            net.client(playerName, ship);
        }
        if (ui.button({470.0f, 250.0f + kRow}, {kColumn, 40.0f}, "SAISIR UNE ADRESSE")) go(Screen::Address);
        if (ui.link({470.0f, 250.0f + 2.0f * kRow}, kColumn, "PSEUDO", playerName)) {
            editName(Screen::Multi);
            return;
        }
        if (ui.button({470.0f, 250.0f + 3.0f * kRow + 10.0f}, {kColumn, 36.0f}, "RETOUR", true, kQuiet) || ui.in.back) {
            net.close();
            go(Screen::Main);
            return;
        }
        ui.text({470.0f, 250.0f + 4.0f * kRow}, notice, 20.0f, kYellow);

        ui.panel({1190.0f, 412.0f}, {250.0f, 216.0f});
        ui.text({1190.0f, 242.0f}, "PARTIES TROUVÉES", 24.0f, kCyan, Align::Center, FontId::Bold);
        int shown = 0;
        for (int i = 0; i < net.foundCount && shown < 4; i++) {
            const net::FoundHost& h = net.found[i];
            if (now - h.seen > 4.0) continue;
            std::snprintf(buf, sizeof(buf), "%s  %d/%d%s", h.name, h.players, sim::kMaxVehicles,
                          h.racing ? tr("  en course") : "");
            if (ui.button({1190.0f, 306.0f + 86.0f * static_cast<float>(shown)}, {228.0f, 36.0f},
                          buf, !h.racing, kMagenta)) {
                net.join(h.ip, h.port);
                notice = "";
                go(Screen::Lobby);
                return;
            }
            shown++;
        }
        if (shown == 0) ui.text({1190.0f, 430.0f}, "Recherche en cours...", 22.0f, kDim);
        return;
    }

    if (screen == Screen::Name) {
        // Tout tient dans la moitié haute : le clavier du téléphone couvre le bas.
        ui.title({800.0f, 90.0f}, "VOTRE PSEUDO", 52.0f);
        // Seize caractères au plus, parmi ceux que la police sait dessiner.
        auto length = [](const char* text) {
            int count = 0;
            for (const char* p = text; *p; p++) count += (static_cast<unsigned char>(*p) & 0xC0) != 0x80;
            return count;
        };
        size_t len = std::strlen(nameDraft);
        for (const char* p = ui.in.text; *p;) {
            const unsigned char c = static_cast<unsigned char>(*p);
            const int bytes = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
            // Latin-1 seulement : un octet, ou deux octets commençant par C2 ou C3.
            const bool drawable = (bytes == 1 && c >= 32 && c != '=') || (bytes == 2 && (c == 0xC2 || c == 0xC3) && p[1]);
            if (drawable && length(nameDraft) < 16 && len + static_cast<size_t>(bytes) < sizeof(nameDraft)) {
                std::memcpy(nameDraft + len, p, static_cast<size_t>(bytes));
                len += static_cast<size_t>(bytes);
                nameDraft[len] = '\0';
            }
            for (int i = 0; i < bytes && *p; i++) p++;
        }
        if (ui.in.backspace && len > 0) {
            // Retire le dernier caractère entier, pas seulement son dernier octet.
            do len--;
            while (len > 0 && (static_cast<unsigned char>(nameDraft[len]) & 0xC0) == 0x80);
            nameDraft[len] = '\0';
        }
        ui.panel({800.0f, 196.0f}, {340.0f, 48.0f});
        const bool blink = static_cast<int>(now * 2.0) % 2 == 0;
        std::snprintf(buf, sizeof(buf), "%s%s", nameDraft, blink ? "_" : " ");
        ui.text({800.0f, 212.0f}, buf, 42.0f, kWhite, Align::Center, FontId::Bold);
        ui.text({800.0f, 278.0f}, "16 caractères au plus", 20.0f, kDim);
        auto leave = [&] {
            if (window) SDL_StopTextInput(window);
            go(nameReturn);
        };
        // Un pseudo vide ou fait d'espaces n'est pas accepté.
        bool blank = true;
        for (const char* p = nameDraft; *p; p++) blank = blank && *p == ' ';
        if (ui.button({975.0f, 356.0f}, {165.0f, 42.0f}, "VALIDER", !blank, kYellow) || (ui.in.accept && !blank)) {
            // Pseudo du classement en ligne : c'est le serveur qui le garde.
            if (nameReturn == Screen::Account) {
                online.saveProfile(nameDraft, online.player().country);
                leave();
                return;
            }
            std::snprintf(playerName, sizeof(playerName), "%s", nameDraft);
            std::snprintf(settings.name, sizeof(settings.name), "%s", playerName);
            settings.save();
            if (nameReturn == Screen::Multi) net.client(playerName, ship); // le réseau reprend le nouveau nom
            leave();
            return;
        }
        if (ui.button({625.0f, 356.0f}, {165.0f, 42.0f}, "RETOUR", true, kQuiet) || ui.in.back) leave();
        return;
    }

    if (screen == Screen::Address) {
        ui.title({800.0f, 90.0f}, "ADRESSE DE L'HÔTE", 52.0f);
        // Saisie au clavier physique, en plus du pavé à l'écran.
        size_t len = std::strlen(address);
        for (int i = 0; i < ui.in.typedCount && len + 1 < sizeof(address); i++) {
            address[len++] = ui.in.typed[i];
            address[len] = '\0';
        }
        if (ui.in.backspace && len > 0) address[--len] = '\0';

        ui.panel({800.0f, 190.0f}, {340.0f, 44.0f});
        ui.text({800.0f, 205.0f}, address[0] ? address : "192.168.1.10", 38.0f,
                address[0] ? kWhite : vec4(1.0f, 1.0f, 1.0f, 0.25f), Align::Center, FontId::Bold);
        const char* keys[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", ".", "0", "<"};
        for (int i = 0; i < 12; i++) {
            vec2 c{655.0f + 145.0f * static_cast<float>(i % 3),
                   300.0f + 92.0f * static_cast<float>(i / 3)};
            if (!ui.button(c, {64.0f, 39.0f}, keys[i])) continue;
            len = std::strlen(address);
            if (keys[i][0] == '<') {
                if (len > 0) address[len - 1] = '\0';
            } else if (len + 1 < sizeof(address)) {
                address[len] = keys[i][0];
                address[len + 1] = '\0';
            }
        }
        uint32_t ip = net::parseIp(address);
        if (ui.button({975.0f, 690.0f}, {165.0f, 44.0f}, "REJOINDRE", ip != 0, kYellow)) {
            net.join(ip, net::kPort);
            go(Screen::Lobby);
            return;
        }
        if (ui.button({625.0f, 690.0f}, {165.0f, 44.0f}, "RETOUR", true, kQuiet) || ui.in.back) go(Screen::Multi);
        return;
    }

    if (screen == Screen::Lobby) {
        bool hosting = net.role == net::Role::Host;
        ui.title({800.0f, 100.0f}, "SALON", 60.0f);
        const sim::RaceConfig& lobby = net.lobby;
        if (hosting)
            ui.text({800.0f, 142.0f}, "Les autres joueurs vous voient dans Multijoueur", 22.0f, kDim);
        else if (!net.joined)
            ui.text({800.0f, 142.0f}, "Connexion à l'hôte...", 22.0f, kYellow);
        else
            ui.text({800.0f, 142.0f}, net.hostInLobby ? "En attente du lancement par l'hôte"
                                                      : "Course en cours, vous jouerez la suivante",
                    22.0f, kDim);
        // Coupe en cours, pour les joueurs qui n'ont pas la ligne de l'hôte.
        if (!hosting && net.joined && net.cup.cup >= 0) {
            char cupLine[64];
            std::snprintf(cupLine, sizeof(cupLine), "%s : %s %d / %d", tr(sim::cupInfo(net.cup.cup).name), tr("course"),
                          std::min(net.cup.done + 1, sim::kCupRaces), sim::kCupRaces);
            ui.text({800.0f, 174.0f}, cupLine, 22.0f, kYellow);
        }

        // L'état du salon s'écrit sous la liste des joueurs.
        const char* status = "";
        float y = raceSettings(470.0f, 226.0f, hosting);
        if (hosting) {
            // On ne part que lorsque tout le monde a reçu le morceau.
            const int peers = net.peerCount(), ready = net.peersReady();
            const bool everyone = publishedSong != 0 && ready == peers;
            if (ui.button({470.0f, y + 10.0f}, {kColumn, 46.0f}, "LANCER LA COURSE", everyone && !pending, kYellow)) {
                later([this] { startHosted(); });
                return;
            }
            if (notice[0]) {
                status = notice;
            } else if (!everyone && peers > 0) {
                std::snprintf(buf, sizeof(buf), tr("Envoi du morceau : %d sur %d prêts"), ready, peers);
                status = buf;
            }
            y += 112.0f;
        } else if (songStatus[0]) {
            status = songStatus;
        } else if (notice[0]) {
            status = notice;
        }
        if (ui.button({470.0f, y}, {kColumn, 36.0f}, "QUITTER LE SALON", true, kQuiet) || ui.in.back) {
            leaveNetwork();
            net.client(playerName, ship);
            go(Screen::Multi);
            return;
        }

        ui.panel({1190.0f, 370.0f}, {250.0f, 184.0f});
        char head[48];
        std::snprintf(head, sizeof(head), tr("JOUEURS  %d"), lobby.racerCount);
        ui.text({1190.0f, 226.0f}, head, 24.0f, kCyan, Align::Center, FontId::Bold);
        for (int i = 0; i < lobby.racerCount; i++) {
            float rowY = 276.0f + 38.0f * static_cast<float>(i);
            bool me = hosting ? i == 0 : i == net.mySlot;
            ui.text({964.0f, rowY}, lobby.racers[i].name, 26.0f, me ? kYellow : kWhite, Align::Left,
                    FontId::Bold);
            ui.text({1416.0f, rowY}, sim::shipStats(lobby.racers[i].ship).name, 22.0f, kDim,
                    Align::Right);
        }
        if (hosting && opponents > 0 && lobby.racerCount < sim::kMaxVehicles) {
            char more[32];
            std::snprintf(more, sizeof(more), tr("+ %d IA"), std::min(opponents,
                          sim::kMaxVehicles - lobby.racerCount));
            ui.text({1190.0f, 276.0f + 38.0f * static_cast<float>(lobby.racerCount) + 4.0f}, more,
                    23.0f, kMagenta);
        }
        if (status[0]) ui.text({1190.0f, 596.0f}, status, 20.0f, kYellow);
    }
}

void App::fill(const gfx::FontAtlas& fonts, glm::vec2 screenSize, gfx::FrameParams& out) {
    race.fill(fonts, screenSize, out);
    if (screen == Screen::Race || screen == Screen::Tutorial) {
        // Le bandeau de fin, ou l'encart du tutoriel, s'ajoute à l'interface de course.
        if (out.hud && !menuHud.verts.empty()) {
            race.hud.verts.insert(race.hud.verts.end(), menuHud.verts.begin(), menuHud.verts.end());
        }
    } else {
        out.hud = &menuHud;
    }
}

} // namespace game
