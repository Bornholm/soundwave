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

// Connexion avec un compte Google. Sous Windows et Linux : le navigateur du
// système, et le code d'autorisation reçu sur un port local (OAuth pour les
// applications de bureau, avec PKCE). C'est le serveur qui échange ce code,
// avec le secret du client : le jeu n'embarque que l'identifiant du client,
// fixé à la compilation. Sans lui, la connexion n'est pas disponible.
class GoogleSignIn {
  public:
    static bool available();

    // Ouvre la page de connexion de Google. Fil principal.
    void start();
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
