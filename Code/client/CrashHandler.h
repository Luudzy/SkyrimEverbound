#pragma once

class CrashHandler
{
    PVOID m_handler{nullptr};
    static LPTOP_LEVEL_EXCEPTION_FILTER m_pUnhandled; // For remembering "original" UnhandledExceptionFilter

  public:
    CrashHandler();
    ~CrashHandler();

    static void PruneOldDumps(const wchar_t* apDumpDir, const wchar_t* apKeepFileName) noexcept;
    static inline LPTOP_LEVEL_EXCEPTION_FILTER GetOriginalUnhandledExceptionFilter()
    {
        return m_pUnhandled;
    }
};
