#pragma once

#include <Messages/StringCacheUpdate.h>

struct StringCache
{
    TP_NOCOPYMOVE(StringCache);

    // Admission limits for the authoritative (server) cache. Strings arrive from untrusted clients through
    // CachedString, so only short strings are interned and the cache is bounded in entries and bytes. A string
    // that is not admitted keeps travelling inline, which CachedString already supports, so the wire format is
    // unchanged. kMaxEntries stays below the 16-bit count field of StringCacheUpdate.
    static constexpr size_t kMaxStringLength = 256;
    static constexpr size_t kMaxEntries = 4096;
    static constexpr size_t kMaxTotalBytes = 96 * 1024;
    // Upper bound of string payload bytes in one StringCacheUpdate, well below the transport message ceiling.
    static constexpr size_t kMaxUpdateBytes = 64 * 1024;
    // The whole cache can be pushed to a joining player in one synchronous burst, ahead of its other join messages.
    // GameNetworkingSockets refuses (and TiltedConnect silently drops) sends once its per-connection send buffer is
    // full (k_ESteamNetworkingConfig_SendBufferSize, 512 KiB by default and not changed by this project), so the
    // worst-case burst must stay far below that, leaving the rest for snapshots. Each value costs at most a 2-byte
    // length prefix (lengths <= 256), each chunk a small fixed header.
    static constexpr size_t kMaxBurstBytes = 128 * 1024;
    static constexpr size_t kTransportSendBufferBytes = 512 * 1024;
    static_assert(kMaxTotalBytes + kMaxEntries * 2 + 1024 <= kMaxBurstBytes, "worst-case string cache burst exceeds its budget");
    static_assert(kMaxBurstBytes * 4 <= kTransportSendBufferBytes, "string cache burst must leave most of the send buffer free");
    static_assert(kMaxStringLength < 16384, "a value's length prefix must stay within 2 varint bytes");
    static_assert(kMaxEntries <= 0xFFFF, "StringCacheUpdate encodes StartId and its value count in 16 bits");

    [[nodiscard]] bool Contains(const TiltedPhoques::String&) const noexcept;

    [[nodiscard]] std::optional<uint32_t> operator[](const TiltedPhoques::String&) const noexcept;
    [[nodiscard]] std::optional<const TiltedPhoques::String> operator[](uint32_t) const noexcept;
    uint32_t Add(const TiltedPhoques::String&) noexcept;
    // Queues a string for admission by ProcessDirty. Returns false when the string can never be admitted.
    bool AddWanted(const TiltedPhoques::String&) noexcept;
    [[nodiscard]] size_t Size() const noexcept;
    [[nodiscard]] size_t TotalBytes() const noexcept { return m_totalBytes; }
    // Serializes values from aStartId onwards, at most aMaxBytes of string payload (always at least one value when
    // any remain). aStartId is advanced past the serialized values; callers commit it only after a successful send.
    [[nodiscard]] StringCacheUpdate Serialize(uint32_t& aStartId, size_t aMaxBytes = kMaxUpdateBytes) const noexcept;
    // Sends every value from aCursor onwards as contiguous chunks through aSend (bool(const StringCacheUpdate&)),
    // stopping at the first chunk aSend refuses. Returns the cursor after the last accepted chunk; a result below
    // Size() means the receiver is missing values and must not be sent cached ids for them.
    template <class TSend> [[nodiscard]] uint32_t SendFrom(uint32_t aCursor, TSend&& aSend, size_t aMaxBytes = kMaxUpdateBytes) const
    {
        while (aCursor < m_idToString.size())
        {
            uint32_t next = aCursor;
            const auto cChunk = Serialize(next, aMaxBytes);
            if (!aSend(cChunk))
                break;
            aCursor = next;
        }
        return aCursor;
    }

    // Applies a contiguous update. A gap, an overlap or a duplicate value is rejected without mutating the cache.
    [[nodiscard]] bool Deserialize(const StringCacheUpdate& aMessage) noexcept;
    void Clear() noexcept;
    // Admits queued strings within the limits. Returns true only when new values were added.
    bool ProcessDirty() noexcept;
    void ClearDirty() noexcept;

    static StringCache& Get() noexcept;

private:
    TiltedPhoques::Vector<TiltedPhoques::String> m_idToString;
    mutable TiltedPhoques::Set<TiltedPhoques::String> m_wantedStrings;
    TiltedPhoques::Map<TiltedPhoques::String, uint32_t> m_stringToId;
    size_t m_totalBytes = 0;

    StringCache();
};
