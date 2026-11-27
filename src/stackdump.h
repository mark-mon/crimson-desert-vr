#pragma once
// Dev: log the calling thread and its return-address chain (module+offset) - CDVR frame structure research.
namespace stackdump {
void Log(const char* what);
}
