// Tests des outils communs : lecture et écriture de JSON.
#include "core/json.h"

#include <cstdio>
#include <string>

static int failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            ++failures;                                                   \
            std::printf("ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond); \
        }                                                                 \
    } while (0)

int main() {
    bool ok = false;
    const core::Json j = core::Json::parse(
        R"({"entries":[{"position":1,"name":"Willou","country":"FR","score":1231,"time":262.02713}],)"
        R"("me":null,"best":true,"accent":"été 🚀","esc":"a\"b\\c\n"})",
        &ok);
    CHECK(ok);
    CHECK(j["entries"].size() == 1);
    CHECK(j["entries"][0]["name"].asString() == "Willou");
    CHECK(j["entries"][0]["score"].asInt() == 1231);
    CHECK(j["entries"][0]["time"].asNumber() > 262.027 && j["entries"][0]["time"].asNumber() < 262.028);
    CHECK(j["me"].isNull() && j.has("me") && !j.has("absent"));
    CHECK(j["best"].asBool());
    CHECK(j["accent"].asString() == "\xc3\xa9t\xc3\xa9 \xf0\x9f\x9a\x80");
    CHECK(j["esc"].asString() == "a\"b\\c\n");
    // Accès qui ne mènent nulle part : valeurs par défaut, sans planter.
    CHECK(j["entries"][5]["name"].asString().empty());
    CHECK(j["best"]["x"].asInt(7) == 7);
    CHECK(j["entries"].asInt(-1) == -1);
    // Entrées malformées.
    for (const char* bad : {"", "{", "[1,2", "{\"a\":}", "{\"a\" 1}", "tru", "\"x", "[1] 2", "{\"a\":1,}"}) {
        core::Json::parse(bad, &ok);
        CHECK(!ok);
    }
    std::string deep(200, '[');
    core::Json::parse(deep, &ok);
    CHECK(!ok);
    // Écriture.
    CHECK(core::Json::quote("a\"b\\\n\x01") == "\"a\\\"b\\\\\\n\\u0001\"");
    const core::Json back = core::Json::parse("{\"n\":" + core::Json::quote("Ré \"x\"") + "}", &ok);
    CHECK(ok && back["n"].asString() == "Ré \"x\"");
    if (failures) {
        std::printf("%d échec(s)\n", failures);
        return 1;
    }
    std::printf("outils communs : tous les tests passent\n");
    return 0;
}
