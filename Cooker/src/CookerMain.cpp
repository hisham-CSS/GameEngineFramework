// AssetCooker — the engine's headless asset-work process (P4-3 phase 4).
//
// The out-of-process half of the asset pipeline, ShaderCompileWorker-style:
// the editor (or CI) spawns it for batch work, so a hostile asset takes
// down the cooker, not the editor, and long jobs use the whole machine
// without touching the editor's frame loop. It links Engine.dll but never
// initializes GL — every operation is CPU-only by design.
//
// Protocol (stdout, line-oriented — the editor parses this):
//   OK   <path>            per file with no findings (verbose mode only)
//   WARN <path>: <reason>
//   ERR  <path>: <reason>
//   DONE models=<n> textures=<n> warnings=<n> errors=<n>
// Exit code: 0 = clean (warnings allowed), 1 = errors found, 2 = bad usage.
//
// Commands:
//   validate <root>   decode every model (parallel), check every texture
//                     against its .import settings; report what would load
//                     wrong or wastefully at runtime.
// Planned (NOT implemented): cook-textures (BC7/mips to ImportSettings,
// lands with P4-2 alongside engine DDS loading — atomic tmp+rename output
// arrives with it), cook-meshes, pack.
#include "Engine.h"

#include <cstdio>
#include <cstring>
#include <filesystem>

using namespace MyCoreEngine;

namespace {

int usage()
{
    std::fprintf(stderr,
        "AssetCooker - headless asset validation/cooking/packing\n"
        "usage:\n"
        "  AssetCooker validate <assetRoot>\n"
        "  AssetCooker cook <assetRoot> <outDir> [--profile desktop|handheld|web]\n"
        "  AssetCooker pack <cookedDir> <out.pak>\n");
    return 2;
}

int runValidate(const char* root)
{
    // a validation gate must FAIL CLOSED: a typo'd root (or wrong CWD)
    // would otherwise scan zero assets and report a clean exit 0
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        std::printf("ERR  %s: asset root not found (cwd-relative?)\n", root);
        return 2;
    }

    JobSystem jobs; // dedicated pool; ValidateAssetTree pumps it itself
    const AssetValidationReport report = ValidateAssetTree(root, jobs);

    int warnings = 0;
    for (const auto& issue : report.issues) {
        const bool err = issue.level == AssetValidationIssue::Level::Err;
        if (!err) ++warnings;
        std::printf("%s %s: %s\n", err ? "ERR " : "WARN",
                    issue.path.c_str(), issue.message.c_str());
    }
    std::printf("DONE models=%d textures=%d warnings=%d errors=%d\n",
                report.modelsChecked, report.texturesChecked,
                warnings, report.errorCount());
    return report.errorCount() > 0 ? 1 : 0;
}

int runCook(const char* root, const char* outDir, const char* profileName)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        std::printf("ERR  %s: asset root not found\n", root);
        return 2;
    }
    CookProfile profile;
    if (profileName && std::strcmp(profileName, "handheld") == 0) {
        profile.name = "handheld";
        profile.defaultTextureFormat = CookedTextureFormat::BC7;
        profile.maxTextureDimension = 1024;
    } else if (profileName && std::strcmp(profileName, "web") == 0) {
        profile.name = "web";
        profile.defaultTextureFormat = CookedTextureFormat::BasisU;
        profile.maxTextureDimension = 1024;
    } else {
        profile.name = "desktop";
        profile.defaultTextureFormat = CookedTextureFormat::BC7;
        profile.maxTextureDimension = 0;
    }

    JobSystem jobs;
    const CookReport r = CookAssetTree(root, outDir, profile, jobs);
    for (const auto& msg : r.errorMessages) {
        std::printf("ERR  %s\n", msg.c_str());
    }
    std::printf("DONE cooked_models=%d cooked_textures=%d copied=%d errors=%d profile=%s\n",
                r.modelsCooked, r.texturesCooked, r.filesCopied, r.errors, profile.name.c_str());
    return r.errors > 0 ? 1 : 0;
}

int runPack(const char* dir, const char* pakPath)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
        std::printf("ERR  %s: input directory not found\n", dir);
        return 2;
    }
    PakWriter writer;
    if (!writer.AddDirectory(dir)) {
        std::printf("ERR  %s: failed scanning directory\n", dir);
        return 1;
    }
    if (!writer.WriteToFile(pakPath)) {
        std::printf("ERR  %s: failed writing pak archive\n", pakPath);
        return 1;
    }
    std::printf("DONE entries=%zu pak=%s\n", writer.EntryCount(), pakPath);
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 3 && std::strcmp(argv[1], "validate") == 0) {
        return runValidate(argv[2]);
    }
    if (argc >= 4 && std::strcmp(argv[1], "cook") == 0) {
        const char* profile = "desktop";
        if (argc >= 6 && std::strcmp(argv[4], "--profile") == 0) {
            profile = argv[5];
        }
        return runCook(argv[2], argv[3], profile);
    }
    if (argc >= 4 && std::strcmp(argv[1], "pack") == 0) {
        return runPack(argv[2], argv[3]);
    }
    return usage();
}
