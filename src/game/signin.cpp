#include "game/signin.h"

#include "core/log.h"
#include "game/i18n.h"
#include "net/sock.h"
#include "sim/sha256.h"

#include <SDL3/SDL.h>

#if defined(__ANDROID__)
#include <jni.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>


namespace game {

namespace {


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

bool SignInConfig::usable() const {
#if defined(__ANDROID__)
    return !serverClientId.empty();
#else
    return !authorizationEndpoint.empty() && !clientId.empty();
#endif
}

std::weak_ptr<SignIn::Shared> SignIn::waiting_;
std::mutex SignIn::waitingMutex_;

void SignIn::deliver(const SignInResult& result) {
    std::shared_ptr<Shared> shared;
    {
        std::lock_guard<std::mutex> lock(waitingMutex_);
        shared = waiting_.lock();
        waiting_.reset();
    }
    if (!shared) return;
    std::lock_guard<std::mutex> lock(shared->mutex);
    shared->running = false;
    if (shared->cancelled) return; // le joueur a quitté l'écran entre-temps
    shared->done = true;
    shared->result = result;
}

bool SignIn::busy() const {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->running;
}

void SignIn::cancel() {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->cancelled = true;
#if defined(__ANDROID__)
    // Pas de fil à attendre : le Credential Manager peut ne jamais rappeler
    // (activité détruite pendant sa fenêtre). Son rappel tardif sera ignoré.
    shared_->running = false;
#endif
}

bool SignIn::take(SignInResult& result) {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    if (!shared_->done) return false;
    shared_->done = false;
    result = shared_->result;
    return true;
}

void SignIn::start(const SignInConfig& config) {
    if (!config.usable() || busy()) return;
#if defined(__ANDROID__)
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->running = true;
        shared_->done = false;
        shared_->cancelled = false;
    }
    {
        std::lock_guard<std::mutex> lock(waitingMutex_);
        waiting_ = shared_;
    }
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    bool called = false;
    if (env && activity) {
        jclass cls = env->GetObjectClass(activity);
        jmethodID method = env->GetMethodID(cls, "googleSignIn", "(Ljava/lang/String;)V");
        if (method) {
            jstring id = env->NewStringUTF(config.serverClientId.c_str());
            env->CallVoidMethod(activity, method, id);
            env->DeleteLocalRef(id);
            called = !env->ExceptionCheck();
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
    }
    if (!called) {
        SignInResult failed;
        failed.error = "Connexion indisponible pour l'instant";
        deliver(failed);
    }
    return;
#endif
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
        shared_->result = SignInResult{};
        shared_->result.error = "Port local indisponible";
        return;
    }
    net::sock::setNonBlocking(listener);
    const std::string redirect = "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port));
    const std::string verifier = randomText(64);
    const auto digest = sim::sha256(verifier.data(), verifier.size());
    const std::string challenge = base64url(digest.data(), digest.size());
    const std::string state = randomText(24);
    const char* join = config.authorizationEndpoint.find('?') == std::string::npos ? "?" : "&";
    const std::string url = config.authorizationEndpoint + join + "client_id=" + urlEncode(config.clientId) +
                            "&redirect_uri=" + urlEncode(redirect) + "&response_type=code&scope=" + urlEncode(config.scope) +
                            "&code_challenge=" + challenge + "&code_challenge_method=S256&state=" + state +
                            "&prompt=select_account";
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->running = true;
        shared_->done = false;
        shared_->cancelled = false;
    }
    if (!SDL_OpenURL(url.c_str())) logWarn("Connexion : navigateur introuvable");

    const std::string doneMessage = tr("Connexion réussie. Vous pouvez revenir au jeu.");
    const std::string failMessage = tr("Connexion annulée. Vous pouvez revenir au jeu.");
    std::thread([shared = shared_, listener, redirect, verifier, state, doneMessage, failMessage] {
        std::string error;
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
            // Non bloquante elle aussi : un client local qui se tait (une
            // préconnexion du navigateur) ne doit pas bloquer la lecture
            // au-delà de son délai.
            net::sock::setNonBlocking(client);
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
        // Le code part au serveur du classement, qui l'échange.
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->running = false;
        shared->done = true;
        shared->result = SignInResult{};
        if (!code.empty()) {
            shared->result.code = code;
            shared->result.verifier = verifier;
            shared->result.redirectUri = redirect;
        } else {
            shared->result.error = error;
        }
    }).detach();
}

} // namespace game

#if defined(__ANDROID__)
// Rappel de SoundwaveActivity.googleSignIn, sur le fil principal d'Android.
extern "C" JNIEXPORT void JNICALL Java_dev_soundwave_game_SoundwaveActivity_signInResult(JNIEnv* env, jclass, jstring idToken,
                                                                                        jstring error) {
    auto text = [env](jstring s) {
        std::string out;
        if (const char* chars = s ? env->GetStringUTFChars(s, nullptr) : nullptr) {
            out = chars;
            env->ReleaseStringUTFChars(s, chars);
        }
        return out;
    };
    game::SignInResult result;
    result.idToken = text(idToken);
    result.error = text(error);
    game::SignIn::deliver(result);
}
#endif
