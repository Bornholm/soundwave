#include "game/signin.h"

#include "core/http.h"
#include "core/json.h"
#include "core/log.h"
#include "game/i18n.h"
#include "net/sock.h"
#include "sim/sha256.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>

#ifndef SOUNDWAVE_GOOGLE_DESKTOP_CLIENT_ID
#define SOUNDWAVE_GOOGLE_DESKTOP_CLIENT_ID ""
#endif
#ifndef SOUNDWAVE_GOOGLE_DESKTOP_CLIENT_SECRET
#define SOUNDWAVE_GOOGLE_DESKTOP_CLIENT_SECRET ""
#endif

namespace game {

namespace {

// Le « secret » d'un client de bureau n'en est pas un : Google le demande,
// mais le dit public. C'est PKCE qui protège l'échange.
constexpr const char* kClientId = SOUNDWAVE_GOOGLE_DESKTOP_CLIENT_ID;
constexpr const char* kClientSecret = SOUNDWAVE_GOOGLE_DESKTOP_CLIENT_SECRET;

std::string randomText(size_t n) {
    static const char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
    std::random_device device;
    std::string out;
    for (size_t i = 0; i < n; i++) out += kChars[device() % (sizeof(kChars) - 1)];
    return out;
}

std::string base64url(const uint8_t* data, size_t size) {
    static const char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    for (size_t i = 0; i < size; i += 3) {
        const uint32_t n = uint32_t(data[i]) << 16 | (i + 1 < size ? uint32_t(data[i + 1]) << 8 : 0) | (i + 2 < size ? data[i + 2] : 0);
        out += kTable[(n >> 18) & 63];
        out += kTable[(n >> 12) & 63];
        if (i + 1 < size) out += kTable[(n >> 6) & 63];
        if (i + 2 < size) out += kTable[n & 63];
    }
    return out;
}

std::string urlEncode(const std::string& s) {
    std::string out;
    for (const unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

std::string urlDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            out += static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            out += s[i] == '+' ? ' ' : s[i];
        }
    }
    return out;
}

// Valeur d'un paramètre dans la ligne de requête « GET /?a=1&b=2 HTTP/1.1 ».
std::string queryParam(const std::string& requestLine, const char* name) {
    const size_t q = requestLine.find('?');
    const size_t end = requestLine.find(' ', q == std::string::npos ? 0 : q);
    if (q == std::string::npos) return "";
    const std::string query = requestLine.substr(q + 1, end == std::string::npos ? std::string::npos : end - q - 1);
    const std::string key = std::string(name) + "=";
    size_t at = 0;
    while (at < query.size()) {
        size_t amp = query.find('&', at);
        if (amp == std::string::npos) amp = query.size();
        if (query.compare(at, key.size(), key) == 0) return urlDecode(query.substr(at + key.size(), amp - at - key.size()));
        at = amp + 1;
    }
    return "";
}

void reply(int client, const char* message) {
    std::string page = std::string("<!doctype html><html><head><meta charset=\"utf-8\"><title>Soundwave</title></head>"
                                   "<body style=\"font-family:sans-serif;text-align:center;margin-top:4rem\"><h1>Soundwave</h1><p>") +
                       message + "</p></body></html>";
    const std::string response = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " +
                                 std::to_string(page.size()) + "\r\nConnection: close\r\n\r\n" + page;
    net::sock::send(client, response.data(), response.size());
}

} // namespace

bool GoogleSignIn::available() {
#if defined(__ANDROID__)
    return false; // à venir : Credential Manager
#else
    return kClientId[0] != '\0';
#endif
}

bool GoogleSignIn::busy() const {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->running;
}

void GoogleSignIn::cancel() {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->cancelled = true;
}

bool GoogleSignIn::take(std::string& idToken, std::string& error) {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    if (!shared_->done) return false;
    shared_->done = false;
    idToken = shared_->idToken;
    error = shared_->error;
    return true;
}

