#pragma once

#include "game/score.h"
#include "sim/track.h"
#include "sim/world.h"

namespace game {

// Relevé du score sur un pas de simulation : chocs encaissés, bonus ramassés,
// tenue du tempo. La course et le vérificateur du serveur l'appliquent pas à
// pas de la même façon, pour retrouver le même score au point près.
inline void tallyTick(ScoreTally& tally, const sim::World& before, const sim::World& world, const sim::Track& track,
                      int local) {
    const sim::Vehicle& was = before.vehicles[local];
    const sim::Vehicle& now = world.vehicles[local];
    if (now.finished) return;
    if (now.stunTime > was.stunTime + 0.05f) tally.hits++;
    if (was.item == sim::Item::None && now.item != sim::Item::None) tally.pickups++;
    if (world.countdown <= 0.0f) tally.step(sim::kFixedDt, sim::gapOf(world, track, now), now.scraping);
}

} // namespace game
