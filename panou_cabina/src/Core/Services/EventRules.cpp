#include "EventRules.h"
#include "AudioStorageService.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <cstdio>
#include <cstring>

namespace EventRules
{
    namespace
    {
        constexpr uint32_t RULES_MAGIC = 0x52554C45UL;  // "RULE"
        // v3: slotul 04 este rezervat ringback-ului.
        constexpr uint16_t RULES_VERSION = 3;
        constexpr const char *RULES_PATH = "rules.dat";
        constexpr const char *RULES_TEMP_PATH = "rules.tmp";
        // DOAR PENTRU TEST pas 3: 1 = scrie o configuratie exemplu, 2 = corupe rules.dat la boot. Trebuie 0.
        constexpr uint8_t TEST_RULES_MODE = 0;

        struct RulesFile {
            uint32_t magic;
            uint16_t version;
            uint16_t size;
            Config config;
            uint32_t crc32;
        };

        Config sConfig = {};
        bool sLittleFsReady = false;

        uint32_t crc32(const uint8_t *data, size_t length)
        {
            uint32_t crc = 0xFFFFFFFFUL;
            for (size_t index = 0; index < length; index++) {
                crc ^= data[index];
                for (uint8_t bit = 0; bit < 8; bit++) {
                    crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
                }
            }
            return ~crc;
        }

        uint32_t fileCrc(const RulesFile &file)
        {
            return crc32(reinterpret_cast<const uint8_t *>(&file), offsetof(RulesFile, crc32));
        }

        bool triggerIsValid(const Trigger &trigger)
        {
            switch (trigger.type) {
                case Settings::AudioEvent::Stop:
                case Settings::AudioEvent::Up:
                case Settings::AudioEvent::Down:
                case Settings::AudioEvent::Occupied:
                case Settings::AudioEvent::Released:
                case Settings::AudioEvent::Position:
                case Settings::AudioEvent::Destination:
                    break;
                default:
                    return false;
            }
            if (trigger.delaySeconds > MAX_DELAY_SECONDS) return false;
            const bool hasFloor = trigger.type == Settings::AudioEvent::Position ||
                                  trigger.type == Settings::AudioEvent::Destination;
            return hasFloor ? trigger.param <= MAX_FLOOR : trigger.param == 0;
        }

        bool ruleIsValid(const Rule &rule)
        {
            if (rule.enabled > 1 || rule.slot < FIRST_RULE_SLOT || rule.slot == RINGBACK_SLOT ||
                rule.slot > AudioStorageService::SLOT_COUNT ||
                rule.triggerCount < 1 || rule.triggerCount > MAX_TRIGGERS) {
                return false;
            }
            if (rule.triggerCount == 1 ? rule.op != Operator::None
                                       : (rule.op != Operator::And && rule.op != Operator::Or)) {
                return false;
            }
            for (uint8_t index = 0; index < MAX_TRIGGERS; index++) {
                const Trigger &trigger = rule.triggers[index];
                if (index < rule.triggerCount) {
                    if (!triggerIsValid(trigger)) return false;
                } else if (trigger.type != Settings::AudioEvent::None || trigger.param != 0 ||
                           trigger.delaySeconds != 0) {
                    return false;
                }
            }
            return true;
        }

        bool writeFile(const Config &candidate)
        {
            if (!sLittleFsReady) return false;
            RulesFile file = {};
            file.magic = RULES_MAGIC;
            file.version = RULES_VERSION;
            file.size = sizeof(RulesFile);
            file.config = candidate;
            file.crc32 = fileCrc(file);

            File out = LittleFS.open(RULES_TEMP_PATH, "w");
            if (!out) return false;
            const size_t written = out.write(reinterpret_cast<const uint8_t *>(&file), sizeof(file));
            out.flush();
            out.close();
            if (written != sizeof(file)) {
                LittleFS.remove(RULES_TEMP_PATH);
                return false;
            }
            return LittleFS.rename(RULES_TEMP_PATH, RULES_PATH);
        }

        bool readFile(Config &out, bool &migrated)
        {
            migrated = false;
            File in = LittleFS.open(RULES_PATH, "r");
            if (!in) return false;
            RulesFile file = {};
            const bool complete = in.size() == sizeof(file) &&
                in.read(reinterpret_cast<uint8_t *>(&file), sizeof(file)) == static_cast<int>(sizeof(file));
            in.close();
            if (!complete || file.magic != RULES_MAGIC || file.size != sizeof(RulesFile) ||
                fileCrc(file) != file.crc32) return false;

            if (file.version == 2) {
                out = file.config;
                migrated = true;
                for (Rule &rule : out.rules) {
                    if (rule.slot == RINGBACK_SLOT) {
                        rule.enabled = 0;
                        rule.slot = FIRST_RULE_SLOT;
                    }
                }
            } else if (file.version == RULES_VERSION) {
                out = file.config;
            } else {
                return false;
            }
            return isValid(out);
        }

        void applyTestMode()
        {
            if (TEST_RULES_MODE == 2) {
                File file = LittleFS.open(RULES_PATH, "r+");
                if (file) {
                    file.seek(10);
                    const uint8_t garbage = 0xA5;
                    file.write(&garbage, 1);
                    file.close();
                }
            }
        }

