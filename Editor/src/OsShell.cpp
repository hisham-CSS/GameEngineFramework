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
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <sstream>

namespace editor {

    namespace fs = std::filesystem;

    namespace {
        struct IdeState {
            std::mutex        mu;
            ExternalIdeConfig config;
            fs::path          workspaceRoot;
            fs::path          solutionPath;
        };

        IdeState& ideState() {
            static IdeState s;
            return s;
        }

        std::string toLowerCopy(std::string s) {
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        bool isCodeFileExt(const fs::path& p) {
            const std::string ext = toLowerCopy(p.extension().string());
            return ext == ".cs" || ext == ".csproj" || ext == ".sln" || ext == ".props" ||
                   ext == ".slang" || ext == ".glsl" || ext == ".hlsl" || ext == ".json" ||
                   ext == ".cxml" || ext == ".cstyle" || ext == ".editorconfig";
        }

        void replaceAll(std::string& s, const std::string& from, const std::string& to) {
            if (from.empty()) return;
            std::size_t pos = 0;
            while ((pos = s.find(from, pos)) != std::string::npos) {
                s.replace(pos, from.size(), to);
                pos += to.size();
            }
        }

        std::vector<std::string> splitCommandTokens(const std::string& cmd) {
            std::vector<std::string> out;
            std::string cur;
            bool inQuotes = false;
            for (std::size_t i = 0; i < cmd.size(); ++i) {
                const char c = cmd[i];
                if (c == '"') {
                    inQuotes = !inQuotes;
                } else if (!inQuotes && std::isspace(static_cast<unsigned char>(c))) {
                    if (!cur.empty()) {
                        out.push_back(std::move(cur));
                        cur.clear();
                    }
                } else {
                    cur.push_back(c);
                }
            }
            if (!cur.empty()) out.push_back(std::move(cur));
            return out;
        }

#ifdef _WIN32
        std::wstring utf8ToWide(const std::string& s) {
            if (s.empty()) return {};
            const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
            if (n <= 1) return std::wstring(s.begin(), s.end());
            std::wstring out(static_cast<std::size_t>(n - 1), L'\0');
            ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
            return out;
        }

        std::wstring quoteWindowsArg(const std::wstring& arg) {
            if (arg.empty()) return L"\"\"";
            if (arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
            std::wstring out = L"\"";
            for (std::size_t i = 0; i < arg.size(); ++i) {
                std::size_t backslashes = 0;
                while (i < arg.size() && arg[i] == L'\\') {
                    ++backslashes;
                    ++i;
                }
                if (i == arg.size()) {
                    out.append(backslashes * 2, L'\\');
                    break;
                }
                if (arg[i] == L'"') {
                    out.append(backslashes * 2 + 1, L'\\');
                    out.push_back(L'"');
                } else {
                    out.append(backslashes, L'\\');
                    out.push_back(arg[i]);
                }
            }
            out.push_back(L'"');
            return out;
        }

        std::string getEnvString(const char* name) {
            wchar_t buf[32768] = {};
            const DWORD len = ::GetEnvironmentVariableW(utf8ToWide(name).c_str(), buf, 32768);
            if (len == 0 || len >= 32768) return {};
            const int n = ::WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
            if (n <= 0) return {};
            std::string out(static_cast<std::size_t>(n), '\0');
            ::WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), out.data(), n, nullptr, nullptr);
            return out;
        }

        bool findExecutableOnPath(const std::string& exe, std::wstring& outFullPath) {
            wchar_t found[MAX_PATH] = {};
            const std::wstring wexe = utf8ToWide(exe);
            if (::SearchPathW(nullptr, wexe.c_str(), L".exe", MAX_PATH, found, nullptr) > 0) {
                outFullPath = found;
                return true;
            }
            if (::SearchPathW(nullptr, wexe.c_str(), L".cmd", MAX_PATH, found, nullptr) > 0) {
                outFullPath = found;
                return true;
            }
            return false;
        }

