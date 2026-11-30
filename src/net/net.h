#pragma once

#include "net/share.h"
#include "sim/session.h"

#include <cstdint>
#include <vector>

namespace net {

constexpr uint16_t kPort = 47800;
constexpr int kMaxFound = 8;
constexpr int kHistory = 128;

enum class Role { Off, Host, Client };

// Partie annoncée sur le réseau local.
struct FoundHost {
    char name[20] = "";
    uint32_t ip = 0;   // ordre réseau
    uint16_t port = 0; // ordre hôte
    int players = 0;
    int track = 0;
    bool racing = false;
    double seen = 0.0;
};

// Coupe en cours dans un salon : l'hôte tient le classement et le diffuse.
struct CupState {
    int cup = -1;  // -1 : pas de coupe
    int done = 0;  // courses déjà courues
    int count = 0; // concurrents classés
    char names[sim::kMaxVehicles][20] = {};
    uint8_t points[sim::kMaxVehicles] = {};
    uint8_t gained[sim::kMaxVehicles] = {}; // points de la dernière course
};

// Multijoueur en réseau local, sur UDP.
//
// L'hôte fait autorité : il simule la course et diffuse des instantanés. Chaque
// client envoie ses commandes, simule en avance pour ne pas ressentir la
// latence, puis se recale sur l'hôte en rejouant les commandes pas encore
// prises en compte.
struct Net {
    Role role = Role::Off;
    int sock = -1;
    double now = 0.0;
    // Perte de paquets simulée, pour les tests : part des envois abandonnés.
    float dropRate = 0.0f;
    uint32_t dropState = 0x2545F491u;
    // Réseau simulé, pour les tests : délai fixe, gigue aléatoire, et livraison
    // par rafales à cet intervalle, comme le Wi-Fi d'un téléphone en économie
    // d'énergie. En secondes ; zéro partout : envoi direct.
    double lagDelay = 0.0, lagJitter = 0.0, lagBurst = 0.0;

    // --- Hôte
    struct Peer {
        bool active = false;
        uint32_t ip = 0;
        uint16_t port = 0; // ordre réseau
        int slot = 0;
        double lastHeard = 0.0;
        uint32_t lastSeq = 0; // dernière commande appliquée par l'hôte
        uint64_t songReady = 0; // morceau que ce joueur a reçu et préparé
        // Tampon des commandes reçues, rangées par numéro : l'hôte en applique
        // une par pas, dans l'ordre, comme le client les a jouées. Il absorbe
        // les rafales du Wi-Fi des téléphones.
        sim::Input inputs[kHistory];
        uint32_t inputSeq[kHistory] = {}; // numéro de la commande rangée à cette place
        uint32_t highest = 0;              // plus haut numéro reçu
        bool fresh = true;                 // aucune commande reçue depuis le départ
        bool filling = true;               // le tampon se remplit avant d'être lu
        int target = 2;                    // commandes à garder d'avance
        int calm = 0;                      // pas sans manque, pour réduire le tampon
        int minBacklog = 0;                // plus petite avance sur cette période
        sim::Input applied;                // dernière commande appliquée
        int starved = 0, skipped = 0;      // pour les essais : pas sans commande, commandes sautées
    };
    Peer peers[sim::kMaxVehicles];
    // Joueurs humains présents dans le salon. L'emplacement 0 est l'hôte.
    sim::RaceConfig lobby;
    bool racing = false;
    double lastLobbySend = 0.0;
    // Coupe du salon. L'hôte la remplit, les clients la reçoivent avec le salon.
    CupState cup;
    // Morceau de la course, envoyé aux clients par TCP sur le même numéro de
    // port. songId l'identifie ; 0 tant que rien n'est proposé.
    Share share;
    uint64_t songId = 0;
    // Hôte : nombre de joueurs distants, et combien ont le morceau.
    int peerCount() const;
    int peersReady() const;
    void offerSong(uint64_t id, std::shared_ptr<const std::vector<uint8_t>> data);

    // --- Client
    uint32_t hostIp = 0;
    uint16_t hostPort = 0; // ordre réseau
    bool joined = false;
    int mySlot = -1;
    double lastHeard = 0.0;
    double lastJoinSend = 0.0;
    char myName[20] = "";
    int myShip = 0;
    // Morceau annoncé par l'hôte, et celui que ce client a fini de préparer.
    uint64_t hostSongId = 0;
    uint64_t songReady = 0;
    // L'hôte a lancé la course : la configuration à démarrer est dans startConfig.
    bool startPending = false;
    sim::RaceConfig startConfig;
    // L'hôte est revenu au salon.
    bool hostInLobby = true;
    uint32_t seq = 0;
    sim::Input history[kHistory];
    uint32_t lastSnapshotTick = 0;
    // Écarts entre l'état prédit et l'état corrigé du dernier recalage. Le jeu
    // les résorbe à l'affichage pour qu'une correction ne saute pas aux yeux.
    float corrDist[sim::kMaxVehicles] = {};
    float corrLateral[sim::kMaxVehicles] = {};
    bool corrected = false;
    FoundHost found[kMaxFound];
    int foundCount = 0;

    bool host(const char* name, int ship, uint16_t port = kPort);
    bool client(const char* name, int ship);
    void close();

    // Client : cherche des parties sur le réseau local.
    void discover(uint16_t port = kPort);
    void join(uint32_t ip, uint16_t port);
    // Change de vaisseau dans le salon.
    void setShip(int ship);

    // Lit tous les paquets en attente. `session` est la course en cours, ou nul
    // dans les menus.
    void poll(double now, sim::Session* session);

    // Hôte : démarre la course pour tout le monde avec cette configuration.
    void hostStart(const sim::RaceConfig& config);
    // Hôte : avant chaque pas de course, pose la commande de chaque client.
    void hostFeed(sim::Session& session);
    void hostSendSnapshot(const sim::Session& session);
    void hostBackToLobby();

    // Client : un pas de course. Envoie la commande et prédit localement.
    void clientTick(sim::Session& session, const sim::Input& local);

    bool connected() const;

  private:
    struct Delayed {
        double at;
        uint32_t ip;
        uint16_t port;
        std::vector<uint8_t> data;
    };
    std::vector<Delayed> outbox_; // envois retenus par le réseau simulé
    void flushOutbox();
    void send(uint32_t ip, uint16_t port, const void* data, int size);
    void hostSendLobby();
    void reconcile(sim::Session& session, const void* snapshot);
    int addPeer(uint32_t ip, uint16_t port, const char* name, int ship);
};

// Adresse en notation pointée, pour l'affichage. `ip` en ordre réseau.
void formatIp(uint32_t ip, char* out, int size);
// Renvoie 0 si le texte n'est pas une adresse IPv4.
uint32_t parseIp(const char* text);

} // namespace net
