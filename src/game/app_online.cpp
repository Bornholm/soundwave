// Écrans du classement en ligne : compte, classements, et la ligne de
// l'écran d'arrivée. Tout est facultatif : sans connexion, le jeu ne change pas.
#include "game/app.h"

#include "game/countries.h"
#include "game/i18n.h"
#include "sim/content.h"
#include "sim/generate.h"
#include "sim/replay.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace game {

namespace {

using glm::vec2;
using glm::vec4;
using gfx::Align;
using gfx::FontId;

const vec4 kWhite{1.0f, 1.0f, 1.0f, 1.0f};
const vec4 kCyan{0.25f, 0.92f, 1.0f, 1.0f};
const vec4 kQuiet{0.7f, 0.75f, 0.9f, 1.0f};
const vec4 kMagenta{1.0f, 0.28f, 0.86f, 1.0f};
const vec4 kYellow{1.0f, 0.80f, 0.25f, 1.0f};
const vec4 kDim{0.75f, 0.82f, 1.0f, 0.75f};
const float kRow = 96.0f;
const float kHalf = 360.0f;

// Zones du classement : le monde, les continents, puis le pays du joueur.
struct Zone {
    const char* code;
    const char* label;
};
const Zone kContinents[] = {{"AF", "Afrique"},          {"NA", "Amérique du Nord"}, {"SA", "Amérique du Sud"},
                            {"AS", "Asie"},             {"EU", "Europe"},           {"OC", "Océanie"}};
constexpr int kContinentCount = 6;

const Country* countryByCode(const std::string& code) {
    for (int i = 0; i < kCountryCount; i++)
        if (code == kCountries[i].code) return &kCountries[i];
    return nullptr;
}

const char* countryName(const Country& c) {
    switch (lang()) {
    case Lang::En: return c.en;
    case Lang::Es: return c.es;
    default: return c.fr;
    }
}

const short* countryOrder() {
    switch (lang()) {
    case Lang::En: return kCountryOrderEn;
    case Lang::Es: return kCountryOrderEs;
    default: return kCountryOrderFr;
    }
}

// Pays du système, proposé quand le joueur n'en a pas encore choisi.
std::string systemCountry() {
    int count = 0;
    std::string out;
    if (SDL_Locale** locales = SDL_GetPreferredLocales(&count)) {
        for (int i = 0; i < count && out.empty(); i++)
            if (locales[i]->country && countryByCode(locales[i]->country)) out = locales[i]->country;
        SDL_free(locales);
    }
    return out;
}

// Coupe un texte UTF-8 à un nombre de caractères, sans casser un caractère.
std::string clip(const char* text, int maxChars) {
    int chars = 0;
    const char* p = text;
    for (; *p; p++) {
        if ((static_cast<unsigned char>(*p) & 0xC0) == 0x80) continue;
        if (chars == maxChars) break;
        chars++;
    }
    if (!*p) return text;
    return std::string(text, static_cast<size_t>(p - text)) + "...";
}

void formatTime(char* buf, size_t size, float seconds) {
    const int cs = static_cast<int>(seconds * 100.0f + 0.5f);
    std::snprintf(buf, size, "%d:%02d.%02d", cs / 6000, (cs / 100) % 60, cs % 100);
}

} // namespace

// --- Connexion

void App::startSignIn(bool publishAfter) {
    publishAfterSignIn = publishAfter;
    online.signOut();
    signIn.start(online.authConfig().signIn);
}

void App::updateReference() {
    // Seulement connecté et publiant ses courses : l'empreinte dit ce
    // qu'écoute le joueur, elle ne part pas pour un simple essai.
    songs.fingerprinting = online.signedIn() && online.publish;
    if (songs.loadedPath.empty() || !songs.fingerprinting) return;
    if (matchedSerial != songs.loadSerial) {
        // Connecté après le chargement du morceau : l'empreinte manque encore.
        songs.ensureFingerprint();
        matchedSerial = songs.loadSerial;
        customLocalHash = Online::songHash(music::pack(sim::song(sim::kCustomTrack)));
        online.matchSong(customLocalHash, songs.loadedFingerprint, songs.loadedDuration);
    }
    // Jamais en course, ni en multijoueur où l'hôte a déjà envoyé sa partition.
    const Online::SongReference& ref = online.reference();
    if (ref.state == Online::SongReference::Ready && ref.localHash == customLocalHash && !songs.reference &&
        screen != Screen::Race && net.role == net::Role::Off) {
        if (songs.applyReference(ref.partition, ref.title)) {
            online.rememberSong(currentSong());
            if (track == sim::kCustomTrack) startAttract();
        }
    }
}