        std::wstring resolveWindowsIdeExecutable(const std::string& exe) {
            std::error_code ec;
            const std::string lower = toLowerCopy(exe);
            const std::string localAppData = getEnvString("LOCALAPPDATA");
            if (lower == "code") {
                if (!localAppData.empty()) {
                    const fs::path userExe = fs::path(localAppData) / "Programs" / "Microsoft VS Code" / "Code.exe";
                    if (fs::is_regular_file(userExe, ec)) return userExe.wstring();
                }
                const fs::path sysExe = fs::path("C:/Program Files/Microsoft VS Code/Code.exe");
                if (fs::is_regular_file(sysExe, ec)) return sysExe.wstring();
            } else if (lower == "cursor") {
                if (!localAppData.empty()) {
                    const fs::path userExe = fs::path(localAppData) / "Programs" / "cursor" / "Cursor.exe";
                    if (fs::is_regular_file(userExe, ec)) return userExe.wstring();
                }
            }
            std::wstring onPath;
            if (findExecutableOnPath(exe, onPath)) return onPath;
            if (fs::is_regular_file(fs::path(exe), ec)) return fs::path(exe).wstring();
            return {};
        }

        ExternalIdePreset detectInstalledIde() {
            if (!resolveWindowsIdeExecutable("code").empty())   return ExternalIdePreset::VSCode;
            if (!resolveWindowsIdeExecutable("cursor").empty()) return ExternalIdePreset::Cursor;
            if (!resolveWindowsIdeExecutable("rider").empty())  return ExternalIdePreset::Rider;
            if (!resolveWindowsIdeExecutable("devenv").empty()) return ExternalIdePreset::VisualStudio;
            return ExternalIdePreset::SystemDefault;
        }

        bool spawnDetachedCommand(const ExternalIdeCommand& cmd) {
            if (cmd.executable.empty()) return false;
            const std::wstring resolved = resolveWindowsIdeExecutable(cmd.executable);
            if (resolved.empty()) return false;

            std::wstring cmdLine;
            const std::wstring lowerResolved = [&] {
                std::wstring w = resolved;
                std::transform(w.begin(), w.end(), w.begin(), ::towlower);
                return w;
            }();
            const bool isCmdScript = (lowerResolved.size() >= 4 &&
                                      lowerResolved.substr(lowerResolved.size() - 4) == L".cmd");
            if (isCmdScript) {
                cmdLine = L"cmd.exe /C " + quoteWindowsArg(resolved);
            } else {
                cmdLine = quoteWindowsArg(resolved);
            }
            for (const auto& a : cmd.args) {
                cmdLine.push_back(L' ');
                cmdLine += quoteWindowsArg(utf8ToWide(a));
            }

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            const std::wstring wdir = cmd.workingDir.empty() ? L"" : cmd.workingDir.wstring();
            const DWORD flags = isCmdScript ? CREATE_NO_WINDOW : DETACHED_PROCESS;
            if (::CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, FALSE,
                                 flags, nullptr, wdir.empty() ? nullptr : wdir.c_str(), &si, &pi)) {
                ::CloseHandle(pi.hThread);
                ::CloseHandle(pi.hProcess);
                return true;
            }
            return false;
        }

        bool openWithOsDefault(const fs::path& abs) {
            const std::wstring wpath = abs.wstring();
            const std::wstring wdir  = abs.parent_path().wstring();
            HINSTANCE res = ::ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, wdir.c_str(), SW_SHOWNORMAL);
            if (reinterpret_cast<intptr_t>(res) <= 32) {
                std::wstring args = L"\"" + wpath + L"\"";
                HINSTANCE fb = ::ShellExecuteW(nullptr, L"open", L"notepad.exe", args.c_str(), wdir.c_str(), SW_SHOWNORMAL);
                return reinterpret_cast<intptr_t>(fb) > 32;
            }
            return true;
        }
#else
        bool findExecutableOnPath(const std::string& exe) {
            if (exe.find('/') != std::string::npos) {
                return ::access(exe.c_str(), X_OK) == 0;
            }
            const char* pathEnv = std::getenv("PATH");
            if (!pathEnv) return false;
            std::istringstream iss(pathEnv);
            std::string dir;
            while (std::getline(iss, dir, ':')) {
                if (dir.empty()) continue;
                const fs::path cand = fs::path(dir) / exe;
                if (::access(cand.c_str(), X_OK) == 0) return true;
            }
            return false;
        }

        ExternalIdePreset detectInstalledIde() {
            if (findExecutableOnPath("code"))   return ExternalIdePreset::VSCode;
            if (findExecutableOnPath("cursor")) return ExternalIdePreset::Cursor;
            if (findExecutableOnPath("rider"))  return ExternalIdePreset::Rider;
            return ExternalIdePreset::SystemDefault;
        }

        bool spawnDetachedCommand(const ExternalIdeCommand& cmd) {
            if (cmd.executable.empty() || !findExecutableOnPath(cmd.executable)) return false;
            pid_t pid = ::fork();
            if (pid < 0) return false;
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
                ::execvp(cmd.executable.c_str(), argv.data());
                ::_exit(127);
            }
            return true;
        }

        bool openWithOsDefault(const fs::path& abs) {
#if defined(__APPLE__)
            const std::string cmd = "open \"" + abs.string() + "\" &";
#else
            const std::string cmd = "xdg-open \"" + abs.string() + "\" >/dev/null 2>&1 &";
#endif
            return std::system(cmd.c_str()) == 0;
        }
