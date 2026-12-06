#include "EventEngine.h"

#include "AudioStorageService.h"
#include "Config.h"
#include "EventRules.h"
#include "OpenIPCService.h"
#include "Pins.h"

#include <Arduino.h>

namespace EventEngine
{
    namespace
    {
        enum class TriggerState : uint8_t { Armed, Pending, Satisfied };
        enum class Playing : uint8_t { None, Alarm, Overload, PureStop, Rule, Ringback };
        enum class PassengerCallPhase : uint8_t { Idle, PromptPlaying, AwaitingSecondPress, CallActive };

        struct RuleRuntime {
            TriggerState triggers[EventRules::MAX_TRIGGERS];
            uint32_t since[EventRules::MAX_TRIGGERS];
            bool fired;
            uint8_t firedMask;  // triggerele care au produs declansarea; rearmare cand devin inactive
        };

        RuleRuntime sRuntime[EventRules::RULE_COUNT] = {};
        uint16_t sPriorityQueue = 0;  // reguli Stop pur declansate (bit = index regula)
        uint16_t sQueue = 0;          // celelalte reguli declansate
        Playing sPlaying = Playing::None;
        bool sOverloadInput = false;
        uint32_t sLastOverloadMs = 0;
        PassengerCallPhase sPassengerCallPhase = PassengerCallPhase::Idle;
        uint32_t sPassengerWindowStartedAt = 0;
        bool sRingbackActive = false;
        bool sSpeakerOnCamera = false;
        bool sDefectWasAbnormal = false;
        bool sDefectReported = false;
        uint32_t sDefectStartedAt = 0;
        bool sAlarmInputInitialized = false;
        bool sAlarmRawHigh = true;
        bool sAlarmStableHigh = true;
        uint32_t sAlarmRawChangedAt = 0;
        LiftState sPrevious = {};
        bool sHavePrevious = false;

        void resetRules()
        {
            for (RuleRuntime &runtime : sRuntime) runtime = {};
        }

        void clearAll()
        {
            sPriorityQueue = 0;
            sQueue = 0;
            resetRules();
        }

        bool conditionActive(const EventRules::Trigger &trigger, const LiftState &lift)
        {
            switch (trigger.type) {
                case Settings::AudioEvent::Stop: return lift.sj == Direction::Idle;
                case Settings::AudioEvent::Up: return lift.sj == Direction::Up;
                case Settings::AudioEvent::Down: return lift.sj == Direction::Down;
                case Settings::AudioEvent::Occupied: return lift.ocp == Occupancy::Busy;
                case Settings::AudioEvent::Released: return lift.ocp == Occupancy::Free;
                case Settings::AudioEvent::Position: return lift.pos == trigger.param;
                case Settings::AudioEvent::Destination: return lift.etd == trigger.param;
                default: return false;
            }
        }

        bool transitioned(const EventRules::Trigger &trigger, const LiftState &previous,
                          const LiftState &current)
        {
            switch (trigger.type) {
                case Settings::AudioEvent::Stop:
                    return previous.sj != Direction::Idle && current.sj == Direction::Idle;
                case Settings::AudioEvent::Up:
                    return previous.sj == Direction::Idle && current.sj == Direction::Up;
                case Settings::AudioEvent::Down:
                    return previous.sj == Direction::Idle && current.sj == Direction::Down;
                case Settings::AudioEvent::Occupied:
                    return previous.ocp == Occupancy::Free && current.ocp == Occupancy::Busy;
                case Settings::AudioEvent::Released:
                    return previous.ocp == Occupancy::Busy && current.ocp == Occupancy::Free;
                case Settings::AudioEvent::Position:
                    return previous.pos != trigger.param && current.pos == trigger.param;
                case Settings::AudioEvent::Destination:
                    return previous.etd != trigger.param && current.etd == trigger.param;
                default:
                    return false;
            }
        }

        // Returneaza true cand regula se declanseaza in acest ciclu.
        bool evaluateRule(const EventRules::Rule &rule, RuleRuntime &runtime,
                          const LiftState &previous, const LiftState &current, uint32_t now)
        {
            if (runtime.fired) {
                for (uint8_t index = 0; index < rule.triggerCount; index++) {
                    if ((runtime.firedMask & (1U << index)) &&
                        conditionActive(rule.triggers[index], current)) {
                        return false;
                    }
                }
                runtime = {};
            }

            const bool isAnd = rule.op == EventRules::Operator::And;
            uint8_t satisfied = 0;
            for (uint8_t index = 0; index < rule.triggerCount; index++) {
                const EventRules::Trigger &trigger = rule.triggers[index];
                TriggerState &state = runtime.triggers[index];
                const bool active = conditionActive(trigger, current);
                if (state == TriggerState::Armed && transitioned(trigger, previous, current)) {
                    state = TriggerState::Pending;
                    runtime.since[index] = now;
                }
                if (state != TriggerState::Armed && !active) {
                    // AND: o conditie devenita invalida anuleaza toata activarea.
                    if (isAnd) {
                        runtime = {};
                        return false;
                    }
                    state = TriggerState::Armed;
                    continue;
                }
                if (state == TriggerState::Pending &&
                    now - runtime.since[index] >= static_cast<uint32_t>(trigger.delaySeconds) * 1000UL) {
                    state = TriggerState::Satisfied;
                }
                if (state == TriggerState::Satisfied) satisfied = static_cast<uint8_t>(satisfied | (1U << index));
            }

            const uint8_t all = static_cast<uint8_t>((1U << rule.triggerCount) - 1U);
            const bool fire = isAnd ? satisfied == all : satisfied != 0;
            if (!fire) return false;
            runtime = {};
            runtime.fired = true;
            runtime.firedMask = satisfied;
            return true;
        }

