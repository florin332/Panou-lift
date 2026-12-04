#include "AlarmService.h"
#include "EventEngine.h"
#include "Sound.h"
#include <Arduino.h>

namespace AlarmService
{
    void init() {
        Sound::init();
    }

    void initializeBootState(SharedPanel &state) {
        state.ui.sound.event = SoundEvent::Boot;
        state.ui.sound.seq = 1;
    }

    void update(const SharedPanel &state, Direction previousDirection) {
        (void)previousDirection;
        EventEngine::update(state);
    }

    bool isPlaying() { return Sound::isPlaying(); }
    void stop() { Sound::stop(); }
    bool setGain(float value) { return Sound::setGain(value); }
    float gain() { return Sound::gain(); }
}