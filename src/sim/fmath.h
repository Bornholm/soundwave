#pragma once

#include <cmath>

namespace sim {

// Sinus et cosinus calculés par les seules opérations de base, exactes au
// sens de la norme IEEE : ils rendent le même résultat au bit près sur toutes
// les plateformes, ce que ne garantissent pas ceux de la bibliothèque
// mathématique. La simulation s'en sert pour que le serveur puisse rejouer
// une course faite sur un téléphone. Précision : mieux que 1e-9 en double.
inline double detSin(double x) {
    constexpr double kTwoPi = 6.283185307179586476925, kPi = 3.141592653589793238463, kHalfPi = 1.570796326794896619231;
    x -= kTwoPi * std::nearbyint(x / kTwoPi);
    if (x > kHalfPi) x = kPi - x;
    else if (x < -kHalfPi) x = -kPi - x;
    const double x2 = x * x;
    return x * (1.0 + x2 * (-1.0 / 6.0 + x2 * (1.0 / 120.0 + x2 * (-1.0 / 5040.0 + x2 * (1.0 / 362880.0 +
           x2 * (-1.0 / 39916800.0 + x2 * (1.0 / 6227020800.0 + x2 * (-1.0 / 1307674368000.0))))))));
}

inline double detCos(double x) { return detSin(x + 1.570796326794896619231); }

inline float detSin(float x) { return static_cast<float>(detSin(static_cast<double>(x))); }
inline float detCos(float x) { return static_cast<float>(detCos(static_cast<double>(x))); }

} // namespace sim
