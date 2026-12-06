#ifndef EVENT_RULES_H
#define EVENT_RULES_H

#include "Settings.h"

#include <cstddef>
#include <cstdint>

// Regulile audio pe evenimente, persistate in LittleFS (rules.dat, scriere atomica).
// Accesate numai de pe Core 0.
namespace EventRules
{
    constexpr uint8_t RULE_COUNT = 10;
    constexpr uint8_t MAX_TRIGGERS = 3;
    constexpr uint8_t MAX_DELAY_SECONDS = 120;
    constexpr uint8_t MAX_FLOOR = 17;
    constexpr uint8_t DEFAULT_OVERLOAD_REPEAT_SECONDS = 5;
    // Evenimente hardware fixe; pentru ele se schimba doar sunetul din slot.
    constexpr uint8_t ALARM_SLOT = 1;
    constexpr uint8_t OVERLOAD_SLOT = 2;
    constexpr uint8_t FIRST_RULE_SLOT = 3;
    constexpr uint8_t RINGBACK_SLOT = 4;

    enum class Operator : uint8_t { None, And, Or };

    struct Trigger {
        Settings::AudioEvent type;
        uint8_t param;          // etaj 0..17 pentru Position/Destination, altfel 0
        uint8_t delaySeconds;   // 0..120
    };

    struct Rule {
        uint8_t enabled;
        Operator op;            // None pentru un singur trigger; And/Or obligatoriu pentru 2-3
        uint8_t slot;           // 03, 05..10 (01/02/04 rezervate)
        uint8_t triggerCount;   // 1..3
        Trigger triggers[MAX_TRIGGERS];
    };

    struct Config {
        Rule rules[RULE_COUNT];
        uint8_t overloadRepeatSeconds;  // 0 = fara repetare
    };

    // Incarca rules.dat; la lipsa/CRC invalid/versiune diferita scrie valorile implicite.
    void init(bool littleFsReady);
    const Config &config();
    void defaults(Config &out);
    bool isValid(const Config &candidate);
    // Valideaza si salveaza lotul complet (rules.tmp + rename). false = nimic schimbat.
    bool save(const Config &candidate);
    // Sloturile Alarma/Overload/Ringback + sloturile regulilor active (bit = slot).
    uint16_t usedSlotMask();
    // Regula cu un singur trigger Stop (are fallback hardcodat).
    bool isPureStop(const Rule &rule);
    size_t toJson(char *out, size_t capacity);
}

#endif
