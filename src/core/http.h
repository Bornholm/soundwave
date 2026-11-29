#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// Requêtes HTTPS, sans bibliothèque embarquée : WinHTTP sous Windows, libcurl
// chargée à la demande sous Linux, HttpURLConnection par JNI sous Android.
namespace core {

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<uint8_t> body;
    int timeoutSeconds = 15;
};

struct HttpResponse {
    int status = 0;            // 0 si la requête n'a pas abouti
    std::vector<uint8_t> body;
    std::string error;         // cause d'un échec de transport

    bool ok() const { return status >= 200 && status < 300; }
    std::string text() const { return std::string(body.begin(), body.end()); }
};

// Bloquant : à appeler hors du fil principal. Réponse limitée à 8 Mo.
HttpResponse httpFetch(const HttpRequest& request);

// Requêtes en arrière-plan, chacune sur son fil. Les réponses sont rendues au
// fil principal, par poll(), dans l'ordre où elles arrivent.
class HttpQueue {
  public:
    using Callback = std::function<void(const HttpResponse&)>;

    void send(HttpRequest request, Callback done);
    // Appelle les rappels des réponses arrivées. Fil principal seulement.
    void poll();
    // Requêtes envoyées dont la réponse n'est pas encore rendue.
    int pending() const;

  private:
    // Partagé avec les fils des requêtes, qui peuvent finir après la file.
    struct Shared {
        std::mutex mutex;
        std::vector<std::pair<Callback, HttpResponse>> done;
        int inFlight = 0;
    };
    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
};

} // namespace core
