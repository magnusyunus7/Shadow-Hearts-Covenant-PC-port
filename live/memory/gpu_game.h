#pragma once
#include <cstdint>
uint8_t* acquireExperimentalVram();
bool isExperimentalVram(const uint8_t* ptr);
void reportExperimentalGpu();
