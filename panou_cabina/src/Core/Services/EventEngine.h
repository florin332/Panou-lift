#ifndef EVENT_ENGINE_H
#define EVENT_ENGINE_H

#include "SharedPanel.h"

// Motorul de evenimente audio (numai Core 0): Alarma/Overload fixe + cele 10 reguli.
// Prioritate: Alarma -> Overload -> Stop pur -> alte reguli (coada dupa ID).
namespace EventEngine
{
    void update(const SharedPanel &state);
    // Dupa salvarea regulilor: reseteaza starea si coada, recalculeaza sloturile mapate.
    void reload();
}

#endif
