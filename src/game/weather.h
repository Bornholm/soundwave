#pragma once

#include "gfx/renderer.h"

#include <cstdint>
#include <vector>

namespace game {

// Particules qui remplissent l'air autour du vaisseau.
enum class Particles : uint8_t { None, Rain, Dust, Stars, Ash, Embers, Sparks, Snow, Bubbles, Flakes };

// Météo d'une course : ses particules, ses éclairs et son aurore. Chaque
// thème a deux variantes, et le morceau choisit l'une d'elles.
struct WeatherStyle {
    Particles particles = Particles::None;
    bool lightning = false; // éclairs sur les grands moments et les temps forts
    float aurora = 0.0f;    // force de l'aurore, 0 pour aucune
};

// Variante du thème pour ce morceau : la même graine donne toujours la même.
WeatherStyle weatherFor(int theme, uint32_t seed);

// Météo pendant la course : l'intensité suit l'énergie de la musique, les
// éclairs tombent sur les grands moments et sur certains temps forts.
struct Weather {
    WeatherStyle style;

    void reset(const WeatherStyle& s);
    // songTime : instant du morceau ; energy : énergie du morceau à cet instant,
    // de 0 à 1 ; drops et downbeats : instants des grands moments et des
    // premiers temps de mesure ; heading : direction de la caméra, en radians.
    void update(float dt, float songTime, float energy, bool playing, const std::vector<float>& drops,
                const std::vector<float>& downbeats, float heading);
    // Remplit la météo et les effets du ciel d'une image. light : qualité basse.
    void fill(gfx::FrameParams& out, bool light) const;

  private:
    float level = 0.6f; // intensité lissée
    float flash = 0.0f;
    float azimuth = 0.0f;
    float shape = 0.0f;
    float lastTime = -1.0f;   // instant du morceau à l'image précédente
    float lastStrike = -10.0f;
    float restrike = -1.0f;   // instant du second coup de l'éclair en cours
    int strikes = 0;

    void strike(float songTime, float heading);
};

} // namespace game