#endif
    } // namespace

    const char* ExternalIdePresetName(ExternalIdePreset preset) {
        switch (preset) {
        case ExternalIdePreset::Auto:          return "Auto (Detect IDE)";
        case ExternalIdePreset::VSCode:        return "VS Code";
        case ExternalIdePreset::Cursor:        return "Cursor";
        case ExternalIdePreset::VisualStudio:  return "Visual Studio";
        case ExternalIdePreset::Rider:         return "JetBrains Rider";
        case ExternalIdePreset::Neovim:        return "Neovim";
        case ExternalIdePreset::SystemDefault: return "System Default";
        case ExternalIdePreset::Custom:        return "Custom Command";
        }
        return "Auto (Detect IDE)";
    }

    void SetExternalIdeConfig(const ExternalIdeConfig& cfg) {
        std::lock_guard<std::mutex> lk(ideState().mu);
        ideState().config = cfg;
    }

    ExternalIdeConfig GetExternalIdeConfig() {
        std::lock_guard<std::mutex> lk(ideState().mu);
        return ideState().config;
    }

    void SetIdeWorkspaceContext(const fs::path& workspaceRoot, const fs::path& solutionPath) {
        std::lock_guard<std::mutex> lk(ideState().mu);
        ideState().workspaceRoot = workspaceRoot;
        ideState().solutionPath  = solutionPath;
    }

    ExternalIdeCommand BuildExternalEditorCommand(const ExternalIdeConfig& config,
                                                  const fs::path& workspaceRoot,
                                                  const fs::path& solutionPath,
                                                  const fs::path& filePath,
                                                  int line) {
        ExternalIdeCommand out;
        out.workingDir = workspaceRoot;
        const int safeLine = std::max(1, line);
        const std::string wsStr   = workspaceRoot.string();
        const std::string slnStr  = solutionPath.string();
        const std::string fileStr = filePath.string();
        const std::string lineStr = std::to_string(safeLine);

        ExternalIdePreset effective = config.preset;
        if (effective == ExternalIdePreset::Auto) {
            effective = detectInstalledIde();
        }

        switch (effective) {
        case ExternalIdePreset::VSCode:
        case ExternalIdePreset::Cursor: {
            out.executable = (effective == ExternalIdePreset::VSCode) ? "code" : "cursor";
            if (!wsStr.empty()) out.args.push_back(wsStr);
            if (!fileStr.empty()) {
                out.args.push_back("--goto");
                out.args.push_back(fileStr + ":" + lineStr);
            }
            return out;
        }
        case ExternalIdePreset::VisualStudio: {
            out.executable = "devenv";
            if (!slnStr.empty()) {
                out.args.push_back(slnStr);
            } else if (!wsStr.empty()) {
                out.args.push_back(wsStr);
            }
            if (!fileStr.empty()) {
                out.args.push_back("/Edit");
                out.args.push_back(fileStr);
            }
            return out;
        }
        case ExternalIdePreset::Rider: {
            out.executable = "rider";
            if (!slnStr.empty()) {
                out.args.push_back(slnStr);
            } else if (!wsStr.empty()) {
                out.args.push_back(wsStr);
            }
            if (!fileStr.empty()) {
                out.args.push_back("--line");
                out.args.push_back(lineStr);
                out.args.push_back(fileStr);
            }
            return out;
        }
        case ExternalIdePreset::Neovim: {
            out.executable = "nvim";
            if (!fileStr.empty()) {
                out.args.push_back("+" + lineStr);
                out.args.push_back(fileStr);
            } else {
                out.args.push_back(".");
            }
            return out;
        }
        case ExternalIdePreset::Custom: {
            auto tokens = splitCommandTokens(config.customCommand);
            if (tokens.empty()) {
                out.useSystemDefault = true;
                return out;
            }
            bool sawFilePlaceholder = false;
            for (auto& tok : tokens) {
                if (tok.find("{file}") != std::string::npos) sawFilePlaceholder = true;
                replaceAll(tok, "{workspace}", wsStr);
                replaceAll(tok, "{solution}",  slnStr);
                replaceAll(tok, "{file}",      fileStr);
                replaceAll(tok, "{line}",      lineStr);
            }
            out.executable = tokens[0];
            for (std::size_t i = 1; i < tokens.size(); ++i) {
                if (!tokens[i].empty()) out.args.push_back(std::move(tokens[i]));
            }
            if (!sawFilePlaceholder && !fileStr.empty()) {
                out.args.push_back(fileStr);
            }
            return out;
        }
        case ExternalIdePreset::SystemDefault:
        case ExternalIdePreset::Auto:
            out.useSystemDefault = true;
            return out;
        }
        out.useSystemDefault = true;
        return out;
    }

    bool OpenInExternalEditor(const fs::path& path, int line) {
        std::error_code ec;
        const fs::path abs = fs::absolute(path, ec);
        if (ec || !fs::exists(abs, ec)) return false;

        if (isCodeFileExt(abs)) {
            ExternalIdeConfig cfg;
            fs::path wsRoot;
            fs::path slnPath;
            {
                std::lock_guard<std::mutex> lk(ideState().mu);
                cfg     = ideState().config;
                wsRoot  = ideState().workspaceRoot;
                slnPath = ideState().solutionPath;
            }
            const ExternalIdeCommand cmd = BuildExternalEditorCommand(cfg, wsRoot, slnPath, abs, line);
            if (!cmd.useSystemDefault && spawnDetachedCommand(cmd)) {
                return true;
            }
        }
        return openWithOsDefault(abs);
    }

    bool OpenCSharpWorkspaceInExternalEditor(const fs::path& workspaceRoot,
                                             const fs::path& solutionPath) {
        std::error_code ec;
        const fs::path wsAbs  = workspaceRoot.empty() ? fs::path{} : fs::absolute(workspaceRoot, ec);
        const fs::path slnAbs = solutionPath.empty()  ? fs::path{} : fs::absolute(solutionPath, ec);

        ExternalIdeConfig cfg;
        {
            std::lock_guard<std::mutex> lk(ideState().mu);
            cfg = ideState().config;
        }
        const ExternalIdeCommand cmd = BuildExternalEditorCommand(cfg, wsAbs, slnAbs, {}, 1);
        if (!cmd.useSystemDefault && spawnDetachedCommand(cmd)) {
            return true;
        }
        if (!slnAbs.empty() && fs::exists(slnAbs, ec)) {
            return openWithOsDefault(slnAbs);
        }
        if (!wsAbs.empty() && fs::exists(wsAbs, ec)) {
            return openWithOsDefault(wsAbs);
        }
        return false;
    }

    bool RevealInFileExplorer(const fs::path& path) {
        std::error_code ec;
        const fs::path abs = fs::absolute(path, ec);
        if (ec || !fs::exists(abs, ec)) return false;

#ifdef _WIN32
        if (fs::is_directory(abs, ec)) {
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
        const fs::path target = fs::is_directory(abs, ec) ? abs : abs.parent_path();
        const std::string cmd = "xdg-open \"" + target.string() + "\" >/dev/null 2>&1 &";
        return std::system(cmd.c_str()) == 0;
#endif
    }

    fs::path ResolveScriptSourcePath(const fs::path& path, const fs::path& sourceRoot) {
        std::error_code ec;
        const fs::path cwd = fs::current_path(ec);
        const bool isIsolatedProject = !ec && fs::is_regular_file(cwd / "GameScripts.csproj", ec);
        const fs::path base = sourceRoot.empty() ? cwd : sourceRoot;

        auto resolveCsFilename = [&](const fs::path& fileName) -> fs::path {
            const fs::path projectScript = cwd / "Exported" / "Scripts" / fileName;
            const fs::path gameScript    = base / "Editor" / "src" / "Exported" / "Scripts" / fileName;
            const fs::path sampleScript  = base / "Scripting" / "CatSplat.SampleScripts" / fileName;

            if (isIsolatedProject) {
                if (fs::is_regular_file(projectScript, ec)) return projectScript;
            } else if (!sourceRoot.empty()) {
                // Repo demo workspace: prefer the real source tree over the
                // staged build copy under `<cwd>/Exported/Scripts/`.
                if (fs::is_regular_file(gameScript, ec))   return gameScript;
                if (fs::is_regular_file(sampleScript, ec)) return sampleScript;
                if (fs::is_regular_file(projectScript, ec)) return projectScript;
            } else {
                if (fs::is_regular_file(projectScript, ec)) return projectScript;
                if (fs::is_regular_file(gameScript, ec))    return gameScript;
                if (fs::is_regular_file(sampleScript, ec))  return sampleScript;
            }
            return {};
        };

        const std::string ext = toLowerCopy(path.extension().string());
        if (ext == ".cs") {
            const fs::path hit = resolveCsFilename(path.filename());
            return hit.empty() ? path : hit;
        }

        if (ext == ".csscript") {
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
                    const fs::path hit = resolveCsFilename(shortName + ".cs");
                    if (!hit.empty()) return hit;
                }
            }
            return path;
        }

        // Bare C# type name or namespace-qualified class name (e.g. "SampleGame.SpinnerBehaviour")
        const std::string raw = path.string();
        if (!raw.empty() && ext != ".wasm" && ext != ".wat") {
            const size_t sep = raw.find_last_of("./\\");
            const std::string shortName = (sep == std::string::npos) ? raw : raw.substr(sep + 1);
            if (!shortName.empty()) {
                const fs::path hit = resolveCsFilename(shortName + ".cs");
                if (!hit.empty()) return hit;
            }
        }
        return path;
    }

    fs::path ResolveSiblingToolPath(const std::string& toolName,
                                    const fs::path& exeDir,
                                    const fs::path& fallbackDir) {
        if (toolName.empty()) return {};
        std::string fileName = toolName;
#ifdef _WIN32
        const std::string lower = toLowerCopy(fileName);
        if (lower.size() < 4 || lower.substr(lower.size() - 4) != ".exe") {
            fileName += ".exe";
        }
#endif
        std::error_code ec;
        if (!exeDir.empty()) {
            const fs::path cand = exeDir / fileName;
            if (fs::is_regular_file(cand, ec)) {
                const fs::path canon = fs::weakly_canonical(cand, ec);
                return ec ? cand : canon;
            }
        }
        const fs::path fb = fallbackDir.empty() ? fs::current_path(ec) : fallbackDir;
        if (!fb.empty()) {
            const fs::path cand = fb / fileName;
            if (fs::is_regular_file(cand, ec)) {
                const fs::path canon = fs::weakly_canonical(cand, ec);
                return ec ? cand : canon;
            }
        }
        return exeDir.empty() ? fs::path(fileName) : (exeDir / fileName);
    }

    bool RelaunchCurrentExecutable(const std::vector<std::string>& args) {
#ifdef _WIN32
        std::wstring exePath(32768, L'\0');
        const DWORD len = ::GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
        if (len == 0 || len >= exePath.size()) return false;
        exePath.resize(len);
        std::wstring cmd = quoteWindowsArg(exePath);
        for (const auto& a : args) {
            cmd.push_back(L' ');
            cmd += quoteWindowsArg(utf8ToWide(a));
        }
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (::CreateProcessW(exePath.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                             DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
            ::CloseHandle(pi.hThread);
            ::CloseHandle(pi.hProcess);
            return true;
        }
        return false;
#elif defined(__linux__)
        char exeBuf[4096] = {};
        const ssize_t len = ::readlink("/proc/self/exe", exeBuf, sizeof(exeBuf) - 1);
        if (len <= 0) return false;
        exeBuf[len] = '\0';
        pid_t pid = ::fork();
        if (pid < 0) return false;
        if (pid == 0) {
            ::setsid();
            std::vector<char*> argv;
            argv.reserve(args.size() + 2);
            argv.push_back(exeBuf);
            for (const auto& a : args) {
                argv.push_back(const_cast<char*>(a.c_str()));
            }
            argv.push_back(nullptr);
            ::execv(exeBuf, argv.data());
            ::_exit(127);
        }
        return true;
#else
        (void)args;
        return false;
#endif
    }

} // namespace editor