void App::updateOnline() {
    SignInResult result;
    if (signIn.take(result)) {
        if (!result.idToken.empty()) online.signIn(result.idToken);
        else if (!result.code.empty()) online.signInWithCode(result.code, result.verifier, result.redirectUri);
        else signInError = result.error;
    }
    // Connexion aboutie : la course en attente part, et un pseudo provisoire
    // laisse place à celui que le joueur choisit, prérempli avec son pseudo
    // local. Rien n'est envoyé sans sa validation.
    const bool signedIn = online.signedIn();
    if (signedIn && !wasSignedIn) {
        signInError.clear();
        if (publishAfterSignIn) publishLastRun();
        publishAfterSignIn = false;
        if (online.player().name.rfind("Pilote", 0) == 0 && (screen == Screen::Account || screen == Screen::Race)) {
            std::snprintf(nameDraft, sizeof(nameDraft), "%s", playerName);
            if (window) SDL_StartTextInput(window);
            nameReturn = Screen::Account;
            go(Screen::Name);
        }
    }
    wasSignedIn = signedIn;
}

// --- Compte

void App::drawAccount() {
    char buf[160];
    ui.title({800.0f, 96.0f}, "COMPTE", 64.0f);
    const float left = 420.0f, right = 1180.0f, top = 250.0f;
    const Online::Busy busy = online.busy();
    const bool signingIn = signIn.busy() || busy == Online::Busy::SignIn;

    if (!online.signedIn()) {
        ui.text({800.0f, 200.0f}, "Le classement en ligne est facultatif : sans compte, le jeu ne change pas.", 22.0f, kDim);
        ui.text({800.0f, 236.0f}, "Connecté, vos courses solo rejoignent le classement mondial.", 22.0f, kDim);
        // Le fournisseur et son client viennent du serveur.
        const Online::AuthConfig& config = online.authConfig();
        const bool ready = config.state == Online::AuthConfig::Ready && config.signIn.usable();
        std::snprintf(buf, sizeof(buf), tr("SE CONNECTER AVEC %s"), config.name.empty() ? "..." : config.name.c_str());
        for (char* c = buf; *c; c++) *c = static_cast<char>(std::toupper(static_cast<unsigned char>(*c)));
        if (ui.button({800.0f, 340.0f}, {340.0f, 44.0f}, signingIn ? "CONNEXION..." : buf, ready && !signingIn, kCyan))
            startSignIn(publishAfterSignIn);
        if (config.state == Online::AuthConfig::Loading)
            ui.text({800.0f, 410.0f}, "Chargement...", 20.0f, kQuiet);
        else if (config.state == Online::AuthConfig::Failed)
            ui.text({800.0f, 410.0f}, "Serveur injoignable", 20.0f, kQuiet);
        else if (!ready)
            ui.text({800.0f, 410.0f}, "Connexion indisponible pour l'instant", 20.0f, kQuiet);
#if !defined(__ANDROID__)
        else if (signIn.busy())
            ui.text({800.0f, 410.0f}, "Terminez la connexion dans votre navigateur", 20.0f, kQuiet);
#endif
        const std::string& error = !signInError.empty() ? signInError : online.lastError();
        if (!error.empty() && !signingIn) ui.text({800.0f, 446.0f}, tr(error.c_str()), 20.0f, kMagenta);
        if (ui.selector({800.0f, 520.0f}, kHalf, "À L'ARRIVÉE", online.hideInvite ? "Ne rien proposer" : "Proposer de publier") != 0) {
            online.hideInvite = !online.hideInvite;
            online.saveSettings();
        }
        // RETOUR toujours possible : il abandonne une connexion en cours,
        // qui pourrait ne jamais aboutir.
        if (ui.button({800.0f, 640.0f}, {400.0f, 40.0f}, "RETOUR", true, kQuiet) || ui.in.back) {
            if (signIn.busy()) signIn.cancel();
            go(accountReturn);
        }
        return;
    }

    if (confirmDelete) {
        ui.text({800.0f, 260.0f}, "Supprimer le compte, le pseudo, le pays et tous les scores en ligne ?", 24.0f, kWhite);
        ui.text({800.0f, 300.0f}, "Les records et fantômes de cet appareil restent.", 20.0f, kDim);
        if (ui.button({590.0f, 400.0f}, {190.0f, 40.0f}, busy == Online::Busy::Delete ? "..." : "SUPPRIMER", busy == Online::Busy::None, kMagenta))
            online.deleteAccount();
        if (ui.button({1010.0f, 400.0f}, {190.0f, 40.0f}, "ANNULER", true, kQuiet) || ui.in.back) confirmDelete = false;
        if (!online.signedIn()) confirmDelete = false;
        if (!online.lastError().empty()) ui.text({800.0f, 480.0f}, tr(online.lastError().c_str()), 20.0f, kMagenta);
        return;
    }

    float y = top;
    if (ui.link({left, y}, kHalf, "PSEUDO", online.player().name.c_str())) {
        std::snprintf(nameDraft, sizeof(nameDraft), "%s", online.player().name.c_str());
        if (window) SDL_StartTextInput(window);
        nameReturn = Screen::Account;
        go(Screen::Name);
        return;
    }
    y += kRow;
    // Pays : facultatif, « Aucun » d'abord, puis les pays dans l'ordre
    // alphabétique de la langue du jeu. Le pays du système est proposé.
    const Country* current = countryByCode(online.player().country);
    const char* countryLabel = current ? countryName(*current) : tr("Aucun");
    if (int d = ui.selector({left, y}, kHalf, "PAYS", countryLabel); d != 0 && busy == Online::Busy::None) {
        const short* order = countryOrder();
        int at = -1; // -1 : aucun
        for (int i = 0; current && i < kCountryCount; i++)
            if (&kCountries[order[i]] == current) at = i;
        if (!current && d > 0) {
            // Premier pas : le pays du système, s'il est connu.
            const Country* guess = countryByCode(systemCountry());
            for (int i = 0; guess && i < kCountryCount; i++)
                if (&kCountries[order[i]] == guess) at = i - 1;
        }
        at = (at + 1 + d + kCountryCount + 1) % (kCountryCount + 1) - 1;
        online.saveProfile(online.player().name, at < 0 ? "" : kCountries[order[at]].code);
    }
    y += kRow;
    if (ui.selector({left, y}, kHalf, "PUBLIER", online.publish ? "Mes courses" : "Rien") != 0) {
        online.publish = !online.publish;
        online.saveSettings();
    }
    float bottom = y + kRow;

    y = top;
    ui.text({right, y + 8.0f}, "CODE DE SUPPRESSION", 22.0f, kDim);
    ui.text({right, y + 48.0f}, online.player().deletionCode.c_str(), 34.0f, kWhite, Align::Center, FontId::Bold);
    ui.text({right, y + 84.0f}, "À saisir sur la page de suppression, sans le jeu", 18.0f, kQuiet);
    y += kRow + 40.0f;
    if (online.queued() > 0) {
        std::snprintf(buf, sizeof(buf), tr("%d course(s) en attente d'envoi"), online.queued());
        ui.text({right, y}, buf, 20.0f, kQuiet);
    }
    if (busy == Online::Busy::Profile) ui.text({800.0f, bottom - 30.0f}, "Enregistrement...", 20.0f, kQuiet);
    else if (!online.lastError().empty()) ui.text({800.0f, bottom - 30.0f}, tr(online.lastError().c_str()), 20.0f, kMagenta);

    if (ui.button({420.0f, bottom + 14.0f}, {180.0f, 40.0f}, "SE DÉCONNECTER", true, kQuiet)) online.signOut();
    if (ui.button({800.0f, bottom + 14.0f}, {180.0f, 40.0f}, "SUPPRIMER", true, kMagenta)) confirmDelete = true;
    if (ui.button({1180.0f, bottom + 14.0f}, {180.0f, 40.0f}, "RETOUR", true, kQuiet) || ui.in.back) go(accountReturn);
}

