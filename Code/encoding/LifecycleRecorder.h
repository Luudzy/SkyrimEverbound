#pragma once

// Actor Lifecycle Flight Recorder.
//
// A bounded ring of fixed-size records describing actor lifecycle transitions and native operations.
//  - Record() never allocates, waits or calls into the game. With recording disabled it only reads the enable flag.
//  - Storage is allocated by Configure() at startup, outside the crash path.
//  - Readers and writers try to claim a slot once. A crash can leave a slot claimed, so readers skip it.
//  - DumpToFile() uses stack storage and Win32 file APIs. File I/O can still block.
// Binding generation: populated from ActorBindings::Registry for tracked actors (0 when unknown/untracked).

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <functional>
#include <thread>
#endif

namespace Lifecycle
{
enum class Event : uint16_t
{
    Unknown = 0,
    SessionStart,
    SessionEnd,
    ActorSpawnRequested,
    ActorRemoved,
    LocalActorAssigned,
    RemoteBound,
    ReferenceInvalidated,
    CellAttached,
    CellDetached,
    Ready3D,
    AnimationGraphReady,
    PhysicsReady,
    OwnershipGained,
    OwnershipChanged,
    OwnershipDeclined,
    OwnershipRelinquished,
    NativeOperation, // Phase Enter/Exit; Arg0 = operation id (see Operation)
    PendingCancelled,
    DeathState,        // Arg0 = 1 dead, 0 alive; Arg1 = revision when known
    InventoryRevision, // Arg0 = revision low 32 bits
    KillToMatch,
    RespawnToMatch
};

enum class Operation : uint32_t
{
    None = 0,
    MoveActor,
    ForceAction,
    Kill,
    Resurrect,
    SetInventory
};

enum class Phase : uint16_t
{
    Point = 0,
    Enter = 1,
    Exit = 2
};

inline constexpr uint32_t kUnknown = 0xFFFFFFFFu;

struct Payload
{
    uint64_t Ticks;
    uint32_t ThreadId;
    uint32_t SessionId;
    uint32_t ServerId;
    uint32_t FormId;
    uint32_t BindingGeneration;
    uint32_t OwnershipEpoch;
    uint16_t Type;
    uint16_t Phase;
    uint32_t Arg0;
    uint32_t Arg1;
};
static_assert(sizeof(Payload) == 48, "the dump format and the offline decoder assume 48-byte records");

struct FileHeader
{
    char Magic[8]; // "EVBLIFE1"
    uint32_t Version;
    uint32_t RecordSize;
    uint64_t TicksPerSecond;
    uint64_t NextIndex; // sequence high water mark, including skipped records
    uint32_t Capacity;
    uint32_t Count;     // records that follow
};
static_assert(sizeof(FileHeader) == 40, "the offline decoder assumes a 40-byte header");

inline uint32_t CurrentThreadId() noexcept
{
#if defined(_WIN32)
    return static_cast<uint32_t>(::GetCurrentThreadId());
#else
    return static_cast<uint32_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
#endif
}

inline uint64_t NowTicks() noexcept
{
#if defined(_WIN32)
    LARGE_INTEGER value;
    ::QueryPerformanceCounter(&value);
    return static_cast<uint64_t>(value.QuadPart);
#else
    return static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

inline uint64_t TicksPerSecond() noexcept
{
#if defined(_WIN32)
    LARGE_INTEGER value;
    ::QueryPerformanceFrequency(&value);
    return static_cast<uint64_t>(value.QuadPart);
#else
    return static_cast<uint64_t>(std::chrono::steady_clock::period::den / std::chrono::steady_clock::period::num);
#endif
}

class Recorder
{
  public:
    static Recorder& Get() noexcept
    {
        static Recorder instance;
        return instance;
    }

    // Allocates the ring. Call once at startup, before other threads record. capacity is rounded up to a power of two.
    // Calling it again while recording is not supported.
    void Configure(const bool aEnabled, const uint32_t aCapacity = 8192) noexcept
    {
        m_enabled.store(false, std::memory_order_release);
        if (!aEnabled)
            return;

        uint32_t capacity = 64;
        while (capacity < aCapacity && capacity < (1u << 20))
            capacity <<= 1;

        m_slots.reset(new (std::nothrow) Slot[capacity]());
        if (!m_slots)
            return;

        m_capacity = capacity;
        m_mask = capacity - 1;
        m_ticksPerSecond = TicksPerSecond();
        m_next.store(0, std::memory_order_relaxed);
        m_enabled.store(true, std::memory_order_release);
    }

    [[nodiscard]] bool Enabled() const noexcept { return m_enabled.load(std::memory_order_relaxed); }
    [[nodiscard]] uint32_t Capacity() const noexcept { return m_capacity; }
    [[nodiscard]] uint64_t Written() const noexcept { return m_next.load(std::memory_order_relaxed); }

    uint32_t BeginSession() noexcept
    {
        const uint32_t session = m_session.fetch_add(1, std::memory_order_relaxed) + 1;
        Record(Event::SessionStart, Phase::Point, kUnknown, kUnknown, 0, 0);
        return session;
    }

    void Record(const Event aEvent, const Phase aPhase, const uint32_t aServerId, const uint32_t aFormId, const uint32_t aOwnershipEpoch,
                const uint32_t aArg0, const uint32_t aArg1 = 0, const uint32_t aBindingGeneration = 0) noexcept
    {
        if (!m_enabled.load(std::memory_order_acquire))
            return;

        const uint64_t index = m_next.fetch_add(1, std::memory_order_relaxed);
        Slot& slot = m_slots[index & m_mask];
        const uint64_t sequence = index + 1;
        uint64_t expected = slot.Sequence.load(std::memory_order_relaxed);
        // A stalled writer can reach its slot after a newer writer has already gone around the ring.
        if (sequence == kSlotBusy || expected >= sequence ||
            !slot.Sequence.compare_exchange_strong(expected, kSlotBusy, std::memory_order_acquire, std::memory_order_relaxed))
            return;

        slot.Data.Ticks = NowTicks();
        slot.Data.ThreadId = CurrentThreadId();
        slot.Data.SessionId = m_session.load(std::memory_order_relaxed);
        slot.Data.ServerId = aServerId;
        slot.Data.FormId = aFormId;
        slot.Data.BindingGeneration = aBindingGeneration;
        slot.Data.OwnershipEpoch = aOwnershipEpoch;
        slot.Data.Type = static_cast<uint16_t>(aEvent);
        slot.Data.Phase = static_cast<uint16_t>(aPhase);
        slot.Data.Arg0 = aArg0;
        slot.Data.Arg1 = aArg1;
        slot.Sequence.store(sequence, std::memory_order_release);
    }

    // Copies up to aMax consistent records, oldest first. Torn or overwritten slots are skipped. No allocation.
    size_t Snapshot(Payload* apOut, const size_t aMax) const noexcept
    {
        if (!apOut || aMax == 0 || !m_enabled.load(std::memory_order_acquire))
            return 0;

        const uint64_t end = m_next.load(std::memory_order_acquire);
        const uint64_t span = end < m_capacity ? end : m_capacity;
        size_t written = 0;
        for (uint64_t index = end - span; index < end && written < aMax; ++index)
        {
            if (TryCopy(index, apOut[written]))
                ++written;
        }
        return written;
    }

#if defined(_WIN32)
    // Best-effort dump using Win32 file calls and stack storage.
    bool DumpToFile(const wchar_t* apPath) const noexcept
    {
        if (!apPath || !m_enabled.load(std::memory_order_acquire))
            return false;

        const HANDLE file = ::CreateFileW(apPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;

        const uint64_t end = m_next.load(std::memory_order_acquire);
        const uint64_t span = end < m_capacity ? end : m_capacity;

        FileHeader header{};
        std::memcpy(header.Magic, "EVBLIFE1", 8);
        header.Version = 1;
        header.RecordSize = sizeof(Payload);
        header.TicksPerSecond = m_ticksPerSecond;
        header.NextIndex = end;
        header.Capacity = m_capacity;
        header.Count = 0; // patched below, after the valid records are counted

        constexpr size_t kBatch = 64;
        Payload batch[kBatch];
        size_t inBatch = 0;
        uint32_t count = 0;
        bool ok = true;
        DWORD written = 0;

        // Reserve the header, then stream records.
        ok = ::WriteFile(file, &header, sizeof(header), &written, nullptr) && written == sizeof(header);
        for (uint64_t index = end - span; ok && index < end; ++index)
        {
            if (!TryCopy(index, batch[inBatch]))
                continue;
            ++inBatch;
            ++count;
            if (inBatch == kBatch)
            {
                ok = ::WriteFile(file, batch, static_cast<DWORD>(sizeof(batch)), &written, nullptr) && written == sizeof(batch);
                inBatch = 0;
            }
        }
        if (ok && inBatch > 0)
            ok = ::WriteFile(file, batch, static_cast<DWORD>(inBatch * sizeof(Payload)), &written, nullptr) && written == inBatch * sizeof(Payload);

        if (ok)
        {
            header.Count = count;
            LARGE_INTEGER zero{};
            ok = ::SetFilePointerEx(file, zero, nullptr, FILE_BEGIN) && ::WriteFile(file, &header, sizeof(header), &written, nullptr) &&
                 written == sizeof(header);
        }
        ::CloseHandle(file);
        return ok;
    }

    // Writes lifecycle_<pid>.evb next to the executable without allocating or waiting on a slot.
    bool DumpNextToExecutable() const noexcept
    {
        wchar_t path[MAX_PATH + 32];
        const DWORD length = ::GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return false;

        DWORD cut = length;
        while (cut > 0 && path[cut - 1] != L'\\' && path[cut - 1] != L'/')
            --cut;

        static const wchar_t kPrefix[] = L"lifecycle_";
        for (const wchar_t c : kPrefix)
        {
            if (c == 0)
                break;
            path[cut++] = c;
        }

        wchar_t digits[12];
        int digitCount = 0;
        DWORD pid = ::GetCurrentProcessId();
        do
        {
            digits[digitCount++] = static_cast<wchar_t>(L'0' + pid % 10);
            pid /= 10;
        } while (pid != 0 && digitCount < 11);
        while (digitCount > 0)
            path[cut++] = digits[--digitCount];

        static const wchar_t kSuffix[] = L".evb";
        for (const wchar_t c : kSuffix)
        {
            path[cut++] = c;
            if (c == 0)
                break;
        }
        return DumpToFile(path);
    }
#endif

  private:
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    static constexpr uint64_t kSlotBusy = std::numeric_limits<uint64_t>::max();

    struct Slot
    {
        mutable std::atomic<uint64_t> Sequence{0};
        Payload Data{};
    };

    bool TryCopy(uint64_t aIndex, Payload& aOut) const noexcept
    {
        const Slot& slot = m_slots[aIndex & m_mask];
        const uint64_t sequence = aIndex + 1;
        uint64_t expected = sequence;
        if (sequence == kSlotBusy ||
            !slot.Sequence.compare_exchange_strong(expected, kSlotBusy, std::memory_order_acquire, std::memory_order_relaxed))
            return false;

        aOut = slot.Data;
        slot.Sequence.store(sequence, std::memory_order_release);
        return true;
    }

    Recorder() = default;

    std::atomic<bool> m_enabled{false};
    std::atomic<uint64_t> m_next{0};
    std::atomic<uint32_t> m_session{0};
    std::unique_ptr<Slot[]> m_slots;
    uint32_t m_capacity{0};
    uint32_t m_mask{0};
    uint64_t m_ticksPerSecond{0};
};

// Scoped begin/end around a potentially reentrant native call.
class NativeScope
{
  public:
    NativeScope(const Operation aOperation, const uint32_t aServerId, const uint32_t aFormId, const uint32_t aEpoch = 0, const uint32_t aBindingGeneration = 0) noexcept
        : m_operation(static_cast<uint32_t>(aOperation))
        , m_serverId(aServerId)
        , m_formId(aFormId)
        , m_epoch(aEpoch)
        , m_bindingGeneration(aBindingGeneration)
    {
        Recorder::Get().Record(Event::NativeOperation, Phase::Enter, m_serverId, m_formId, m_epoch, m_operation, 0, m_bindingGeneration);
    }

    ~NativeScope() { Recorder::Get().Record(Event::NativeOperation, Phase::Exit, m_serverId, m_formId, m_epoch, m_operation, 0, m_bindingGeneration); }

    NativeScope(const NativeScope&) = delete;
    NativeScope& operator=(const NativeScope&) = delete;

  private:
    uint32_t m_operation;
    uint32_t m_serverId;
    uint32_t m_formId;
    uint32_t m_epoch;
    uint32_t m_bindingGeneration;
};
} // namespace Lifecycle
