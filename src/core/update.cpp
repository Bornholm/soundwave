#include "core/update.h"

#include "core/http.h"
#include "core/log.h"

#include <thread>

namespace core {

bool UpdateCheck::fetchLatest(std::string& tag, std::string& error) {
#ifdef SOUNDWAVE_UPDATE_CHECK
    HttpRequest req;
    req.url = "https://api.github.com/repos/Bornholm/soundwave/releases/latest";
    req.headers = {{"Accept", "application/vnd.github+json"}};
    req.timeoutSeconds = 10;
    const HttpResponse res = httpFetch(req);
    if (!res.error.empty()) {
        error = res.error;
        return false;
    }
    if (res.status != 200) {
        error = "HTTP " + std::to_string(res.status);
        return false;
    }
    tag = tagFromRelease(res.text());
    if (tag.empty()) error = "réponse sans tag";
    return !tag.empty();
#else
    (void)tag;
    error = "non disponible sur cette plateforme";
    return false;
#endif
}

void UpdateCheck::start(const char* current) {
#ifdef SOUNDWAVE_UPDATE_CHECK
    int parts[3];
    if (!parseVersion(current, parts) || started_.exchange(true)) return;
    const std::string mine = current;
    std::thread([shared = shared_, mine] {
        std::string tag, error;
        if (!fetchLatest(tag, error)) {
            logInfo("Recherche de mise à jour impossible : %s", error.c_str());
            return;
        }
        if (!newerVersion(tag.c_str(), mine.c_str())) return;
        logInfo("Nouvelle version disponible : %s", tag.c_str());
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->available = tag;
    }).detach();
#else
    (void)current;
#endif
}

std::string UpdateCheck::available() const {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->available;
}

} // namespace core
