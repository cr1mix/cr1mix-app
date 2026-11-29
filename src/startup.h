#pragma once
#include "common.h"

struct StartupApp {
    std::wstring name, command, publisher, approveKey, valueName;
    bool allUsers = false, enabled = true;
};

std::vector<StartupApp> startupApps();
bool startupSet(const StartupApp& a, bool on);
