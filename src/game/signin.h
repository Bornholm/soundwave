#pragma once

#include <memory>
#include <mutex>
#include <string>

namespace game {

// Connexion avec un compte Google, qui rend un jeton d'identité à vérifier
// par le serveur du classement. Sous Windows et Linux : le navigateur du
// système, et le code d'autorisation reçu sur un port local (OAuth pour les
// applications de bureau, avec PKCE). Le client OAuth est fixé à la
// compilation ; sans lui, la connexion n'est pas disponible.
class GoogleSignIn {
  public:
    static bool available();

    // Ouvre la page de connexion de Google. Fil principal.
    void start();
    void cancel();
    bool busy() const;
    // Résultat d'une connexion terminée, rendu une seule fois : vrai avec le
    // jeton, ou faux avec la cause dans error si elle a échoué.
    bool take(std::string& idToken, std::string& error);

  private:
    struct Shared {
        std::mutex mutex;
        bool running = false;
        bool done = false;
        bool cancelled = false;
        std::string idToken;
        std::string error;
    };
    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
};

} // namespace game