// --- Classements

std::string App::boardSongHash(int song) {
    if (song < sim::kTrackCount) {
        if (boardHashes[song].empty()) boardHashes[song] = Online::songHash(music::pack(Music::partition(song)));
        return boardHashes[song];
    }
    return Online::songHash(music::pack(sim::song(sim::kCustomTrack)));
}

// Le morceau choisi dans le jeu, tel que le classement le désigne.
SongEntry App::currentSong() {
    SongEntry e;
    if (track < sim::kTrackCount) {
        e.builtin = track;
        e.hash = boardSongHash(track);
        return e;
    }
    e.hash = boardSongHash(sim::kCustomTrack);
    // Le titre que garde le serveur, sinon celui des étiquettes, sinon le
    // nom affiché dans le jeu, qui ne part pas vers le serveur.
    e.title = songs.reference && !songs.referenceTitle.empty() ? songs.referenceTitle
              : !songs.loadedTitle.empty()                     ? songs.loadedTitle
                                                               : sim::trackInfo(sim::kCustomTrack).name;
    e.duration = songs.loadedDuration;
    return e;
}

std::string App::songName(const SongEntry& song) {
    if (song.builtin >= 0) return tr(sim::trackInfo(song.builtin).name);
    if (!song.title.empty()) return song.title;
    char buf[64];
    const int seconds = static_cast<int>(song.duration);
    std::snprintf(buf, sizeof(buf), tr("Morceau sans titre, %d:%02d"), seconds / 60, seconds % 60);
    return buf;
}

