#pragma once

namespace game {

// Un pays, désigné par son code ISO 3166-1 et nommé dans les langues du jeu.
struct Country {
    const char* code;
    const char* fr;
    const char* en;
    const char* es;
};

// Pays rangés par code, puis leur ordre alphabétique dans chaque langue.
extern const Country kCountries[];
extern const int kCountryCount;
extern const short kCountryOrderFr[];
extern const short kCountryOrderEn[];
extern const short kCountryOrderEs[];

} // namespace game
