// src/Core/Services/Settings.h
// Setări persistente per-panou (număr ascensor, gain audio).
//
// ZONĂ PROTEJATĂ DE FLASH:
//   Folosește EEPROM emulat de core-ul earlephilhower, stocat în ultimul
//   sector de flash (4 KB de la capătul memoriei), ÎN AFARA imaginii de
//   firmware. Un update prin fișier .uf2 rescrie doar paginile ocupate de
//   firmware, deci acest sector supraviețuiește update-urilor.

#ifndef SETTINGS_H
#define SETTINGS_H

#include <cstdint>

namespace Settings
{
    enum class AudioEvent : uint8_t
    {
        None,
        Stop,
        Up,
        Down,
        Occupied,
        Released,
        Position,
        Alarm,
        Destination,
        Overload
    };

    struct NetworkSettings
    {
        uint8_t dhcp;
        uint8_t ip[4];
        uint8_t subnet[4];
        uint8_t gateway[4];
        uint8_t dns[4];
    };

    // Citește setările din flash; la primul boot sau date corupte
    // încarcă default-urile din Config.h și le salvează.
    void init();

    // Număr ascensor deservit de acest panou (1..65535)
    uint16_t liftNumber();
    bool setLiftNumber(uint16_t number);   // validează + persistă în flash

    // Gain audio (0.0 .. Config::Audio::MAX_GAIN)
    float audioGain();
    bool setAudioGain(float gain);         // clamp + persistă în flash

    uint8_t audioEventSlot(AudioEvent event);
    bool setAudioEventSlot(AudioEvent event, uint8_t slot);

    // Scrie explicit în flash starea curentă (setterii o fac deja)
    bool save();

    // Revine la default-urile din Config.h și persistă
    bool resetDefaults();

    NetworkSettings networkSettings();
    bool setNetworkSettings(const NetworkSettings &settings);
}

#endif // SETTINGS_H