// Choix du morceau d'un classement : les morceaux livrés, ceux du joueur, et
// la liste publique de tous les morceaux publiés, avec une recherche.
void App::drawBoardSongs() {
    char buf[160];
    ui.title({800.0f, 80.0f}, "CHOISIR UN MORCEAU", 52.0f);
    static const char* const kTabs[] = {"LIVRÉS", "MES MORCEAUX", "TOUS"};
    auto stopTyping = [&] {
        if (pickTyping && window) SDL_StopTextInput(window);
        pickTyping = false;
    };
    for (int i = 0; i < 3; i++) {
        if (ui.button({430.0f + 370.0f * static_cast<float>(i), 150.0f}, {175.0f, 30.0f}, kTabs[i], true, i == pickTab ? kYellow : kCyan) &&
            i != pickTab) {
            pickTab = i;
            pickPage = 0;
            pickSort = -1;
            stopTyping();
            ui.focus = i;
        }
    }

    // Recherche, dans la liste publique seulement.
    // Encarts empilés, séparés d'un même écart : onglets, recherche, table,
    // pages, retour. `cursor` est le haut du prochain encart.
    constexpr float kGap = 16.0f;
    float cursor = 180.0f + kGap; // sous les onglets
    int rows = 7;
    if (pickTab == 2) {
        if (pickTyping) {
            size_t len = std::strlen(pickSearch);
            const size_t before = len;
            for (const char* p = ui.in.text; *p;) {
                const unsigned char c = static_cast<unsigned char>(*p);
                const int bytes = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
                if ((bytes > 1 || c >= 32) && len + static_cast<size_t>(bytes) < sizeof(pickSearch)) {
                    std::memcpy(pickSearch + len, p, static_cast<size_t>(bytes));
                    len += static_cast<size_t>(bytes);
                    pickSearch[len] = '\0';
                }
                for (int i = 0; i < bytes && *p; i++) p++;
            }
            if (ui.in.backspace && len > 0) {
                do len--;
                while (len > 0 && (static_cast<unsigned char>(pickSearch[len]) & 0xC0) == 0x80);
                pickSearch[len] = '\0';
            }
            if (len != before || ui.in.backspace) {
                pickTypedAt = now;
                pickPage = 0;
            }
        }
        const bool blink = pickTyping && static_cast<int>(now * 2.0) % 2 == 0;
        std::snprintf(buf, sizeof(buf), "%s%s", pickSearch, blink ? "_" : "");
        const bool toggled = ui.link({800.0f, cursor + 40.0f}, 500.0f, "RECHERCHE", buf[0] ? buf : tr("Toucher pour chercher"));
        if (toggled) {
            if (pickTyping) {
                stopTyping();
            } else {
                pickTyping = true;
                if (window) SDL_StartTextInput(window);
            }
        } else if (pickTyping && ui.in.accept) {
            stopTyping(); // Entrée valide la recherche, sauf si elle vient de l'ouvrir
        }
        cursor += 80.0f + kGap;
        rows = 6;
    }

    // Les morceaux de l'onglet.
    static const char* const kSortKeys[] = {"title", "duration", "players", "recent"};
    std::vector<SongEntry> list;
    int total = 0;
    const char* empty = nullptr;
    if (pickTab == 2) {
        // La liste publique vient du serveur, triée et découpée par lui, une
        // page à la fois, après une courte pause dans la frappe.
        const int sort = pickSort < 0 ? 2 : pickSort;
        const bool ascending = pickSort < 0 ? false : pickAscending;
        const std::string key = std::string(pickSearch) + "|" + std::to_string(pickPage) + "|" + kSortKeys[sort] + (ascending ? "+" : "-");
        // Après un échec, une nouvelle tentative toutes les cinq secondes.
        if (online.songList().failed && now - pickSentAt > 5.0) pickRequested.clear();
        if (key != pickRequested && now - pickTypedAt > 0.4) {
            pickRequested = key;
            pickSentAt = now;
            online.requestSongs(pickSearch, kSortKeys[sort], ascending, pickPage * rows, rows);
        }
        const SongList& l = online.songList();
        list = l.songs;
        total = l.total;
        empty = l.loading ? "Chargement..." : l.failed ? "Liste injoignable" : "Aucun morceau trouvé";
    } else {
        if (pickTab == 0) {
            for (int i = 0; i < sim::kTrackCount; i++) {
                SongEntry e;
                e.builtin = i;
                e.hash = boardSongHash(i);
                e.duration = Music::partition(i).duration;
                list.push_back(e);
            }
        } else {
            // Le morceau chargé d'abord, puis ceux publiés ou reconnus.
            if (track == sim::kCustomTrack) list.push_back(currentSong());
            for (const SongEntry& e : online.mySongs())
                if (std::none_of(list.begin(), list.end(), [&](const SongEntry& o) { return o.hash == e.hash; })) list.push_back(e);
            empty = "Vos morceaux publiés apparaîtront ici";
        }
        // Pilotes et dernière course : demandés au serveur à l'ouverture de
        // l'onglet, puis triés ici.
        // Redemandées si la liste change, ou cinq secondes après un échec.
        if (online.statsFailed() && now - pickStatsAt > 5.0) pickStatsTab = -1;
        if (pickStatsTab != pickTab || pickStatsCount != list.size()) {
            pickStatsTab = pickTab;
            pickStatsCount = list.size();
            pickStatsAt = now;
            std::vector<std::string> hashes;
            for (const SongEntry& e : list) hashes.push_back(e.hash);
            online.requestStats(hashes);
        }
        for (SongEntry& e : list) {
            const auto it = online.stats().find(e.hash);
            if (it != online.stats().end()) {
                e.players = it->second.players;
                e.lastRun = it->second.lastRun;
            }
        }
        if (pickSort >= 0) {
            std::stable_sort(list.begin(), list.end(), [&](const SongEntry& a, const SongEntry& b) {
                int c = 0;
                switch (pickSort) {
                case 0: c = SDL_strcasecmp(songName(a).c_str(), songName(b).c_str()); break;
                case 1: c = a.duration < b.duration ? -1 : a.duration > b.duration ? 1 : 0; break;
                case 2: c = a.players - b.players; break;
                default: c = a.lastRun < b.lastRun ? -1 : a.lastRun > b.lastRun ? 1 : 0; break;
                }
                return pickAscending ? c < 0 : c > 0;
            });
        }
        total = static_cast<int>(list.size());
    }
    const int pages = std::max(1, (total + rows - 1) / rows);
    // Liste publique en cours de chargement : son total n'est pas encore
    // connu, la page demandée est gardée.
    if (pickTab != 2 || (!online.songList().loading && !online.songList().failed)) pickPage = std::clamp(pickPage, 0, pages - 1);

    // En-têtes : toucher une colonne trie dessus, la toucher encore inverse
    // le sens. Les noms montent, les nombres et les dates descendent d'abord.
    const float tableLeft = 280.0f, tableRight = 1320.0f;
    const float colDuration = 880.0f, colPlayers = 1010.0f, colLast = 1300.0f;
    const float panelTop = cursor;
    const float headerY = panelTop + 22.0f;
    const float rowTop = panelTop + 70.0f;
    struct Column {
        const char* label;
        vec2 center, half;
        gfx::Align align;
        bool ascendingFirst;
    };
    const Column columns[] = {
        {"MORCEAU", {tableLeft + 150.0f, headerY}, {150.0f, 20.0f}, Align::Left, true},
        {"DURÉE", {colDuration - 55.0f, headerY}, {65.0f, 20.0f}, Align::Right, true},
        {"PILOTES", {colPlayers - 55.0f, headerY}, {65.0f, 20.0f}, Align::Right, false},
        {"DERNIÈRE COURSE", {colLast - 120.0f, headerY}, {130.0f, 20.0f}, Align::Right, false},
    };
    const float tableBottom = rowTop + 56.0f * static_cast<float>(rows - 1) + 34.0f;
    ui.panel({(tableLeft + tableRight) * 0.5f, (panelTop + tableBottom) * 0.5f},
             {(tableRight - tableLeft) * 0.5f + 4.0f, (tableBottom - panelTop) * 0.5f});
    const int shownSort = pickTab == 2 && pickSort < 0 ? 2 : pickSort;
    const bool shownAscending = pickTab == 2 && pickSort < 0 ? false : pickAscending;
    for (int c = 0; c < 4; c++) {
        const int order = shownSort == c ? (shownAscending ? 1 : -1) : 0;
        if (ui.header(columns[c].center, columns[c].half, columns[c].label, columns[c].align, order)) {
            if (shownSort == c) {
                pickAscending = !shownAscending;
            } else {
                pickAscending = columns[c].ascendingFirst;
            }
            pickSort = c;
            pickPage = 0;
        }
    }

    // Lignes, dans un seul cadre avec les en-têtes : la ligne entière choisit
    // le morceau. Des filets légers les séparent.
    const size_t first = pickTab == 2 ? 0 : static_cast<size_t>(pickPage * rows);
    const vec2 rowHalf{(tableRight - tableLeft) * 0.5f - 8.0f, 24.0f};
    const int64_t today = static_cast<int64_t>(std::time(nullptr));
    for (int i = 0; i < rows && first + static_cast<size_t>(i) < list.size(); i++) {
        const SongEntry& e = list[first + static_cast<size_t>(i)];
        const vec2 at{(tableLeft + tableRight) * 0.5f, rowTop + 56.0f * static_cast<float>(i)};
        const bool current = e.hash == boardPick.hash;
        if (i > 0) ui.hud->line({tableLeft + 16.0f, at.y - 28.0f}, {tableRight - 16.0f, at.y - 28.0f}, 1.0f, vec4(0.5f, 0.7f, 1.0f, 0.16f));
        if (ui.row(at, rowHalf)) {
            stopTyping();
            boardPick = e;
            go(Screen::Board);
            return;
        }
        const float base = at.y + 8.0f;
        ui.text({tableLeft + 22.0f, base}, clip(songName(e).c_str(), 30).c_str(), 22.0f, current ? kYellow : kWhite, Align::Left, FontId::Bold);
        if (e.duration > 0.0f) {
            const int seconds = static_cast<int>(e.duration);
            std::snprintf(buf, sizeof(buf), "%d:%02d", seconds / 60, seconds % 60);
            ui.text({colDuration, base}, buf, 20.0f, kDim, Align::Right);
        }
        std::snprintf(buf, sizeof(buf), "%d", e.players);
        ui.text({colPlayers, base}, e.players > 0 ? buf : "-", 20.0f, kDim, Align::Right);
        // Dernière course, en jours.
        const char* last = "-";
        if (e.lastRun > 0 && today > 0) {
            const int64_t days = std::max<int64_t>(0, (today - e.lastRun) / 86400);
            if (days == 0) last = tr("aujourd'hui");
            else if (days == 1) last = tr("hier");
            else {
                std::snprintf(buf, sizeof(buf), tr(days < 60 ? "il y a %d j" : days < 730 ? "il y a %d mois" : "il y a %d ans"),
                              static_cast<int>(days < 60 ? days : days < 730 ? days / 30 : days / 365));
                last = buf;
            }
        }
        ui.text({colLast, base}, last, 20.0f, kDim, Align::Right);
    }
    if (list.empty() && empty) ui.text({800.0f, rowTop + 10.0f}, empty, 22.0f, kQuiet);

    float below = tableBottom + kGap;
    if (pages > 1) {
        std::snprintf(buf, sizeof(buf), "%d / %d", pickPage + 1, pages);
        if (int d = ui.selector({800.0f, below + 40.0f}, 300.0f, "PAGE", buf); d != 0) pickPage = (pickPage + d + pages) % pages;
        below += 80.0f + kGap;
    }
    if (ui.button({800.0f, below + 34.0f}, {300.0f, 34.0f}, "RETOUR", true, kQuiet) || (ui.in.back && !pickTyping)) {
        stopTyping();
        go(Screen::Board);
        return;
    }
    if (ui.in.back && pickTyping) stopTyping();
}

