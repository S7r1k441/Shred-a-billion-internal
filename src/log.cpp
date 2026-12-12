#include "log.h"
#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <share.h>
#include <deque>
#include <mutex>

namespace
{
    std::mutex g_mutex;
    FILE* g_file = nullptr;
    std::wstring g_dir;
    std::deque<std::string> g_recent;
}

void logs::Init(const std::wstring& dir)
{
    std::lock_guard lock(g_mutex);
    g_dir = dir;
    if (!g_file)
        g_file = _wfsopen((dir + L"trainer.log").c_str(), L"w", _SH_DENYNO);  // readable while the game runs
    if (!g_file)
    {
        // Folder not writable (Controlled Folder Access, antivirus, read-only zip folder): use %LOCALAPPDATA%.
        wchar_t base[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH))
        {
            std::wstring alt = std::wstring(base) + L"\\ShredTrainer\\";
            CreateDirectoryW(alt.c_str(), nullptr);
            g_file = _wfsopen((alt + L"trainer.log").c_str(), L"w", _SH_DENYNO);
            if (g_file) g_dir = alt;
        }
    }
}

const std::wstring& logs::Dir() { return g_dir; }

void logs::Write(const char* fmt, ...)
{
    char body[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);

    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[2100];
    snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d] %s", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, body);

    std::lock_guard lock(g_mutex);
    if (g_file)
    {
        fputs(line, g_file);
        fputc('\n', g_file);
        fflush(g_file);
    }
    g_recent.emplace_back(line);
    while (g_recent.size() > 400) g_recent.pop_front();
}

std::vector<std::string> logs::Recent(size_t max)
{
    std::lock_guard lock(g_mutex);
    size_t n = g_recent.size() < max ? g_recent.size() : max;
    return { g_recent.end() - n, g_recent.end() };
}
