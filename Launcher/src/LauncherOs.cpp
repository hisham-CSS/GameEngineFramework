#include "LauncherOs.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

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
#include <winhttp.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <cstdlib>
#include <unistd.h>
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <cstdlib>
#include <unistd.h>
#endif

namespace hub {

    namespace fs = std::filesystem;

    namespace {

        bool startsWithCaseInsensitive(const std::string& s, const char* prefix) {
            const std::size_t n = std::strlen(prefix);
            if (s.size() < n) return false;
            for (std::size_t i = 0; i < n; ++i) {
                if (std::tolower(static_cast<unsigned char>(s[i])) !=
                    std::tolower(static_cast<unsigned char>(prefix[i]))) {
                    return false;
                }
            }
            return true;
        }

        bool isHttpUrl(const std::string& url) {
            return startsWithCaseInsensitive(url, "https://") ||
                   startsWithCaseInsensitive(url, "http://");
        }

        fs::path resolveLocalSourcePath(const std::string& urlOrPath) {
            if (startsWithCaseInsensitive(urlOrPath, "file://")) {
                std::string p = urlOrPath.substr(7);
#ifdef _WIN32
                if (p.size() >= 3 && p[0] == '/' && std::isalpha(static_cast<unsigned char>(p[1])) && p[2] == ':') {
                    p.erase(0, 1);
                }
#endif
                return fs::path(p);
            }
            return fs::path(urlOrPath);
        }

        bool copyFileWithProgress(const fs::path& src,
                                  const fs::path& dst,
                                  const DownloadProgressCallback& onProgress,
                                  std::string& outError) {
            std::error_code ec;
            if (!fs::is_regular_file(src, ec)) {
                outError = "Local file not found: " + src.string();
                return false;
            }
            const std::uint64_t total = fs::file_size(src, ec);
            if (dst.has_parent_path()) {
                fs::create_directories(dst.parent_path(), ec);
            }
            std::ifstream in(src, std::ios::binary);
            std::ofstream out(dst, std::ios::binary | std::ios::trunc);
            if (!in.is_open() || !out.is_open()) {
                outError = "Failed opening file for copy: " + src.string() + " -> " + dst.string();
                return false;
            }
            std::array<char, 65536> buf{};
            std::uint64_t copied = 0;
            while (in.good()) {
                in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                const std::streamsize got = in.gcount();
                if (got > 0) {
                    out.write(buf.data(), got);
                    copied += static_cast<std::uint64_t>(got);
                    if (onProgress) onProgress(copied, total);
                }
            }
            if (in.bad() || !out.good()) {
                outError = "I/O error copying " + src.string();
                return false;
            }
            return true;
        }

#ifdef _WIN32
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

        struct WinHttpHandle {
            HINTERNET h = nullptr;
            WinHttpHandle() = default;
            explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
            ~WinHttpHandle() { if (h) ::WinHttpCloseHandle(h); }
            WinHttpHandle(const WinHttpHandle&) = delete;
            WinHttpHandle& operator=(const WinHttpHandle&) = delete;
            explicit operator bool() const { return h != nullptr; }
        };

        bool winHttpFetch(const std::string& url,
                          const std::function<bool(const char*, std::size_t, std::uint64_t)>& onChunk,
                          std::string& outError) {
            const std::wstring wUrl = utf8ToWide(url);
            URL_COMPONENTS uc{};
            uc.dwStructSize = sizeof(uc);
            std::wstring host(512, L'\0');
            std::wstring path(2048, L'\0');
            std::wstring extra(1024, L'\0');
            uc.lpszHostName     = host.data();
            uc.dwHostNameLength = static_cast<DWORD>(host.size());
            uc.lpszUrlPath      = path.data();
            uc.dwUrlPathLength  = static_cast<DWORD>(path.size());
            uc.lpszExtraInfo    = extra.data();
            uc.dwExtraInfoLength = static_cast<DWORD>(extra.size());

            if (!::WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
                outError = "Invalid URL: " + url;
                return false;
            }
            host.resize(uc.dwHostNameLength);
            path.resize(uc.dwUrlPathLength);
            extra.resize(uc.dwExtraInfoLength);
            const std::wstring fullPath = path + extra;

            WinHttpHandle session(::WinHttpOpen(
                L"CatSplatHub/2.0",
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0));
            if (!session) {
                outError = "WinHttpOpen failed (error " + std::to_string(::GetLastError()) + ").";
                return false;
            }
            ::WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 120000);