void App::drawBoard() {
    char buf[160];
    ui.title({800.0f, 76.0f}, "CLASSEMENT", 56.0f);
    ui.text({800.0f, 114.0f}, "Comptent les courses solo à trois adversaires aux personnalités variées", 18.0f, kQuiet);
    // Encarts séparés d'un même écart : deux rangées de réglages, la table,
    // les boutons.
    constexpr float kGap = 16.0f;
    const float left = 420.0f, right = 1180.0f, half = 330.0f;
    float y = 136.0f + 40.0f;
    // À l'ouverture : le morceau choisi dans le jeu. La ligne MORCEAU ouvre
    // l'écran de choix, avec la liste de tous les morceaux publiés.
    if (boardPick.hash.empty()) boardPick = currentSong();
    if (ui.link({left, y}, half, "MORCEAU", clip(songName(boardPick).c_str(), 18).c_str())) {
        pickTab = boardPick.builtin >= 0 ? 0 : 1;
        pickPage = 0;
        pickTyping = false;
        go(Screen::BoardSongs);
        ui.focus = pickTab; // le clavier part de l'onglet ouvert
        return;
    }
    static const char* const kLevels[] = {"Facile", "Normale", "Difficile"};
    if (int d = ui.selector({right, y}, half, "DIFFICULTÉ", kLevels[boardDifficulty]); d != 0)
        boardDifficulty = (boardDifficulty + d + 3) % 3;
    y += 80.0f + kGap;
    if (int d = ui.selector({left, y}, half, "VAISSEAU", boardShip < 0 ? tr("Tous") : sim::shipStats(boardShip).name); d != 0)
        boardShip = (boardShip + 1 + d + sim::kShipCount + 1) % (sim::kShipCount + 1) - 1;
    // Zones : le monde, les continents, puis le pays du joueur s'il en a un.
    const Country* mine = online.signedIn() ? countryByCode(online.player().country) : nullptr;
    const int zoneCount = 1 + kContinentCount + (mine ? 1 : 0);
    boardZone = std::clamp(boardZone, 0, zoneCount - 1);
    const char* zoneName = boardZone == 0 ? tr("Monde") : boardZone <= kContinentCount ? tr(kContinents[boardZone - 1].label) : countryName(*mine);
    if (int d = ui.selector({right, y}, half, "ZONE", zoneName); d != 0) boardZone = (boardZone + d + zoneCount) % zoneCount;

    BoardQuery q;
    q.song = boardPick.hash;
    q.difficulty = boardDifficulty;
    q.ship = boardShip;
    if (boardZone > 0 && boardZone <= kContinentCount) q.continent = kContinents[boardZone - 1].code;
    else if (boardZone > kContinentCount && mine) q.country = mine->code;
    // Un autre classement : il s'ouvre sur la page du joueur, s'il y figure.
    BoardQuery previous = boardQuery;
    previous.offset = 0;
    if (!boardRequested || !(q == previous)) {
        boardPage = 0;
        boardFindMe = true;
    }
    const BoardView& b = online.board();
    if (boardFindMe && boardRequested && q == previous && !b.loading) {
        boardFindMe = false;
        if (!b.failed && b.hasMe) boardPage = (b.me.position - 1) / 10;
    }
    q.offset = boardPage * 10;
    // Un classement en échec (réseau, trop de demandes) est redemandé toutes
    // les cinq secondes.
    const bool retry = b.failed && b.retry && now - boardSentAt > 5.0;
    if (!boardRequested || !(q == boardQuery) || retry) {
        boardQuery = q;
        boardRequested = true;
        boardSentAt = now;
        online.requestBoard(q);
    }

    // Tableau : place, pseudo, pays, vaisseau, score, temps. Un seul cadre,
    // aligné sur les réglages, des filets entre les lignes ; la place du
    // joueur, hors de la page affichée, vient en onzième ligne.
    const float tableLeft = left - half, tableRight = right + half;
    const float panelTop = y + 40.0f + kGap;
    const float headerY = panelTop + 22.0f;
    const float rowTop = panelTop + 64.0f, line = 36.0f;
    constexpr int kRows = 11;
    const float panelBottom = rowTop + line * (kRows - 1) + 26.0f;
    ui.panel({800.0f, (panelTop + panelBottom) * 0.5f}, {(tableRight - tableLeft) * 0.5f, (panelBottom - panelTop) * 0.5f});
    const float colPos = tableLeft + 90.0f, colName = tableLeft + 120.0f, colCountry = tableLeft + 690.0f, colShip = tableLeft + 840.0f;
    const float colScore = tableRight - 200.0f, colTime = tableRight - 30.0f;
    const vec4 headerColor{1.0f, 1.0f, 1.0f, 0.55f}; // comme les en-têtes de la table des morceaux
    ui.text({colName, headerY + 7.0f}, "PILOTE", 19.0f, headerColor, Align::Left, FontId::Bold);
    ui.text({colCountry, headerY + 7.0f}, "PAYS", 19.0f, headerColor, Align::Left, FontId::Bold);
    ui.text({colShip, headerY + 7.0f}, "VAISSEAU", 19.0f, headerColor, Align::Left, FontId::Bold);
    ui.text({colScore, headerY + 7.0f}, "SCORE", 19.0f, headerColor, Align::Right, FontId::Bold);
    ui.text({colTime, headerY + 7.0f}, "TEMPS", 19.0f, headerColor, Align::Right, FontId::Bold);
    auto row = [&](float ry, const OnlineEntry& e, bool me) {
        const vec4 color = me ? kYellow : kWhite;
        if (me) ui.hud->roundRect({800.0f, ry - 8.0f}, {(tableRight - tableLeft) * 0.5f - 10.0f, 16.0f}, 8.0f, vec4(1.0f, 0.8f, 0.25f, 0.10f), vec4(0.0f), 0.0f);
        std::snprintf(buf, sizeof(buf), "%d", e.position);
        ui.text({colPos, ry}, buf, 22.0f, color, Align::Right, FontId::Bold);
        ui.text({colName, ry}, clip(e.name.c_str(), 20).c_str(), 22.0f, color, Align::Left, FontId::Bold);
        ui.text({colCountry, ry}, e.country.c_str(), 20.0f, kDim, Align::Left);
        ui.text({colShip, ry}, sim::shipStats(std::clamp(e.ship, 0, sim::kShipCount - 1)).name, 20.0f, kDim, Align::Left);
        std::snprintf(buf, sizeof(buf), "%d", e.score);
        ui.text({colScore, ry}, buf, 22.0f, color, Align::Right, FontId::Bold);
        formatTime(buf, sizeof(buf), e.time);
        ui.text({colTime, ry}, buf, 20.0f, kDim, Align::Right);
    };
    auto rule = [&](float ry, float alpha) {
        ui.hud->line({tableLeft + 16.0f, ry}, {tableRight - 16.0f, ry}, 1.0f, vec4(0.5f, 0.7f, 1.0f, alpha));
    };
    if (b.loading) {
        ui.text({800.0f, rowTop + 2.0f * line}, "Chargement...", 24.0f, kQuiet);
    } else if (b.failed) {
        ui.text({800.0f, rowTop + 2.0f * line}, "Classement injoignable", 24.0f, kMagenta);
    } else if (b.entries.empty()) {
        ui.text({800.0f, rowTop + 2.0f * line}, "Personne encore : à vous de jouer", 24.0f, kQuiet);
    }
    bool meShown = false;
    float ry = rowTop;
    for (size_t i = 0; i < b.entries.size() && i < 10; i++) {
        const bool me = b.hasMe && b.entries[i].position == b.me.position;
        meShown = meShown || me;
        if (i > 0) rule(ry - line * 0.5f - 8.0f, 0.16f);
        row(ry, b.entries[i], me);
        ry += line;
    }
    if (b.hasMe && !meShown) {
        // Sa propre place, sous un filet plus marqué : elle ne suit pas la dixième.
        const float meY = rowTop + line * (kRows - 1);
        rule(meY - line * 0.5f - 8.0f, 0.4f);
        row(meY, b.me, true);
    }

    // Rangée du bas : Y FIGURER sans compte, les pages s'il y en a plusieurs,
    // RETOUR. Les éléments se répartissent sur la largeur de la table.
    const float buttonY = panelBottom + kGap + 40.0f;
    const int pages = std::max(1, (b.total + 9) / 10);
    // Le classement a pu rétrécir : la page reste dans ses bornes.
    if (!b.loading && !b.failed && boardPage > pages - 1) boardPage = pages - 1;
    const bool paged = pages > 1 && !b.failed;
    const bool invite = !online.signedIn();
    const float edgeLeft = tableLeft + 190.0f, edgeRight = tableRight - 190.0f;
    if (invite && ui.button({paged ? edgeLeft : 590.0f, buttonY}, {190.0f, 38.0f}, "Y FIGURER", true, kCyan)) {
        accountReturn = Screen::Board;
        go(Screen::Account);
        return;
    }
    if (paged) {
        std::snprintf(buf, sizeof(buf), "%d / %d", boardPage + 1, pages);
        if (int d = ui.selector({800.0f, buttonY}, 290.0f, "PAGE", buf); d != 0) {
            boardPage = (boardPage + d + pages) % pages;
            boardFindMe = false;
        }
    }
    const float backX = paged ? edgeRight : invite ? 1010.0f : 800.0f;
    if (ui.button({backX, buttonY}, {190.0f, 38.0f}, "RETOUR", true, kQuiet) || ui.in.back) go(Screen::Main);
}

