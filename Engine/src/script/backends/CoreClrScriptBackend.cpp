#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include "CoreClrScriptBackend.h"
#include "../ScriptCAbi.h"

#include <hostfxr.h>
#include <coreclr_delegates.h>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <Windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MyCoreEngine {

    namespace {

        using NativeInitializeFn      = int      (CORECLR_DELEGATE_CALLTYPE*)(intptr_t vtablePtr);
        using NativeLoadAssemblyFn    = int      (CORECLR_DELEGATE_CALLTYPE*)(const char* assemblyPathUtf8);
        using NativeGetFactoryCountFn = int      (CORECLR_DELEGATE_CALLTYPE*)();
        using NativeGetTypesJsonFn    = int      (CORECLR_DELEGATE_CALLTYPE*)(char* outUtf8, int capacity);
        using NativeCreateInstanceFn  = uint64_t (CORECLR_DELEGATE_CALLTYPE*)(const char* typeNameUtf8, uint64_t entityId);
        using NativeCallStartFn       = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, uint64_t entityId);
        using NativeCallUpdateFn      = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, uint64_t entityId, float dt);
        using NativeCallFixedUpdateFn = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, uint64_t entityId, float fixedDt);
        using NativeCallCollisionFn   = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, uint64_t selfId, uint64_t otherId,
                                                                              uint8_t isBegin, uint8_t isTrigger,
                                                                              float px, float py, float pz,
                                                                              float nx, float ny, float nz,
                                                                              float impulse);
        using NativeGetFieldsJsonFn   = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, char* outUtf8, int capacity);
        using NativeGetFloatFieldFn   = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, float* outVal);
        using NativeSetFloatFieldFn   = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, float val);
        using NativeGetBoolFieldFn    = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, uint8_t* outVal);
        using NativeSetBoolFieldFn    = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, uint8_t val);
        using NativeGetIntFieldFn     = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, int32_t* outVal);
        using NativeSetIntFieldFn     = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, int32_t val);
        using NativeGetVec3FieldFn    = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, float* outX, float* outY, float* outZ);
        using NativeSetVec3FieldFn    = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, float x, float y, float z);
        using NativeGetColorFieldFn   = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, float* outR, float* outG, float* outB, float* outA);
        using NativeSetColorFieldFn   = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, float r, float g, float b, float a);
        using NativeGetStringFieldFn  = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, char* outUtf8, int capacity);
        using NativeSetStringFieldFn  = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId, const char* fieldUtf8, const char* valUtf8);
        using NativeDestroyInstanceFn = int      (CORECLR_DELEGATE_CALLTYPE*)(uint64_t scriptId);
        using NativeDestroyAllFn      = void     (CORECLR_DELEGATE_CALLTYPE*)();

#ifdef _WIN32
        std::wstring toPlatformString(const std::filesystem::path& p) {
            return p.wstring();
        }
        void* loadLibrary(const char_t* path) {
            return static_cast<void*>(::LoadLibraryW(path));
        }
        void* getExport(void* lib, const char* name) {
            return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(lib), name));
        }
#else
        std::string toPlatformString(const std::filesystem::path& p) {
            return p.string();
        }
        void* loadLibrary(const char_t* path) {
            return ::dlopen(path, RTLD_LAZY | RTLD_LOCAL);
        }
        void* getExport(void* lib, const char* name) {
            return ::dlsym(lib, name);
        }