void GoogleSignIn::start() {
    if (!available() || busy()) return;
    // Port local choisi par le système, sur l'interface de bouclage seulement.
    const int listener = net::sock::open(SOCK_STREAM);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    socklen_t length = sizeof(addr);
    if (listener < 0 || ::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(listener, 4) != 0 ||
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &length) != 0) {
        if (listener >= 0) net::sock::close(listener);
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->done = true;
        shared_->idToken.clear();
        shared_->error = "Port local indisponible";
        return;
    }
    net::sock::setNonBlocking(listener);
    const std::string redirect = "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port));
    const std::string verifier = randomText(64);
    const auto digest = sim::sha256(verifier.data(), verifier.size());
    const std::string challenge = base64url(digest.data(), digest.size());
    const std::string state = randomText(24);
    const std::string url = std::string("https://accounts.google.com/o/oauth2/v2/auth?client_id=") + urlEncode(kClientId) +
                            "&redirect_uri=" + urlEncode(redirect) + "&response_type=code&scope=openid" +
                            "&code_challenge=" + challenge + "&code_challenge_method=S256&state=" + state +
                            "&prompt=select_account";
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->running = true;
        shared_->done = false;
        shared_->cancelled = false;
    }
    if (!SDL_OpenURL(url.c_str())) logWarn("Connexion Google : navigateur introuvable");

    const std::string doneMessage = tr("Connexion réussie. Vous pouvez revenir au jeu.");
    const std::string failMessage = tr("Connexion annulée. Vous pouvez revenir au jeu.");
    std::thread([shared = shared_, listener, redirect, verifier, state, doneMessage, failMessage] {
        std::string idToken, error;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(5);
        std::string code;
        while (code.empty() && error.empty()) {
            {
                std::lock_guard<std::mutex> lock(shared->mutex);
                if (shared->cancelled) error = "Connexion annulée";
            }
            if (!error.empty()) break;
            if (std::chrono::steady_clock::now() > deadline) {
                error = "Délai dépassé";
                break;
            }
            const int client = net::sock::accept(listener);
            if (client < 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            // La requête du navigateur : sa première ligne porte le code.
            std::string request;
            char chunk[2048];
            const auto readUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (request.find("\r\n") == std::string::npos && request.size() < 8192 && std::chrono::steady_clock::now() < readUntil) {
                const long n = net::sock::recv(client, chunk, sizeof chunk);
                if (n > 0) request.append(chunk, static_cast<size_t>(n));
                else if (n == 0) break;
                else std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            const std::string line = request.substr(0, request.find("\r\n"));
            if (line.rfind("GET /?", 0) != 0) {
                // Autre requête du navigateur (icône) : on l'ignore.
                net::sock::close(client);
                continue;
            }
            if (queryParam(line, "state") != state) {
                reply(client, failMessage.c_str());
                error = "Réponse inattendue";
            } else if (const std::string refused = queryParam(line, "error"); !refused.empty()) {
                reply(client, failMessage.c_str());
                error = "Connexion annulée";
            } else {
                code = queryParam(line, "code");
                reply(client, code.empty() ? failMessage.c_str() : doneMessage.c_str());
                if (code.empty()) error = "Réponse inattendue";
            }
            net::sock::close(client);
        }
        net::sock::close(listener);
        if (!code.empty()) {
            // Échange du code contre le jeton d'identité.
            core::HttpRequest req;
            req.method = "POST";
            req.url = "https://oauth2.googleapis.com/token";
            req.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
            const std::string body = "grant_type=authorization_code&code=" + urlEncode(code) + "&client_id=" + urlEncode(kClientId) +
                                     "&client_secret=" + urlEncode(kClientSecret) + "&redirect_uri=" + urlEncode(redirect) +
                                     "&code_verifier=" + urlEncode(verifier);
            req.body.assign(body.begin(), body.end());
            const core::HttpResponse res = core::httpFetch(req);
            idToken = core::Json::parse(res.text())["id_token"].asString();
            if (idToken.empty()) {
                error = res.status == 0 ? "Google injoignable" : "Échange refusé par Google";
                logWarn("Connexion Google : échange refusé (%d)", res.status);
            }
        }
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->running = false;
        shared->done = true;
        shared->idToken = idToken;
        shared->error = idToken.empty() ? error : "";
    }).detach();
}

} // namespace game
