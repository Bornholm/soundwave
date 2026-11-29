#pragma once

#include "core/http.h"
#include "game/signin.h"

#include <cstdint>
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

    bool operator==(const BoardQuery&) const = default;
};

struct BoardView {
    BoardQuery query;
    bool loading = false;
    bool failed = false;
    std::vector<OnlineEntry> entries;
    bool hasMe = false;
    OnlineEntry me;
};

// Ce qu'est devenue la dernière course envoyée.
struct SubmitStatus {
    enum State : uint8_t { None, Pending, Done, Unranked, Rejected } state = None;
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

    // Classement, sans compte nécessaire.
    void requestBoard(const BoardQuery& query);
    const BoardView& board() const { return board_; }

    // Course solo terminée : journal, et partition s'il s'agit d'un morceau du
    // joueur, que le serveur peut ne pas encore connaître.
    void submit(const std::vector<uint8_t>& journal, const std::vector<uint8_t>& partition, const std::string& title);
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
