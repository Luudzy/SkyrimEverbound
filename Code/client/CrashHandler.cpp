#include <BranchInfo.h>
#include "CrashHandler.h"
#include <CrashPolicy.h>
#include <LifecycleRecorder.h>
#include <DbgHelp.h>
#include <Windows.h>
#include <cwchar>

namespace
{
CrashPolicy::WaitFreeCrashClaim s_crashClaim;

bool BuildDumpPaths(wchar_t* apDirOut, size_t aDirCap, wchar_t* apFileNameOut, size_t aNameCap, wchar_t* apFullPathOut, size_t aFullCap) noexcept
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

    return swprintf_s(apFullPathOut, aFullCap, L"%ls\\%ls", apDirOut, apFileNameOut) > 0;
}
} // namespace

LONG WINAPI VectoredExceptionHandler(PEXCEPTION_POINTERS pExceptionInfo)
{
    if (!pExceptionInfo || !pExceptionInfo->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;

    const DWORD cExceptionCode = pExceptionInfo->ExceptionRecord->ExceptionCode;
    if (!CrashPolicy::IsFatalCrashExceptionCode(cExceptionCode))
        return EXCEPTION_CONTINUE_SEARCH;

    // Wait-free claim: never acquire a blocking mutex inside a VEH (avoids self-deadlock on reentrant faults
    // and avoids serializing non-fatal exceptions across threads).
    const DWORD cThreadId = GetCurrentThreadId();
    if (s_crashClaim.TryClaim(cThreadId) != CrashPolicy::ClaimOutcome::Acquired)
        return EXCEPTION_CONTINUE_SEARCH;

    LONG retval = EXCEPTION_CONTINUE_SEARCH;

    // First thing: persist the actor lifecycle ring. Only Win32 file calls and stack storage, no heap, no locks.
    Lifecycle::Recorder::Get().DumpNextToExecutable();

#if (IS_MASTER)
    volatile static bool bMiniDump = false;
#else
    volatile static bool bMiniDump = true;
#endif
    if (bMiniDump)
    {
        wchar_t dumpDir[MAX_PATH]{};
        wchar_t dumpName[128]{};
        wchar_t dumpPath[MAX_PATH]{};
        if (BuildDumpPaths(dumpDir, MAX_PATH, dumpName, 128, dumpPath, MAX_PATH))
        {
            const HANDLE cDumpFile = CreateFileW(dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (cDumpFile != INVALID_HANDLE_VALUE)
            {
                MINIDUMP_EXCEPTION_INFORMATION exceptionInfo{cThreadId, pExceptionInfo, FALSE};
                const auto cDumpType = static_cast<MINIDUMP_TYPE>(
                    MiniDumpWithDataSegs | MiniDumpWithProcessThreadData | MiniDumpWithHandleData | MiniDumpWithThreadInfo);
                const BOOL cWritten = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), cDumpFile, cDumpType, &exceptionInfo, nullptr, nullptr);
                CloseHandle(cDumpFile);
                if (cWritten)
                    CrashHandler::PruneOldDumps(dumpDir, dumpName);
                else
                    DeleteFileW(dumpPath);
            }
        }
    }

    // Preserve compatibility with external CrashLogger top-level unhandled exception filters.
    LPTOP_LEVEL_EXCEPTION_FILTER pCurrentUnhandledExceptionFilter = SetUnhandledExceptionFilter(CrashHandler::GetOriginalUnhandledExceptionFilter());
    SetUnhandledExceptionFilter(pCurrentUnhandledExceptionFilter);
    if (pCurrentUnhandledExceptionFilter && pCurrentUnhandledExceptionFilter != CrashHandler::GetOriginalUnhandledExceptionFilter())
    {
        if ((*pCurrentUnhandledExceptionFilter)(pExceptionInfo) == EXCEPTION_CONTINUE_EXECUTION)
            retval = EXCEPTION_CONTINUE_EXECUTION;
    }

    if (retval == EXCEPTION_CONTINUE_EXECUTION)
    {
        // The external filter recovered execution; release the claim so a later real crash is still captured.
        s_crashClaim.Release(cThreadId);
        return retval;
    }

    // Best-effort log flush after crash artifacts are already safely persisted on disk.
    if (auto logger = spdlog::default_logger())
    {
        logger->critical(
            "VectoredExceptionHandler: fatal exception code={:#x} address={} flags={:#x}",
            cExceptionCode, pExceptionInfo->ExceptionRecord->ExceptionAddress, pExceptionInfo->ExceptionRecord->ExceptionFlags);
        logger->flush();
    }

    return retval;
}

LPTOP_LEVEL_EXCEPTION_FILTER CrashHandler::m_pUnhandled = nullptr;

CrashHandler::CrashHandler()
{
    m_pUnhandled = SetUnhandledExceptionFilter(nullptr);
    SetUnhandledExceptionFilter(m_pUnhandled);

    m_handler = AddVectoredExceptionHandler(1, &VectoredExceptionHandler);
}

CrashHandler::~CrashHandler()
{
    if (m_handler)
    {
        RemoveVectoredExceptionHandler(m_handler);
        m_handler = nullptr;
    }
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
