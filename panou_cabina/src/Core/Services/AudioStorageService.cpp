#include "AudioStorageService.h"

#include "EventRules.h"
#include "SDCard.h"
#include "Sound.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <SD.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace AudioStorageService
{
    namespace
    {
        constexpr uint32_t MAX_AUDIO_FILE_SIZE = 1024UL * 1024UL;
        constexpr uint32_t OPERATION_TIMEOUT_MS = 120000;
        constexpr size_t IO_BUFFER_SIZE = 512;

        enum class State : uint8_t {
            Idle,
            WaitingForDisplay,
            WaitingForPlayback,
            Receiving,
            Validating,
            Copying,
            Complete,
            Failed
        };

        struct WavInfo {
            uint32_t dataOffset = 0;
            uint32_t dataSize = 0;
        };

        constexpr uint32_t SLOTS_MAGIC = 0x534C5444UL;
        constexpr uint16_t SLOTS_VERSION = 2;
        constexpr const char *SLOTS_PATH = "slots.dat";
        constexpr const char *SLOTS_TEMP_PATH = "slots.tmp";

        struct SlotRecord {
            uint8_t used;
            uint8_t reserved[3];
            uint32_t crc32;
            char source[32];
        };

        struct SlotsFile {
            uint32_t magic;
            uint16_t version;
            uint16_t count;
            SlotRecord records[SLOT_COUNT];
            uint32_t crc32;
        };

        SlotsFile sSlotsFile = {};

        State sState = State::Idle;
        File sUploadFile;
        File sPlaybackFile;
        char sFileName[32] = {};
        char sTempPath[48] = {};
        char sFinalSdPath[40] = {};
        char sError[64] = {};
        uint32_t sTotalBytes = 0;
        uint32_t sBytes = 0;
        uint32_t sExpectedCrc = 0;
        uint32_t sUploadCrc = 0xFFFFFFFFUL;
        uint32_t sStartedAt = 0;
        // Cerere: bit 0-7 slot, 8-15 eveniment fallback, 16-31 token. PROCESSING = preluata de Core 1.
        constexpr uint32_t REQUEST_PROCESSING = 0xFFFFFFFFUL;
        std::atomic<uint32_t> sPendingPlayback{0};
        // Fallback: bit 0-7 eveniment, 16-31 token.
        std::atomic<uint32_t> sPendingFallback{0};
        // Redarile cu token anterior lui sCutoffToken sunt oprite (intrerupere prin prioritate).
        std::atomic<uint16_t> sCutoffToken{0};
        std::atomic<uint16_t> sStreamToken{0};
        uint16_t sNextToken = 1;
        std::atomic<uint16_t> sMappedMask{0};
        std::atomic<bool> sMappedSlotFault{false};
        // Verificarea S5 (numai Core 1).
        std::atomic<bool> sCheckRequested{false};
        uint16_t sCheckMask = 0;
        uint8_t sCheckSlot = 0;
        File sCheckFile;
        uint32_t sCheckCrc = 0xFFFFFFFFUL;
        uint8_t sCheckBuffer[IO_BUFFER_SIZE] = {};
        bool sCheckOnSd = false;
        // S3b: starea sursei SD a sloturilor mapate invalide (scrisa pe Core 1).
        enum class SdSource : uint8_t { Unknown, Valid, Invalid };
        std::atomic<uint8_t> sSdSource[SLOT_COUNT + 1] = {};
        std::atomic<bool> sSourceCheckRequested{false};
        uint16_t sSourceMask = 0;
        // DOAR PENTRU TEST: slotul indicat pica verificarea S5; trebuie sa ramana 0.
        constexpr uint8_t TEST_FAIL_CHECK_SLOT = 0;
        bool sSdExclusive = false;
        bool sLittleFsReady = false;
        std::atomic<bool> sUploadActive{false};
        bool sPlaybackActive = false;
        uint8_t sPlaybackId = 0;
        uint32_t sPlaybackBytesRemaining = 0;
        int16_t sPlaybackSamples[256] = {};
        bool sSlots[SLOT_COUNT + 1] = {};
        SlotInfo sSlotInfo[SLOT_COUNT + 1] = {};
        std::atomic<bool> sDisplayRequested{false};
        std::atomic<bool> sDisplayAck{false};
        std::atomic<bool> sSoundSettingsHold{false};

        bool tokenIsStale(uint16_t token)
        {
            return static_cast<int16_t>(static_cast<uint16_t>(
                token - sCutoffToken.load(std::memory_order_acquire))) < 0;
        }

        uint16_t readLe16(const uint8_t *data)
        {
            return static_cast<uint16_t>(data[0]) |
                   static_cast<uint16_t>(data[1] << 8);
        }

        uint32_t readLe32(const uint8_t *data)
        {
            return static_cast<uint32_t>(data[0]) |
                   (static_cast<uint32_t>(data[1]) << 8) |
                   (static_cast<uint32_t>(data[2]) << 16) |
                   (static_cast<uint32_t>(data[3]) << 24);
        }

        bool chunkIdIs(const uint8_t *data, const char *id)
        {
            return data[0] == static_cast<uint8_t>(id[0]) &&
                   data[1] == static_cast<uint8_t>(id[1]) &&
                   data[2] == static_cast<uint8_t>(id[2]) &&
                   data[3] == static_cast<uint8_t>(id[3]);
        }

        uint32_t crc32Update(uint32_t crc, const uint8_t *data, size_t length)
        {
            for (size_t index = 0; index < length; index++) {
                crc ^= data[index];
                for (uint8_t bit = 0; bit < 8; bit++) {
                    crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
                }
            }
            return crc;
        }

        bool parseAudioFilename(const char *name, uint8_t &id)
        {
            const size_t length = strlen(name);
            if (length < 8 || length > 31 || name[0] < '0' || name[0] > '9' ||
                name[1] < '0' || name[1] > '9' || name[2] != '_' ||
                strcmp(name + length - 4, ".wav") != 0) {
                return false;
            }

            id = static_cast<uint8_t>((name[0] - '0') * 10 + (name[1] - '0'));
            if (id == 0 || id > 31) return false;
            for (size_t index = 3; index < length - 4; index++) {
                const char value = name[index];
                if (!((value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') ||
                      value == '_' || value == '-')) {
                    return false;
                }
            }
            return true;
        }

        bool removeOtherFilesWithId(uint8_t id, const char *keepName)
        {
            char names[31][32] = {};
            uint8_t count = 0;
            File root = SD.open("/");
            if (!root || !root.isDirectory()) {
                if (root) root.close();
                return false;
            }

            File entry = root.openNextFile();
            while (entry) {
                uint8_t entryId = 0;
                const char *name = entry.name();
                if (!entry.isDirectory() && name != nullptr &&
                    parseAudioFilename(name, entryId) && entryId == id &&
                    strcmp(name, keepName) != 0) {
                    if (count == 31) {
                        entry.close();
                        root.close();
                        return false;
                    }
                    snprintf(names[count++], sizeof(names[0]), "%s", name);
                }
                entry.close();
                entry = root.openNextFile();
            }
            root.close();

            for (uint8_t index = 0; index < count; index++) {
                char path[36];
                snprintf(path, sizeof(path), "/%s", names[index]);
                if (SD.exists(path) && !SD.remove(path)) return false;
            }
            return true;
        }

        bool inspectWav(File &file, WavInfo &info)
        {
            uint8_t header[12];
            const uint32_t fileSize = file.size();
            if (fileSize < sizeof(header) || !file.seek(0) ||
                file.read(header, sizeof(header)) != static_cast<int>(sizeof(header)) ||
                !chunkIdIs(header, "RIFF") || !chunkIdIs(header + 8, "WAVE")) {
                return false;
            }

            const uint32_t riffSize = readLe32(header + 4);
            if (riffSize < 4 || riffSize > fileSize - 8) return false;
            const uint32_t riffEnd = riffSize + 8;
            uint32_t offset = 12;
            bool validFormat = false;
            bool foundData = false;

            while (offset <= riffEnd && riffEnd - offset >= 8) {
                uint8_t chunkHeader[8];
                if (!file.seek(offset) ||
                    file.read(chunkHeader, sizeof(chunkHeader)) != static_cast<int>(sizeof(chunkHeader))) {
                    return false;
                }

                const uint32_t chunkSize = readLe32(chunkHeader + 4);
                const uint32_t chunkDataOffset = offset + 8;
                if (chunkSize > riffEnd - chunkDataOffset) return false;

                if (chunkIdIs(chunkHeader, "fmt ")) {
                    uint8_t format[16];
                    if (chunkSize < sizeof(format) || !file.seek(chunkDataOffset) ||
                        file.read(format, sizeof(format)) != static_cast<int>(sizeof(format))) {
                        return false;
                    }
                    validFormat = readLe16(format) == 1 &&
                                  readLe16(format + 2) == 1 &&
                                  readLe32(format + 4) == 16000 &&
                                  readLe32(format + 8) == 32000 &&
                                  readLe16(format + 12) == 2 &&
                                  readLe16(format + 14) == 16;
                } else if (chunkIdIs(chunkHeader, "data")) {
                    if (foundData || chunkSize == 0 || (chunkSize & 1U)) return false;
                    info.dataOffset = chunkDataOffset;
                    info.dataSize = chunkSize;
                    foundData = true;
                }

                const uint32_t paddedChunkSize = chunkSize + (chunkSize & 1U);
                if (paddedChunkSize > riffEnd - chunkDataOffset) return false;
                offset = chunkDataOffset + paddedChunkSize;
            }
            return validFormat && foundData;
        }

        bool calculateFileCrc(File &file, uint32_t &crc)
        {
            uint8_t buffer[IO_BUFFER_SIZE];
            if (!file.seek(0)) return false;
            uint32_t value = 0xFFFFFFFFUL;
            while (true) {
                const int bytesRead = file.read(buffer, sizeof(buffer));
                if (bytesRead < 0) return false;
                if (bytesRead == 0) break;
                value = crc32Update(value, buffer, static_cast<size_t>(bytesRead));
            }
            crc = ~value;
            return true;
        }

        bool validWavAndCrc(File &file, uint32_t &crc, WavInfo &info)
        {
            return inspectWav(file, info) && calculateFileCrc(file, crc);
        }

        void refreshMappedSlotFault()
        {
            const uint16_t mask = sMappedMask.load(std::memory_order_acquire);
            bool fault = false;
            for (uint8_t id = 1; id <= SLOT_COUNT; id++) {
                if ((mask & (1U << id)) && !sSlots[id]) fault = true;
            }
            sMappedSlotFault.store(fault, std::memory_order_release);
        }

        void setSlot(uint8_t id, const WavInfo &info, uint32_t crc)
        {
            sSlots[id] = true;
            sSlotInfo[id].isValid = true;
            sSlotInfo[id].dataOffset = info.dataOffset;
            sSlotInfo[id].dataSize = info.dataSize;
            sSlotInfo[id].crc32 = crc;
            refreshMappedSlotFault();
        }

        void invalidateSlot(uint8_t id)
        {
            sSlots[id] = false;
            sSlotInfo[id] = {};
            refreshMappedSlotFault();
        }

        uint32_t slotsFileCrc(const SlotsFile &file)
        {
            return ~crc32Update(0xFFFFFFFFUL, reinterpret_cast<const uint8_t *>(&file),
                                offsetof(SlotsFile, crc32));
        }

        void loadSlotRecords()
        {
            sSlotsFile = {};
            File file = LittleFS.open(SLOTS_PATH, "r");
            if (!file) return;
            SlotsFile loaded = {};
            const bool complete = file.size() == sizeof(loaded) &&
                file.read(reinterpret_cast<uint8_t *>(&loaded), sizeof(loaded)) ==
                    static_cast<int>(sizeof(loaded));
            file.close();
            if (!complete || loaded.magic != SLOTS_MAGIC || loaded.version != SLOTS_VERSION ||
                loaded.count != SLOT_COUNT || slotsFileCrc(loaded) != loaded.crc32) {
                return;
            }
            for (SlotRecord &record : loaded.records) {
                if (record.used != 1 || record.source[sizeof(record.source) - 1] != '\0') {
                    record = {};
                }
            }
            sSlotsFile = loaded;
        }

        // Scriere in fisier temporar + rename (atomic in LittleFS).
        bool saveSlotRecords()
        {
            sSlotsFile.magic = SLOTS_MAGIC;
            sSlotsFile.version = SLOTS_VERSION;
            sSlotsFile.count = SLOT_COUNT;
            sSlotsFile.crc32 = slotsFileCrc(sSlotsFile);

            File file = LittleFS.open(SLOTS_TEMP_PATH, "w");
            if (!file) {
                snprintf(sError, sizeof(sError), "LittleFS nu poate crea %s", SLOTS_TEMP_PATH);
                return false;
            }
            const size_t written = file.write(reinterpret_cast<const uint8_t *>(&sSlotsFile),
                                              sizeof(sSlotsFile));
            file.flush();
            file.close();
            if (written != sizeof(sSlotsFile)) {
                LittleFS.remove(SLOTS_TEMP_PATH);
                snprintf(sError, sizeof(sError), "Scriere %s incompleta", SLOTS_TEMP_PATH);
                return false;
            }
            if (!LittleFS.rename(SLOTS_TEMP_PATH, SLOTS_PATH)) {
                snprintf(sError, sizeof(sError), "Nu se poate confirma %s", SLOTS_PATH);
                return false;
            }
            return true;
        }

        bool clearSlotRecord(uint8_t id)
        {
            SlotRecord &record = sSlotsFile.records[id - 1];
            if (record.used == 0) return true;
            record = {};
            return saveSlotRecords();
        }

        bool storeSlotRecord(uint8_t id, uint32_t crc, const char *sdPath)
        {
            const char *source = sdPath[0] == '/' ? sdPath + 1 : sdPath;
            SlotRecord &record = sSlotsFile.records[id - 1];
            if (record.used == 1 && record.crc32 == crc && strcmp(record.source, source) == 0) {
                return true;
            }
            record = {};
            record.used = 1;
            record.crc32 = crc;
            snprintf(record.source, sizeof(record.source), "%s", source);
            return saveSlotRecords();
        }

        void abortSlotCheckFile()
        {
            if (sCheckFile) sCheckFile.close();
            sCheckSlot = 0;
        }

        uint16_t mappedSlotMask()
        {
            return sMappedMask.load(std::memory_order_acquire);
        }

        void queueSourceCheck(uint8_t id)
        {
            sSdSource[id].store(static_cast<uint8_t>(SdSource::Unknown), std::memory_order_release);
            sSourceMask = static_cast<uint16_t>(sSourceMask | (1U << id));
        }

        void finishSlotCheck(bool ok)
        {
            const uint8_t id = sCheckSlot;
            const bool onSd = sCheckOnSd;
            abortSlotCheckFile();
            if (onSd) {
                sSourceMask = static_cast<uint16_t>(sSourceMask & ~(1U << id));
                sSdSource[id].store(static_cast<uint8_t>(ok ? SdSource::Valid : SdSource::Invalid),
                                    std::memory_order_release);
                return;
            }
            sCheckMask = static_cast<uint16_t>(sCheckMask & ~(1U << id));
            if (!ok) {
                invalidateSlot(id);
                if (sSlotsFile.records[id - 1].used == 1) queueSourceCheck(id);
            }
        }

        // Un bloc per apel; fisierul intrerupt de o redare se reia de la inceput.
        // Intai sloturile LittleFS mapate, apoi sursele SD ale sloturilor mapate invalide.
        void updateSlotCheck()
        {
            if (!sLittleFsReady || sUploadActive.load(std::memory_order_acquire)) {
                abortSlotCheckFile();
                return;
            }
            if (sCheckRequested.exchange(false, std::memory_order_acq_rel)) {
                abortSlotCheckFile();
                sCheckMask = 0;
                const uint16_t mapped = mappedSlotMask();
                for (uint8_t id = 1; id <= SLOT_COUNT; id++) {
                    if ((mapped & (1U << id)) && sSlots[id]) {
                        sCheckMask = static_cast<uint16_t>(sCheckMask | (1U << id));
                    }
                }
            }
            if (sSourceCheckRequested.exchange(false, std::memory_order_acq_rel)) {
                if (sCheckOnSd) abortSlotCheckFile();
                sSourceMask = 0;
                const uint16_t mapped = mappedSlotMask();
                for (uint8_t id = 1; id <= SLOT_COUNT; id++) {
                    sSdSource[id].store(static_cast<uint8_t>(SdSource::Unknown), std::memory_order_release);
                    if ((mapped & (1U << id)) && !sSlots[id] && sSlotsFile.records[id - 1].used == 1) {
                        queueSourceCheck(id);
                    }
                }
            }
            if (sPendingPlayback.load(std::memory_order_acquire) != 0 || Sound::isSdStreamActive()) {
                abortSlotCheckFile();
                return;
            }
            if (sCheckSlot == 0) {
                const bool onSd = sCheckMask == 0;
                const uint16_t mask = onSd ? sSourceMask : sCheckMask;
                if (mask == 0 || (onSd && !SDCard::isReady())) return;
                uint8_t id = 1;
                while (!(mask & (1U << id))) id++;
                sCheckSlot = id;
                sCheckOnSd = onSd;
                const SlotRecord &record = sSlotsFile.records[id - 1];
                if (onSd ? (sSlots[id] || record.used != 1) : !sSlots[id]) {
                    if (onSd) sSourceMask = static_cast<uint16_t>(sSourceMask & ~(1U << id));
                    else sCheckMask = static_cast<uint16_t>(sCheckMask & ~(1U << id));
                    sCheckSlot = 0;
                    return;
                }
                sCheckCrc = 0xFFFFFFFFUL;
                if (onSd) {
                    char path[40];
                    snprintf(path, sizeof(path), "/%s", record.source);
                    sCheckFile = SD.open(path, FILE_READ);
                } else {
                    char path[12];
                    snprintf(path, sizeof(path), "%02u.wav", static_cast<unsigned>(id));
                    sCheckFile = LittleFS.open(path, "r");
                }
                if (!sCheckFile) finishSlotCheck(false);
                return;
            }
            const int bytesRead = sCheckFile.read(sCheckBuffer, sizeof(sCheckBuffer));
            if (bytesRead < 0) {
                finishSlotCheck(false);
                return;
            }
            if (bytesRead > 0) {
                sCheckCrc = crc32Update(sCheckCrc, sCheckBuffer, static_cast<size_t>(bytesRead));
                return;
            }
            // Referinta din slots.dat provine din manifest, deci egalitatea valideaza si sursa SD.
            const SlotRecord &record = sSlotsFile.records[sCheckSlot - 1];
            finishSlotCheck(record.used == 1 && ~sCheckCrc == record.crc32 &&
                            (sCheckOnSd || sCheckSlot != TEST_FAIL_CHECK_SLOT));
        }

        bool copySdFileToLittleFs(const char *sdPath, uint8_t id, uint32_t sourceCrc,
                                  const WavInfo &sourceInfo)
        {
            char flashPath[12];
            snprintf(flashPath, sizeof(flashPath), "%02u.wav", static_cast<unsigned>(id));

            File existing = LittleFS.open(flashPath, "r");
            if (existing) {
                WavInfo existingInfo;
                uint32_t existingCrc = 0;
                const bool existingValid = validWavAndCrc(existing, existingCrc, existingInfo);
                existing.close();
                if (existingValid && existingCrc == sourceCrc) {
                    if (!storeSlotRecord(id, sourceCrc, sdPath)) {
                        invalidateSlot(id);
                        return false;
                    }
                    setSlot(id, existingInfo, existingCrc);
                    return true;
                }
            }

            invalidateSlot(id);
            if (!clearSlotRecord(id)) return false;
            if (LittleFS.exists(flashPath) && !LittleFS.remove(flashPath)) {
                snprintf(sError, sizeof(sError), "LittleFS nu poate sterge %s", flashPath);
                return false;
            }

            File source = SD.open(sdPath, FILE_READ);
            if (!source) {
                snprintf(sError, sizeof(sError), "WAV-ul valid nu se redeschide de pe SD");
                return false;
            }
            File destination = LittleFS.open(flashPath, "w");
            if (!destination) {
                source.close();
                snprintf(sError, sizeof(sError), "LittleFS nu poate crea %s; spatiu insuficient?", flashPath);
                return false;
            }

            uint8_t buffer[IO_BUFFER_SIZE];
            bool copied = true;
            while (true) {
                const int bytesRead = source.read(buffer, sizeof(buffer));
                if (bytesRead < 0) {
                    copied = false;
                    snprintf(sError, sizeof(sError), "Citire SD esuata la copierea WAV");
                    break;
                }
                if (bytesRead == 0) break;
                if (destination.write(buffer, static_cast<size_t>(bytesRead)) !=
                    static_cast<size_t>(bytesRead)) {
                    copied = false;
                    snprintf(sError, sizeof(sError), "Scriere LittleFS incompleta; spatiu insuficient?");
                    break;
                }
            }
            source.close();
            destination.flush();
            destination.close();
            if (!copied) return false;

            File check = LittleFS.open(flashPath, "r");
            if (!check) {
                FSInfo info{};
                const bool hasInfo = LittleFS.info(info);
                snprintf(sError, sizeof(sError), "Read-back lipsa (exists=%u, used=%lu/%lu)",
                         LittleFS.exists(flashPath) ? 1U : 0U,
                         static_cast<unsigned long>(hasInfo ? info.usedBytes : 0),
                         static_cast<unsigned long>(hasInfo ? info.totalBytes : 0));
                return false;
            }
            WavInfo copiedInfo;
            uint32_t copiedCrc = 0;
            const bool copiedValid = validWavAndCrc(check, copiedCrc, copiedInfo);
            check.close();
            if (!copiedValid) {
                snprintf(sError, sizeof(sError), "Copia LittleFS nu mai este WAV valid");
                return false;
            }
            if (copiedCrc != sourceCrc) {
                snprintf(sError, sizeof(sError), "CRC32 read-back LittleFS diferit");
                return false;
            }
            if (copiedInfo.dataSize != sourceInfo.dataSize) {
                snprintf(sError, sizeof(sError), "Dimensiune WAV diferita dupa copiere");
                return false;
            }
            if (!storeSlotRecord(id, copiedCrc, sdPath)) return false;
            setSlot(id, copiedInfo, copiedCrc);
            return true;
        }

        bool ensureLittleFs()
        {
            if (!sLittleFsReady) {
                LittleFS.setConfig(littlefs_impl::LittleFSConfig(true));
                sLittleFsReady = LittleFS.begin();
                if (!sLittleFsReady) {
                    snprintf(sError, sizeof(sError), "Montarea LittleFS a esuat");
                    return false;
                }
            }
            return true;
        }

        constexpr const char *MANIFEST_PATH = "/SOUNDS.CRC";
        constexpr const char *MANIFEST_TEMP_PATH = "/SOUNDS.TMP";
        // 31 linii x 41 caractere incap cu rezerva.
        char sManifest[2048] = {};

        bool parseHex32(const char *text, uint32_t &value)
        {
            value = 0;
            for (uint8_t index = 0; index < 8; index++) {
                const char c = text[index];
                uint8_t digit;
                if (c >= '0' && c <= '9') digit = static_cast<uint8_t>(c - '0');
                else if (c >= 'a' && c <= 'f') digit = static_cast<uint8_t>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') digit = static_cast<uint8_t>(c - 'A' + 10);
                else return false;
                value = (value << 4) | digit;
            }
            return true;
        }

        // Necesita acces exclusiv SD. Returneaza false doar la eroare de citire.
        bool readManifest()
        {
            sManifest[0] = '\0';
            if (!SD.exists(MANIFEST_PATH) && SD.exists(MANIFEST_TEMP_PATH)) {
                SD.rename(MANIFEST_TEMP_PATH, MANIFEST_PATH);
            }
            File file = SD.open(MANIFEST_PATH, FILE_READ);
            if (!file) return true;
            const size_t size = file.size();
            if (size >= sizeof(sManifest)) {
                file.close();
                return false;
            }
            const int bytesRead = file.read(reinterpret_cast<uint8_t *>(sManifest), size);
            file.close();
            if (bytesRead != static_cast<int>(size)) return false;
            sManifest[size] = '\0';
            return true;
        }

        // Itereaza liniile valide "crc32hex nume"; callback-ul returneaza false pentru oprire.
        template <typename Callback>
        void forEachManifestLine(Callback callback)
        {
            const char *cursor = sManifest;
            while (*cursor != '\0') {
                const char *end = strchr(cursor, '\n');
                const size_t length = end != nullptr ? static_cast<size_t>(end - cursor) : strlen(cursor);
                char line[48];
                if (length < sizeof(line)) {
                    memcpy(line, cursor, length);
                    line[length] = '\0';
                    if (length > 0 && line[length - 1] == '\r') line[length - 1] = '\0';
                    uint32_t crc = 0;
                    uint8_t id = 0;
                    if (strlen(line) > 9 && line[8] == ' ' && parseHex32(line, crc) &&
                        parseAudioFilename(line + 9, id)) {
                        if (!callback(line + 9, crc)) return;
                    }
                }
                if (end == nullptr) break;
                cursor = end + 1;
            }
        }

        bool lookupManifest(const char *name, uint32_t &crc)
        {
            if (!readManifest()) return false;
            bool found = false;
            forEachManifestLine([&](const char *entry, uint32_t entryCrc) {
                if (strcmp(entry, name) != 0) return true;
                crc = entryCrc;
                found = true;
                return false;
            });
            return found;
        }

        // Inlocuieste toate intrarile cu acelasi ID (un singur fisier per ID pe SD).
        bool writeManifestEntry(const char *name, uint32_t crc)
        {
            if (!readManifest()) return false;
            SD.remove(MANIFEST_TEMP_PATH);
            File out = SD.open(MANIFEST_TEMP_PATH, FILE_WRITE);
            if (!out) return false;
            bool ok = true;
            forEachManifestLine([&](const char *entry, uint32_t entryCrc) {
                if (entry[0] == name[0] && entry[1] == name[1]) return true;
                char line[48];
                const int length = snprintf(line, sizeof(line), "%08lx %s\n",
                                            static_cast<unsigned long>(entryCrc), entry);
                ok = out.write(reinterpret_cast<const uint8_t *>(line), static_cast<size_t>(length)) ==
                     static_cast<size_t>(length);
                return ok;
            });
            char line[48];
            const int length = snprintf(line, sizeof(line), "%08lx %s\n",
                                        static_cast<unsigned long>(crc), name);
            if (ok) {
                ok = out.write(reinterpret_cast<const uint8_t *>(line), static_cast<size_t>(length)) ==
                     static_cast<size_t>(length);
            }
            out.flush();
            out.close();
            if (!ok) {
                SD.remove(MANIFEST_TEMP_PATH);
                return false;
            }
            if (SD.exists(MANIFEST_PATH) && !SD.remove(MANIFEST_PATH)) return false;
            return SD.rename(MANIFEST_TEMP_PATH, MANIFEST_PATH);
        }

        void finish(State finalState, const char *error)
        {
            if (sUploadFile) sUploadFile.close();
            if (sSdExclusive) {
                SDCard::releaseExclusive();
                sSdExclusive = false;
            }
            Sound::setInhibited(false);
            sUploadActive.store(false, std::memory_order_release);
            sDisplayRequested.store(false, std::memory_order_release);
            sDisplayAck.store(false, std::memory_order_relaxed);
            sState = finalState;
            if (error != nullptr) snprintf(sError, sizeof(sError), "%s", error);
            // Uploadul poate inlocui sursa SD a unui slot.
            sSourceCheckRequested.store(true, std::memory_order_release);
        }

        void fail(const char *error)
        {
            if (sUploadFile) sUploadFile.close();
            if (sSdExclusive && sTempPath[0] != '\0') SD.remove(sTempPath);
            finish(State::Failed, error);
        }

        bool operationBusy()
        {
            return sState != State::Idle && sState != State::Complete && sState != State::Failed;
        }

        const char *operationError(const char *message)
        {
            snprintf(sError, sizeof(sError), "%s", message);
            return sError;
        }

        void endSlotOperation()
        {
            if (sSdExclusive) {
                SDCard::releaseExclusive();
                sSdExclusive = false;
            }
            Sound::setInhibited(false);
            sUploadActive.store(false, std::memory_order_release);
            sDisplayRequested.store(false, std::memory_order_release);
            sDisplayAck.store(false, std::memory_order_relaxed);
        }

        // Operatie sincrona pe Core 0: audio inhibat, display inghetat, optional SD exclusiv.
        const char *beginSlotOperation(bool needSd)
        {
            if (operationBusy()) return operationError("Alta operatiune audio este in curs");
            sError[0] = '\0';
            if (needSd && !SDCard::isReady()) return operationError("Card SD indisponibil");
            if (needSd && SDCard::isExclusiveRequested()) {
                return operationError("Card SD ocupat de alta operatiune");
            }
            Sound::setInhibited(true);
            if (Sound::isPlaying()) {
                Sound::setInhibited(false);
                return operationError("Redare audio in curs; reincercati");
            }
            sUploadActive.store(true, std::memory_order_release);
            sDisplayAck.store(false, std::memory_order_relaxed);
            sDisplayRequested.store(true, std::memory_order_release);
            const uint32_t startedAt = millis();
            while (!sDisplayAck.load(std::memory_order_acquire)) {
                if (millis() - startedAt > 2000) {
                    endSlotOperation();
                    return operationError("Display-ul nu a confirmat inghetarea");
                }
                delay(1);
            }
            if (needSd) {
                if (!SDCard::acquireExclusive(1000)) {
                    endSlotOperation();
                    return operationError("Card SD ocupat");
                }
                sSdExclusive = true;
            }
            return nullptr;
        }

        void appendSafeName(char *out, size_t capacity, const char *name)
        {
            size_t length = 0;
            for (const char *cursor = name; *cursor != '\0' && length + 1 < capacity; ++cursor) {
                const char c = *cursor;
                const bool safe = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                                  c == '_' || c == '-' || c == '.';
                out[length++] = safe ? c : '?';
            }
            out[length] = '\0';
        }
    }

    void init()
    {
        LittleFS.setConfig(littlefs_impl::LittleFSConfig(true));
        sLittleFsReady = LittleFS.begin();
        EventRules::init(sLittleFsReady);
        sMappedMask.store(EventRules::usedSlotMask(), std::memory_order_release);
        refreshMappedSlotFault();
        if (!sLittleFsReady) return;

        for (uint8_t id = SLOT_COUNT + 1; id <= 31; id++) {
            char path[12];
            snprintf(path, sizeof(path), "%02u.wav", static_cast<unsigned>(id));
            if (LittleFS.exists(path)) LittleFS.remove(path);
        }
        if (LittleFS.exists(SLOTS_TEMP_PATH)) LittleFS.remove(SLOTS_TEMP_PATH);
        loadSlotRecords();

        for (uint8_t id = 1; id <= SLOT_COUNT; id++) {
            const SlotRecord &record = sSlotsFile.records[id - 1];
            if (record.used != 1) continue;
            char path[12];
            snprintf(path, sizeof(path), "%02u.wav", static_cast<unsigned>(id));
            File file = LittleFS.open(path, "r");
            if (!file) continue;
            WavInfo info;
            uint32_t crc = 0;
            if (validWavAndCrc(file, crc, info) && crc == record.crc32) setSlot(id, info, crc);
            file.close();
        }
        sSourceCheckRequested.store(true, std::memory_order_release);
    }

    void update()
    {
        if (sState != State::WaitingForDisplay && sState != State::WaitingForPlayback) return;
        if (millis() - sStartedAt > OPERATION_TIMEOUT_MS) {
            fail("Asteptarea pentru audio a expirat");
            return;
        }
        if (sState == State::WaitingForDisplay) {
            if (!sDisplayAck.load(std::memory_order_acquire)) return;
            sState = State::WaitingForPlayback;
        }
        if (Sound::isPlaying()) return;
        if (!SDCard::isReady() || !SDCard::acquireExclusive(1000)) {
            fail("Card SD ocupat sau indisponibil");
            return;
        }
        sSdExclusive = true;
        SD.remove(sTempPath);
        sUploadFile = SD.open(sTempPath, FILE_WRITE);
        if (!sUploadFile) {
            fail("Nu se poate crea fisierul temporar pe SD");
            return;
        }
        sState = State::Receiving;
    }

    bool beginUpload(uint32_t totalBytes, const char *fileName, uint32_t expectedCrc32)
    {
        if (sState != State::Idle && sState != State::Complete && sState != State::Failed) {
            snprintf(sError, sizeof(sError), "Alta operatiune audio este in curs");
            return false;
        }
        uint8_t id = 0;
        if (totalBytes < 44 || totalBytes > MAX_AUDIO_FILE_SIZE || fileName == nullptr ||
            !parseAudioFilename(fileName, id)) {
            snprintf(sError, sizeof(sError), "Nume, ID sau dimensiune WAV invalida");
            return false;
        }

        snprintf(sFileName, sizeof(sFileName), "%s", fileName);
        snprintf(sTempPath, sizeof(sTempPath), "/.%02u.upload", static_cast<unsigned>(id));
        snprintf(sFinalSdPath, sizeof(sFinalSdPath), "/%s", fileName);
        sTotalBytes = totalBytes;
        sBytes = 0;
        sExpectedCrc = expectedCrc32;
        sUploadCrc = 0xFFFFFFFFUL;
        sStartedAt = millis();
        sError[0] = '\0';
        sUploadActive.store(true, std::memory_order_release);
        sDisplayAck.store(false, std::memory_order_relaxed);
        sDisplayRequested.store(true, std::memory_order_release);
        Sound::setInhibited(true);
        sState = State::WaitingForDisplay;
        return true;
    }

    bool isReadyForUpload()
    {
        return sState == State::Receiving;
    }

    bool writeUploadChunk(const uint8_t *data, size_t length)
    {
        if (sState != State::Receiving || data == nullptr || length == 0 ||
            sBytes + length > sTotalBytes || sUploadFile.write(data, length) != length) {
            return false;
        }
        sUploadCrc = crc32Update(sUploadCrc, data, length);
        sBytes += static_cast<uint32_t>(length);
        return true;
    }

    bool endUpload()
    {
        if (sState != State::Receiving || sBytes != sTotalBytes) {
            fail("Upload WAV incomplet");
            return false;
        }
        sState = State::Validating;
        sUploadFile.close();
        if (~sUploadCrc != sExpectedCrc) {
            fail("CRC32 upload invalid");
            return false;
        }

        File uploaded = SD.open(sTempPath, FILE_READ);
        if (!uploaded) {
            fail("Fisierul WAV de pe SD nu poate fi deschis");
            return false;
        }
        WavInfo sourceInfo;
        uint32_t sourceCrc = 0;
        const bool sourceValid = validWavAndCrc(uploaded, sourceCrc, sourceInfo) &&
                                 sourceCrc == sExpectedCrc;
        uploaded.close();
        if (!sourceValid) {
            fail("WAV invalid sau CRC32 SD diferit");
            return false;
        }

        uint8_t id = static_cast<uint8_t>((sFileName[0] - '0') * 10 + (sFileName[1] - '0'));
        if (!removeOtherFilesWithId(id, sFileName)) {
            fail("Nu se pot elimina duplicatele ID-ului WAV de pe SD");
            return false;
        }
        if (SD.exists(sFinalSdPath) && !SD.remove(sFinalSdPath)) {
            fail("Nu se poate inlocui WAV-ul de pe SD");
            return false;
        }
        if (!SD.rename(sTempPath, sFinalSdPath)) {
            fail("Nu se poate confirma WAV-ul pe SD");
            return false;
        }

        sState = State::Copying;
        if (!writeManifestEntry(sFileName, sourceCrc)) {
            fail("WAV salvat, dar manifestul SOUNDS.CRC nu s-a actualizat");
            return false;
        }
        finish(State::Complete, nullptr);
        return true;
    }

    void abortUpload()
    {
        if (sState == State::Idle || sState == State::Complete || sState == State::Failed) return;
        fail("Upload WAV intrerupt");
    }

    const char *loadSlotFromSd(uint8_t slot, const char *fileName)
    {
        uint8_t fileId = 0;
        if (slot == 0 || slot > SLOT_COUNT) return operationError("Slot invalid");
        if (fileName == nullptr || !parseAudioFilename(fileName, fileId)) {
            return operationError("Nume fisier invalid");
        }
        if (const char *error = beginSlotOperation(true)) return error;

        char path[40];
        snprintf(path, sizeof(path), "/%s", fileName);
        File source = SD.open(path, FILE_READ);
        if (!source) {
            endSlotOperation();
            return operationError("Fisierul nu exista pe SD");
        }
        WavInfo info;
        uint32_t crc = 0;
        const bool valid = validWavAndCrc(source, crc, info);
        source.close();
        uint32_t reference = 0;
        const char *error = nullptr;
        if (!valid) {
            error = "WAV invalid pe SD";
        } else if (!lookupManifest(fileName, reference)) {
            error = "Fara CRC de referinta; reincarcati fisierul din web";
        } else if (reference != crc) {
            error = "CRC diferit de manifest; fisier corupt pe SD";
        } else if (!ensureLittleFs() || !copySdFileToLittleFs(path, slot, crc, info)) {
            if (sError[0] == '\0') snprintf(sError, sizeof(sError), "Copiere in slot esuata");
            endSlotOperation();
            return sError;
        }
        endSlotOperation();
        sSourceCheckRequested.store(true, std::memory_order_release);
        return error != nullptr ? operationError(error) : nullptr;
    }

    const char *clearSlot(uint8_t slot)
    {
        if (slot == 0 || slot > SLOT_COUNT) return operationError("Slot invalid");
        if (const char *error = beginSlotOperation(false)) return error;
        if (!ensureLittleFs()) {
            endSlotOperation();
            return sError;
        }
        invalidateSlot(slot);
        if (!clearSlotRecord(slot)) {
            endSlotOperation();
            return sError;
        }
        char path[12];
        snprintf(path, sizeof(path), "%02u.wav", static_cast<unsigned>(slot));
        const bool removed = !LittleFS.exists(path) || LittleFS.remove(path);
        endSlotOperation();
        sSourceCheckRequested.store(true, std::memory_order_release);
        return removed ? nullptr : operationError("Fisierul slotului nu poate fi sters");
    }

    size_t slotsJson(char *out, size_t capacity)
    {
        size_t used = static_cast<size_t>(snprintf(out, capacity, "{\"slots\":["));
        const EventRules::Config &rules = EventRules::config();
        for (uint8_t id = 1; id <= SLOT_COUNT && used < capacity; id++) {
            const SlotRecord &record = sSlotsFile.records[id - 1];
            char source[32];
            appendSafeName(source, sizeof(source), record.used == 1 ? record.source : "");
            char use[48] = {};
            if (id == EventRules::ALARM_SLOT) {
                snprintf(use, sizeof(use), "Alarma");
            } else if (id == EventRules::OVERLOAD_SLOT) {
                snprintf(use, sizeof(use), "Suprasarcina");
            } else if (id == EventRules::RINGBACK_SLOT) {
                snprintf(use, sizeof(use), "Ringback");
            } else {
                size_t length = 0;
                for (uint8_t index = 0; index < EventRules::RULE_COUNT; index++) {
                    const EventRules::Rule &rule = rules.rules[index];
                    if (rule.enabled != 1 || rule.slot != id || length + 5 >= sizeof(use)) continue;
                    length += static_cast<size_t>(snprintf(use + length, sizeof(use) - length,
                        "%sR%u", length == 0 ? "" : " ", static_cast<unsigned>(index + 1)));
                }
            }
            static const char *const kSdState[] = { "unknown", "valid", "invalid" };
            const uint8_t sdState = sSdSource[id].load(std::memory_order_acquire);
            used += static_cast<size_t>(snprintf(out + used, capacity - used,
                "%s{\"id\":%u,\"valid\":%s,\"source\":\"%s\",\"crc\":\"%08lx\",\"sd\":\"%s\",\"use\":\"%s\"}",
                id == 1 ? "" : ",", static_cast<unsigned>(id), sSlots[id] ? "true" : "false",
                source, static_cast<unsigned long>(record.used == 1 ? record.crc32 : 0),
                kSdState[sdState <= 2 ? sdState : 0], use));
        }
        if (used < capacity) used += static_cast<size_t>(snprintf(out + used, capacity - used, "]}"));
        return used < capacity ? used : 0;
    }

    void getStatus(Status &out)
    {
        out.phase = (sState == State::WaitingForDisplay || sState == State::WaitingForPlayback)
            ? Phase::Waiting
            : (sState == State::Receiving ? Phase::Receiving
            : (sState == State::Validating ? Phase::Validating
            : (sState == State::Copying ? Phase::Copying
            : (sState == State::Complete ? Phase::Complete
            : (sState == State::Failed ? Phase::Failed : Phase::Idle)))));
        out.bytes = sBytes;
        out.total = sTotalBytes;
        snprintf(out.fileName, sizeof(out.fileName), "%s", sFileName);
        snprintf(out.error, sizeof(out.error), "%s", sError);
    }

    const char *lastError()
    {
        return sError;
    }

    bool slotInfo(uint8_t id, SlotInfo &out)
    {
        if (id == 0 || id > SLOT_COUNT || !sSlots[id]) return false;
        out = sSlotInfo[id];
        return true;
    }

    const char *listSdFilesJson(char *out, size_t capacity, size_t &length)
    {
        length = 0;
        if (sState != State::Idle && sState != State::Complete && sState != State::Failed) {
            return "Alta operatiune audio este in curs";
        }
        if (!SDCard::isReady()) return "Card SD indisponibil";
        // Fanionul exclusiv e folosit doar de pe Core 0, deci e o verificare sigura de ocupare.
        if (SDCard::isExclusiveRequested()) return "Card SD ocupat de alta operatiune";
        if (Sound::isPlaying()) return "Redare audio in curs; reincercati";
        if (!SDCard::acquireExclusive(1000)) return "Card SD ocupat";

        File root = SD.open("/");
        if (!root || !root.isDirectory()) {
            if (root) root.close();
            SDCard::releaseExclusive();
            return "Radacina cardului SD nu poate fi citita";
        }

        // Rezerva pentru inchiderea JSON-ului: ],"truncated":true}
        constexpr size_t TAIL_RESERVE = 24;
        size_t used = static_cast<size_t>(snprintf(out, capacity, "{\"files\":["));
        bool first = true;
        bool truncated = false;
        File entry = root.openNextFile();
        while (entry) {
            const char *name = entry.name();
            if (name != nullptr && name[0] != '\0' && name[0] != '.') {
                char escaped[96];
                size_t escapedLength = 0;
                for (const char *cursor = name; *cursor != '\0' && escapedLength + 3 < sizeof(escaped); ++cursor) {
                    const uint8_t value = static_cast<uint8_t>(*cursor);
                    if (value < 0x20) continue;
                    if (value == '"' || value == '\\') escaped[escapedLength++] = '\\';
                    escaped[escapedLength++] = static_cast<char>(value);
                }
                escaped[escapedLength] = '\0';

                uint8_t id = 0;
                const bool isDirectory = entry.isDirectory();
                if (isDirectory || !parseAudioFilename(name, id)) id = 0;
                char item[160];
                const int itemLength = snprintf(item, sizeof(item),
                    "%s{\"name\":\"%s\",\"size\":%lu,\"dir\":%s,\"id\":%u}",
                    first ? "" : ",", escaped,
                    static_cast<unsigned long>(isDirectory ? 0 : entry.size()),
                    isDirectory ? "true" : "false", static_cast<unsigned>(id));
                if (itemLength <= 0 || used + static_cast<size_t>(itemLength) + TAIL_RESERVE >= capacity) {
                    truncated = true;
                    entry.close();
                    break;
                }
                memcpy(out + used, item, static_cast<size_t>(itemLength));
                used += static_cast<size_t>(itemLength);
                first = false;
            }
            entry.close();
            entry = root.openNextFile();
        }
        root.close();
        SDCard::releaseExclusive();

        used += static_cast<size_t>(snprintf(out + used, capacity - used,
                                             "],\"truncated\":%s}", truncated ? "true" : "false"));
        length = used;
        return nullptr;
    }

    static PlayResult startSlot(uint8_t id)
    {
        if (!sLittleFsReady) return PlayResult::NotReady;
        if (id == 0 || id > SLOT_COUNT || !sSlots[id] || !sSlotInfo[id].isValid) {
            return PlayResult::NotFound;
        }
        if (sUploadActive.load(std::memory_order_acquire) || sPlaybackActive ||
            Sound::isPlaying()) {
            return PlayResult::Busy;
        }

        char path[12];
        snprintf(path, sizeof(path), "%02u.wav", static_cast<unsigned>(id));
        File file = LittleFS.open(path, "r");
        if (!file) return PlayResult::NotFound;

        const SlotInfo info = sSlotInfo[id];
        if (file.size() < static_cast<size_t>(info.dataOffset) + info.dataSize ||
            !file.seek(info.dataOffset)) {
            file.close();
            invalidateSlot(id);
            return PlayResult::InvalidWav;
        }
        if (!Sound::beginSdStream()) {
            file.close();
            return PlayResult::Busy;
        }

        sPlaybackFile = file;
        sPlaybackId = id;
        sPlaybackBytesRemaining = info.dataSize;
        sPlaybackActive = true;
        return PlayResult::Started;
    }

    PlayResult playFromLittleFs(uint8_t id)
    {
        sStreamToken.store(sCutoffToken.load(std::memory_order_acquire), std::memory_order_release);
        return startSlot(id);
    }

    void requestPlay(uint8_t slot, Settings::AudioEvent fallback, bool interrupt)
    {
        const uint16_t token = sNextToken++;
        if (sNextToken == 0) sNextToken = 1;
        if (interrupt) {
            sCutoffToken.store(token, std::memory_order_release);
            sPendingFallback.store(0, std::memory_order_release);
            Sound::stop();
        }
        const uint32_t tokenBits = static_cast<uint32_t>(token) << 16;
        const uint32_t eventBits = static_cast<uint32_t>(static_cast<uint8_t>(fallback)) << 8;
        if (slot == 0 || slot > SLOT_COUNT) {
            if (fallback != Settings::AudioEvent::None) {
                sPendingFallback.store(tokenBits | static_cast<uint8_t>(fallback), std::memory_order_release);
            }
            return;
        }
        sPendingPlayback.store(tokenBits | eventBits | slot, std::memory_order_release);
    }

    void requestStop()
    {
        const uint16_t token = sNextToken++;
        if (sNextToken == 0) sNextToken = 1;
        sCutoffToken.store(token, std::memory_order_release);
        sPendingPlayback.store(0, std::memory_order_release);
        sPendingFallback.store(0, std::memory_order_release);
        Sound::stop();
    }

    bool playbackIdle()
    {
        return sPendingPlayback.load(std::memory_order_acquire) == 0 &&
               sPendingFallback.load(std::memory_order_acquire) == 0 && !Sound::isPlaying();
    }

    void setMappedSlots(uint16_t mask)
    {
        sMappedMask.store(mask, std::memory_order_release);
        refreshMappedSlotFault();
    }

    void updateCore0()
    {
        const uint32_t fallback = sPendingFallback.exchange(0, std::memory_order_acq_rel);
        if (fallback != 0 && !tokenIsStale(static_cast<uint16_t>(fallback >> 16))) {
            switch (static_cast<Settings::AudioEvent>(fallback & 0xFF)) {
                case Settings::AudioEvent::Stop: Sound::liftStopped(); break;
                case Settings::AudioEvent::Alarm: Sound::alarm(); break;
                case Settings::AudioEvent::Overload: Sound::overload(); break;
                default: break;
            }
        }
        // Un stream pornit de Core 1 dupa o intrerupere se opreste aici (Sound e detinut de Core 0).
        if (Sound::isSdStreamActive() && tokenIsStale(sStreamToken.load(std::memory_order_acquire))) {
            Sound::stop();
        }
    }

    bool mappedSlotFault()
    {
        return sMappedSlotFault.load(std::memory_order_acquire);
    }

    void requestMappedSlotCheck()
    {
        sCheckRequested.store(true, std::memory_order_release);
    }

    // Pas de avarie provizoriu (vezi events_todo S3b): poate fi eliminat, cu trecere directa la hardcodat.
    bool playSdSource(uint8_t slot)
    {
        if (slot == 0 || slot > SLOT_COUNT || !SDCard::isReady()) return false;
        const SlotRecord &record = sSlotsFile.records[slot - 1];
        if (record.used != 1 ||
            sSdSource[slot].load(std::memory_order_acquire) != static_cast<uint8_t>(SdSource::Valid)) {
            return false;
        }
        return SDCard::playAudioPath(record.source) == SDCard::PlayResult::Started;
    }

    void updateCore1()
    {
        if (!sPlaybackActive) {
            const uint32_t request = sPendingPlayback.load(std::memory_order_acquire);
            uint32_t expected = request;
            if (request != 0 && request != REQUEST_PROCESSING &&
                sPendingPlayback.compare_exchange_strong(expected, REQUEST_PROCESSING,
                                                         std::memory_order_acq_rel)) {
                abortSlotCheckFile();
                const uint16_t token = static_cast<uint16_t>(request >> 16);
                const uint8_t slot = static_cast<uint8_t>(request & 0xFF);
                const uint8_t event = static_cast<uint8_t>((request >> 8) & 0xFF);
                sStreamToken.store(token, std::memory_order_release);
                const PlayResult result = startSlot(slot);
                uint32_t processing = REQUEST_PROCESSING;
                if (result == PlayResult::Busy) {
                    sPendingPlayback.compare_exchange_strong(processing, request, std::memory_order_acq_rel);
                } else {
                    if (result != PlayResult::Started && !tokenIsStale(token) &&
                        !playSdSource(slot) && event != 0) {
                        sPendingFallback.store((static_cast<uint32_t>(token) << 16) | event,
                                               std::memory_order_release);
                    }
                    sPendingPlayback.compare_exchange_strong(processing, 0, std::memory_order_acq_rel);
                }
            }
        }
        if (!sPlaybackActive) {
            updateSlotCheck();
            return;
        }
        abortSlotCheckFile();
        if (!Sound::isSdStreamActive()) {
            sPlaybackFile.close();
            sPlaybackActive = false;
            sPlaybackBytesRemaining = 0;
            return;
        }

        const size_t freeSamples = Sound::sdStreamFreeSamples();
        if (freeSamples == 0) return;
        if (sPlaybackBytesRemaining == 0) {
            Sound::finishSdStream();
            sPlaybackFile.close();
            sPlaybackActive = false;
            return;
        }

        const size_t samplesToRead = std::min(
            std::min(freeSamples, sizeof(sPlaybackSamples) / sizeof(sPlaybackSamples[0])),
            static_cast<size_t>(sPlaybackBytesRemaining / sizeof(int16_t)));
        const size_t bytesToRead = samplesToRead * sizeof(int16_t);
        const int bytesRead = sPlaybackFile.read(
            reinterpret_cast<uint8_t *>(sPlaybackSamples), bytesToRead);
        if (bytesRead <= 0 || (bytesRead & 1) != 0) {
            invalidateSlot(sPlaybackId);
            Sound::finishSdStream();
            sPlaybackFile.close();
            sPlaybackActive = false;
            sPlaybackId = 0;
            sPlaybackBytesRemaining = 0;
            return;
        }

        const size_t samplesRead = static_cast<size_t>(bytesRead) / sizeof(int16_t);
        const size_t pushed = Sound::pushSdStreamSamples(sPlaybackSamples, samplesRead);
        sPlaybackBytesRemaining -= static_cast<uint32_t>(bytesRead);
        if (pushed != samplesRead || sPlaybackBytesRemaining == 0) {
            Sound::finishSdStream();
            sPlaybackFile.close();
            sPlaybackActive = false;
            sPlaybackId = 0;
        }
    }

    bool displayRequested()
    {
        return sDisplayRequested.load(std::memory_order_acquire);
    }

    void acknowledgeDisplay()
    {
        // Fisierul verificarii se inchide pe Core 1 inainte ca Core 0 sa scrie in LittleFS.
        abortSlotCheckFile();
        sDisplayAck.store(true, std::memory_order_release);
    }

    void setSoundSettingsHold(bool active)
    {
        sSoundSettingsHold.store(active, std::memory_order_release);
    }

    bool soundSettingsHold()
    {
        return sSoundSettingsHold.load(std::memory_order_acquire);
    }
}