// --- Écran d'arrivée

void App::drawArrivalOnline() {
    if (lastRun.journal.empty()) return;
    char buf[128];
    const vec2 at{800.0f, 668.0f};
    if (online.signedIn() && lastRun.sent) {
        const SubmitStatus& s = online.lastSubmit();
        switch (s.state) {
        case SubmitStatus::Pending: ui.text(at, "Envoi au classement en ligne...", 20.0f, kQuiet); break;
        case SubmitStatus::Done:
            if (!s.best) {
                ui.text(at, "Votre record en ligne tient toujours", 20.0f, kQuiet);
            } else if (s.position > 0) {
                std::snprintf(buf, sizeof(buf), tr(s.best ? "Nouveau record en ligne : %de mondial" : "Classement en ligne : %de mondial"),
                              s.position);
                ui.text(at, buf, 22.0f, s.best ? kYellow : kQuiet);
            }
            break;
        case SubmitStatus::Unranked: ui.text(at, "Course hors classement en ligne", 20.0f, kQuiet); break;
        case SubmitStatus::Rejected: ui.text(at, "Course refusée par le classement", 20.0f, kMagenta); break;
        case SubmitStatus::Reference:
            ui.text(at, "Ce morceau a une partition de référence : la prochaine course la prendra", 20.0f, kQuiet);
            break;
        default: break;
        }
        return;
    }
    if (online.signedIn() || !online.hideInvite) {
        // Une ligne discrète, jamais une fenêtre : le joueur peut l'ignorer.
        if (ui.button(at, {190.0f, 26.0f}, "PUBLIER CE SCORE EN LIGNE", true, kQuiet)) {
            if (online.signedIn()) {
                publishLastRun();
            } else {
                // Connexion depuis l'écran COMPTE ; la course part ensuite.
                publishAfterSignIn = true;
                accountReturn = Screen::Race;
                go(Screen::Account);
            }
        }
    }
}

} // namespace game
