#pragma once

namespace tc4 {
// The area index is zero only for the prologue. The silo has a second
// playable phase before its results. Do not select by section alone.
constexpr bool resultsAudio(unsigned stage, unsigned area, unsigned phase, unsigned section)
{
    if (stage == 3 && area == 3)
        return phase == 2 && section == 37;
    if (phase != 1)
        return false;
    switch (stage)
    {
    case 1: return (area == 0 && section == 5) || (area == 1 && section == 9) ||
                   (area == 2 && section == 12) || (area == 3 && section == 15);
    case 2: return (area == 1 && section == 19) || (area == 2 && section == 21) ||
                   (area == 3 && section == 24);
    case 3: return (area == 1 && section == 29) || (area == 2 && section == 32);
    default: return false;
    }
}
}