        void applyTestSample()
        {
            if (TEST_RULES_MODE != 1) return;
            Config sample = sConfig;
            Rule &rule = sample.rules[3];
            rule = {};
            rule.enabled = 1;
            rule.op = Operator::Or;
            rule.slot = 7;
            rule.triggerCount = 2;
            rule.triggers[0] = { Settings::AudioEvent::Position, 5, 3 };
            rule.triggers[1] = { Settings::AudioEvent::Destination, 2, 0 };
            sample.overloadRepeatSeconds = 10;
            if (memcmp(&sample, &sConfig, sizeof(sample)) != 0) save(sample);
        }

        const char *eventName(Settings::AudioEvent event)
        {
            static const char *const names[] = {
                "none", "stop", "up", "down", "occupied", "released",
                "position", "alarm", "destination", "overload"
            };
            const uint8_t index = static_cast<uint8_t>(event);
            return index < sizeof(names) / sizeof(names[0]) ? names[index] : "none";
        }

        const char *operatorName(Operator op)
        {
            return op == Operator::And ? "and" : (op == Operator::Or ? "or" : "none");
        }
    }

    void defaults(Config &out)
    {
        out = {};
        for (Rule &rule : out.rules) {
            rule.slot = FIRST_RULE_SLOT;
            rule.triggerCount = 1;
            rule.op = Operator::None;
            rule.triggers[0].type = Settings::AudioEvent::Stop;
        }
        out.rules[0].enabled = 1;
        out.overloadRepeatSeconds = DEFAULT_OVERLOAD_REPEAT_SECONDS;
    }

    bool isValid(const Config &candidate)
    {
        if (candidate.overloadRepeatSeconds > MAX_DELAY_SECONDS) return false;
        for (const Rule &rule : candidate.rules) {
            if (!ruleIsValid(rule)) return false;
        }
        return true;
    }

    void init(bool littleFsReady)
    {
        sLittleFsReady = littleFsReady;
        defaults(sConfig);
        if (!sLittleFsReady) return;
        if (LittleFS.exists(RULES_TEMP_PATH)) LittleFS.remove(RULES_TEMP_PATH);
        applyTestMode();
        Config loaded = {};
        bool migrated = false;
        if (readFile(loaded, migrated)) {
            sConfig = loaded;
            if (migrated) writeFile(sConfig);
        } else {
            writeFile(sConfig);
        }
        applyTestSample();
    }

    const Config &config()
    {
        return sConfig;
    }

    bool save(const Config &candidate)
    {
        if (!isValid(candidate) || !writeFile(candidate)) return false;
        sConfig = candidate;
        return true;
    }

    uint16_t usedSlotMask()
    {
        uint16_t mask = static_cast<uint16_t>((1U << ALARM_SLOT) | (1U << OVERLOAD_SLOT) |
                              (1U << RINGBACK_SLOT));
        for (const Rule &rule : sConfig.rules) {
            if (rule.enabled == 1) mask = static_cast<uint16_t>(mask | (1U << rule.slot));
        }
        return mask;
    }

    bool isPureStop(const Rule &rule)
    {
        return rule.triggerCount == 1 && rule.triggers[0].type == Settings::AudioEvent::Stop;
    }

    size_t toJson(char *out, size_t capacity)
    {
        size_t used = static_cast<size_t>(snprintf(out, capacity,
            "{\"alarmSlot\":%u,\"overloadSlot\":%u,\"overloadRepeat\":%u,\"rules\":[",
            static_cast<unsigned>(ALARM_SLOT), static_cast<unsigned>(OVERLOAD_SLOT),
            static_cast<unsigned>(sConfig.overloadRepeatSeconds)));
        for (uint8_t index = 0; index < RULE_COUNT && used < capacity; index++) {
            const Rule &rule = sConfig.rules[index];
            used += static_cast<size_t>(snprintf(out + used, capacity - used,
                "%s{\"id\":%u,\"enabled\":%s,\"op\":\"%s\",\"slot\":%u,\"triggers\":[",
                index == 0 ? "" : ",", static_cast<unsigned>(index + 1),
                rule.enabled ? "true" : "false", operatorName(rule.op),
                static_cast<unsigned>(rule.slot)));
            for (uint8_t t = 0; t < rule.triggerCount && used < capacity; t++) {
                const Trigger &trigger = rule.triggers[t];
                used += static_cast<size_t>(snprintf(out + used, capacity - used,
                    "%s{\"type\":\"%s\",\"param\":%u,\"delay\":%u}",
                    t == 0 ? "" : ",", eventName(trigger.type),
                    static_cast<unsigned>(trigger.param), static_cast<unsigned>(trigger.delaySeconds)));
            }
            if (used < capacity) used += static_cast<size_t>(snprintf(out + used, capacity - used, "]}"));
        }
        if (used < capacity) used += static_cast<size_t>(snprintf(out + used, capacity - used, "]}"));
        return used < capacity ? used : 0;
    }
}
