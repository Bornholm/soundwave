#include "core/http.h"

#include <algorithm>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#elif defined(__ANDROID__)
#include <SDL3/SDL.h>
#include <jni.h>
#else
#include <dlfcn.h>
#endif

namespace core {

namespace {

constexpr size_t kMaxBody = 8u << 20;
// Nom de client générique : rien qui désigne le joueur ou sa machine.
constexpr const char* kUserAgent = "Soundwave";

} // namespace

#ifdef _WIN32

namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

} // namespace

HttpResponse httpFetch(const HttpRequest& req) {
    HttpResponse res;
    const std::wstring url = widen(req.url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256] = {}, path[2048] = {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 2048;
    wchar_t extra[2048] = {};
    parts.lpszExtraInfo = extra;
    parts.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) {
        res.error = "adresse invalide";
        return res;
    }
    HINTERNET session = WinHttpOpen(widen(kUserAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        res.error = "WinHttpOpen";
        return res;
    }
    const int ms = req.timeoutSeconds * 1000;
    WinHttpSetTimeouts(session, ms, ms, ms, ms);
    HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
    const std::wstring target = std::wstring(path) + extra;
    HINTERNET request = connection
        ? WinHttpOpenRequest(connection, widen(req.method).c_str(), target.c_str(), nullptr, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
        : nullptr;
    std::wstring headers;
    for (const auto& [name, value] : req.headers) headers += widen(name + ": " + value + "\r\n");
    void* body = req.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<uint8_t*>(req.body.data());
    const DWORD size = static_cast<DWORD>(req.body.size());
    if (request &&
        WinHttpSendRequest(request, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                           headers.empty() ? 0 : static_cast<DWORD>(-1L), body, size, size, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        DWORD status = 0, statusSize = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        res.status = static_cast<int>(status);
        for (;;) {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(request, &available) || available == 0) break;
            const size_t at = res.body.size();
            res.body.resize(at + available);
            DWORD read = 0;
            if (!WinHttpReadData(request, res.body.data() + at, available, &read)) break;
            res.body.resize(at + read);
            if (read == 0 || res.body.size() > kMaxBody) break;
        }
    } else {
        res.error = "erreur WinHTTP " + std::to_string(GetLastError());
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return res;
}

#elif defined(__ANDROID__)

// Par la méthode httpFetch de SoundwaveActivity, qui renvoie
// {Integer statut, byte[] corps, String erreur}.
HttpResponse httpFetch(const HttpRequest& req) {
    HttpResponse res;
    // Attache au besoin le fil courant à la machine Java.
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) {
        res.error = "JNI indisponible";
        return res;
    }
    jclass cls = env->GetObjectClass(activity);
    jmethodID method = env->GetMethodID(cls, "httpFetch",
                                        "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[BI)[Ljava/lang/Object;");
    if (!method) {
        env->ExceptionClear();
        res.error = "httpFetch introuvable";
        env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
        return res;
    }
    jstring jmethod = env->NewStringUTF(req.method.c_str());
    jstring jurl = env->NewStringUTF(req.url.c_str());
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray jheaders = env->NewObjectArray(static_cast<jsize>(req.headers.size() * 2), stringClass, nullptr);
    for (size_t i = 0; i < req.headers.size(); i++) {
        jstring name = env->NewStringUTF(req.headers[i].first.c_str());
        jstring value = env->NewStringUTF(req.headers[i].second.c_str());
        env->SetObjectArrayElement(jheaders, static_cast<jsize>(2 * i), name);
        env->SetObjectArrayElement(jheaders, static_cast<jsize>(2 * i + 1), value);
        env->DeleteLocalRef(name);
        env->DeleteLocalRef(value);
    }
    jbyteArray jbody = nullptr;
    if (!req.body.empty()) {
        jbody = env->NewByteArray(static_cast<jsize>(req.body.size()));
        env->SetByteArrayRegion(jbody, 0, static_cast<jsize>(req.body.size()), reinterpret_cast<const jbyte*>(req.body.data()));
    }
    auto result = static_cast<jobjectArray>(
        env->CallObjectMethod(activity, method, jmethod, jurl, jheaders, jbody, static_cast<jint>(req.timeoutSeconds * 1000)));
    if (env->ExceptionCheck() || !result) {
        env->ExceptionClear();
        res.error = "exception Java";
    } else {
        jobject status = env->GetObjectArrayElement(result, 0);
        jclass integer = env->FindClass("java/lang/Integer");
        res.status = env->CallIntMethod(status, env->GetMethodID(integer, "intValue", "()I"));
        auto body = static_cast<jbyteArray>(env->GetObjectArrayElement(result, 1));
        if (body) {
            const jsize n = std::min<jsize>(env->GetArrayLength(body), static_cast<jsize>(kMaxBody));
            res.body.resize(static_cast<size_t>(n));
            env->GetByteArrayRegion(body, 0, n, reinterpret_cast<jbyte*>(res.body.data()));
            env->DeleteLocalRef(body);
        }
        auto error = static_cast<jstring>(env->GetObjectArrayElement(result, 2));
        if (error) {
            if (const char* chars = env->GetStringUTFChars(error, nullptr)) {
                res.error = chars;
                env->ReleaseStringUTFChars(error, chars);
            }
            env->DeleteLocalRef(error);
        }
        env->DeleteLocalRef(integer);
        env->DeleteLocalRef(status);
        env->DeleteLocalRef(result);
    }
    if (jbody) env->DeleteLocalRef(jbody);
    env->DeleteLocalRef(jheaders);
    env->DeleteLocalRef(stringClass);
    env->DeleteLocalRef(jurl);
    env->DeleteLocalRef(jmethod);
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return res;
}

#else

namespace {

// Le strict nécessaire de l'API de libcurl. Ces valeurs font partie de son
// ABI et ne changent pas d'une version à l'autre.
constexpr int kOptWriteData = 10001, kOptUrl = 10002, kOptPostFields = 10015, kOptUserAgent = 10018;
constexpr int kOptHttpHeader = 10023, kOptCustomRequest = 10036, kOptWriteFunction = 20011;
constexpr int kOptPostFieldSizeLarge = 30120;
constexpr int kOptTimeout = 13, kOptFollow = 52, kOptConnectTimeout = 78, kOptNoSignal = 99;
constexpr int kInfoResponseCode = 0x200002;

size_t appendBody(char* data, size_t size, size_t count, void* user) {
    std::vector<uint8_t>& body = *static_cast<std::vector<uint8_t>*>(user);
    if (body.size() + size * count > kMaxBody) return 0;
    body.insert(body.end(), data, data + size * count);
    return size * count;
}

struct Curl {
    using Init = void* (*)();
    using SetOpt = int (*)(void*, int, ...);
    using Perform = int (*)(void*);
    using GetInfo = int (*)(void*, int, ...);
    using Cleanup = void (*)(void*);
    using SlistAppend = void* (*)(void*, const char*);
    using SlistFree = void (*)(void*);
    Init init = nullptr;
    SetOpt setopt = nullptr;
    Perform perform = nullptr;
    GetInfo getinfo = nullptr;
    Cleanup cleanup = nullptr;
    SlistAppend slistAppend = nullptr;
    SlistFree slistFree = nullptr;
    bool ok = false;

    // Chargée une fois, à la demande : le jeu n'en dépend pas pour démarrer.
    static const Curl& get() {
        static const Curl curl = [] {
            Curl c;
            void* lib = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
            if (!lib) return c;
            c.init = reinterpret_cast<Init>(dlsym(lib, "curl_easy_init"));
            c.setopt = reinterpret_cast<SetOpt>(dlsym(lib, "curl_easy_setopt"));
            c.perform = reinterpret_cast<Perform>(dlsym(lib, "curl_easy_perform"));
            c.getinfo = reinterpret_cast<GetInfo>(dlsym(lib, "curl_easy_getinfo"));
            c.cleanup = reinterpret_cast<Cleanup>(dlsym(lib, "curl_easy_cleanup"));
            c.slistAppend = reinterpret_cast<SlistAppend>(dlsym(lib, "curl_slist_append"));
            c.slistFree = reinterpret_cast<SlistFree>(dlsym(lib, "curl_slist_free_all"));
            c.ok = c.init && c.setopt && c.perform && c.getinfo && c.cleanup && c.slistAppend && c.slistFree;
            return c;
        }();
        return curl;
    }
};

} // namespace

HttpResponse httpFetch(const HttpRequest& req) {
    HttpResponse res;
    const Curl& c = Curl::get();
    void* curl = c.ok ? c.init() : nullptr;
    if (!curl) {
        res.error = c.ok ? "libcurl inutilisable" : "libcurl introuvable";
        return res;
    }
    using Write = size_t (*)(char*, size_t, size_t, void*);
    c.setopt(curl, kOptUrl, req.url.c_str());
    c.setopt(curl, kOptUserAgent, kUserAgent);
    c.setopt(curl, kOptCustomRequest, req.method.c_str());
    c.setopt(curl, kOptWriteFunction, static_cast<Write>(appendBody));
    c.setopt(curl, kOptWriteData, static_cast<void*>(&res.body));
    c.setopt(curl, kOptFollow, 1L);
    c.setopt(curl, kOptConnectTimeout, 10L);
    c.setopt(curl, kOptTimeout, static_cast<long>(req.timeoutSeconds));
    c.setopt(curl, kOptNoSignal, 1L); // appelé hors du fil principal
    if (!req.body.empty()) {
        c.setopt(curl, kOptPostFields, req.body.data());
        c.setopt(curl, kOptPostFieldSizeLarge, static_cast<long long>(req.body.size()));
    }
    void* headers = nullptr;
    for (const auto& [name, value] : req.headers) headers = c.slistAppend(headers, (name + ": " + value).c_str());
    if (headers) c.setopt(curl, kOptHttpHeader, headers);
    const int result = c.perform(curl);
    long status = 0;
    c.getinfo(curl, kInfoResponseCode, &status);
    c.cleanup(curl);
    if (headers) c.slistFree(headers);
    if (result != 0) {
        res.error = "erreur libcurl " + std::to_string(result);
        return res;
    }
    res.status = static_cast<int>(status);
    return res;
}

#endif

void HttpQueue::send(HttpRequest request, Callback done) {
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->inFlight++;
    }
    std::thread([shared = shared_, request = std::move(request), done = std::move(done)]() mutable {
        HttpResponse response = httpFetch(request);
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->done.emplace_back(std::move(done), std::move(response));
    }).detach();
}

void HttpQueue::poll() {
    std::vector<std::pair<Callback, HttpResponse>> ready;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        ready.swap(shared_->done);
        shared_->inFlight -= static_cast<int>(ready.size());
    }
    for (auto& [callback, response] : ready)
        if (callback) callback(response);
}

int HttpQueue::pending() const {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->inFlight;
}

} // namespace core
