#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// Empreinte acoustique d'un morceau (Chromaprint) : elle reconnaît un même
// morceau quels que soient son encodage, son volume ou un léger décalage, et
// distingue deux morceaux différents. Le serveur du classement s'en sert pour
// donner à tous les joueurs d'un même morceau la même partition de référence.
namespace music {

// Durée prise en compte, depuis le début du morceau, comme AcoustID.
constexpr float kFingerprintSeconds = 120.0f;

// Empreinte brute : un entier de 32 bits pour environ 0,124 s de son. Vide si
// le son est trop court.
std::vector<uint32_t> fingerprint(const float* mono, size_t count, int sampleRate);

// Part des bits qui diffèrent entre deux empreintes, au meilleur décalage
// (jusqu'à environ 10 s). Autour de 0,05 pour un même morceau, de 0,4 à 0,5
// pour deux morceaux différents. 1 si elles ne se recouvrent pas assez.
float fingerprintDistance(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b);

} // namespace music
