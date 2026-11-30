#pragma once

#include "core/http.h"
#include "core/json.h"
#include "game/signin.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace game {

// Joueur connecté au classement en ligne.
struct OnlinePlayer {
    int64_t id = 0;
    std::string name;
    std::string country;   // code ISO, vide s'il n'en a pas choisi
    std::string continent;
    std::string deletionCode; // à saisir sur la page web pour effacer le compte
};

// Une ligne d'un classement.
struct OnlineEntry {
    int position = 0;
    std::string name;
    std::string country;
    int ship = 0;
    int score = 0;
    float time = 0.0f;
};

// Classement demandé : un morceau (empreinte de sa partition), une
// difficulté, un vaisseau (-1 : tous), et un pays ou un continent.
struct BoardQuery {
    std::string song;
    int difficulty = 2;
    int ship = -1;
    std::string country;
    std::string continent;
    int offset = 0; // première place demandée, moins un

    bool operator==(const BoardQuery&) const = default;
};

struct BoardView {
    BoardQuery query;
    bool loading = false;
    bool failed = false;
    bool retry = false; // l'échec est passager : réseau, trop de demandes, panne
    std::vector<OnlineEntry> entries;
    bool hasMe = false;
    OnlineEntry me;
    int total = 0; // pilotes classés
};

// Un morceau d'un classement. `builtin` : numéro d'un morceau livré, -1 pour
// un morceau du joueur.
struct SongEntry {
    std::string hash;
    std::string title; // vide : sans titre dans ses étiquettes
    float duration = 0.0f;
    int players = 0;     // pilotes classés
    int64_t lastRun = 0; // date de la dernière course, en secondes Unix ; 0 : jamais
    int builtin = -1;
};

// Une page de la liste publique des morceaux du joueur.
struct SongList {
    std::string search;
    int offset = 0;
    int total = 0;
    bool loading = false;
    bool failed = false;
    std::vector<SongEntry> songs;
};

// Ce qu'est devenue la dernière course envoyée.
struct SubmitStatus {
    // Reference : le morceau du joueur a déjà une partition de référence, que
    // la course n'a pas prise ; la suivante la prendra.
    enum State : uint8_t { None, Pending, Done, Unranked, Rejected, Reference } state = None;
    bool best = false; // elle bat le record du joueur
    int position = 0;  // place au classement mondial, 0 si inconnue
};

// Classement en ligne : session, profil, classements et envoi des courses.
// Tout passe par des requêtes en arrière-plan ; les réponses sont traitées
// dans update(), sur le fil principal. Sans connexion, rien n'est envoyé.
class Online {
  public:
    // Lit la session et la file des courses à envoyer.
    void init();
    // Traite les réponses arrivées et envoie la file. À chaque image.
    void update(double now);

    bool signedIn() const { return !token_.empty(); }
    const OnlinePlayer& player() const { return player_; }

    // Réglages, gardés avec la session.
    bool publish = true;     // envoyer chaque course solo classée
    bool hideInvite = false; // ne plus proposer de publier sur l'écran d'arrivée
    void saveSettings() const;

    // Comment se connecter, demandé au serveur (GET /v1/auth/config).
    struct AuthConfig {
        enum State : uint8_t { Unknown, Loading, Ready, Failed } state = Unknown;
        std::string name;          // nom du fournisseur, pour le bouton
        bool desktop = false;      // connexion de bureau configurée
        SignInConfig signIn;
        std::string androidClientId; // client que demande le Credential Manager de Google
    };
    void requestAuthConfig();
    const AuthConfig& authConfig() const { return authConfig_; }

    // Connexion avec un jeton d'identité obtenu par la plateforme.
    enum class Busy : uint8_t { None, SignIn, Profile, Delete };
    Busy busy() const { return busy_; }
    const std::string& lastError() const { return error_; }
    void signIn(const std::string& idToken);
    // Versions de bureau : code d'autorisation obtenu avec PKCE, que le
    // serveur échange avec le secret du client.
    void signInWithCode(const std::string& code, const std::string& verifier, const std::string& redirectUri);
    void signOut();
    void saveProfile(const std::string& name, const std::string& country);
    void deleteAccount();

