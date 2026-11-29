#pragma once

#include "sim/content.h"
#include "sim/session.h"

#include <array>
#include <cstdint>
#include <vector>

namespace sim {

// Version des règles de la course : à augmenter dès qu'un changement de la
// simulation, de la génération des pistes ou du score change l'issue d'une
// course. Le classement en ligne tient un tableau par version : un score n'est
// comparé qu'à ceux faits sous les mêmes règles.
constexpr int kRulesVersion = 1;

// Journal d'une course solo : tout ce qu'il faut pour la rejouer à
// l'identique, la simulation étant déterministe. Le serveur du classement
// rejoue ainsi chaque course envoyée et recalcule son score.
struct Replay {
    int rules = kRulesVersion;
    std::array<uint8_t, 32> partition{}; // SHA-256 de la partition empaquetée
    RaceConfig config;
    int localIndex = 0;
    std::vector<Input> inputs; // commandes du joueur, une par pas

    // Commande arrondie telle que le journal la garde : direction au 1/127.
    // Le jeu applique la commande arrondie, pour que la course rejouée soit
    // exactement celle qui a été courue.
    static Input quantize(const Input& in);

    std::vector<uint8_t> encode() const;
    bool decode(const uint8_t* data, size_t size);
};

} // namespace sim