        uint8_t lowestBit(uint16_t mask)
        {
            uint8_t index = 0;
            while (!(mask & (1U << index))) index++;
            return index;
        }

        void dispatchRule(uint8_t index, bool interrupt)
        {
            const EventRules::Rule &rule = EventRules::config().rules[index];
            const bool pureStop = EventRules::isPureStop(rule);
            sPriorityQueue = static_cast<uint16_t>(sPriorityQueue & ~(1U << index));
            sQueue = static_cast<uint16_t>(sQueue & ~(1U << index));
            AudioStorageService::requestPlay(rule.slot,
                pureStop ? Settings::AudioEvent::Stop : Settings::AudioEvent::None, interrupt);
            sPlaying = pureStop ? Playing::PureStop : Playing::Rule;
        }

        void finishPassengerCall()
        {
            if (sRingbackActive) AudioStorageService::requestStop();
            sRingbackActive = false;
            sPlaying = Playing::None;
            if (sSpeakerOnCamera) {
                digitalWrite(Pins::Relay::SPEAKER_SELECT, HIGH);
                sSpeakerOnCamera = false;
            }
            sPassengerCallPhase = PassengerCallPhase::Idle;
        }

        bool alarmPressEdge(uint32_t now)
        {
            const bool rawHigh = digitalRead(Pins::Inputs::ALARM) == HIGH;
            if (!sAlarmInputInitialized) {
                sAlarmInputInitialized = true;
                sAlarmRawHigh = rawHigh;
                sAlarmStableHigh = rawHigh;
                sAlarmRawChangedAt = now;
                return false;
            }
            if (rawHigh != sAlarmRawHigh) {
                sAlarmRawHigh = rawHigh;
                sAlarmRawChangedAt = now;
                return false;
            }
            if (sAlarmStableHigh == sAlarmRawHigh ||
                now - sAlarmRawChangedAt < Config::OpenIPC::BUTTON_DEBOUNCE_MS) {
                return false;
            }
            sAlarmStableHigh = sAlarmRawHigh;
            return !sAlarmStableHigh;
        }

    }

    void reload()
    {
        clearAll();
        AudioStorageService::setMappedSlots(EventRules::usedSlotMask());
    }

