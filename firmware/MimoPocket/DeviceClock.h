#pragma once

#include <time.h>

bool validDeviceTime(time_t epoch);
void loadDeviceClock();
bool updateDeviceClock(time_t epoch);
void syncDeviceClock(bool connected);
