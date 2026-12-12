#include <Windows.h>
#include <string>
#include "dx11_hook.h"
#include "game.h"
#include "il2cpp_api.h"
#include "log.h"

static DWORD WINAPI InitThread(LPVOID module)
{
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(static_cast<HMODULE>(module), path, MAX_PATH);
    std::wstring dir = path;
    dir = dir.substr(0, dir.find_last_of(L'\\') + 1);
    // The injector loads a copy from <build>\loaded\ so rebuilding isn't blocked; log next to the real build.
    const std::wstring sub = L"\\loaded\\";
    if (dir.size() > sub.size() && _wcsicmp(dir.c_str() + dir.size() - sub.size(), sub.c_str()) == 0)
        dir.resize(dir.size() - sub.size() + 1);
    logs::Init(dir);
    logs::Write("Shred a Billion trainer loaded");

    if (!il2::Init())
    {
        logs::Write("il2cpp runtime not found; is this SHRED A BILLION?");
        return 0;
    }
    logs::Write("il2cpp ready");
    bool ok = game::Init();
    logs::Write("game hooks: %s", ok ? "ready" : "FAILED");
    overlay::Init();
    return 0;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        // One trainer per game process: a second injection would hook everything twice.
        wchar_t name[64];
        swprintf_s(name, L"ShredTrainer_%lu", GetCurrentProcessId());
        CreateMutexW(nullptr, FALSE, name);
        if (GetLastError() == ERROR_ALREADY_EXISTS) return TRUE;
        if (HANDLE t = CreateThread(nullptr, 0, InitThread, module, 0, nullptr))
            CloseHandle(t);
    }
    return TRUE;
}
