"""Helper: type a command + Enter into a test server console. Usage: console_quit.py <pid> [command]."""
import ctypes
import ctypes.wintypes as w
import sys


class KEY(ctypes.Structure):
    _fields_ = [("bKeyDown", w.BOOL), ("wRepeatCount", w.WORD), ("wVirtualKeyCode", w.WORD),
                ("wVirtualScanCode", w.WORD), ("uChar", w.WCHAR), ("dwControlKeyState", w.DWORD)]


class REC(ctypes.Structure):
    _fields_ = [("EventType", w.WORD), ("pad", w.WORD), ("Event", KEY)]


def main(pid: int, command: str = "/quit") -> int:
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateFileW.argtypes = [w.LPCWSTR, w.DWORD, w.DWORD, w.LPVOID, w.DWORD, w.DWORD, w.HANDLE]
    k.CreateFileW.restype = w.HANDLE
    k.WriteConsoleInputW.argtypes = [w.HANDLE, ctypes.POINTER(REC), w.DWORD, ctypes.POINTER(w.DWORD)]
    k.WriteConsoleInputW.restype = w.BOOL
    k.CloseHandle.argtypes = [w.HANDLE]
    k.CloseHandle.restype = w.BOOL
    k.FreeConsole()
    if not k.AttachConsole(pid):
        print("attach failed", ctypes.get_last_error())
        return 2
    h = k.CreateFileW("CONIN$", 0xC0000000, 3, None, 3, 0, None)
    if h == ctypes.c_void_p(-1).value:
        print("open console input failed", ctypes.get_last_error())
        k.FreeConsole()
        return 3

    recs = []
    for ch in command + "\r":
        for down in (True, False):
            r = REC()
            r.EventType = 1  # KEY_EVENT
            r.Event = KEY(down, 1, 0x0D if ch == "\r" else 0, 0, ch, 0)
            recs.append(r)
    arr = (REC * len(recs))(*recs)
    n = w.DWORD()
    ok = k.WriteConsoleInputW(h, arr, len(recs), ctypes.byref(n))
    error = ctypes.get_last_error() if not ok else 0
    k.CloseHandle(h)
    k.FreeConsole()
    complete = bool(ok) and n.value == len(recs)
    print("written", complete, n.value, "expected", len(recs), "error", error)
    return 0 if complete else 3


if __name__ == "__main__":
    sys.exit(main(int(sys.argv[1]), *sys.argv[2:]))
