#pragma once

#include <Messages/ClientMessageFactory.h>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <cstddef>
#include <cstdint>

namespace Protocol
{
/**
 * @brief AUD-NET-03 / EVB-REV-NET0304 N1: unauthenticated connections may only decode
 * AuthenticationRequest. Reject empty buffers and all other opcodes before ClientMessageFactory::Extract
 * can allocate containers from untrusted packet counts.
 */
[[nodiscard]] inline bool IsPreAuthPacketAllowed(const void* apData, const size_t aSize) noexcept
{
    if (!apData || aSize == 0)
        return false;

    TiltedPhoques::ViewBuffer buf(const_cast<uint8_t*>(static_cast<const uint8_t*>(apData)), aSize);
    TiltedPhoques::Buffer::Reader peek(&buf);
    uint64_t opcode = kClientOpcodeMax;
    return peek.ReadBits(opcode, 8) && opcode == kAuthenticationRequest;
}
} // namespace Protocol
