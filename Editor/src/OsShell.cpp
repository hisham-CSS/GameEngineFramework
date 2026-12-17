#include "OsShell.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <shellapi.h>
#else
#include <cstdlib>
#endif

#include <fstream>
#include <sstream>

namespace editor {

    bool OpenInExternalEditor(const std::filesystem::path& path) {
        std::error_code ec;
        const std::filesystem::path abs = std::filesystem::absolute(path, ec);
        if (ec || !std::filesystem::exists(abs, ec)) return false;

#ifdef _WIN32
        const std::wstring wpath = abs.wstring();
        const std::wstring wdir  = abs.parent_path().wstring();
        HINSTANCE res = ::ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, wdir.c_str(), SW_SHOWNORMAL);
        const auto code = reinterpret_cast<intptr_t>(res);
        if (code <= 32) {
            // Fallback for extensions with no registered Windows handler (e.g. .csscript, .slang)
            std::wstring args = L"\"" + wpath + L"\"";
            HINSTANCE fb = ::ShellExecuteW(nullptr, L"open", L"notepad.exe", args.c_str(), wdir.c_str(), SW_SHOWNORMAL);
            return reinterpret_cast<intptr_t>(fb) > 32;
        }
        return true;
#elif defined(__APPLE__)
        const std::string cmd = "open \"" + abs.string() + "\" &";
        return std::system(cmd.c_str()) == 0;
#else
        const std::string cmd = "xdg-open \"" + abs.string() + "\" >/dev/null 2>&1 &";
        return std::system(cmd.c_str()) == 0;
#endif
    }

    bool RevealInFileExplorer(const std::filesystem::path& path) {
        std::error_code ec;
        const std::filesystem::path abs = std::filesystem::absolute(path, ec);
        if (ec || !std::filesystem::exists(abs, ec)) return false;

#ifdef _WIN32
        if (std::filesystem::is_directory(abs, ec)) {
            const std::wstring wdir = abs.wstring();
            HINSTANCE res = ::ShellExecuteW(nullptr, L"explore", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return reinterpret_cast<intptr_t>(res) > 32;
        }
        std::wstring args = L"/select,\"" + abs.wstring() + L"\"";
        HINSTANCE res = ::ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<intptr_t>(res) > 32;
#elif defined(__APPLE__)
        const std::string cmd = "open -R \"" + abs.string() + "\" &";
        return std::system(cmd.c_str()) == 0;
#else
        const std::filesystem::path target = std::filesystem::is_directory(abs, ec) ? abs : abs.parent_path();
        const std::string cmd = "xdg-open \"" + target.string() + "\" >/dev/null 2>&1 &";
        return std::system(cmd.c_str()) == 0;
#endif
    }

    std::filesystem::path ResolveScriptSourcePath(const std::filesystem::path& path,
                                                  const std::filesystem::path& sourceRoot) {
        std::error_code ec;
        const std::filesystem::path base = sourceRoot.empty()
            ? std::filesystem::current_path(ec) : sourceRoot;

        if (path.extension() == ".cs") {
            const std::filesystem::path projectScript =
                std::filesystem::current_path(ec) / "Exported" / "Scripts" / path.filename();
            if (!ec && std::filesystem::exists(projectScript, ec)) {
                return projectScript;
            }
            const std::filesystem::path gameScript =
                base / "Editor" / "src" / "Exported" / "Scripts" / path.filename();
            if (std::filesystem::exists(gameScript, ec)) {
                return gameScript;
            }
            const std::filesystem::path sampleScript =
                base / "Scripting" / "CatSplat.SampleScripts" / path.filename();
            if (std::filesystem::exists(sampleScript, ec)) {
                return sampleScript;
            }
            return path;
        }

        if (path.extension() == ".csscript") {
            std::ifstream in(path);
            if (in.is_open()) {
                std::string line;
                std::string typeName;
                while (std::getline(in, line)) {
                    if (line.rfind("type=", 0) == 0) {
                        typeName = line.substr(5);
                        while (!typeName.empty() && (typeName.back() == '\r' || typeName.back() == '\n' || typeName.back() == ' ')) {
                            typeName.pop_back();
                        }
                        break;
                    }
                }
                if (!typeName.empty()) {
                    const size_t dot = typeName.find_last_of('.');
                    const std::string shortName = (dot == std::string::npos) ? typeName : typeName.substr(dot + 1);
                    const std::filesystem::path gameCandidate =
                        base / "Editor" / "src" / "Exported" / "Scripts" / (shortName + ".cs");
                    if (std::filesystem::exists(gameCandidate, ec)) {
                        return gameCandidate;
                    }
                    const std::filesystem::path candidate =
                        base / "Scripting" / "CatSplat.SampleScripts" / (shortName + ".cs");
                    if (std::filesystem::exists(candidate, ec)) {
                        return candidate;
                    }
                }
            }
        }
        return path;
    }

    bool RelaunchCurrentExecutable() {
#ifdef _WIN32
        wchar_t exePath[MAX_PATH] = {};
        const DWORD len = ::GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) return false;
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        std::wstring cmd = std::wstring(L"\"") + exePath + L"\"";
        if (::CreateProcessW(exePath, cmd.data(), nullptr, nullptr, FALSE,
                             DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
            ::CloseHandle(pi.hThread);
            ::CloseHandle(pi.hProcess);
            return true;
        }
        return false;
#else
        return false;
#endif
    }

} // namespace editor
