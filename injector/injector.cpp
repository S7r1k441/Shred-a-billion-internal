// Usage: injector.exe [process name or PID, default "ShredABillion.exe"] [path\to\shred_trainer.dll]
// Default DLL is shred_trainer.dll next to this exe. Waits for the process if it isn't running yet.
#include <Windows.h>
#include <TlHelp32.h>
#include <cstdio>
#include <cwchar>
#include <string>

static DWORD FindProcess(const wchar_t* name)
{
    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe{ sizeof(pe) };
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
    {
        if (_wcsicmp(pe.szExeFile, name) == 0)
        {
            pid = pe.th32ProcessID;
            break;
        }
    }
    CloseHandle(snap);
    return pid;
}

static bool Inject(DWORD pid, const std::wstring& dll)
{
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                              PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!proc)
    {
        wprintf(L"OpenProcess failed (%lu). Try running as administrator.\n", GetLastError());
        return false;
    }

    const size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    bool ok = remote && WriteProcessMemory(proc, remote, dll.c_str(), bytes, nullptr);

    if (ok)
    {
        // kernel32 is mapped at the same address in every process this boot.
        auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        HANDLE thread = CreateRemoteThread(proc, nullptr, 0, loadLibrary, remote, 0, nullptr);
        ok = thread != nullptr;
        if (thread)
        {
            WaitForSingleObject(thread, 10000);
            DWORD exitCode = 0;
            GetExitCodeThread(thread, &exitCode);
            ok = exitCode != 0;  // truncated HMODULE, but zero still means LoadLibrary failed
            CloseHandle(thread);
        }
    }

    if (remote) VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    return ok;
}

int wmain(int argc, wchar_t** argv)
{
    const wchar_t* target = argc >= 2 ? argv[1] : L"ShredABillion.exe";

    std::wstring dll;
    if (argc >= 3)
    {
        dll = argv[2];
    }
    else
    {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        dll = self;
        dll = dll.substr(0, dll.find_last_of(L'\\') + 1) + L"shred_trainer.dll";
    }

    wchar_t full[MAX_PATH];
    if (!GetFullPathNameW(dll.c_str(), MAX_PATH, full, nullptr) || GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES)
    {
        wprintf(L"DLL not found: %s\n", dll.c_str());
        return 1;
    }

    wchar_t* end = nullptr;
    DWORD pid = wcstoul(target, &end, 10);
    if (*end != L'\0')
    {
        wprintf(L"Waiting for %s (start the game)...\n", target);
        while (!(pid = FindProcess(target)))
            Sleep(500);
        Sleep(3000);  // give Unity time to load GameAssembly and create its D3D11 device
    }

    // Inject a per-process copy from loaded\ so the build output stays free to be rebuilt while the game runs.
    std::wstring src = full;
    std::wstring loadedDir = src.substr(0, src.find_last_of(L'\\') + 1) + L"loaded";
    CreateDirectoryW(loadedDir.c_str(), nullptr);
    std::wstring copy = loadedDir + L"\\shred_trainer_" + std::to_wstring(pid) + L".dll";
    if (CopyFileW(src.c_str(), copy.c_str(), FALSE))
        wcscpy_s(full, copy.c_str());
    else
        wprintf(L"(could not copy to %s, error %lu: the folder isn't writable, injecting the original)\n", copy.c_str(), GetLastError());

    wprintf(L"Injecting %s into PID %lu\n", full, pid);
    if (!Inject(pid, full))
    {
        wprintf(L"Injection failed. Try running run.bat as administrator, and check your antivirus didn't block the DLL.\n");
        return 1;
    }

    // Confirm the DLL really is in the game.
    std::wstring dllName = full;
    dllName = dllName.substr(dllName.find_last_of(L'\\') + 1);
    bool found = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap != INVALID_HANDLE_VALUE)
    {
        MODULEENTRY32W me{ sizeof(me) };
        for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
            if (_wcsicmp(me.szModule, dllName.c_str()) == 0) { found = true; break; }
        CloseHandle(snap);
    }
    wprintf(found ? L"Trainer is loaded in the game.\n" : L"WARNING: trainer not found in the game's module list (blocked by antivirus?)\n");

    std::wstring buildDir = src.substr(0, src.find_last_of(L'\\') + 1);
    wchar_t lad[MAX_PATH] = {};
    GetEnvironmentVariableW(L"LOCALAPPDATA", lad, MAX_PATH);
    wprintf(L"Log: %strainer.log\n  (or %s\\ShredTrainer\\trainer.log if that folder isn't writable)\n", buildDir.c_str(), lad);
    wprintf(L"Done. Press Insert or F8 in game to open the menu (a small tag at the top of the screen means it's running).\n");
    return 0;
}