#endif

        // Compare dotted version strings ("10.0.13" > "9.0.21" > "8.0.32").
        std::vector<int> parseVersionParts(const std::string& s) {
            std::vector<int> parts;
            std::istringstream iss(s);
            std::string tok;
            while (std::getline(iss, tok, '.')) {
                try { parts.push_back(std::stoi(tok)); } catch (...) { parts.push_back(0); }
            }
            return parts;
        }

        std::filesystem::path findHostfxrLibrary() {
            namespace fs = std::filesystem;
            std::vector<fs::path> dotnetRoots;
            if (const char* envRoot = std::getenv("DOTNET_ROOT"); envRoot && *envRoot) {
                dotnetRoots.emplace_back(envRoot);
            }
#ifdef _WIN32
            if (const char* pf = std::getenv("ProgramFiles"); pf && *pf) {
                dotnetRoots.emplace_back(fs::path(pf) / "dotnet");
            }
            dotnetRoots.emplace_back("C:/Program Files/dotnet");
            const char* kLibName = "hostfxr.dll";
#elif defined(__APPLE__)
            dotnetRoots.emplace_back("/usr/local/share/dotnet");
            const char* kLibName = "libhostfxr.dylib";
#else
            dotnetRoots.emplace_back("/usr/share/dotnet");
            dotnetRoots.emplace_back("/usr/local/share/dotnet");
            const char* kLibName = "libhostfxr.so";
#endif
            fs::path bestPath;
            std::vector<int> bestVer;
            for (const auto& root : dotnetRoots) {
                const fs::path fxrDir = root / "host" / "fxr";
                std::error_code ec;
                if (!fs::exists(fxrDir, ec) || !fs::is_directory(fxrDir, ec)) continue;
                for (const auto& entry : fs::directory_iterator(fxrDir, ec)) {
                    if (!entry.is_directory(ec)) continue;
                    const fs::path candidate = entry.path() / kLibName;
                    if (!fs::exists(candidate, ec)) continue;
                    const auto ver = parseVersionParts(entry.path().filename().string());
                    if (bestPath.empty() || ver > bestVer) {
                        bestVer = ver;
                        bestPath = candidate;
                    }
                }
                if (!bestPath.empty()) return bestPath;
            }
            return {};
        }

        // CoreCLR can only be initialized once per OS process; keep the host
        // handles and RuntimeBridge entrypoints alive in a process singleton.
        struct CoreClrProcessHost {
            std::mutex mutex;
            bool initialized = false;
            std::string initError;

            void* hostfxrLib = nullptr;
            hostfxr_initialize_for_runtime_config_fn initForConfigFn = nullptr;
            hostfxr_get_runtime_delegate_fn          getDelegateFn   = nullptr;
            hostfxr_close_fn                         closeFn         = nullptr;
            load_assembly_and_get_function_pointer_fn loadAsmAndGetFn = nullptr;

            NativeInitializeFn      nativeInitialize      = nullptr;
            NativeLoadAssemblyFn    nativeLoadAssembly    = nullptr;
            NativeGetFactoryCountFn nativeGetFactoryCount = nullptr;
            NativeGetTypesJsonFn    nativeGetTypesJson    = nullptr;
            NativeCreateInstanceFn  nativeCreateInstance  = nullptr;
            NativeCallStartFn       nativeCallStart       = nullptr;
            NativeCallUpdateFn      nativeCallUpdate      = nullptr;
            NativeCallFixedUpdateFn nativeCallFixedUpdate = nullptr;
            NativeCallCollisionFn   nativeCallCollision   = nullptr;
            NativeGetFieldsJsonFn   nativeGetFieldsJson   = nullptr;
            NativeGetFloatFieldFn   nativeGetFloatField   = nullptr;
            NativeSetFloatFieldFn   nativeSetFloatField   = nullptr;
            NativeGetBoolFieldFn    nativeGetBoolField    = nullptr;
            NativeSetBoolFieldFn    nativeSetBoolField    = nullptr;
            NativeGetIntFieldFn     nativeGetIntField     = nullptr;
            NativeSetIntFieldFn     nativeSetIntField     = nullptr;
            NativeGetVec3FieldFn    nativeGetVec3Field    = nullptr;
            NativeSetVec3FieldFn    nativeSetVec3Field    = nullptr;
            NativeGetColorFieldFn   nativeGetColorField   = nullptr;
            NativeSetColorFieldFn   nativeSetColorField   = nullptr;
            NativeGetStringFieldFn  nativeGetStringField  = nullptr;
            NativeSetStringFieldFn  nativeSetStringField  = nullptr;
            NativeDestroyInstanceFn nativeDestroyInstance = nullptr;
            NativeDestroyAllFn      nativeDestroyAll      = nullptr;

            std::unordered_map<std::string, std::filesystem::file_time_type> loadedAssemblies;
            const void* activeBackend = nullptr;

            bool bindVtable(const void* owner, const CseScriptHostVTable& vt) {
                if (!initialized || !nativeInitialize) return false;
                if (activeBackend == owner) return true;
                if (nativeInitialize(reinterpret_cast<intptr_t>(&vt)) == 0) return false;
                activeBackend = owner;
                return true;
            }

            bool ensureStarted(const std::filesystem::path& gameAssemblyPath, std::string& errOut) {
                std::lock_guard<std::mutex> lock(mutex);
                if (initialized) return true;

                // 1. Locate installed hostfxr shared library (DOTNET_ROOT or standard .NET install).
                const std::filesystem::path hostfxrFile = findHostfxrLibrary();
                if (hostfxrFile.empty()) {
                    errOut = "CoreCLR: .NET runtime (hostfxr) not found on this machine";
                    initError = errOut;
                    return false;
                }

                const auto hostfxrStr = toPlatformString(hostfxrFile);
                hostfxrLib = loadLibrary(hostfxrStr.c_str());
                if (!hostfxrLib) {
                    errOut = "CoreCLR: failed to load hostfxr library: " + hostfxrFile.string();
                    initError = errOut;
                    return false;
                }

                initForConfigFn = reinterpret_cast<hostfxr_initialize_for_runtime_config_fn>(
                    getExport(hostfxrLib, "hostfxr_initialize_for_runtime_config"));
                getDelegateFn = reinterpret_cast<hostfxr_get_runtime_delegate_fn>(
                    getExport(hostfxrLib, "hostfxr_get_runtime_delegate"));
                closeFn = reinterpret_cast<hostfxr_close_fn>(
                    getExport(hostfxrLib, "hostfxr_close"));

                if (!initForConfigFn || !getDelegateFn || !closeFn) {
                    errOut = "CoreCLR: hostfxr missing required exports";
                    initError = errOut;
                    return false;
                }

                // 2. Locate runtimeconfig.json and CatSplat.SDK.dll beside the assembly,
                //    falling back to `<exeDir>/Scripting/` for standalone binary installs
                //    (ADR-027).
                const std::filesystem::path absAsm = std::filesystem::absolute(gameAssemblyPath);
                const std::filesystem::path dir = absAsm.parent_path();

                std::filesystem::path exeScriptingDir;
                {
                    std::error_code ec;
#ifdef _WIN32
                    std::wstring exeBuf(32768, L'\0');
                    const DWORD len = ::GetModuleFileNameW(nullptr, exeBuf.data(), static_cast<DWORD>(exeBuf.size()));
                    if (len > 0 && len < exeBuf.size()) {
                        exeBuf.resize(len);
                        exeScriptingDir = std::filesystem::path(exeBuf).parent_path() / "Scripting";
                    }
#elif defined(__linux__)
                    char exeBuf[4096] = {};
                    const ssize_t len = ::readlink("/proc/self/exe", exeBuf, sizeof(exeBuf) - 1);
                    if (len > 0) {
                        exeBuf[len] = '\0';
                        exeScriptingDir = std::filesystem::path(exeBuf).parent_path() / "Scripting";
                    }
#endif
                    if (!exeScriptingDir.empty() && !std::filesystem::is_directory(exeScriptingDir, ec)) {
                        exeScriptingDir.clear();
                    }
                }

                std::filesystem::path runtimeConfig = absAsm;
                runtimeConfig.replace_extension(".runtimeconfig.json");
                if (!std::filesystem::exists(runtimeConfig)) {
                    runtimeConfig = dir / "CatSplat.SDK.runtimeconfig.json";
                }
                if (!std::filesystem::exists(runtimeConfig) && !exeScriptingDir.empty()) {
                    runtimeConfig = exeScriptingDir / "CatSplat.SDK.runtimeconfig.json";
                }
                if (!std::filesystem::exists(runtimeConfig)) {
                    errOut = "CoreCLR: runtimeconfig.json not found beside " + absAsm.string();
                    initError = errOut;
                    return false;
                }

                std::filesystem::path sdkDll = dir / "CatSplat.SDK.dll";
                if (!std::filesystem::exists(sdkDll) && !exeScriptingDir.empty()) {
                    sdkDll = exeScriptingDir / "CatSplat.SDK.dll";
                }
                if (!std::filesystem::exists(sdkDll)) {
                    errOut = "CoreCLR: CatSplat.SDK.dll not found beside " + absAsm.string();
                    initError = errOut;
                    return false;
                }
                const std::filesystem::path sdkSourceDir = sdkDll.parent_path();

                // Shadow-copy CatSplat.SDK.dll + runtimeconfig.json into a per-process
                // temp folder before HostFXR maps them, so Windows never locks the C#
                // project's bin/ output during live in-Editor `dotnet build` hot-reloads.
                {
                    std::error_code ec;
#ifdef _WIN32
                    const unsigned long pid = ::GetCurrentProcessId();
#else
                    const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
                    const std::filesystem::path shadowDir =
                        std::filesystem::temp_directory_path(ec) / ("catsplat_clr_" + std::to_string(pid));
                    if (!ec) {
                        std::filesystem::create_directories(shadowDir, ec);
                        const std::filesystem::path shadowSdk = shadowDir / "CatSplat.SDK.dll";
                        const std::filesystem::path shadowRc  = shadowDir / "CatSplat.SDK.runtimeconfig.json";
                        std::filesystem::copy_file(sdkDll, shadowSdk,
                                                   std::filesystem::copy_options::overwrite_existing, ec);
                        if (!ec) {
                            std::filesystem::copy_file(runtimeConfig, shadowRc,
                                                       std::filesystem::copy_options::overwrite_existing, ec);
                        }
                        if (!ec) {
                            const std::filesystem::path pdb = sdkSourceDir / "CatSplat.SDK.pdb";
                            if (std::filesystem::exists(pdb, ec)) {
                                std::filesystem::copy_file(pdb, shadowDir / "CatSplat.SDK.pdb",
                                                           std::filesystem::copy_options::overwrite_existing, ec);
                            }
                            const std::filesystem::path deps = sdkSourceDir / "CatSplat.SDK.deps.json";
                            if (std::filesystem::exists(deps, ec)) {
                                std::filesystem::copy_file(deps, shadowDir / "CatSplat.SDK.deps.json",
                                                           std::filesystem::copy_options::overwrite_existing, ec);
                            }
                            sdkDll = shadowSdk;
                            runtimeConfig = shadowRc;
                        }
                    }
                }

                // 3. Initialize CoreCLR runtime from runtimeconfig.json.
                hostfxr_handle ctx = nullptr;
                const auto rcStr = toPlatformString(runtimeConfig);
                const int rc = initForConfigFn(rcStr.c_str(), nullptr, &ctx);
                if (rc != 0 && rc != 1) { // 0 = Success, 1 = Success_HostAlreadyInitialized
                    errOut = "CoreCLR: hostfxr_initialize_for_runtime_config failed (rc=" + std::to_string(rc) + ")";
                    initError = errOut;
                    if (ctx) closeFn(ctx);
                    return false;
                }

                void* loadAsmDelegate = nullptr;
                const int drc = getDelegateFn(ctx, hdt_load_assembly_and_get_function_pointer, &loadAsmDelegate);
                closeFn(ctx);
                if (drc != 0 || !loadAsmDelegate) {
                    errOut = "CoreCLR: hostfxr_get_runtime_delegate failed (rc=" + std::to_string(drc) + ")";
                    initError = errOut;
                    return false;
                }
                loadAsmAndGetFn = reinterpret_cast<load_assembly_and_get_function_pointer_fn>(loadAsmDelegate);

                // 4. Resolve CatSplat.SDK.RuntimeBridge [UnmanagedCallersOnly] exports.
                const auto sdkStr = toPlatformString(sdkDll);
#ifdef _WIN32
                const wchar_t* kBridgeType = L"CatSplat.SDK.RuntimeBridge, CatSplat.SDK";
                auto resolve = [&](const wchar_t* methodName, void** outFn) -> bool {
                    return loadAsmAndGetFn(sdkStr.c_str(), kBridgeType, methodName,
                                           UNMANAGEDCALLERSONLY_METHOD, nullptr, outFn) == 0
                           && *outFn != nullptr;
                };
                const bool ok =
                    resolve(L"NativeInitialize",      reinterpret_cast<void**>(&nativeInitialize)) &&
                    resolve(L"NativeLoadAssembly",    reinterpret_cast<void**>(&nativeLoadAssembly)) &&
                    resolve(L"NativeGetFactoryCount",      reinterpret_cast<void**>(&nativeGetFactoryCount)) &&
                    resolve(L"NativeGetRegisteredTypesJson",reinterpret_cast<void**>(&nativeGetTypesJson)) &&
                    resolve(L"NativeCreateInstance",       reinterpret_cast<void**>(&nativeCreateInstance)) &&
                    resolve(L"NativeCallStart",       reinterpret_cast<void**>(&nativeCallStart)) &&
                    resolve(L"NativeCallUpdate",      reinterpret_cast<void**>(&nativeCallUpdate)) &&
                    resolve(L"NativeCallFixedUpdate",      reinterpret_cast<void**>(&nativeCallFixedUpdate)) &&
                    resolve(L"NativeCallCollision",        reinterpret_cast<void**>(&nativeCallCollision)) &&
                    resolve(L"NativeGetInstanceFieldsJson",reinterpret_cast<void**>(&nativeGetFieldsJson)) &&
                    resolve(L"NativeGetFloatField",        reinterpret_cast<void**>(&nativeGetFloatField)) &&
                    resolve(L"NativeSetFloatField",        reinterpret_cast<void**>(&nativeSetFloatField)) &&
                    resolve(L"NativeGetBoolField",         reinterpret_cast<void**>(&nativeGetBoolField)) &&
                    resolve(L"NativeSetBoolField",         reinterpret_cast<void**>(&nativeSetBoolField)) &&
                    resolve(L"NativeGetIntField",          reinterpret_cast<void**>(&nativeGetIntField)) &&
                    resolve(L"NativeSetIntField",          reinterpret_cast<void**>(&nativeSetIntField)) &&
                    resolve(L"NativeGetVec3Field",         reinterpret_cast<void**>(&nativeGetVec3Field)) &&
                    resolve(L"NativeSetVec3Field",         reinterpret_cast<void**>(&nativeSetVec3Field)) &&
                    resolve(L"NativeGetColorField",        reinterpret_cast<void**>(&nativeGetColorField)) &&
                    resolve(L"NativeSetColorField",        reinterpret_cast<void**>(&nativeSetColorField)) &&
                    resolve(L"NativeGetStringField",       reinterpret_cast<void**>(&nativeGetStringField)) &&
                    resolve(L"NativeSetStringField",       reinterpret_cast<void**>(&nativeSetStringField)) &&
                    resolve(L"NativeDestroyInstance",      reinterpret_cast<void**>(&nativeDestroyInstance)) &&
                    resolve(L"NativeDestroyAll",      reinterpret_cast<void**>(&nativeDestroyAll));
#else
                const char* kBridgeType = "CatSplat.SDK.RuntimeBridge, CatSplat.SDK";
                auto resolve = [&](const char* methodName, void** outFn) -> bool {
                    return loadAsmAndGetFn(sdkStr.c_str(), kBridgeType, methodName,
                                           UNMANAGEDCALLERSONLY_METHOD, nullptr, outFn) == 0
                           && *outFn != nullptr;
                };
                const bool ok =
                    resolve("NativeInitialize",      reinterpret_cast<void**>(&nativeInitialize)) &&
                    resolve("NativeLoadAssembly",    reinterpret_cast<void**>(&nativeLoadAssembly)) &&
                    resolve("NativeGetFactoryCount",      reinterpret_cast<void**>(&nativeGetFactoryCount)) &&
                    resolve("NativeGetRegisteredTypesJson",reinterpret_cast<void**>(&nativeGetTypesJson)) &&
                    resolve("NativeCreateInstance",       reinterpret_cast<void**>(&nativeCreateInstance)) &&
                    resolve("NativeCallStart",       reinterpret_cast<void**>(&nativeCallStart)) &&
                    resolve("NativeCallUpdate",      reinterpret_cast<void**>(&nativeCallUpdate)) &&
                    resolve("NativeCallFixedUpdate",      reinterpret_cast<void**>(&nativeCallFixedUpdate)) &&
                    resolve("NativeCallCollision",        reinterpret_cast<void**>(&nativeCallCollision)) &&
                    resolve("NativeGetInstanceFieldsJson",reinterpret_cast<void**>(&nativeGetFieldsJson)) &&
                    resolve("NativeGetFloatField",        reinterpret_cast<void**>(&nativeGetFloatField)) &&
                    resolve("NativeSetFloatField",        reinterpret_cast<void**>(&nativeSetFloatField)) &&
                    resolve("NativeGetBoolField",         reinterpret_cast<void**>(&nativeGetBoolField)) &&
                    resolve("NativeSetBoolField",         reinterpret_cast<void**>(&nativeSetBoolField)) &&
                    resolve("NativeGetIntField",          reinterpret_cast<void**>(&nativeGetIntField)) &&
                    resolve("NativeSetIntField",          reinterpret_cast<void**>(&nativeSetIntField)) &&
                    resolve("NativeGetVec3Field",         reinterpret_cast<void**>(&nativeGetVec3Field)) &&
                    resolve("NativeSetVec3Field",         reinterpret_cast<void**>(&nativeSetVec3Field)) &&
                    resolve("NativeGetColorField",        reinterpret_cast<void**>(&nativeGetColorField)) &&
                    resolve("NativeSetColorField",        reinterpret_cast<void**>(&nativeSetColorField)) &&
                    resolve("NativeGetStringField",       reinterpret_cast<void**>(&nativeGetStringField)) &&
                    resolve("NativeSetStringField",       reinterpret_cast<void**>(&nativeSetStringField)) &&
                    resolve("NativeDestroyInstance",      reinterpret_cast<void**>(&nativeDestroyInstance)) &&
                    resolve("NativeDestroyAll",      reinterpret_cast<void**>(&nativeDestroyAll));
#endif
                if (!ok) {
                    errOut = "CoreCLR: failed to resolve RuntimeBridge exports from " + sdkDll.string();
                    initError = errOut;
                    return false;
                }

                initialized = true;
                return true;
            }

            bool ensureAssemblyLoaded(const std::filesystem::path& asmPath, std::string& errOut) {
                std::lock_guard<std::mutex> lock(mutex);
                if (!initialized || !nativeLoadAssembly) {
                    errOut = "CoreCLR runtime not initialized";
                    return false;
                }
                const std::string canonical = std::filesystem::absolute(asmPath).string();
                std::error_code ec;
                if (!std::filesystem::exists(canonical, ec)) {
                    errOut = "CoreCLR: assembly not found: " + canonical;
                    return false;
                }
                const auto mtime = std::filesystem::last_write_time(canonical, ec);
                auto it = loadedAssemblies.find(canonical);
                if (it != loadedAssemblies.end() && !ec && it->second == mtime) {
                    return true;
                }
                if (nativeLoadAssembly(canonical.c_str()) == 0) {
                    errOut = "CoreCLR: failed to load managed assembly: " + canonical;
                    return false;
                }
                loadedAssemblies[canonical] = mtime;
                return true;
            }
        };

        CoreClrProcessHost& processHost() {
            static CoreClrProcessHost host;
            return host;
        }

        std::string trim(const std::string& s) {
            size_t b = 0;
            while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
            size_t e = s.size();
            while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
            return s.substr(b, e - b);
        }

        // Normalize a ".cs" / ".csscript" path (e.g. "Scripting/.../NewBehaviour.cs" or
        // "NewBehaviour.cs") into its bare C# class name ("NewBehaviour").
        std::string classNameFromFileName(const std::string& raw) {
            std::filesystem::path p(raw);
            std::string ext = p.extension().string();
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".cs" || ext == ".csscript") {
                return p.stem().string();
            }
            return raw;
        }

        // Parse "<assembly>::<type>", key=value lines ("assembly=...\ntype=..."),
        // raw ".cs" filenames/source, or bare C# type names ("SpinnerBehaviour").
        void parseScriptSpec(const std::string& debugName,
                             const std::string& source,
                             const std::string& defaultAssembly,
                             std::string& outAssembly,
                             std::string& outType) {
            const bool looksLikeCSharpSource =
                source.find("class ") != std::string::npos ||
                source.find("namespace ") != std::string::npos ||
                source.find("using ") != std::string::npos;

            if (!looksLikeCSharpSource) {
                std::istringstream iss(source);
                std::string line;
                while (std::getline(iss, line)) {
                    const std::string t = trim(line);
                    if (t.empty() || t[0] == '#' || (t.size() >= 2 && t[0] == '/' && t[1] == '/')) continue;
                    if (t.rfind("assembly=", 0) == 0) {
                        outAssembly = trim(t.substr(9));
                    } else if (t.rfind("type=", 0) == 0) {
                        outType = trim(t.substr(5));
                    } else {
                        const size_t sep = t.find("::");
                        if (sep != std::string::npos) {
                            outAssembly = trim(t.substr(0, sep));
                            outType = trim(t.substr(sep + 2));
                        } else if (outType.empty()) {
                            outType = classNameFromFileName(t);
                        }
                    }
                }
            }
            if (outAssembly.empty()) {
                const size_t sep = debugName.find("::");
                if (sep != std::string::npos) {
                    outAssembly = trim(debugName.substr(0, sep));
                    if (outType.empty()) outType = trim(debugName.substr(sep + 2));
                }
            }
            if (outType.empty() && !debugName.empty()) {
                outType = classNameFromFileName(trim(debugName));
            }
            if (outAssembly.empty() && !defaultAssembly.empty()) {
                outAssembly = defaultAssembly;
            }
        }

    } // namespace

    struct CoreClrScriptBackend::Impl {
        IScriptHost* host = nullptr;
        std::string  defaultAssemblyPath;
        CseScriptHostVTable vtable{};
        bool vtableBound = false;
        uint64_t nextLocalId = 1;
        // Maps engine ScriptId -> managed RuntimeBridge instance id.
        std::unordered_map<uint64_t, uint64_t> instances;
    };

    CoreClrScriptBackend::CoreClrScriptBackend() : impl_(std::make_unique<Impl>()) {}
    CoreClrScriptBackend::~CoreClrScriptBackend() { shutdown(); }

    bool CoreClrScriptBackend::initialize(const ScriptSettings& settings, IScriptHost* host) {
        if (!host) return false;
        impl_->host = host;
        impl_->defaultAssemblyPath = settings.defaultAssemblyPath;
        impl_->vtable = MakeScriptHostCAbi(host);
        impl_->vtableBound = false;
        auto& ph = processHost();

        // Eagerly bootstrap & load the default game script assembly when present
        // so Editor Add Component / Inspector reflection sees every C#
        // [ScriptComponent] immediately before pressing Play.
        std::error_code ec;
        if (!impl_->defaultAssemblyPath.empty() &&
            std::filesystem::exists(impl_->defaultAssemblyPath, ec)) {
            std::string hostErr;
            if (ph.ensureStarted(impl_->defaultAssemblyPath, hostErr)) {
                ph.activeBackend = nullptr;
                impl_->vtableBound = ph.bindVtable(this, impl_->vtable);
                ph.ensureAssemblyLoaded(impl_->defaultAssemblyPath, hostErr);
            }
        } else if (ph.initialized) {
            ph.activeBackend = nullptr; // force rebind for this fresh session
            impl_->vtableBound = ph.bindVtable(this, impl_->vtable);
        }
        return true;
    }

    void CoreClrScriptBackend::shutdown() {
        destroyAllScripts();
        auto& ph = processHost();
        if (ph.activeBackend == this) ph.activeBackend = nullptr;
        impl_->host = nullptr;
        impl_->vtableBound = false;
    }

    ScriptId CoreClrScriptBackend::loadScript(const std::string& debugName,
                                              const std::string& source,
                                              ScriptError& err) {
        err = {};
        if (!impl_->host) {
            err.message = "CoreClrScriptBackend not initialized";
            return ScriptId{};
        }

        std::string assemblyPath;
        std::string typeName;
        parseScriptSpec(debugName, source, impl_->defaultAssemblyPath, assemblyPath, typeName);

        if (typeName.empty()) {
            err.message = "CoreCLR script descriptor missing 'type=<Namespace.Class>'";
            return ScriptId{};
        }
        if (assemblyPath.empty()) {
            err.message = "CoreCLR script assembly not configured (build Scripting/CatSplat.SampleScripts or provide assembly=...)";
            return ScriptId{};
        }

        auto& ph = processHost();
        std::string hostErr;
        if (!ph.ensureStarted(assemblyPath, hostErr)) {
            err.message = hostErr;
            return ScriptId{};
        }

        if (!ph.bindVtable(this, impl_->vtable)) {
            err.message = "CoreCLR RuntimeBridge.NativeInitialize rejected C ABI vtable";
            return ScriptId{};
        }
        impl_->vtableBound = true;

        if (!ph.ensureAssemblyLoaded(assemblyPath, hostErr)) {
            err.message = hostErr;
            return ScriptId{};
        }

        const uint64_t managedId = ph.nativeCreateInstance(typeName.c_str(), CSE_INVALID_ENTITY);
        if (managedId == 0) {
            err.message = "CoreCLR: script type '" + typeName +
                          "' not registered (missing [ScriptComponent] or CatSplat.Generators analyzer?)";
            return ScriptId{};
        }

        const uint64_t key = impl_->nextLocalId++;
        const ScriptId id = static_cast<ScriptId>(key);
        impl_->instances[key] = managedId;
        return id;
    }

    void CoreClrScriptBackend::destroyScript(ScriptId id) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) return;
        auto& ph = processHost();
        if (ph.initialized && ph.nativeDestroyInstance) {
            ph.nativeDestroyInstance(it->second);
        }
        impl_->instances.erase(it);
    }

    void CoreClrScriptBackend::destroyAllScripts() {
        auto& ph = processHost();
        if (ph.initialized && ph.nativeDestroyInstance) {
            for (const auto& [localId, managedId] : impl_->instances) {
                ph.nativeDestroyInstance(managedId);
            }
        }
        impl_->instances.clear();
    }

    size_t CoreClrScriptBackend::scriptCount() const {
        return impl_->instances.size();
    }

    bool CoreClrScriptBackend::hasCallback(ScriptId id, ScriptCallback cb) const {
        if (impl_->instances.find(static_cast<uint64_t>(id)) == impl_->instances.end()) return false;
        switch (cb) {
            case ScriptCallback::Start:
            case ScriptCallback::Update:
            case ScriptCallback::FixedUpdate:
            case ScriptCallback::Destroy:
            case ScriptCallback::Collision:
                return true;
        }
        return false;
    }

    bool CoreClrScriptBackend::callStart(ScriptId id, ScriptEntity self, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) {
            err.message = "CoreCLR: unknown ScriptId in callStart";
            return false;
        }
        auto& ph = processHost();
        ph.bindVtable(this, impl_->vtable);
        if (ph.nativeCallStart(it->second, static_cast<uint64_t>(self)) == 0) {
            err.message = "CoreCLR: OnStart failed";
            return false;
        }
        return true;
    }

    bool CoreClrScriptBackend::callUpdate(ScriptId id, ScriptEntity self, float dt, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) {
            err.message = "CoreCLR: unknown ScriptId in callUpdate";
            return false;
        }
        auto& ph = processHost();
        ph.bindVtable(this, impl_->vtable);
        if (ph.nativeCallUpdate(it->second, static_cast<uint64_t>(self), dt) == 0) {
            err.message = "CoreCLR: OnUpdate failed";
            return false;
        }
        return true;
    }

    bool CoreClrScriptBackend::callFixedUpdate(ScriptId id, ScriptEntity self, float fixedDt, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) {
            err.message = "CoreCLR: unknown ScriptId in callFixedUpdate";
            return false;
        }
        auto& ph = processHost();
        ph.bindVtable(this, impl_->vtable);
        if (ph.nativeCallFixedUpdate(it->second, static_cast<uint64_t>(self), fixedDt) == 0) {
            err.message = "CoreCLR: OnFixedUpdate failed";
            return false;
        }
        return true;
    }

    bool CoreClrScriptBackend::callDestroy(ScriptId id, ScriptEntity /*self*/, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) return true;
        auto& ph = processHost();
        ph.bindVtable(this, impl_->vtable);
        ph.nativeDestroyInstance(it->second);
        impl_->instances.erase(it);
        (void)err;
        return true;
    }

    bool CoreClrScriptBackend::callCollision(ScriptId id, ScriptEntity self,
                                             const ScriptCollision& hit, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) {
            err.message = "CoreCLR: unknown ScriptId in callCollision";
            return false;
        }
        auto& ph = processHost();
        if (!ph.initialized || !ph.nativeCallCollision) return true;
        ph.bindVtable(this, impl_->vtable);
        const uint8_t isBegin = (hit.phase && std::string(hit.phase) == "begin") ? 1u : 0u;
        const uint8_t isTrig  = hit.isTrigger ? 1u : 0u;
        if (ph.nativeCallCollision(it->second,
                                   static_cast<uint64_t>(self),
                                   static_cast<uint64_t>(hit.other),
                                   isBegin, isTrig,
                                   hit.point.x, hit.point.y, hit.point.z,
                                   hit.normal.x, hit.normal.y, hit.normal.z,
                                   hit.impulse) == 0) {
            err.message = "CoreCLR: OnCollision failed";
            return false;
        }
        return true;
    }

    int CoreClrScriptBackend::registeredFactoryCount() const {
        auto& ph = processHost();
        if (!ph.initialized || !ph.nativeGetFactoryCount) return 0;
        return ph.nativeGetFactoryCount();
    }

    void CoreClrScriptBackend::onReload() {
        if (impl_->defaultAssemblyPath.empty()) return;
        std::error_code ec;
        if (!std::filesystem::exists(impl_->defaultAssemblyPath, ec)) return;
        auto& ph = processHost();
        std::string err;
        if (!ph.ensureStarted(impl_->defaultAssemblyPath, err)) return;
        ph.bindVtable(this, impl_->vtable);
        ph.ensureAssemblyLoaded(impl_->defaultAssemblyPath, err);
    }

    std::vector<ScriptTypeDesc> CoreClrScriptBackend::listRegisteredTypes() const {
        std::vector<ScriptTypeDesc> out;
        auto& ph = processHost();
        if (!ph.initialized || !ph.nativeGetTypesJson) return out;

        std::vector<char> buf(32768, '\0');
        const int n = ph.nativeGetTypesJson(buf.data(), static_cast<int>(buf.size()));
        if (n <= 2) return out;
        try {
            const auto arr = nlohmann::json::parse(buf.data(), buf.data() + n);
            if (!arr.is_array()) return out;
            for (const auto& item : arr) {
                ScriptTypeDesc td;
                td.fullName    = item.value("type", "");
                td.shortName   = item.value("shortName", td.fullName);
                td.displayName = item.value("displayName", td.shortName);
                if (!td.fullName.empty()) out.push_back(std::move(td));
            }
        } catch (...) {
        }
        return out;
    }

    std::vector<ScriptFieldDesc> CoreClrScriptBackend::getFields(ScriptId id) const {
        std::vector<ScriptFieldDesc> out;
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) return out;
        auto& ph = processHost();
        if (!ph.initialized || !ph.nativeGetFieldsJson) return out;

        std::vector<char> buf(16384, '\0');
        const int n = ph.nativeGetFieldsJson(it->second, buf.data(), static_cast<int>(buf.size()));
        if (n <= 2) return out;
        try {
            const auto arr = nlohmann::json::parse(buf.data(), buf.data() + n);
            if (!arr.is_array()) return out;
            for (const auto& item : arr) {
                ScriptFieldDesc fd;
                fd.name        = item.value("name", "");
                fd.displayName = item.value("displayName", fd.name);
                fd.type        = item.value("type", "float");
                fd.minVal      = item.value("min", 0.0f);
                fd.maxVal      = item.value("max", 0.0f);
                if (!fd.name.empty()) out.push_back(std::move(fd));
            }
        } catch (...) {
        }
        return out;
    }

    bool CoreClrScriptBackend::getFloatField(ScriptId id, const std::string& field, float& out) const {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (it == impl_->instances.end() || !ph.initialized || !ph.nativeGetFloatField) return false;
        return ph.nativeGetFloatField(it->second, field.c_str(), &out) != 0;
    }

    bool CoreClrScriptBackend::setFloatField(ScriptId id, const std::string& field, float value) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (it == impl_->instances.end() || !ph.initialized || !ph.nativeSetFloatField) return false;
        return ph.nativeSetFloatField(it->second, field.c_str(), value) != 0;
    }

    bool CoreClrScriptBackend::getBoolField(ScriptId id, const std::string& field, bool& out) const {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (it == impl_->instances.end() || !ph.initialized || !ph.nativeGetBoolField) return false;
        uint8_t b = 0;
        if (ph.nativeGetBoolField(it->second, field.c_str(), &b) == 0) return false;
        out = (b != 0);
        return true;
    }

    bool CoreClrScriptBackend::setBoolField(ScriptId id, const std::string& field, bool value) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (it == impl_->instances.end() || !ph.initialized || !ph.nativeSetBoolField) return false;
        return ph.nativeSetBoolField(it->second, field.c_str(), value ? 1 : 0) != 0;
    }

    bool CoreClrScriptBackend::getIntField(ScriptId id, const std::string& field, int& out) const {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (it == impl_->instances.end() || !ph.initialized || !ph.nativeGetIntField) return false;
        int32_t v = 0;
        if (ph.nativeGetIntField(it->second, field.c_str(), &v) == 0) return false;
        out = static_cast<int>(v);
        return true;
    }

    bool CoreClrScriptBackend::setIntField(ScriptId id, const std::string& field, int value) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (it == impl_->instances.end() || !ph.initialized || !ph.nativeSetIntField) return false;
        return ph.nativeSetIntField(it->second, field.c_str(), static_cast<int32_t>(value)) != 0;
    }

    bool CoreClrScriptBackend::getVec3Field(ScriptId id, const std::string& field, float out[3]) const {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (!out || it == impl_->instances.end() || !ph.initialized || !ph.nativeGetVec3Field) return false;
        return ph.nativeGetVec3Field(it->second, field.c_str(), &out[0], &out[1], &out[2]) != 0;
    }

    bool CoreClrScriptBackend::setVec3Field(ScriptId id, const std::string& field, const float value[3]) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (!value || it == impl_->instances.end() || !ph.initialized || !ph.nativeSetVec3Field) return false;
        return ph.nativeSetVec3Field(it->second, field.c_str(), value[0], value[1], value[2]) != 0;
    }

    bool CoreClrScriptBackend::getColorField(ScriptId id, const std::string& field, float out[4]) const {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (!out || it == impl_->instances.end() || !ph.initialized || !ph.nativeGetColorField) return false;
        return ph.nativeGetColorField(it->second, field.c_str(), &out[0], &out[1], &out[2], &out[3]) != 0;
    }

    bool CoreClrScriptBackend::setColorField(ScriptId id, const std::string& field, const float value[4]) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (!value || it == impl_->instances.end() || !ph.initialized || !ph.nativeSetColorField) return false;
        return ph.nativeSetColorField(it->second, field.c_str(), value[0], value[1], value[2], value[3]) != 0;
    }

    bool CoreClrScriptBackend::getStringField(ScriptId id, const std::string& field, std::string& out) const {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (it == impl_->instances.end() || !ph.initialized || !ph.nativeGetStringField) return false;
        char buf[2048]{};
        const int n = ph.nativeGetStringField(it->second, field.c_str(), buf, static_cast<int>(sizeof(buf)));
        if (n < 0) return false;
        out.assign(buf, static_cast<size_t>(n));
        return true;
    }

    bool CoreClrScriptBackend::setStringField(ScriptId id, const std::string& field, const std::string& value) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        auto& ph = processHost();
        if (it == impl_->instances.end() || !ph.initialized || !ph.nativeSetStringField) return false;
        return ph.nativeSetStringField(it->second, field.c_str(), value.c_str()) != 0;
    }

} // namespace MyCoreEngine
