#include <BranchInfo.h>
#include "CrashHandler.h"
#include <CrashPolicy.h>
#include <LifecycleRecorder.h>
#include <DbgHelp.h>
#include <Windows.h>
#include <cstdio>
#include <cwchar>

namespace
{
CrashPolicy::CrashCaptureGate s_crashGate;

struct ActiveGateGuard
{
    DWORD ThreadId;
    ~ActiveGateGuard() noexcept { s_crashGate.Leave(ThreadId); }
};

bool BuildDumpPaths(
    wchar_t* apDirOut, size_t aDirCap, wchar_t* apFileNameOut, size_t aNameCap, wchar_t* apFullPathOut, size_t aFullCap,
    wchar_t* apSummaryPathOut, size_t aSummaryCap) noexcept
{
    wchar_t modulePath[MAX_PATH]{};
    const DWORD cPathLength = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    if (cPathLength == 0 || cPathLength >= MAX_PATH)
        return false;

    wchar_t* pLastSlash = std::wcsrchr(modulePath, L'\\');
    if (!pLastSlash)
        return false;
    *pLastSlash = L'\0';

    if (swprintf_s(apDirOut, aDirCap, L"%ls", modulePath) < 0)
        return false;

    SYSTEMTIME st{};
    GetSystemTime(&st);
    const DWORD cProcessId = GetCurrentProcessId();
    if (swprintf_s(
            apFileNameOut, aNameCap, L"crash_UTC_%04u-%02u-%02u_%02u-%02u-%02u_%lu.dmp",
            static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth), static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour), static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
            static_cast<unsigned long>(cProcessId)) < 0)
        return false;

    if (swprintf_s(apFullPathOut, aFullCap, L"%ls\\%ls", apDirOut, apFileNameOut) <= 0)
        return false;

    return swprintf_s(apSummaryPathOut, aSummaryCap, L"%ls\\crash_last_summary.txt", apDirOut) > 0;
}

