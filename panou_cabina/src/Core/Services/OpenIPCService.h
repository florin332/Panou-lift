#ifndef OPEN_IPC_SERVICE_H
#define OPEN_IPC_SERVICE_H

#include <cstdint>

namespace OpenIPCService
{
    enum class CallState : uint8_t { Idle, Ringing, Answered, Unknown };
    enum class DefectResult : uint8_t { None, Accepted, Cooldown, Failed };

    void init();
    void update();
    bool startPassengerCall();
    bool hangupCall();
    bool requestDefectCall();
    CallState callState();
    DefectResult defectResult();
    bool busy();
}

#endif