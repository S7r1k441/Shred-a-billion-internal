#pragma once
#include <string>
#include <vector>

namespace logs
{
    void Init(const std::wstring& dir);                 // creates <dir>\trainer.log
    void Write(const char* fmt, ...);                   // timestamped line, also kept for the menu
    std::vector<std::string> Recent(size_t max = 200);  // newest last
    const std::wstring& Dir();
}