void WriteCrashSummaryNoLocks(
    const wchar_t* apSummaryPath, const EXCEPTION_RECORD& acRecord, const DWORD aThreadId, const bool aIsUnhandled,
    const bool aDumpWritten, const DWORD aDumpError) noexcept
{
    if (!apSummaryPath || apSummaryPath[0] == L'\0')
        return;

    // Stack-only formatting + direct Win32 file write: never touches spdlog mutexes or heap allocators.
    char buffer[512]{};
    const int cLen = snprintf(
        buffer, sizeof(buffer),
        "stage=%s code=0x%08lX flags=0x%08lX address=0x%p thread=%lu minidump=%s minidump_err=0x%08lX\r\n",
        aIsUnhandled ? "unhandled" : "veh",
        static_cast<unsigned long>(acRecord.ExceptionCode),
        static_cast<unsigned long>(acRecord.ExceptionFlags),
        acRecord.ExceptionAddress,
        static_cast<unsigned long>(aThreadId),
        aDumpWritten ? "ok" : "skipped_or_failed",
        static_cast<unsigned long>(aDumpError));
    if (cLen <= 0)
        return;

    const HANDLE cFile = CreateFileW(apSummaryPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (cFile == INVALID_HANDLE_VALUE)
        return;

    DWORD written = 0;
    WriteFile(cFile, buffer, static_cast<DWORD>(cLen), &written, nullptr);
    CloseHandle(cFile);
}

LONG WINAPI TopLevelUnhandledExceptionFilter(PEXCEPTION_POINTERS apExceptionInfo);

LONG HandleCrashException(PEXCEPTION_POINTERS apExceptionInfo, const bool aIsUnhandled) noexcept
{
    if (!apExceptionInfo || !apExceptionInfo->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;

    const EXCEPTION_RECORD& cRecord = *apExceptionInfo->ExceptionRecord;
    const DWORD cExceptionCode = cRecord.ExceptionCode;
    if (!CrashPolicy::IsFatalCrashExceptionCode(cExceptionCode))
        return EXCEPTION_CONTINUE_SEARCH;

    const DWORD cThreadId = GetCurrentThreadId();
    const CrashPolicy::FaultIdentity cFault{
        reinterpret_cast<uintptr_t>(apExceptionInfo->ExceptionRecord),
        static_cast<uint32_t>(cExceptionCode),
        reinterpret_cast<uintptr_t>(cRecord.ExceptionAddress),
    };
    const uint64_t cNowMs = GetTickCount64();

    // Wait-free gate: avoids mutex self-deadlock on reentrant faults, bounds first-chance VEH captures,
    // and deduplicates a real crash that flows from VEH into the top-level unhandled filter.
    if (s_crashGate.TryEnter(cThreadId, cFault, cNowMs, aIsUnhandled) != CrashPolicy::ClaimOutcome::Acquired)
        return EXCEPTION_CONTINUE_SEARCH;

    // Always release the active-handler claim before returning so a handled first-chance SEH exception
    // cannot permanently blind capture of a genuine fatal crash later in the session.
    ActiveGateGuard activeGuard{cThreadId};

    // First thing: persist the actor lifecycle ring. Only Win32 file calls and stack storage, no heap, no locks.
    Lifecycle::Recorder::Get().DumpNextToExecutable();

    wchar_t dumpDir[MAX_PATH]{};
    wchar_t dumpName[128]{};
    wchar_t dumpPath[MAX_PATH]{};
    wchar_t summaryPath[MAX_PATH]{};
    const bool cHasPaths = BuildDumpPaths(dumpDir, MAX_PATH, dumpName, 128, dumpPath, MAX_PATH, summaryPath, MAX_PATH);

    // Persist a lock-free crash summary before invoking in-process MiniDumpWriteDump (which can still fail or hang
    // under severe loader-lock or heap corruption; external out-of-process capture remains a separate launcher concern).
    if (cHasPaths)
        WriteCrashSummaryNoLocks(summaryPath, cRecord, cThreadId, aIsUnhandled, false, ERROR_SUCCESS);

    bool dumpWritten = false;
    DWORD dumpError = ERROR_SUCCESS;

#if (IS_MASTER)
    volatile static bool bMiniDump = false;
#else
    volatile static bool bMiniDump = true;
#endif
    if (bMiniDump && cHasPaths)
    {
        const HANDLE cDumpFile = CreateFileW(dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (cDumpFile != INVALID_HANDLE_VALUE)
        {
            MINIDUMP_EXCEPTION_INFORMATION exceptionInfo{cThreadId, apExceptionInfo, FALSE};
            const auto cDumpType = static_cast<MINIDUMP_TYPE>(
                MiniDumpWithDataSegs | MiniDumpWithProcessThreadData | MiniDumpWithHandleData | MiniDumpWithThreadInfo);
            const BOOL cWritten = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), cDumpFile, cDumpType, &exceptionInfo, nullptr, nullptr);
            dumpError = cWritten ? ERROR_SUCCESS : GetLastError();
            CloseHandle(cDumpFile);
            if (cWritten)
            {
                dumpWritten = true;
                CrashHandler::PruneOldDumps(dumpDir, dumpName);
            }
            else
            {
                DeleteFileW(dumpPath);
            }
        }
        else
        {
            dumpError = GetLastError();
        }
    }

    if (cHasPaths)
        WriteCrashSummaryNoLocks(summaryPath, cRecord, cThreadId, aIsUnhandled, dumpWritten, dumpError);

    LONG retval = EXCEPTION_CONTINUE_SEARCH;
    if (!aIsUnhandled)
    {
        // Preserve compatibility with external CrashLogger top-level unhandled exception filters installed after us.
        LPTOP_LEVEL_EXCEPTION_FILTER pCurrentUnhandled = SetUnhandledExceptionFilter(CrashHandler::GetOriginalUnhandledExceptionFilter());
        SetUnhandledExceptionFilter(pCurrentUnhandled);
        if (pCurrentUnhandled &&
            pCurrentUnhandled != CrashHandler::GetOriginalUnhandledExceptionFilter() &&
            pCurrentUnhandled != &TopLevelUnhandledExceptionFilter)
        {
            if ((*pCurrentUnhandled)(apExceptionInfo) == EXCEPTION_CONTINUE_EXECUTION)
                retval = EXCEPTION_CONTINUE_EXECUTION;
        }
    }

    if (retval == EXCEPTION_CONTINUE_EXECUTION)
        s_crashGate.MarkRecovered(!aIsUnhandled);

    return retval;
}

LONG WINAPI VectoredExceptionHandler(PEXCEPTION_POINTERS apExceptionInfo)
{
    return HandleCrashException(apExceptionInfo, false);
}

LONG WINAPI TopLevelUnhandledExceptionFilter(PEXCEPTION_POINTERS apExceptionInfo)
{
    const LONG cResult = HandleCrashException(apExceptionInfo, true);
    if (cResult == EXCEPTION_CONTINUE_EXECUTION)
        return cResult;

    if (LPTOP_LEVEL_EXCEPTION_FILTER pOriginal = CrashHandler::GetOriginalUnhandledExceptionFilter();
        pOriginal && pOriginal != &TopLevelUnhandledExceptionFilter)
    {
        return (*pOriginal)(apExceptionInfo);
    }

    return EXCEPTION_CONTINUE_SEARCH;
}
} // namespace

