#pragma once

#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>

// Strict decoding (EVB-NET-01 N2). The TiltedCore reader has no persistent failure state: a ReadBits that does not fit
// returns false, writes 0 and does NOT advance, so a truncated packet decodes as zeroed fields. The factories therefore
// decode from a zero-padded copy and reject the message when the reader moved past the REAL end of the payload (see
// StrictExtract in the message factories). While that is happening the true payload size is published here, so the
// bounded readers and HasRemainingBits keep seeing the real size instead of the padded one.
inline thread_local std::optional<uint64_t> t_readLimitBits;

// Set by any decoder that detects an impossible claim (a count or length larger than the data left). A valid packet never
// triggers it; DecodeStrict turns it into a rejection instead of letting the claim be silently clamped.
inline thread_local bool t_readViolation = false;
inline void NoteReadViolation() noexcept
{
    t_readViolation = true;
}

struct ReadLimitScope
{
    explicit ReadLimitScope(const uint64_t aBits) noexcept
        : m_previous(t_readLimitBits)
    {
        t_readLimitBits = aBits;
    }
    ~ReadLimitScope() { t_readLimitBits = m_previous; }
    ReadLimitScope(const ReadLimitScope&) = delete;
    ReadLimitScope& operator=(const ReadLimitScope&) = delete;

private:
    std::optional<uint64_t> m_previous;
};

// Total number of readable bits of the payload being decoded.
[[nodiscard]] inline uint64_t ReaderTotalBits(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    return t_readLimitBits.value_or(static_cast<uint64_t>(aReader.GetBuffer()->GetSize()) * 8u);
}

// Decodes one message through aDecode(reader) from a zero-padded copy of the unread payload and returns true only if the
// decoder never read past the real end. Use it in the message factories; it never mutates state itself.
template <typename TDecode> [[nodiscard]] bool DecodeStrict(TiltedPhoques::Buffer::Reader& aReader, TDecode&& aDecode) noexcept
{
    constexpr size_t cSlackBytes = 32; // larger than any single read (64 bits), so an over-read always advances
    const size_t cRealBytes = aReader.GetBuffer()->GetSize();
    const size_t cStartBits = aReader.GetBitPosition();
    if (cStartBits > cRealBytes * 8u)
        return false;

    TiltedPhoques::Buffer padded(cRealBytes + cSlackBytes);
    uint8_t* const pWrite = padded.GetWriteData();
    std::copy_n(aReader.GetBuffer()->GetData(), cRealBytes, pWrite);
    std::fill(pWrite + cRealBytes, pWrite + cRealBytes + cSlackBytes, uint8_t{0});

    TiltedPhoques::Buffer::Reader paddedReader(&padded);
    paddedReader.Advance(cStartBits / 8u);
    if (cStartBits % 8u != 0)
    {
        uint64_t skipped = 0;
        (void)paddedReader.ReadBits(skipped, cStartBits % 8u);
    }

    bool decoded = false;
    const bool cPreviousViolation = t_readViolation;
    t_readViolation = false;
    {
        const ReadLimitScope scope(static_cast<uint64_t>(cRealBytes) * 8u);
        decoded = aDecode(paddedReader);
    }
    const bool cViolation = t_readViolation;
    t_readViolation = cPreviousViolation;
    if (!decoded || cViolation || paddedReader.GetBitPosition() > static_cast<uint64_t>(cRealBytes) * 8u)
        return false;

    // Leave the caller's reader where the strict decoder ended.
    const size_t cEndBits = paddedReader.GetBitPosition();
    aReader.Reset();
    aReader.Advance(cEndBits / 8u);
    if (cEndBits % 8u != 0)
    {
        uint64_t skipped = 0;
        (void)aReader.ReadBits(skipped, cEndBits % 8u);
    }
    return true;
}

