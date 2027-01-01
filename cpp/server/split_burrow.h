#pragma once
#include "shared/game/components.h"
namespace flix {
// Late splits can finish equipping after the next dive expires. Bound the handoff to two renewals.
struct SplitBurrowRenewal { Entity other; double deadline; int remaining = 2; };
}
FLIX_COMPONENT(flix::SplitBurrowRenewal);
