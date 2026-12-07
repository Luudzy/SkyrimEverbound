#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <cstdint>

/**
 * @brief Astra C2: defers an authoritative remote death (NotifyDeathStateChange(IsDead=true))
 * when the bound actor currently has no loaded 3D (GetNiNode() == nullptr) outside WaitingFor3D.
 * Verified on SE 1.7.104.0 Actor::KillImpl (ID 37896, 0x1406ab0cf): calling Kill() without 3D
 * skips Havok ragdoll activation. Fenced by session, ownership epoch, binding generation, and
 * S1 NativeInstanceId; cleared on revive, ownership handoff, actor removal, or disconnect.
 */
struct PendingRemoteDeath
{
    uint32_t OwnershipEpoch{0};
    uint32_t BindingGeneration{0};
    uint32_t Session{0};
    uint64_t NativeInstanceId{0};
    bool CreditLocalKiller{false};
    double ReadyWaitMs{0.0};
};
