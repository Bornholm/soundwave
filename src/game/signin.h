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
};

// Connexion à un fournisseur OpenID Connect (Google par défaut). Sous Windows
// et Linux : le navigateur du système, et le code d'autorisation reçu sur un
// port local, avec PKCE. C'est le serveur qui échange ce code, avec le secret
// du client.
class SignIn {
  public:
    // Une connexion de bureau est possible sur cette plateforme.
    static bool supported();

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
};

} // namespace game
