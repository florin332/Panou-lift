#ifndef AUDIO_STORAGE_SERVICE_H
#define AUDIO_STORAGE_SERVICE_H

#include "Settings.h"

#include <cstddef>
#include <cstdint>

namespace AudioStorageService
{
    // Sloturi LittleFS 01-10; ID-urile fisierelor de pe SD raman 01-31.
    constexpr uint8_t SLOT_COUNT = 10;

    enum class Phase : uint8_t {
        Idle,
        Waiting,
        Receiving,
        Validating,
        Copying,
        Complete,
        Failed
    };

    struct Status {
        Phase phase = Phase::Idle;
        uint32_t bytes = 0;
        uint32_t total = 0;
        char fileName[32] = {};
        char error[64] = {};
    };

    struct SlotInfo {
        bool isValid = false;
        uint32_t dataOffset = 0;
        uint32_t dataSize = 0;
        uint32_t crc32 = 0;
    };

    enum class PlayResult : uint8_t {
        Started,
        NotReady,
        NotFound,
        InvalidWav,
        Busy
    };

    void init();
    void update();
    bool beginUpload(uint32_t totalBytes, const char *fileName, uint32_t expectedCrc32);
    bool isReadyForUpload();
    bool writeUploadChunk(const uint8_t *data, size_t length);
    bool endUpload();
    void abortUpload();
    void getStatus(Status &out);
    const char *lastError();
    bool slotInfo(uint8_t id, SlotInfo &out);
    // Operatii sincrone Core 0 (Service Mode verificat de apelant). nullptr = succes.
    const char *loadSlotFromSd(uint8_t slot, const char *fileName);
    const char *clearSlot(uint8_t slot);
    // JSON cu starea sloturilor si maparea evenimentelor; 0 daca nu incape.
    size_t slotsJson(char *out, size_t capacity);
    // Listeaza radacina cardului SD ca JSON (Core 0). Returneaza nullptr la
    // succes sau mesajul de eroare.
    const char *listSdFilesJson(char *out, size_t capacity, size_t &length);
    // Redare manuala (mb_84), numai pe Core 1.
    PlayResult playFromLittleFs(uint8_t id);
    // Core 0: cere redarea unui slot; lantul slot -> SD -> fallback hardcodat (fallback None = fara).
    // interrupt opreste imediat orice redare anterioara.
    void requestPlay(uint8_t slot, Settings::AudioEvent fallback, bool interrupt);
    // Core 0: anuleaza redarile in curs sau in asteptare.
    void requestStop();
    // Core 0: nicio cerere in curs si nimic nu se reda.
    bool playbackIdle();
    // Core 0: sloturile folosite de evenimente/reguli (bit = slot), pentru "S !" si verificarea S5.
    void setMappedSlots(uint16_t mask);
    void updateCore1();
    // Core 0: reda fallback-ul hardcodat si opreste stream-urile intrerupte.
    void updateCore0();
    // true daca un slot mapat pe un eveniment este invalid (indicator "S !").
    bool mappedSlotFault();
    // Core 0, la tranzitia Liber -> Ocupat: reverifica CRC-ul sloturilor mapate pe Core 1.
    void requestMappedSlotCheck();

    bool displayRequested();
    void acknowledgeDisplay();

    // Inghetare display pentru sesiunea web de gestionare sunete (mesaj
    // "UPDATE SOUNDS"); separata de operatiunile de upload/indexare.
    void setSoundSettingsHold(bool active);
    bool soundSettingsHold();
}

#endif