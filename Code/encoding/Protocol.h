#pragma once

#include <cstdint>

// ADR-0012 phase (a): informational protocol version and capability bits exchanged in the handshake.
// The acceptance rule is UNCHANGED (the server still requires Version == BUILD_COMMIT); these fields only let a peer
// know what the other side speaks. A legacy peer that does not send them decodes as ProtocolVersion 0, Capabilities 0.
// v3 (STAB-032): ownership epochs on DrawWeaponRequest and RequestActionEvents (optional trailing fields).
// v4: ownership epochs on movement snapshots in both directions (optional trailing fields).
// v5: causal inventory corrections and application receipts.
// v6: application receipts identify the exact admitted inventory revision.
// v7 (ADR-0017): atomic two-endpoint inventory transfers, observer fanout, and cross-session recovery tokens.
// v7 + kCapEnvironmentalHit (RQ/STAB-030): replication of the root hit of an environmental destruction chain. Additive:
// the two new opcodes are appended and only exchanged between peers that both advertise the bit.
inline constexpr uint32_t kProtocolVersion = 7;

// Capability bits. A sender may use a feature only if the peer advertised the bit (ADR-0012 phase (c) rule).
inline constexpr uint64_t kCapServerShutdownNotice = 1ull << 0; // peer understands NotifyServerShutdown
inline constexpr uint64_t kCapOwnershipEpochEvents = 1ull << 1;  // peer sends/validates ownership epochs on DrawWeaponRequest and RequestActionEvents

inline constexpr uint64_t kCapInventorySnapshotRecovery = 1ull << 2; // bounded RequestInventorySnapshot recovery and divergence convergence

// What this build supports. The effective set for a session is the intersection of both peers.
inline constexpr uint64_t kCapMovementOwnershipEpoch = 1ull << 3;
inline constexpr uint64_t kCapCausalInventoryCorrection = 1ull << 4;
inline constexpr uint64_t kCapInventoryCorrectionRevision = 1ull << 5;
// Complete v7 atomic inventory transfer contract (ADR-0017). Requires snapshot recovery + causal correction + revisions.
inline constexpr uint64_t kCapInventoryTransfer = 1ull << 6;
// Root hit of an environmental destruction chain (EnvironmentalHitRequest / NotifyEnvironmentalHit).
inline constexpr uint64_t kCapEnvironmentalHit = 1ull << 7;
inline constexpr uint64_t kInventoryTransferPrerequisites =
    kCapInventorySnapshotRecovery | kCapCausalInventoryCorrection | kCapInventoryCorrectionRevision;
inline constexpr uint64_t kProtocolCapabilities =
    kCapServerShutdownNotice | kCapOwnershipEpochEvents | kCapInventorySnapshotRecovery | kCapMovementOwnershipEpoch |
    kCapCausalInventoryCorrection | kCapInventoryCorrectionRevision | kCapInventoryTransfer | kCapEnvironmentalHit;

namespace Protocol
{
[[nodiscard]] constexpr uint64_t NegotiateCapabilities(uint64_t aPeerCapabilities, uint64_t aLocalCapabilities) noexcept
{
    uint64_t negotiated = aPeerCapabilities & aLocalCapabilities;
    if ((negotiated & kCapInventoryTransfer) != 0 &&
        (negotiated & kInventoryTransferPrerequisites) != kInventoryTransferPrerequisites)
    {
        negotiated &= ~kCapInventoryTransfer;
    }
    return negotiated;
}
} // namespace Protocol