LPTOP_LEVEL_EXCEPTION_FILTER CrashHandler::m_pUnhandled = nullptr;

CrashHandler::CrashHandler()
{
    m_pUnhandled = SetUnhandledExceptionFilter(&TopLevelUnhandledExceptionFilter);

    // Register at the tail (First = 0) so runtime VEHs (e.g. V8/CEF guard-page handlers) run first.
    m_handler = AddVectoredExceptionHandler(0, &VectoredExceptionHandler);
}

CrashHandler::~CrashHandler()
{
    if (m_handler)
    {
        RemoveVectoredExceptionHandler(m_handler);
        m_handler = nullptr;
    }

    // Restore the original top-level filter only if nobody replaced ours after startup (e.g. CrashLogger).
    LPTOP_LEVEL_EXCEPTION_FILTER pCurrent = SetUnhandledExceptionFilter(m_pUnhandled);
    if (pCurrent && pCurrent != &TopLevelUnhandledExceptionFilter)
        SetUnhandledExceptionFilter(pCurrent);
}

void CrashHandler::PruneOldDumps(const wchar_t* apDumpDir, const wchar_t* apKeepFileName) noexcept
{
    if (!apDumpDir || !apKeepFileName)
        return;

    wchar_t pattern[MAX_PATH]{};
    if (swprintf_s(pattern, MAX_PATH, L"%ls\\crash_*.dmp", apDumpDir) <= 0)
        return;

    struct DumpEntry
    {
        wchar_t Name[128]{};
        uint64_t LastWriteTime{};
    };

    // Keep up to kMaxRetainedDumps newest crash dumps using stack storage only (no heap allocation).
    constexpr size_t kMaxTracked = 32;
    DumpEntry entries[kMaxTracked]{};
    size_t count = 0;

    WIN32_FIND_DATAW findData{};
    const HANDLE hFind = FindFirstFileW(pattern, &findData);
    if (hFind == INVALID_HANDLE_VALUE)
        return;

    do
    {
        if ((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            continue;
        if (std::wcscmp(findData.cFileName, apKeepFileName) == 0)
            continue;

        const uint64_t cWriteTime = (static_cast<uint64_t>(findData.ftLastWriteTime.dwHighDateTime) << 32) | findData.ftLastWriteTime.dwLowDateTime;
        if (count < kMaxTracked)
        {
            if (swprintf_s(entries[count].Name, 128, L"%ls", findData.cFileName) > 0)
            {
                entries[count].LastWriteTime = cWriteTime;
                ++count;
            }
        }
    } while (FindNextFileW(hFind, &findData));
    FindClose(hFind);

    // Keep (kMaxRetainedDumps - 1) prior dumps alongside apKeepFileName; delete older ones.
    constexpr size_t kKeepPrior = CrashPolicy::kMaxRetainedDumps > 0 ? CrashPolicy::kMaxRetainedDumps - 1 : 0;
    while (count > kKeepPrior)
    {
        size_t oldest = 0;
        for (size_t i = 1; i < count; ++i)
        {
            if (entries[i].LastWriteTime < entries[oldest].LastWriteTime)
                oldest = i;
        }

        wchar_t fullPath[MAX_PATH]{};
        if (swprintf_s(fullPath, MAX_PATH, L"%ls\\%ls", apDumpDir, entries[oldest].Name) > 0)
            DeleteFileW(fullPath);

        entries[oldest] = entries[count - 1];
        --count;
    }
}
