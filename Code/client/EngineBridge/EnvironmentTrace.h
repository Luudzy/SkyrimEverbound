#pragma once

#include <BranchInfo.h>
#include <cstdint>

#if (!IS_MASTER) && !defined(TP_SKYRIM_1_6_1170)
namespace EngineBridge::EnvironmentTrace
{
inline constexpr uint32_t kBleakFallsCell = 0x000371DE;

void Start() noexcept;
void Flush() noexcept;
bool IsEnabled() noexcept;
}
#endif