// Reads an element count from an UNTRUSTED packet and bounds it by the bits still unread.
//
// Every serialized element takes at least one bit, so a valid packet never has a count larger than the bits left
// in it and is unaffected. A forged count (for example 2^40) would otherwise drive a decode loop for billions of
// iterations (100% CPU, audit A-14) or a huge resize() (out-of-memory). With the bound the loop can never run
// longer than the packet is big. Reads of the remaining count elements past the end simply stop early.
[[nodiscard]] inline uint32_t ReadBoundedCount(TiltedPhoques::Buffer::Reader& aReader, uint64_t aMinBitsPerElement) noexcept;

[[nodiscard]] inline uint32_t ReadBoundedCount(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    return ReadBoundedCount(aReader, 1u);
}

// Same, for elements whose encoding is known to take at least aMinBitsPerElement bits (AUD-NET-03). Bounding by one bit
// per element let a forged count reach (packet bits) elements, and a resize() of large structs then allocated about
// sizeof(T) / 1 bit times the packet size. With the real minimum the count is bounded by what the packet can encode.
[[nodiscard]] inline uint32_t ReadBoundedCount(TiltedPhoques::Buffer::Reader& aReader, const uint64_t aMinBitsPerElement) noexcept
{
    const uint64_t cCount = TiltedPhoques::Serialization::ReadVarInt(aReader);

    const uint64_t cTotalBits = ReaderTotalBits(aReader);
    const uint64_t cPosition = static_cast<uint64_t>(aReader.GetBitPosition());
    const uint64_t cRemainingBits = cTotalBits > cPosition ? cTotalBits - cPosition : 0u;
    const uint64_t cMaxElements = cRemainingBits / std::max<uint64_t>(aMinBitsPerElement, 1u);

    if (cCount > cMaxElements)
        NoteReadViolation();
    return static_cast<uint32_t>(std::min(cCount, cMaxElements));
}

// Reads a length-prefixed string (same wire format as TiltedPhoques::Serialization::ReadString: VarInt byte count,
// then the bytes) from an UNTRUSTED packet. The library reader resizes to the forged length before reading, so a
// length such as 2^40 throws bad_alloc inside a noexcept decoder and terminates the process, including before
// authentication. Here the length is bounded by the bytes still unread; a longer claim yields an empty string.
// Verified against the library reader for every bit offset in TPTests ("Bounded string reader matches ...").
[[nodiscard]] inline TiltedPhoques::String ReadBoundedString(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    const uint64_t cLength = TiltedPhoques::Serialization::ReadVarInt(aReader);

    const uint64_t cTotalBits = ReaderTotalBits(aReader);
    const uint64_t cPosition = static_cast<uint64_t>(aReader.GetBitPosition());
    const uint64_t cRemainingBytes = (cTotalBits > cPosition ? cTotalBits - cPosition : 0u) / 8u;

    TiltedPhoques::String result;
    if (cLength > cRemainingBytes)
    {
        NoteReadViolation();
        return result;
    }

    // The library format aligns to the next byte boundary after the length, even for an empty string, and ReadBytes
    // is what performs that alignment. Always call it (with 0 bytes when empty) so the reader position stays identical.
    result.resize(static_cast<size_t>(cLength));
    uint8_t scratch = 0;
    uint8_t* const pDestination = result.empty() ? &scratch : reinterpret_cast<uint8_t*>(result.data());
    if (!aReader.ReadBytes(pDestination, static_cast<size_t>(cLength)))
    {
        NoteReadViolation();
        result.clear();
    }
    return result;
}

// True when at least aBits bits remain unread. Used for optional trailing fields appended after the original wire
// format: a legacy sender simply does not include them.
[[nodiscard]] inline bool HasRemainingBits(TiltedPhoques::Buffer::Reader& aReader, uint64_t aBits) noexcept
{
    const uint64_t cTotalBits = ReaderTotalBits(aReader);
    const uint64_t cPosition = static_cast<uint64_t>(aReader.GetBitPosition());
    return cTotalBits > cPosition && cTotalBits - cPosition >= aBits;
}
