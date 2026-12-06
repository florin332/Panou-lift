#include "OpenIPCService.h"

#include "Config.h"
#include "Sound.h"
#include "Transport.h"

#include <Arduino.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace OpenIPCService
{
    namespace
    {
        enum class Request : uint8_t { None, PassengerCall, PassengerStatus, Hangup, Defect };

        constexpr size_t RESPONSE_CAPACITY = 768;
        constexpr size_t BODY_CAPACITY = 512;
        constexpr size_t READ_BUDGET = 96;

        Request sQueuedRequest = Request::None;
        Request sActiveRequest = Request::None;
        CallState sCallState = CallState::Idle;
        DefectResult sDefectResult = DefectResult::None;
        bool sCallPolling = false;
        bool sPassengerCallActive = false;
        bool sReadingResponse = false;
        char sResponse[RESPONSE_CAPACITY] = {};
        size_t sResponseLength = 0;
        uint32_t sRequestStartedAt = 0;
        uint32_t sLastStatusPollAt = 0;
        uint32_t sPassengerCallStartedAt = 0;
        uint8_t sStatusPollFailures = 0;

        void recordStatusPollFailure()
        {
            if (sStatusPollFailures < Config::OpenIPC::STATUS_FAILURES_BEFORE_UNKNOWN) {
                sStatusPollFailures++;
            }
            if (sStatusPollFailures >= Config::OpenIPC::STATUS_FAILURES_BEFORE_UNKNOWN) {
                sCallState = CallState::Unknown;
            }
        }

        bool queueRequest(Request request)
        {
            if (request == Request::None || sQueuedRequest != Request::None) return false;
            sQueuedRequest = request;
            return true;
        }

        const char *requestMethod(Request request)
        {
            switch (request) {
                case Request::PassengerCall: return "POST /api/v1/sip/call";
                case Request::PassengerStatus: return "GET /api/v1/sip/status";
                case Request::Hangup: return "POST /api/v1/sip/hangup";
                case Request::Defect: return "GET /cgi-bin/defect.cgi";
                default: return nullptr;
            }
        }

        bool startRequest(Request request)
        {
            const char *method = requestMethod(request);
            if (method == nullptr) return false;

            Sound::update();
            const bool connected = Transport::cameraConnect();
            Sound::update();
            if (!connected) {
                Transport::cameraDisconnect();
                return false;
            }

            const bool needsBasicAuth = request != Request::Defect;
            const char *authHeader = needsBasicAuth && Config::OpenIPC::AUTHORIZATION_BASE64[0] != '\0'
                ? "Authorization: Basic " : "";
            const char *authToken = authHeader[0] != '\0'
                ? Config::OpenIPC::AUTHORIZATION_BASE64 : "";
            const char *authLineEnding = authHeader[0] != '\0' ? "\r\n" : "";
            char requestText[384] = {};
            const int requestLength = snprintf(requestText, sizeof(requestText),
                "%s HTTP/1.1\r\nHost: %u.%u.%u.%u\r\n%s%s%s%sConnection: close\r\n\r\n",
                method,
                Config::OpenIPC::CAMERA_IP[0], Config::OpenIPC::CAMERA_IP[1],
                Config::OpenIPC::CAMERA_IP[2], Config::OpenIPC::CAMERA_IP[3],
                (request == Request::PassengerCall || request == Request::Hangup) ?
                    "Content-Length: 0\r\n" : "",
                authHeader, authToken, authLineEnding);
            if (requestLength <= 0 || static_cast<size_t>(requestLength) >= sizeof(requestText)) {
                Transport::cameraDisconnect();
                return false;
            }

            // Ethernet_Generic 2.8.1 sends the complete buffer but returns 0.
            Sound::update();
            Transport::cameraWrite(reinterpret_cast<const uint8_t *>(requestText),
                                    static_cast<size_t>(requestLength));
            Sound::update();
            sActiveRequest = request;
            sReadingResponse = true;
            sResponseLength = 0;
            sResponse[0] = '\0';
            sRequestStartedAt = millis();
            return true;
        }

        bool responseParts(int &statusCode, const char *&body, size_t &bodyLength)
        {
            const char *lineEnd = strstr(sResponse, "\r\n");
            const char *bodyStart = strstr(sResponse, "\r\n\r\n");
            if (lineEnd == nullptr || bodyStart == nullptr) return false;

            char statusLine[48] = {};
            const size_t statusLength = static_cast<size_t>(lineEnd - sResponse);
            if (statusLength == 0 || statusLength >= sizeof(statusLine)) return false;
            memcpy(statusLine, sResponse, statusLength);
            statusLine[statusLength] = '\0';
            if (sscanf(statusLine, "HTTP/%*s %d", &statusCode) != 1) return false;

            body = bodyStart + 4;
            bodyLength = sResponseLength - static_cast<size_t>(body - sResponse);
            return true;
        }

        bool containsIgnoreCase(const char *text, const char *needle)
        {
            if (text == nullptr || needle == nullptr || *needle == '\0') return false;
            const size_t needleLength = strlen(needle);
            for (const char *candidate = text; *candidate != '\0'; candidate++) {
                size_t index = 0;
                while (index < needleLength && candidate[index] != '\0' &&
                       tolower(static_cast<unsigned char>(candidate[index])) ==
                           tolower(static_cast<unsigned char>(needle[index]))) {
                    index++;
                }
                if (index == needleLength) return true;
            }
            return false;
        }

        bool decodeChunkedBody(const char *encoded, size_t encodedLength,
                               char *decoded, size_t decodedCapacity)
        {
            size_t inputOffset = 0;
            size_t outputLength = 0;
            while (inputOffset < encodedLength) {
                const char *lineEnd = nullptr;
                for (size_t index = inputOffset; index + 1 < encodedLength; index++) {
                    if (encoded[index] == '\r' && encoded[index + 1] == '\n') {
                        lineEnd = encoded + index;
                        break;
                    }
                }
                if (lineEnd == nullptr) return false;

                char sizeText[16] = {};
                const size_t sizeLength = static_cast<size_t>(lineEnd - (encoded + inputOffset));
                if (sizeLength == 0 || sizeLength >= sizeof(sizeText)) return false;
                memcpy(sizeText, encoded + inputOffset, sizeLength);
                sizeText[sizeLength] = '\0';
                char *sizeEnd = nullptr;
                const unsigned long chunkSize = strtoul(sizeText, &sizeEnd, 16);
                if (sizeEnd == sizeText || (*sizeEnd != '\0' && *sizeEnd != ';')) return false;

                inputOffset = static_cast<size_t>(lineEnd - encoded) + 2;
                if (chunkSize == 0) {
                    if (outputLength >= decodedCapacity) return false;
                    decoded[outputLength] = '\0';
                    return true;
                }
                if (chunkSize > encodedLength - inputOffset ||
                    chunkSize + outputLength >= decodedCapacity) return false;
                memcpy(decoded + outputLength, encoded + inputOffset, chunkSize);
                outputLength += chunkSize;
                inputOffset += chunkSize;
                if (inputOffset + 2 > encodedLength || encoded[inputOffset] != '\r' ||
                    encoded[inputOffset + 1] != '\n') return false;
                inputOffset += 2;
            }
            return false;
        }

        const char *findJsonValue(const char *json, const char *key)
        {
            char quotedKey[32] = {};
            const int keyLength = snprintf(quotedKey, sizeof(quotedKey), "\"%s\"", key);
            if (keyLength <= 0 || static_cast<size_t>(keyLength) >= sizeof(quotedKey)) return nullptr;

            const char *position = json;
            while ((position = strstr(position, quotedKey)) != nullptr) {
                position += keyLength;
                while (*position == ' ' || *position == '\t' || *position == '\r' || *position == '\n') position++;
                if (*position++ != ':') continue;
                while (*position == ' ' || *position == '\t' || *position == '\r' || *position == '\n') position++;
                return position;
            }
            return nullptr;
        }

        bool jsonBooleanIsTrue(const char *json, const char *key)
        {
            const char *value = findJsonValue(json, key);
            return value != nullptr && strncmp(value, "true", 4) == 0 &&
                   (value[4] == ',' || value[4] == '}' || value[4] == ' ' || value[4] == '\r' || value[4] == '\n');
        }

        bool jsonNumberIsZero(const char *json, const char *key)
        {
            const char *value = findJsonValue(json, key);
            if (value == nullptr || *value < '0' || *value > '9') return false;
            char *end = nullptr;
            const long number = strtol(value, &end, 10);
            return number == 0 && end != value &&
                   (*end == ',' || *end == '}' || *end == ' ' || *end == '\r' || *end == '\n');
        }

        bool jsonStringEquals(const char *json, const char *key, const char *expected)
        {
            const char *value = findJsonValue(json, key);
            if (value == nullptr || *value++ != '"') return false;
            const size_t expectedLength = strlen(expected);
            return strncmp(value, expected, expectedLength) == 0 && value[expectedLength] == '"';
        }

        CallState parseCallState(const char *body, size_t bodyLength)
        {
            while (bodyLength > 0 && (*body == ' ' || *body == '\r' || *body == '\n' || *body == '\t')) {
                body++;
                bodyLength--;
            }
            while (bodyLength > 0 && (body[bodyLength - 1] == ' ' || body[bodyLength - 1] == '\r' ||
                   body[bodyLength - 1] == '\n' || body[bodyLength - 1] == '\t')) bodyLength--;
            if (bodyLength < 2 || body[0] != '{' || body[bodyLength - 1] != '}') return CallState::Unknown;

            char json[BODY_CAPACITY] = {};
            if (bodyLength >= sizeof(json)) return CallState::Unknown;
            memcpy(json, body, bodyLength);
            json[bodyLength] = '\0';

            if (jsonBooleanIsTrue(json, "idle") && jsonNumberIsZero(json, "activeLegs")) {
                return CallState::Idle;
            }
            if (jsonStringEquals(json, "state", "confirmed")) return CallState::Answered;
            if (jsonBooleanIsTrue(json, "ringing") || jsonStringEquals(json, "state", "calling")) {
                return CallState::Ringing;
            }
            return CallState::Unknown;
        }

        void handleRequestResult(Request request, bool transportOk)
        {
            int statusCode = 0;
            const char *encodedBody = nullptr;
            size_t encodedLength = 0;
            char decodedBody[BODY_CAPACITY] = {};
            bool responseOk = transportOk && responseParts(statusCode, encodedBody, encodedLength);
            const bool chunked = containsIgnoreCase(sResponse, "Transfer-Encoding: chunked");
            const char *body = encodedBody;
            size_t bodyLength = encodedLength;

            if (responseOk && chunked) {
                responseOk = decodeChunkedBody(encodedBody, encodedLength, decodedBody, sizeof(decodedBody));
                body = decodedBody;
                bodyLength = strlen(decodedBody);
            }
            responseOk = responseOk && statusCode >= 200 && statusCode < 300;

            switch (request) {
                case Request::PassengerCall:
                    Serial.printf("[OPENIPC] passenger call POST %s, HTTP %d\n",
                                  responseOk ? "accepted" : "failed", statusCode);
                    if (responseOk) {
                        sCallPolling = true;
                        sLastStatusPollAt = millis() - Config::OpenIPC::STATUS_POLL_INTERVAL_MS;
                        sCallState = CallState::Unknown;
                    } else {
                        sCallPolling = false;
                        sPassengerCallActive = false;
                        sCallState = CallState::Idle;
                    }
                    break;
                case Request::PassengerStatus:
                    if (responseOk) {
                        const CallState parsedState = parseCallState(body, bodyLength);
                        if (parsedState == CallState::Unknown) {
                            recordStatusPollFailure();
                        } else {
                            sStatusPollFailures = 0;
                            sCallState = parsedState;
                            if (sCallState == CallState::Idle) {
                                sCallPolling = false;
                                sPassengerCallActive = false;
                            }
                        }
                    } else {
                        recordStatusPollFailure();
                    }
                    sLastStatusPollAt = millis();
                    break;
                case Request::Hangup:
                    sCallState = CallState::Idle;
                    sCallPolling = false;
                    sPassengerCallActive = false;
                    break;
                case Request::Defect:
                    if (transportOk && statusCode >= 200 && statusCode < 300) {
                        sDefectResult = containsIgnoreCase(body, "429") ?
                            DefectResult::Cooldown : DefectResult::Accepted;
                    } else {
                        sDefectResult = DefectResult::Failed;
                    }
                    break;
                default:
                    break;
            }
        }

        void finishRequest(bool success)
        {
            const Request completed = sActiveRequest;
            Transport::cameraDisconnect();
            sReadingResponse = false;
            sActiveRequest = Request::None;
            handleRequestResult(completed, success);
        }

        void updateResponse(uint32_t now)
        {
            uint8_t bytes[READ_BUDGET];
            const int available = Transport::cameraAvailable();
            if (available > 0) {
                const size_t count = static_cast<size_t>(available) < sizeof(bytes) ?
                    static_cast<size_t>(available) : sizeof(bytes);
                const int received = Transport::cameraRead(bytes, count);
                if (received > 0) {
                    if (static_cast<size_t>(received) > sizeof(sResponse) - sResponseLength - 1) {
                        finishRequest(false);
                        return;
                    }
                    memcpy(sResponse + sResponseLength, bytes, static_cast<size_t>(received));
                    sResponseLength += static_cast<size_t>(received);
                    sResponse[sResponseLength] = '\0';
                }
            }

            if (!Transport::cameraConnected() && Transport::cameraAvailable() == 0) {
                finishRequest(sResponseLength > 0);
            } else if (now - sRequestStartedAt >= Config::OpenIPC::RESPONSE_TIMEOUT_MS) {
                finishRequest(false);
            }
        }
    }

    void init()
    {
        sCallState = CallState::Idle;
        sDefectResult = DefectResult::None;
        sCallPolling = false;
        sPassengerCallActive = false;
        sStatusPollFailures = 0;
        sQueuedRequest = Request::None;
        sActiveRequest = Request::None;
        sReadingResponse = false;
        sResponseLength = 0;
    }

    void update()
    {
        const uint32_t now = millis();
        if (sPassengerCallActive &&
            now - sPassengerCallStartedAt >= Config::OpenIPC::MAX_CALL_DURATION_MS) {
            if (sActiveRequest == Request::PassengerCall || sActiveRequest == Request::PassengerStatus) {
                Transport::cameraDisconnect();
                sReadingResponse = false;
                sActiveRequest = Request::None;
            }
            if (sQueuedRequest == Request::PassengerCall || sQueuedRequest == Request::PassengerStatus) {
                sQueuedRequest = Request::None;
            }
            sCallPolling = false;
            sPassengerCallActive = false;
            sStatusPollFailures = 0;
            sCallState = CallState::Idle;
            return;
        }
        if (sReadingResponse) {
            updateResponse(now);
            return;
        }

        const uint16_t pollInterval = sCallState == CallState::Unknown
            ? Config::OpenIPC::UNKNOWN_POLL_INTERVAL_MS
            : Config::OpenIPC::STATUS_POLL_INTERVAL_MS;
        if (sQueuedRequest == Request::None && sCallPolling &&
            now - sLastStatusPollAt >= pollInterval) {
            sQueuedRequest = Request::PassengerStatus;
        }
        if (sQueuedRequest == Request::None) return;

        const Request request = sQueuedRequest;
        sQueuedRequest = Request::None;
        if (!startRequest(request)) {
            if (request == Request::PassengerCall) {
                Serial.println("[OPENIPC] passenger call connect/send failed");
            }
            handleRequestResult(request, false);
        }
    }

    bool startPassengerCall()
    {
        if (sCallState != CallState::Idle || sCallPolling || !queueRequest(Request::PassengerCall)) return false;
        sCallState = CallState::Unknown;
        sPassengerCallActive = true;
        sPassengerCallStartedAt = millis();
        sStatusPollFailures = 0;
        return true;
    }

    bool hangupCall()
    {
        return queueRequest(Request::Hangup);
    }

    bool requestDefectCall()
    {
        sDefectResult = DefectResult::None;
        return queueRequest(Request::Defect);
    }

    CallState callState() { return sCallState; }
    DefectResult defectResult() { return sDefectResult; }
    bool busy() { return sReadingResponse || sQueuedRequest != Request::None; }
}