#pragma once

#include "game/ghost.h"
#include "game/score.h"
#include "game/hud.h"
#include "game/input.h"
#include "game/synth.h"
#include "game/weather.h"
#include "gfx/renderer.h"
#include "sim/replay.h"
#include "sim/session.h"

namespace game {

using sim::kHuman;
using sim::RaceConfig;
using sim::RacerSetup;

// Une course à l'écran : la session de simulation, plus la caméra de
// poursuite, le son et l'interface.
struct Race : sim::Session {
    float accumulator = 0.0f;
    // Client réseau : chaque pas passe par le code réseau, qui prédit et corrige.
    void (*clientTick)(void* user, Race& race, const sim::Input& local) = nullptr;
    void* clientUser = nullptr;
    // Hôte d'une partie en réseau : pose les commandes des clients avant
    // chaque pas.
    void (*hostTick)(void* user, Race& race) = nullptr;
    void* hostUser = nullptr;

    std::vector<glm::vec2> minimap;
    gfx::HudBatch hud;
    Controls controls;
    // Synthétiseur à tenir informé de l'état de la course. Peut rester nul.
    Synth* synth = nullptr;
    // Texte de mesures à afficher en bas de l'écran, fourni par la boucle principale.
    const char* statsLine = "";
    // Effets visuels des bonus et des chocs : des orbes lumineux qui enflent
    // et s'éteignent, accrochés à un vaisseau ou posés sur la piste.
    struct Fx {
        int follow = -1;          // vaisseau suivi, ou -1 pour un point de la piste
        float dist = 0.0f, lateral = 0.0f, height = 0.0f;
        float age = 0.0f, life = 0.0f;
        glm::vec3 color{1.0f};
        float from = 0.0f, to = 0.0f; // rayon au début et à la fin, en mètres
        float gain = 1.0f;
    };
    static constexpr int kMaxFx = 24;
    Fx fx[kMaxFx];
    void spawnFx(const Fx& effect);
    // Bruits et effets déclenchés par ce que le dernier pas a changé.
    void react(const sim::World& before);
    // Voile de couleur sur tout l'écran, quand le joueur ramasse ou encaisse.
    glm::vec3 flashColor{0.0f};
    float flash = 0.0f;
    float hitShake = 0.0f;
    // Relevé du joueur pour le score, et score figé à l'arrivée.
    ScoreTally tally;
    Score score;
    bool scored = false;
    // Renseignés par le jeu une fois le score enregistré : record précédent
    // sur ce morceau, 0 s'il n'y en avait pas, et s'il vient d'être battu.
    int bestScore = 0;
    bool newRecord = false;
    // Fantôme du meilleur temps sur ce morceau, posé par le jeu après init,
    // et relevé de la course en cours, quand le jeu veut l'enregistrer.
    Ghost ghost;
    bool showGhost = false;
    Ghost recording;
    bool recordGhost = false; // course solo du joueur : fantôme et journal
    sim::Replay replay;       // commandes du joueur, pour le classement en ligne
    // Journal de la course solo terminée, prêt à envoyer ; vide sinon.
    std::vector<uint8_t> finishedReplay() const;
    // Renseignés par le jeu à l'arrivée : meilleur temps précédent, 0 s'il
    // n'y en avait pas, et s'il vient d'être battu.
    float bestTime = 0.0f;
    bool newBestTime = false;
    bool lightDecor = false; // qualité basse : moins d'objets volants
    float beatKick = 0.0f; // secousse de la caméra sur le temps, selon la hargne du morceau
    float bands[8] = {}; // niveaux de la musique, lissés pour l'affichage
    bool keepSong = false; // le morceau vient de l'hôte : ne pas le réanalyser
    int forcedTheme = -1;  // thème imposé, pour les captures ; -1 pour celui du morceau
    int theme = 0;      // décor de la piste
    Weather weather;    // particules, éclairs et aurore de la course
    std::vector<float> downbeatTimes; // premiers temps de mesure, pour les éclairs
    int songSerial = 0; // change quand la piste change : le rendu la reconstruit alors
    bool pinToSync = false; // tient le vaisseau local sur le point de synchronisation
    bool showHud = true;
    // Éléments de l'interface affichés, voir HudPart, et hauteur du compte à rebours.
    uint32_t hudParts = kHudAll;
    float countdownY = 400.0f;

    // Double appui sur une direction : vrille. On retient l'instant du
    // dernier appui de chaque côté ; la demande de vrille est tenue quelques
    // pas, pour que la simulation et l'hôte la voient à coup sûr.
    static constexpr float kDoubleTap = 0.28f; // secondes au plus entre les deux appuis
    float tapClock = 0.0f;
    float lastTap[2] = {-10.0f, -10.0f};
    bool tapDown[2] = {};
    float rollHold = 0.0f;
    int8_t rollWanted = 0;
    // Bips d'un tir qui approche : secondes avant le prochain.
    float alertWait = 0.0f;

    // Caméra lissée.
    float camLateral = 0.0f;
    float camFov = 1.12f;
    float camShake = 0.0f;
    // Écarts de correction réseau, résorbés en douceur à l'affichage.
    float smoothDist[sim::kMaxVehicles] = {};
    float smoothLateral[sim::kMaxVehicles] = {};

    void init(const RaceConfig& config, int localIndex);
    // Piste courte et sans musique, prête en un instant : le fond de l'écran
    // de chargement au lancement du jeu.
    void initBlank();
    // Avance la simulation du temps écoulé depuis la dernière image.
    void update(float dt, const Controls& input);
    // Caméra, son et lissages, à appeler une fois par image.
    void updatePresentation(float dt);
    // screen : taille de l'écran vue par le jeu, en pixels.
    void fill(const gfx::FontAtlas& fonts, glm::vec2 screen, gfx::FrameParams& out);

    bool finished() const { return world.vehicles[localIndex].finished; }
    // Secondes avant que le tir le plus proche rattrape le joueur, ou un
    // nombre négatif si aucun ne le vise.
    float shotThreat() const;
    // Caméra en orbite autour du vaisseau local, pour les menus. Angle en radians.
    bool orbit = false;
    float orbitAngle = 0.0f;
    // Décale le vaisseau dans l'image : x vers la droite, y vers le bas, en mètres.
    glm::vec2 orbitShift{0.0f};
};

// Course d'exemple : un joueur et trois IA de personnalités différentes.
RaceConfig defaultConfig(int track, bool gridStart);

} // namespace game