    void update(const SharedPanel &state)
    {
        const LiftState &current = state.lift1;
        const uint32_t now = millis();
        if (!sHavePrevious) {
            sPrevious = current;
            sHavePrevious = true;
        }
        const LiftState previous = sPrevious;
        sPrevious = current;

        if (previous.ocp == Occupancy::Free && current.ocp == Occupancy::Busy) {
            AudioStorageService::requestMappedSlotCheck();
        }
        if (current.svc == ServiceState::Normal) {
            sDefectWasAbnormal = false;
            sDefectReported = false;
        } else {
            if (!sDefectWasAbnormal) {
                sDefectWasAbnormal = true;
                sDefectStartedAt = now;
                sDefectReported = false;
            }
            if (!sDefectReported && now - sDefectStartedAt >= Config::OpenIPC::DEFECT_DEBOUNCE_MS) {
                sDefectReported = OpenIPCService::requestDefectCall();
            }
        }
        if (sPlaying != Playing::None && AudioStorageService::playbackIdle()) sPlaying = Playing::None;

        if (sPassengerCallPhase == PassengerCallPhase::PromptPlaying && sPlaying != Playing::Alarm &&
            AudioStorageService::playbackIdle()) {
            sPassengerCallPhase = PassengerCallPhase::AwaitingSecondPress;
            sPassengerWindowStartedAt = now;
            Serial.println("[INTERCOM] slot 01 ended: 10 second window started");
        } else if (sPassengerCallPhase == PassengerCallPhase::AwaitingSecondPress &&
                   now - sPassengerWindowStartedAt >= Config::OpenIPC::PASSENGER_CONFIRM_WINDOW_MS) {
            sPassengerCallPhase = PassengerCallPhase::Idle;
            Serial.println("[INTERCOM] confirm window expired");
        } else if (sPassengerCallPhase == PassengerCallPhase::CallActive) {
            const OpenIPCService::CallState callState = OpenIPCService::callState();
            if (callState == OpenIPCService::CallState::Idle) {
                finishPassengerCall();
            } else if (callState == OpenIPCService::CallState::Ringing) {
                AudioStorageService::SlotInfo ringbackInfo = {};
                if (!sSpeakerOnCamera && sPlaying == Playing::None && AudioStorageService::playbackIdle() &&
                    AudioStorageService::slotInfo(EventRules::RINGBACK_SLOT, ringbackInfo) &&
                    ringbackInfo.isValid) {
                    AudioStorageService::requestPlay(EventRules::RINGBACK_SLOT,
                                                     Settings::AudioEvent::None, false);
                    sPlaying = Playing::Ringback;
                    sRingbackActive = true;
                }
            } else if (callState == OpenIPCService::CallState::Answered && !sSpeakerOnCamera) {
                if (sRingbackActive) {
                    AudioStorageService::requestStop();
                    sRingbackActive = false;
                    sPlaying = Playing::None;
                }
                if (AudioStorageService::playbackIdle()) {
                    digitalWrite(Pins::Relay::SPEAKER_SELECT, LOW);
                    sSpeakerOnCamera = true;
                }
            } else if (callState == OpenIPCService::CallState::Unknown && sRingbackActive) {
                AudioStorageService::requestStop();
                sRingbackActive = false;
                if (sPlaying == Playing::Ringback) sPlaying = Playing::None;
            }
        }

        const bool alarm = digitalRead(Pins::Inputs::ALARM) == LOW;
        const bool alarmPressed = alarmPressEdge(now);
        if (alarmPressed && sPassengerCallPhase == PassengerCallPhase::Idle) {
            clearAll();
            AudioStorageService::requestPlay(EventRules::ALARM_SLOT, Settings::AudioEvent::Alarm, true);
            sPlaying = Playing::Alarm;
            sPassengerCallPhase = PassengerCallPhase::PromptPlaying;
            Serial.println("[INTERCOM] first press: slot 01");
        } else if (alarmPressed && sPassengerCallPhase == PassengerCallPhase::PromptPlaying) {
            Serial.println("[INTERCOM] press ignored: slot 01 still playing");
        } else if (alarmPressed && sPassengerCallPhase == PassengerCallPhase::AwaitingSecondPress) {
            const bool queued = OpenIPCService::startPassengerCall();
            Serial.printf("[INTERCOM] second press: call queue %s\n", queued ? "accepted" : "busy");
            if (queued) sPassengerCallPhase = PassengerCallPhase::CallActive;
        }

        // Alarma: prioritate generala; cat timp e activa (intrare + durata sunetului) lantul audio ramane liber.
        const bool overload = digitalRead(Pins::Inputs::OVERLOAD) == LOW;
        if (alarm || sPlaying == Playing::Alarm) {
            sOverloadInput = overload;
            clearAll();
            return;
        }

        if (overload && !sOverloadInput) {
            clearAll();
            AudioStorageService::requestPlay(EventRules::OVERLOAD_SLOT, Settings::AudioEvent::Overload, true);
            sPlaying = Playing::Overload;
            sLastOverloadMs = now;
        } else if (overload && sPlaying == Playing::None) {
            const uint8_t repeat = EventRules::config().overloadRepeatSeconds;
            if (repeat != 0 && now - sLastOverloadMs >= static_cast<uint32_t>(repeat) * 1000UL) {
                AudioStorageService::requestPlay(EventRules::OVERLOAD_SLOT, Settings::AudioEvent::Overload, false);
                sPlaying = Playing::Overload;
                sLastOverloadMs = now;
            }
        }
        sOverloadInput = overload;
        if (overload) {
            clearAll();
            return;
        }

        if (sPassengerCallPhase == PassengerCallPhase::CallActive) {
            clearAll();
            return;
        }

        const EventRules::Config &config = EventRules::config();
        for (uint8_t index = 0; index < EventRules::RULE_COUNT; index++) {
            const EventRules::Rule &rule = config.rules[index];
            if (rule.enabled != 1) continue;
            if (!evaluateRule(rule, sRuntime[index], previous, current, now)) continue;
            if (EventRules::isPureStop(rule)) sPriorityQueue = static_cast<uint16_t>(sPriorityQueue | (1U << index));
            else sQueue = static_cast<uint16_t>(sQueue | (1U << index));
        }

        if (sPriorityQueue != 0) {
            // Stop pur intrerupe sunetul altei reguli, dar nu un alt Stop pur.
            if (sPlaying == Playing::Rule) dispatchRule(lowestBit(sPriorityQueue), true);
            else if (sPlaying == Playing::None) dispatchRule(lowestBit(sPriorityQueue), false);
        } else if (sQueue != 0 && sPlaying == Playing::None) {
            dispatchRule(lowestBit(sQueue), false);
        }
    }
}
