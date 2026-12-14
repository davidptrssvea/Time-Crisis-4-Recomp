#pragma once

#include <cstdint>

namespace vpn3
{
bool practiceRecordsEnabled();
bool appendPracticeRecord(bool boss, int chapter, uint64_t value, char difficulty, unsigned players);
}
