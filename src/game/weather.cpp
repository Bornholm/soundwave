#include "game/weather.h"

#include <algorithm>
#include <cmath>

namespace game {

namespace {

uint32_t mix(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

float unit(uint32_t x) { return static_cast<float>(mix(x) >> 8) / 16777216.0f; }

// Réglages de chaque sorte de particules.
struct ParticleLook {
    glm::vec3 velocity; // m/s
    float box;          // côté du cube, en mètres
    glm::vec3 color;
    float width; // mètres
    int count;
    float exposure; // longueur des traînées : vitesse relative × exposition
    // Part de la vitesse de la caméra dans l'orientation des traînées : 1 pour
    // des traînées qui filent vers l'arrière, moins pour qu'elles gardent le
    // sens de leur propre mouvement, comme la pluie qui tombe.
    float follow = 1.0f;
};

ParticleLook lookOf(Particles p) {
    switch (p) {
    case Particles::Rain: return {{2.0f, -60.0f, 0.0f}, 110.0f, {0.32f, 0.40f, 0.75f}, 0.035f, 2200, 1.0f / 30.0f, 0.12f};
    case Particles::Dust: return {{7.0f, 0.6f, 2.0f}, 120.0f, {0.40f, 0.26f, 0.14f}, 0.10f, 1400, 1.0f / 400.0f};
    case Particles::Stars: return {{0.0f, 0.0f, 0.0f}, 200.0f, {0.28f, 0.32f, 0.36f}, 0.05f, 1200, 1.0f / 70.0f};
    case Particles::Ash: return {{1.2f, -3.5f, 0.6f}, 100.0f, {0.30f, 0.27f, 0.28f}, 0.13f, 1600, 1.0f / 400.0f};
    case Particles::Embers: return {{0.8f, 7.0f, 0.3f}, 100.0f, {1.30f, 0.55f, 0.10f}, 0.08f, 800, 1.0f / 70.0f};
    case Particles::Sparks: return {{0.5f, -22.0f, 0.0f}, 90.0f, {1.10f, 0.88f, 0.38f}, 0.045f, 700, 1.0f / 70.0f};
    case Particles::Snow: return {{0.4f, -1.5f, 0.3f}, 100.0f, {0.24f, 0.45f, 0.36f}, 0.14f, 1600, 1.0f / 500.0f};
    case Particles::Bubbles: return {{0.0f, 6.0f, 0.0f}, 100.0f, {0.35f, 0.55f, 0.62f}, 0.20f, 900, 1.0f / 500.0f};
    case Particles::Flakes: return {{0.8f, -4.0f, 0.4f}, 100.0f, {0.40f, 0.48f, 0.65f}, 0.13f, 1600, 1.0f / 400.0f};
    default: return {{0.0f, 0.0f, 0.0f}, 100.0f, {0.0f, 0.0f, 0.0f}, 0.0f, 0, 0.0f};
    }
}

} // namespace

WeatherStyle weatherFor(int theme, uint32_t seed) {
    // Deux variantes par thème, dans l'ordre des thèmes livrés.
    static const WeatherStyle kStyles[gfx::kThemeCount][2] = {
        {{Particles::Rain, true, 0.0f}, {Particles::None, false, 1.0f}},       // Néon City : orage, ou aurore
        {{Particles::Dust, false, 0.0f}, {Particles::Dust, true, 0.0f}},       // Canyon Solaire : vent de sable, orage sec
        {{Particles::Stars, false, 0.45f}, {Particles::Stars, false, 0.0f}},    // Station : poussière d'étoiles
        {{Particles::Ash, true, 0.0f}, {Particles::Embers, false, 0.0f}},      // Fonderie : cendres et orage, ou braises
        {{Particles::Sparks, false, 0.0f}, {Particles::Ash, true, 0.0f}},      // Chaîne de montage : étincelles, ou cendres
        {{Particles::Embers, false, 0.0f}, {Particles::Embers, true, 0.0f}},   // Haut fourneau : braises
        {{Particles::Snow, false, 0.0f}, {Particles::Bubbles, false, 0.0f}},   // La Fosse : neige marine, ou bulles
        {{Particles::Bubbles, false, 0.8f}, {Particles::Snow, false, 0.8f}},   // Méduses : sous une aurore
        {{Particles::Snow, false, 0.0f}, {Particles::Bubbles, false, 0.0f}},   // Léviathan
        {{Particles::Rain, true, 0.0f}, {Particles::None, false, 0.7f}},       // Océan de nuit : grain, ou aurore
        {{Particles::Flakes, false, 0.0f}, {Particles::Stars, false, 0.0f}},   // Forêt de cristal : neige, ou poussière
    };
    const int t = std::clamp(theme, 0, gfx::kThemeCount - 1);
    return kStyles[t][mix(seed * 2654435761u + 17u) & 1u];
}

void Weather::reset(const WeatherStyle& s) {
    style = s;
    level = 0.6f;
    flash = 0.0f;
    lastTime = -1.0f;
    lastStrike = -10.0f;
    restrike = -1.0f;
    strikes = 0;
}

void Weather::strike(float songTime, float heading) {
    strikes++;
    flash = 1.0f;
    lastStrike = songTime;
    restrike = songTime + 0.10f + 0.08f * unit(static_cast<uint32_t>(strikes) * 31u);
    // Devant la caméra, un peu à gauche ou à droite.
    azimuth = heading + (unit(static_cast<uint32_t>(strikes) * 7u + 3u) - 0.5f) * 1.3f;
    shape = unit(static_cast<uint32_t>(strikes) * 13u + 5u) * 50.0f;
}

void Weather::update(float dt, float songTime, float energy, bool playing, const std::vector<float>& drops,
                     const std::vector<float>& downbeats, float heading) {
    const float target = playing ? 0.35f + 0.9f * std::clamp(energy, 0.0f, 1.0f) : 0.6f;
    level += (target - level) * (1.0f - std::exp(-dt * 2.0f));
    flash *= std::exp(-dt * 5.0f);
    if (restrike >= 0.0f && songTime >= restrike) {
        flash = std::max(flash, 0.75f);
        restrike = -1.0f;
    }
    if (style.lightning && playing && lastTime >= 0.0f && songTime > lastTime && songTime - lastTime < 0.5f) {
        auto crossed = [&](float t) { return t > lastTime && t <= songTime; };
        bool now = false;
        for (float d : drops) now = now || crossed(d);
        // Sur un premier temps de mesure sur cinq environ, quand le morceau
        // est fort, et pas plus d'un toutes les trois secondes.
        if (!now && energy > 0.55f && songTime - lastStrike > 3.0f) {
            for (size_t i = 0; i < downbeats.size(); i++)
                if (crossed(downbeats[i]) && unit(static_cast<uint32_t>(i) * 97u + 11u) < 0.22f) now = true;
        }
        if (now) strike(songTime, heading);
    }
    lastTime = playing ? songTime : -1.0f;
}

void Weather::fill(gfx::FrameParams& out, bool light) const {
    const ParticleLook look = lookOf(style.particles);
    out.weather.count = light ? look.count / 2 : look.count;
    out.weather.velocity = look.velocity;
    out.weather.box = look.box;
    out.weather.color = look.color * level;
    out.weather.width = look.width;
    out.weather.exposure = look.exposure;
    out.camVelocity *= look.follow;
    out.skyFx = glm::vec4(style.aurora * (0.5f + 0.5f * level), flash, azimuth, shape);
}

} // namespace game
