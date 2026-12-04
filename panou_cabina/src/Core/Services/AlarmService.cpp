#include "AlarmService.h"
#include "AudioStorageService.h"
#include "Pins.h"
#include "Sound.h"
#include <Arduino.h>

namespace AlarmService
{
    namespace
    {
        unsigned long lastOverloadSoundMillis = 0;
        bool overloadWasActive = false;
        bool alarmWasActive = false;
        Occupancy lastOccupancy = Occupancy::Free;
    }

    void init() {
        Sound::init();
        lastOverloadSoundMillis = 0;
        overloadWasActive = false;
        alarmWasActive = false;
    }

    void initializeBootState(SharedPanel &state) {
        state.ui.sound.event = SoundEvent::Boot;
        state.ui.sound.seq = 1;
    }

    void update(const SharedPanel &state, Direction previousDirection) {
        if (lastOccupancy == Occupancy::Free && state.lift1.ocp == Occupancy::Busy) {
            AudioStorageService::requestMappedSlotCheck();
        }
        lastOccupancy = state.lift1.ocp;

        if (previousDirection != Direction::Idle && state.lift1.sj == Direction::Idle) {
            AudioStorageService::requestPlayEvent(Settings::AudioEvent::Stop);
        }

        const bool alarmActive = digitalRead(Pins::Inputs::ALARM) == LOW;
        if (alarmActive && !alarmWasActive) {
            AudioStorageService::requestPlayEvent(Settings::AudioEvent::Alarm);
        }
        alarmWasActive = alarmActive;

        const bool overloadActive = digitalRead(Pins::Inputs::OVERLOAD) == LOW;
        if (!overloadActive) {
            overloadWasActive = false;
        } else if (!overloadWasActive) {
            AudioStorageService::requestPlayEvent(Settings::AudioEvent::Overload);
            lastOverloadSoundMillis = millis();
            overloadWasActive = true;
        } else if (millis() - lastOverloadSoundMillis >= 5000 && !Sound::isPlaying()) {
            AudioStorageService::requestPlayEvent(Settings::AudioEvent::Overload);
            lastOverloadSoundMillis = millis();
        }
    }

    bool isPlaying() { return Sound::isPlaying(); }
    void stop() { Sound::stop(); }
    bool setGain(float value) { return Sound::setGain(value); }
    float gain() { return Sound::gain(); }
}