            WinHttpHandle connect(::WinHttpConnect(session.h, host.c_str(), uc.nPort, 0));
            if (!connect) {
                outError = "WinHttpConnect failed (error " + std::to_string(::GetLastError()) + ").";
                return false;
            }

            const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
            WinHttpHandle request(::WinHttpOpenRequest(
                connect.h, L"GET", fullPath.empty() ? L"/" : fullPath.c_str(),
                nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
            if (!request) {
                outError = "WinHttpOpenRequest failed (error " + std::to_string(::GetLastError()) + ").";
                return false;
            }

            DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            ::WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY,
                               &redirectPolicy, sizeof(redirectPolicy));

            const wchar_t* headers = L"Accept: application/vnd.github+json, application/json, */*\r\n";
            if (!::WinHttpSendRequest(request.h, headers, static_cast<DWORD>(-1L),
                                      WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                !::WinHttpReceiveResponse(request.h, nullptr)) {
                outError = "HTTP request failed (WinHTTP error " + std::to_string(::GetLastError()) + ").";
                return false;
            }

            DWORD statusCode = 0;
            DWORD statusSize = sizeof(statusCode);
            ::WinHttpQueryHeaders(request.h,
                                  WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                  WINHTTP_HEADER_NAME_BY_INDEX,
                                  &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
            if (statusCode < 200 || statusCode >= 300) {
                outError = "HTTP " + std::to_string(statusCode) + " from " + url;
                return false;
            }

            std::uint64_t contentLength = 0;
            wchar_t clBuf[64] = {};
            DWORD clSize = sizeof(clBuf);
            if (::WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH,
                                      WINHTTP_HEADER_NAME_BY_INDEX,
                                      clBuf, &clSize, WINHTTP_NO_HEADER_INDEX)) {
                contentLength = std::wcstoull(clBuf, nullptr, 10);
            }

            std::array<char, 65536> buf{};
            while (true) {
                DWORD avail = 0;
                if (!::WinHttpQueryDataAvailable(request.h, &avail)) {
                    outError = "WinHttpQueryDataAvailable failed (error " + std::to_string(::GetLastError()) + ").";
                    return false;
                }
                if (avail == 0) break;
                const DWORD want = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
                DWORD readBytes = 0;
                if (!::WinHttpReadData(request.h, buf.data(), want, &readBytes)) {
                    outError = "WinHttpReadData failed (error " + std::to_string(::GetLastError()) + ").";
                    return false;
                }
                if (readBytes == 0) break;
                if (!onChunk(buf.data(), readBytes, contentLength)) {
                    return false;
                }
            }
            return true;
        }

        bool runHiddenProcessCapture(const std::vector<std::string>& argv,
                                     std::string& outStdout,
                                     int& outExitCode,
                                     std::string& outError) {
            if (argv.empty()) {
                outError = "Empty command.";
                return false;
            }
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;

            HANDLE hRead = nullptr, hWrite = nullptr;
            if (!::CreatePipe(&hRead, &hWrite, &sa, 0)) {
                outError = "CreatePipe failed.";
                return false;
            }
            ::SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

            std::wstring cmdLine;
            for (std::size_t i = 0; i < argv.size(); ++i) {
                if (i > 0) cmdLine.push_back(L' ');
                cmdLine += quoteWindowsArg(utf8ToWide(argv[i]));
            }

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = hWrite;
            si.hStdError  = hWrite;
            si.hStdInput  = nullptr;

            PROCESS_INFORMATION pi{};
            const BOOL ok = ::CreateProcessW(
                nullptr, cmdLine.data(), nullptr, nullptr, TRUE,
                CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
            ::CloseHandle(hWrite);

            if (!ok) {
                ::CloseHandle(hRead);
                outError = "Failed starting process '" + argv[0] + "' (error " +
                           std::to_string(::GetLastError()) + ").";
                return false;
            }

            outStdout.clear();
            std::array<char, 4096> buf{};
            DWORD bytesRead = 0;
            while (::ReadFile(hRead, buf.data(), static_cast<DWORD>(buf.size()), &bytesRead, nullptr) &&
                   bytesRead > 0) {
                outStdout.append(buf.data(), bytesRead);
            }
            ::CloseHandle(hRead);

            ::WaitForSingleObject(pi.hProcess, INFINITE);
            DWORD exitCode = 1;
            ::GetExitCodeProcess(pi.hProcess, &exitCode);
            ::CloseHandle(pi.hThread);
            ::CloseHandle(pi.hProcess);
            outExitCode = static_cast<int>(exitCode);
            return true;
        }
#else
        bool runHiddenProcessCapture(const std::vector<std::string>& argv,
                                     std::string& outStdout,
                                     int& outExitCode,
                                     std::string& outError) {
            if (argv.empty()) {
                outError = "Empty command.";
                return false;
            }
            int pipefd[2] = {-1, -1};
            if (::pipe(pipefd) != 0) {
                outError = "pipe() failed.";
                return false;
            }
            const pid_t pid = ::fork();
            if (pid < 0) {
                ::close(pipefd[0]);
                ::close(pipefd[1]);
                outError = "fork() failed.";
                return false;
            }
            if (pid == 0) {
                ::close(pipefd[0]);
                ::dup2(pipefd[1], STDOUT_FILENO);
                ::dup2(pipefd[1], STDERR_FILENO);
                ::close(pipefd[1]);
                std::vector<char*> cargv;
                cargv.reserve(argv.size() + 1);
                for (const auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
                cargv.push_back(nullptr);
                ::execvp(cargv[0], cargv.data());
                ::_exit(127);
            }

            ::close(pipefd[1]);
            outStdout.clear();
            std::array<char, 4096> buf{};
            ssize_t n = 0;
            while ((n = ::read(pipefd[0], buf.data(), buf.size())) > 0) {
                outStdout.append(buf.data(), static_cast<std::size_t>(n));
            }
            ::close(pipefd[0]);

            int status = 0;
            ::waitpid(pid, &status, 0);
            outExitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
            return true;
        }
#endif

    } // namespace

    fs::path CurrentExecutablePath() {
        std::error_code ec;
#ifdef _WIN32
        std::wstring buf(32768, L'\0');
        const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len > 0 && len < buf.size()) {
            buf.resize(len);
            return fs::path(buf);
        }
#elif defined(__linux__)
        char buf[4096] = {};
        const ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (len > 0) {
            buf[len] = '\0';
            return fs::path(buf);
        }
#elif defined(__APPLE__)
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        if (size > 0) {
            std::string buf(size, '\0');
            if (_NSGetExecutablePath(buf.data(), &size) == 0) {
                return fs::weakly_canonical(fs::path(buf.c_str()), ec);
            }
        }
#endif
        return fs::current_path(ec);
    }

    fs::path CurrentExecutableDirectory() {
        std::error_code ec;
        const fs::path exe = CurrentExecutablePath();
        if (!exe.empty() && fs::is_regular_file(exe, ec)) {
            return exe.parent_path();
        }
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

    bool BrowseForArchiveFile(const std::string& title, fs::path& outFile) {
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
                dlg->SetOptions(opts | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
            }
            const COMDLG_FILTERSPEC filters[] = {
                { L"Sample / Release Archives (*.zip;*.tar.gz)", L"*.zip;*.tar.gz;*.tgz" },
                { L"All Files (*.*)", L"*.*" }
            };
            dlg->SetFileTypes(2, filters);
            if (!title.empty()) {
                const std::wstring wtitle = utf8ToWide(title);
                dlg->SetTitle(wtitle.c_str());
            }
            if (SUCCEEDED(dlg->Show(nullptr))) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                    PWSTR pszPath = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                        outFile = fs::path(pszPath);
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
        (void)outFile;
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
        const pid_t pid = ::fork();
        if (pid == 0) {
            ::setsid();
            const std::string s = abs.string();
            char* argv[] = { const_cast<char*>("open"), const_cast<char*>("-R"),
                             const_cast<char*>(s.c_str()), nullptr };
            ::execvp("open", argv);
            ::_exit(127);
        }
        return pid > 0;
#else
        const fs::path target = fs::is_directory(abs, ec) ? abs : abs.parent_path();
        const pid_t pid = ::fork();
        if (pid == 0) {
            ::setsid();
            const std::string s = target.string();
            char* argv[] = { const_cast<char*>("xdg-open"), const_cast<char*>(s.c_str()), nullptr };
            ::execvp("xdg-open", argv);
            ::_exit(127);
        }
        return pid > 0;
#endif
    }

    bool OpenUrlInBrowser(const std::string& url) {
        if (url.empty()) return false;
#ifdef _WIN32
        const std::wstring wUrl = utf8ToWide(url);
        HINSTANCE res = ::ShellExecuteW(nullptr, L"open", wUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<intptr_t>(res) > 32;
#elif defined(__APPLE__)
        const pid_t pid = ::fork();
        if (pid == 0) {
            ::setsid();
            char* argv[] = { const_cast<char*>("open"), const_cast<char*>(url.c_str()), nullptr };
            ::execvp("open", argv);
            ::_exit(127);
        }
        return pid > 0;
#else
        const pid_t pid = ::fork();
        if (pid == 0) {
            ::setsid();
            char* argv[] = { const_cast<char*>("xdg-open"), const_cast<char*>(url.c_str()), nullptr };
            ::execvp("xdg-open", argv);
            ::_exit(127);
        }
        return pid > 0;
#endif
    }

    bool HttpGetText(const std::string& url,
                     std::string& outBody,
                     std::string& outError) {
        outBody.clear();
        if (!isHttpUrl(url)) {
            const fs::path local = resolveLocalSourcePath(url);
            std::ifstream in(local, std::ios::binary);
            if (!in.is_open()) {
                outError = "Could not open local file: " + local.string();
                return false;
            }
            std::ostringstream oss;
            oss << in.rdbuf();
            outBody = oss.str();
            return true;
        }

#ifdef _WIN32
        return winHttpFetch(
            url,
            [&](const char* data, std::size_t len, std::uint64_t) -> bool {
                outBody.append(data, len);
                return true;
            },
            outError);
#else
        int exitCode = 1;
        std::string output;
        if (!runHiddenProcessCapture(
                {"curl", "-fsSL", "-A", "CatSplatHub/2.0", "--connect-timeout", "15", "--max-time", "60", url},
                output, exitCode, outError)) {
            return false;
        }
        if (exitCode != 0) {
            outError = "curl failed (exit " + std::to_string(exitCode) + "): " + output;
            return false;
        }
        outBody = std::move(output);
        return true;
#endif
    }

    bool DownloadFile(const std::string& url,
                      const fs::path& dstPath,
                      const DownloadProgressCallback& onProgress,
                      std::string& outError) {
        if (!isHttpUrl(url)) {
            return copyFileWithProgress(resolveLocalSourcePath(url), dstPath, onProgress, outError);
        }

        std::error_code ec;
        if (dstPath.has_parent_path()) {
            fs::create_directories(dstPath.parent_path(), ec);
        }

#ifdef _WIN32
        std::ofstream out(dstPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            outError = "Could not open destination file for download: " + dstPath.string();
            return false;
        }
        std::uint64_t received = 0;
        const bool ok = winHttpFetch(
            url,
            [&](const char* data, std::size_t len, std::uint64_t total) -> bool {
                out.write(data, static_cast<std::streamsize>(len));
                if (!out.good()) {
                    outError = "Disk write failed while downloading to " + dstPath.string();
                    return false;
                }
                received += len;
                if (onProgress) onProgress(received, total);
                return true;
            },
            outError);
        out.close();
        if (!ok) {
            fs::remove(dstPath, ec);
        }
        return ok;
#else
        int exitCode = 1;
        std::string output;
        if (!runHiddenProcessCapture(
                {"curl", "-fsSL", "-A", "CatSplatHub/2.0", "--connect-timeout", "15",
                 "-o", dstPath.string(), url},
                output, exitCode, outError)) {
            return false;
        }
        if (exitCode != 0) {
            fs::remove(dstPath, ec);
            outError = "Download failed (curl exit " + std::to_string(exitCode) + "): " + output;
            return false;
        }
        const std::uint64_t sz = fs::file_size(dstPath, ec);
        if (onProgress && !ec) onProgress(sz, sz);
        return true;
#endif
    }

    bool ExtractArchive(const fs::path& archivePath,
                        const fs::path& destDir,
                        std::string& outError) {
        std::error_code ec;
        if (!fs::is_regular_file(archivePath, ec)) {
            outError = "Archive not found: " + archivePath.string();
            return false;
        }
        fs::create_directories(destDir, ec);
        if (ec) {
            outError = "Could not create extraction directory: " + destDir.string();
            return false;
        }

        int exitCode = 1;
        std::string output;
#ifdef _WIN32
        if (!runHiddenProcessCapture(
                {"tar.exe", "-xf", archivePath.string(), "-C", destDir.string()},
                output, exitCode, outError)) {
            return false;
        }
        if (exitCode != 0) {
            outError = "Archive extraction failed (tar exit " + std::to_string(exitCode) + "): " + output;
            return false;
        }
        return true;
#else
        std::string ext = archivePath.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".zip") {
            if (runHiddenProcessCapture(
                    {"unzip", "-qo", archivePath.string(), "-d", destDir.string()},
                    output, exitCode, outError) &&
                exitCode == 0) {
                return true;
            }
            if (runHiddenProcessCapture(
                    {"python3", "-m", "zipfile", "-e", archivePath.string(), destDir.string()},
                    output, exitCode, outError) &&
                exitCode == 0) {
                return true;
            }
            outError = "Failed extracting zip archive (need unzip or python3): " + output;
            return false;
        }
        if (!runHiddenProcessCapture(
                {"tar", "-xf", archivePath.string(), "-C", destDir.string()},
                output, exitCode, outError)) {
            return false;
        }
        if (exitCode != 0) {
            outError = "Archive extraction failed (tar exit " + std::to_string(exitCode) + "): " + output;
            return false;
        }
        return true;
#endif
    }

    DotnetSdkStatus DetectDotnetSdk() {
        std::string output, err;
        int exitCode = 1;
        if (!runHiddenProcessCapture({"dotnet", "--list-sdks"}, output, exitCode, err) || exitCode != 0) {
            return {};
        }
        return ParseDotnetListSdks(output);
    }

    bool LaunchHubSelfUpdatePlan(const HubSelfUpdatePlan& plan,
                                 std::string& outError) {
        if (plan.payloadDir.empty() || plan.targetHubDir.empty()) {
            outError = "Hub self-update plan is missing payload or target directory.";
            return false;
        }
        std::error_code ec;
#ifdef _WIN32
        const unsigned long long stamp = static_cast<unsigned long long>(::GetTickCount64());
        const fs::path scriptPath = fs::temp_directory_path(ec) /
                                    ("catsplathub_update_" + std::to_string(plan.waitPid) + "_" +
                                     std::to_string(stamp) + ".cmd");
        {
            // Open in binary mode: BuildWindowsSelfUpdateScript already emits "\r\n",
            // and text mode on Windows doubles every CR to "\r\r\n".
            std::ofstream bat(scriptPath, std::ios::binary | std::ios::trunc);
            if (!bat.is_open()) {
                outError = "Could not write Hub updater script: " + scriptPath.string();
                return false;
            }
            const std::string script = BuildWindowsSelfUpdateScript(plan);
            bat.write(script.data(), static_cast<std::streamsize>(script.size()));
            if (!bat.good()) {
                outError = "Failed writing Hub updater script: " + scriptPath.string();
                return false;
            }
        }

        // Resolve %COMSPEC% and pass `/D /C ""scriptPath""` so spaces and AutoRun
        // registry entries never corrupt batch invocation.
        std::wstring comspec;
        wchar_t comspecBuf[512] = {};
        const DWORD comspecLen = ::GetEnvironmentVariableW(
            L"COMSPEC", comspecBuf, static_cast<DWORD>(std::size(comspecBuf)));
        const bool hasFullComspec = (comspecLen > 0 && comspecLen < std::size(comspecBuf));
        comspec = hasFullComspec ? std::wstring(comspecBuf, comspecLen) : L"cmd.exe";

        std::wstring cmdLine = L"\"" + comspec + L"\" /D /C \"\"" + scriptPath.wstring() + L"\"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        // Do NOT combine CREATE_NO_WINDOW with DETACHED_PROCESS: Windows defines
        // them as mutually exclusive, and passing both deadlocks cmd.exe child
        // pipelines (`tasklist | find`), leaving Hub closed without updating.
        const BOOL ok = ::CreateProcessW(
            hasFullComspec ? comspec.c_str() : nullptr,
            cmdLine.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
            nullptr, nullptr, &si, &pi);
        if (!ok) {
            fs::remove(scriptPath, ec);
            outError = "Failed launching Hub self-updater (error " + std::to_string(::GetLastError()) + ").";
            return false;
        }
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
        return true;
#else
        const fs::path scriptPath = fs::temp_directory_path(ec) /
                                    ("catsplathub_update_" + std::to_string(plan.waitPid) + "_" +
                                     std::to_string(::getpid()) + ".sh");
        {
            std::ofstream sh(scriptPath, std::ios::binary | std::ios::trunc);
            if (!sh.is_open()) {
                outError = "Could not write Hub updater script: " + scriptPath.string();
                return false;
            }
            const std::string script = BuildPosixSelfUpdateScript(plan);
            sh.write(script.data(), static_cast<std::streamsize>(script.size()));
            if (!sh.good()) {
                outError = "Failed writing Hub updater script: " + scriptPath.string();
                return false;
            }
        }
        ::chmod(scriptPath.c_str(), 0700);
        const pid_t child = ::fork();
        if (child < 0) {
            fs::remove(scriptPath, ec);
            outError = "fork() failed launching Hub self-updater.";
            return false;
        }
        if (child == 0) {
            ::setsid();
            const std::string sp = scriptPath.string();
            char* argv[] = { const_cast<char*>("/bin/sh"), const_cast<char*>(sp.c_str()), nullptr };
            ::execv("/bin/sh", argv);
            ::_exit(127);
        }
        return true;
#endif
    }

    bool LaunchHubSelfUpdateAndExit(const fs::path& stagedHubDir,
                                    const fs::path& currentHubDir,
                                    const fs::path& currentExePath,
                                    std::string& outError) {
        std::error_code ec;
#ifdef _WIN32
        constexpr const char* kLauncherName = "Launcher.exe";
#else
        constexpr const char* kLauncherName = "Launcher";
#endif
        fs::path payloadDir = stagedHubDir;
        if (!fs::is_regular_file(payloadDir / kLauncherName, ec)) {
            for (const auto& e : fs::directory_iterator(stagedHubDir, ec)) {
                if (e.is_directory(ec) && fs::is_regular_file(e.path() / kLauncherName, ec)) {
                    payloadDir = e.path();
                    break;
                }
            }
        }
        if (!fs::is_regular_file(payloadDir / kLauncherName, ec)) {
            outError = std::string("Staged Hub archive is missing ") + kLauncherName + ".";
            return false;
        }

        HubSelfUpdatePlan plan;
#ifdef _WIN32
        plan.waitPid = static_cast<std::uint64_t>(::GetCurrentProcessId());
#else
        plan.waitPid = static_cast<std::uint64_t>(::getpid());
#endif
        plan.payloadDir      = payloadDir;
        plan.targetHubDir    = currentHubDir;
        plan.relaunchExePath = currentExePath;
        plan.cleanupDir      = ResolveHubSelfUpdateCleanupDir(stagedHubDir);
        plan.logFilePath     = fs::temp_directory_path(ec) / "CatSplatHub_update.log";
        return LaunchHubSelfUpdatePlan(plan, outError);
    }

} // namespace hub
