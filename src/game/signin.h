#pragma once

#include <memory>
#include <mutex>
#include <string>

namespace game {

// Ce que rend une connexion : un jeton d'identité (Android), ou un code
// d'autorisation à faire échanger par le serveur du classement (Windows et
// Linux), ou la cause d'un échec.
struct SignInResult {
    std::string idToken;
    std::string code, verifier, redirectUri;
    std::string error;
};

// Où et comment se connecter, tel que le serveur du classement le décrit
// (GET /v1/auth/config). Rien de tout cela n'est fixé dans le jeu.
struct SignInConfig {
    std::string authorizationEndpoint; // page de connexion du fournisseur
    std::string clientId;
    std::string scope = "openid";
    // Android : client « Web » que demande le Credential Manager de Google.
    std::string serverClientId;

    // La connexion est possible avec cette configuration, sur cette plateforme.
    bool usable() const;
};

// Connexion à un fournisseur OpenID Connect (Google par défaut). Sous Windows
// et Linux : le navigateur du système, et le code d'autorisation reçu sur un
// port local, avec PKCE. C'est le serveur qui échange ce code, avec le secret
// du client. Sous Android : le Credential Manager de Google, qui rend
// directement un jeton d'identité.
class SignIn {
  public:

    // Ouvre la page de connexion. Fil principal.
    void start(const SignInConfig& config);
    void cancel();
    bool busy() const;
    // Résultat d'une connexion terminée, rendu une seule fois.
    bool take(SignInResult& result);

  private:
    struct Shared {
        std::mutex mutex;
        bool running = false;
        bool done = false;
        bool cancelled = false;
        SignInResult result;
    };
    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();

  public:
    // Android : résultat rendu par le Credential Manager, depuis Java.
    static void deliver(const SignInResult& result);

  private:
    // Une seule connexion Android à la fois, dans un seul SignIn : celui de
    // l'application.
    static std::weak_ptr<Shared> waiting_;
    static std::mutex waitingMutex_;
};

} // namespace game
