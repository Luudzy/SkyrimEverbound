#pragma once

#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Serialization.hpp>
#include <TiltedCore/Stl.hpp>
#include <Messages/Message.h>

namespace SendBuffer
{
// Buffer::Writer does not retain failed-write state when growth fails. Track every
// rejected allocation attempt, including a large write followed by smaller writes that fit.
class LimitedAllocator final : public TiltedPhoques::Allocator
{
public:
    LimitedAllocator(TiltedPhoques::Allocator& aAllocator, size_t aCapacity) noexcept
        : m_allocator(aAllocator)
        , m_capacity(aCapacity)
    {
    }

    void* Allocate(size_t aSize) noexcept override
    {
        if (aSize > m_capacity)
        {
            m_failed = true;
            m_exceededCapacity = true;
            return nullptr;
        }
        void* pData = m_allocator.Allocate(aSize);
        m_failed |= (pData == nullptr);
        return pData;
    }

    void Free(void* apData) noexcept override { m_allocator.Free(apData); }
    size_t Size(void* apData) noexcept override { return m_allocator.Size(apData); }
    [[nodiscard]] bool Failed() const noexcept { return m_failed; }
    [[nodiscard]] bool ExceededCapacity() const noexcept { return m_exceededCapacity; }
    void ResetFailed() noexcept
    {
        m_failed = false;
        m_exceededCapacity = false;
    }

private:
    TiltedPhoques::Allocator& m_allocator;
    size_t m_capacity;
    bool m_failed{false};
    bool m_exceededCapacity{false};
};

template <typename MessageT>
class PacketBuffer
{
public:
    PacketBuffer(const MessageT& acMessage, TiltedPhoques::Allocator& aAllocator, size_t aCapacity) noexcept
        : m_allocator(aAllocator, aCapacity)
        , m_writer(&m_buffer)
    {
        m_buffer.SetAllocator(&m_allocator);
        if (!m_buffer.Resize(aCapacity))
            return;
        m_writer.WriteBits(0, 8); // PacketView / Snappy header byte.
        acMessage.Serialize(m_writer);
    }

    TP_NOCOPYMOVE(PacketBuffer);

    [[nodiscard]] bool IsComplete() const noexcept
    {
        return !m_allocator.Failed() && m_buffer.GetWriteData() != nullptr && m_writer.Size() <= m_buffer.GetSize();
    }

    [[nodiscard]] bool ExceededCapacity() const noexcept { return m_allocator.ExceededCapacity(); }
    [[nodiscard]] uint8_t* GetData() const noexcept { return m_buffer.GetWriteData(); }
    [[nodiscard]] size_t Size() const noexcept { return m_writer.Size(); }

private:
    LimitedAllocator m_allocator;
    TiltedPhoques::Buffer m_buffer;
    TiltedPhoques::Buffer::Writer m_writer;
};

// Reusable fixed-capacity buffer for hot-path server serialization with zero per-send allocations
// while still rejecting any message that attempts to overflow the fixed capacity.
class FixedScratchBuffer
{
public:
    explicit FixedScratchBuffer(size_t aCapacity) noexcept
        : m_allocator(*TiltedPhoques::Allocator::GetDefault(), aCapacity)
        , m_capacity(aCapacity)
    {
        m_buffer.SetAllocator(&m_allocator);
        m_ready = m_buffer.Resize(aCapacity);
    }

    TP_NOCOPYMOVE(FixedScratchBuffer);

    template <typename MessageT>
    [[nodiscard]] bool Serialize(const MessageT& acMessage, size_t& aOutSize) noexcept
    {
        aOutSize = 0;
        if (!m_ready || m_buffer.GetSize() != m_capacity || m_buffer.GetWriteData() == nullptr)
            return false;

        m_allocator.ResetFailed();
        TiltedPhoques::Buffer::Writer writer(&m_buffer);
        writer.WriteBits(0, 8); // PacketView / Snappy header byte.
        acMessage.Serialize(writer);
        if (m_allocator.Failed() || writer.Size() > m_capacity || m_buffer.GetSize() != m_capacity)
            return false;

        aOutSize = writer.Size();
        return true;
    }

    [[nodiscard]] uint8_t* GetData() const noexcept { return m_buffer.GetWriteData(); }

private:
    LimitedAllocator m_allocator;
    TiltedPhoques::Buffer m_buffer;
    size_t m_capacity;
    bool m_ready{false};
};
} // namespace SendBuffer