    // Morceaux du joueur courus au moins une fois, les plus courus d'abord,
    // filtrés sur le titre. Sans compte nécessaire.
    // `sort` : "players", "title", "duration" ou "recent".
    void requestSongs(const std::string& search, const char* sort, bool ascending, int offset, int limit);
    const SongList& songList() const { return songList_; }
    // Pilotes et dernière course de morceaux donnés (livrés ou du joueur),
    // pour les trier. Les réponses complètent stats().
    void requestStats(const std::vector<std::string>& hashes);
    // Statistiques reçues, par empreinte.
    const std::map<std::string, SongEntry>& stats() const { return stats_; }
    // La dernière demande de statistiques a échoué.
    bool statsFailed() const { return statsFailed_; }

    // Morceaux du joueur qu'il a publiés ou dont il a reçu la partition de
    // référence, gardés sur l'appareil, du plus récent au plus ancien.
    const std::vector<SongEntry>& mySongs() const { return mySongs_; }
    void rememberSong(const SongEntry& song);

    // Classement, sans compte nécessaire.
    void requestBoard(const BoardQuery& query);
    const BoardView& board() const { return board_; }

    // Partition de référence d'un morceau du joueur, cherchée par son
    // empreinte acoustique. `localHash` désigne la partition analysée sur cet
    // appareil, qu'elle remplace.
    struct SongReference {
        enum State : uint8_t { None, Searching, Ready, Unknown, Failed } state = None;
        std::string localHash;
        std::string hash, title;
        std::vector<uint8_t> partition;
    };
    // Connecté seulement : l'empreinte dit ce qu'écoute le joueur.
    void matchSong(const std::string& localHash, const std::vector<uint32_t>& fingerprint, float duration);
    const SongReference& reference() const { return reference_; }

    // Course solo terminée : journal, et pour un morceau du joueur, sa
    // partition, son empreinte acoustique et le titre de ses étiquettes, que
    // le serveur peut ne pas encore connaître.
    void submit(const std::vector<uint8_t>& journal, const std::vector<uint8_t>& partition, const std::string& title,
                const std::vector<uint32_t>& fingerprint);
    const SubmitStatus& lastSubmit() const { return submit_; }
    int queued() const { return static_cast<int>(queue_.size()); }

    // Empreinte SHA-256, en hexadécimal, d'une partition empaquetée : c'est
    // ainsi que le serveur désigne un morceau.
    static std::string songHash(const std::vector<uint8_t>& partition);

  private:
    struct Pending {
        std::string file; // nom de base dans le dossier de la file
        std::vector<uint8_t> journal;
        std::vector<uint8_t> partition;
        std::string title;
        std::vector<uint8_t> fingerprint; // entiers de 32 bits, petit-boutistes
        bool latest = false; // la dernière course envoyée, celle de l'écran d'arrivée
    };

    core::HttpQueue http_;
    std::string dir_;
    std::string token_;
    OnlinePlayer player_;
    Busy busy_ = Busy::None;
    std::string error_;
    BoardView board_;
    AuthConfig authConfig_;
    SongReference reference_;
    SongList songList_;
    std::map<std::string, SongEntry> stats_;
    bool statsFailed_ = false;
    int songSerial_ = 0;
    std::vector<SongEntry> mySongs_;
    void saveMySongs() const;
    void fetchReference(const std::string& localHash, const core::Json& ref);
    int boardSerial_ = 0;
    SubmitStatus submit_;
    std::vector<Pending> queue_;
    bool sending_ = false;
    double retryAt_ = 0.0;
    double now_ = 0.0;

    core::HttpRequest request(const char* method, const std::string& path) const;
    void saveSession() const;
    void readPlayer(const std::string& json);
    void openSession(const char* path, const std::string& body);
    void sendNext();
    void dropFirst();
};

} // namespace game
