#include "LauncherOs.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <cstdlib>
#include <unistd.h>
#else
#include <cstdlib>
#include <unistd.h>
#endif

namespace hub {

    namespace fs = std::filesystem;

#ifdef _WIN32
    namespace {
        std::wstring utf8ToWide(const std::string& s) {
            if (s.empty()) return {};
            const int needed = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
            if (needed <= 1) return {};
            std::wstring out(static_cast<std::size_t>(needed - 1), L'\0');
            ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), needed);
            return out;
        }

        // Windows CommandLineToArgvW-compatible quoting for CreateProcessW.
        std::wstring quoteWindowsArg(const std::wstring& arg) {
            if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
                return arg;
            }
            std::wstring out;
            out.push_back(L'"');
            for (std::size_t i = 0; i < arg.size(); ++i) {
                std::size_t numBackslashes = 0;
                while (i < arg.size() && arg[i] == L'\\') {
                    ++i;
                    ++numBackslashes;
                }
                if (i == arg.size()) {
                    out.append(numBackslashes * 2, L'\\');
                    break;
                } else if (arg[i] == L'"') {
                    out.append(numBackslashes * 2 + 1, L'\\');
                    out.push_back(L'"');
                } else {
                    out.append(numBackslashes, L'\\');
                    out.push_back(arg[i]);
                }
            }
            out.push_back(L'"');
            return out;
        }
    } // namespace
#endif

    fs::path CurrentExecutableDirectory() {
        std::error_code ec;
#ifdef _WIN32
        std::wstring buf(32768, L'\0');
        const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len > 0 && len < buf.size()) {
            buf.resize(len);
            return fs::path(buf).parent_path();
        }
#elif defined(__linux__)
        char buf[4096] = {};
        const ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (len > 0) {
            buf[len] = '\0';
            return fs::path(buf).parent_path();
        }
#elif defined(__APPLE__)
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        if (size > 0) {
            std::string buf(size, '\0');
            if (_NSGetExecutablePath(buf.data(), &size) == 0) {
                return fs::weakly_canonical(fs::path(buf.c_str()), ec).parent_path();
            }
        }
#endif
        return fs::current_path(ec);
    }

    bool BrowseForFolder(const std::string& title, fs::path& outDir) {
#ifdef _WIN32
        const HRESULT hrInit = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        const bool needUninit = SUCCEEDED(hrInit);

        IFileOpenDialog* dlg = nullptr;
        HRESULT hr = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL,
                                        IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg));
        bool picked = false;
        if (SUCCEEDED(hr) && dlg) {
            DWORD opts = 0;
            if (SUCCEEDED(dlg->GetOptions(&opts))) {
                dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
            }
            if (!title.empty()) {
                const std::wstring wtitle = utf8ToWide(title);
                dlg->SetTitle(wtitle.c_str());
            }
            if (SUCCEEDED(dlg->Show(nullptr))) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                    PWSTR pszPath = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                        outDir = fs::path(pszPath);
                        picked = true;
                        ::CoTaskMemFree(pszPath);
                    }
                    item->Release();
                }
            }
            dlg->Release();
        }
        if (needUninit) ::CoUninitialize();
        return picked;
#else
        (void)title;
        (void)outDir;
        return false;
#endif
    }

    bool LaunchDetachedProcess(const LaunchCommand& cmd, std::string& outError) {
        std::error_code ec;
        if (cmd.executable.empty() || !fs::is_regular_file(cmd.executable, ec)) {
            outError = "Executable not found: " + cmd.executable;
            return false;
        }
        if (!cmd.workingDir.empty() && !fs::is_directory(cmd.workingDir, ec)) {
            outError = "Working directory does not exist: " + cmd.workingDir;
            return false;
        }

#ifdef _WIN32
        const std::wstring wExe = fs::path(cmd.executable).wstring();
        const std::wstring wCwd = cmd.workingDir.empty() ? std::wstring() : fs::path(cmd.workingDir).wstring();

        std::wstring cmdLine = quoteWindowsArg(wExe);
        for (const auto& a : cmd.args) {
            cmdLine.push_back(L' ');
            cmdLine += quoteWindowsArg(utf8ToWide(a));
        }

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};

        const BOOL ok = ::CreateProcessW(
            wExe.c_str(),
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NEW_CONSOLE | CREATE_NEW_PROCESS_GROUP,
            nullptr,
            wCwd.empty() ? nullptr : wCwd.c_str(),
            &si,
            &pi);

        if (!ok) {
            outError = "CreateProcessW failed (Win32 error " + std::to_string(::GetLastError()) + ").";
            return false;
        }
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
        return true;
#else
        const pid_t pid = ::fork();
        if (pid < 0) {
            outError = "fork() failed.";
            return false;
        }
        if (pid == 0) {
            ::setsid();
            if (!cmd.workingDir.empty()) {
                (void)::chdir(cmd.workingDir.c_str());
            }
            std::vector<char*> argv;
            argv.reserve(cmd.args.size() + 2);
            argv.push_back(const_cast<char*>(cmd.executable.c_str()));
            for (const auto& a : cmd.args) {
                argv.push_back(const_cast<char*>(a.c_str()));
            }
            argv.push_back(nullptr);
            ::execv(cmd.executable.c_str(), argv.data());
            ::_exit(127);
        }
        return true;
#endif
    }

    bool RevealInExplorer(const fs::path& path) {
        std::error_code ec;
        const fs::path abs = fs::absolute(path, ec);
        if (ec || !fs::exists(abs, ec)) return false;

#ifdef _WIN32
        if (fs::is_directory(abs, ec)) {
            const std::wstring wdir = abs.wstring();
            HINSTANCE res = ::ShellExecuteW(nullptr, L"explore", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return reinterpret_cast<intptr_t>(res) > 32;
        }
        const std::wstring args = L"/select,\"" + abs.wstring() + L"\"";
        HINSTANCE res = ::ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<intptr_t>(res) > 32;
#elif defined(__APPLE__)
        const std::string cmd = "open -R \"" + abs.string() + "\" &";
        return std::system(cmd.c_str()) == 0;
#else
        const fs::path target = fs::is_directory(abs, ec) ? abs : abs.parent_path();
        const std::string cmd = "xdg-open \"" + target.string() + "\" >/dev/null 2>&1 &";
        return std::system(cmd.c_str()) == 0;
#endif
    }

} // namespace hub
