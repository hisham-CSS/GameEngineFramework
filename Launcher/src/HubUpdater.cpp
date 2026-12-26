#include "HubUpdater.h"
#include "CSharpIdeTemplates.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace hub {

    namespace fs = std::filesystem;

    namespace {

        // ---------------------------------------------------------------------
        // Self-contained FIPS 180-4 SHA-256 (zero external library deps)
        // ---------------------------------------------------------------------
        struct Sha256Ctx {
            std::uint32_t state[8] = {
                0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
            };
            std::uint64_t bitCount = 0;
            std::uint8_t  buf[64]  = {};
            std::size_t   bufLen   = 0;

            static constexpr std::uint32_t rotr(std::uint32_t x, std::uint32_t n) {
                return (x >> n) | (x << (32u - n));
            }

            void processBlock(const std::uint8_t block[64]) {
                static constexpr std::uint32_t kK[64] = {
                    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
                    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
                    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
                    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
                    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
                    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
                    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
                    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
                    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
                    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
                    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
                    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
                    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
                    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
                    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
                    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
                };

                std::uint32_t w[64];
                for (int i = 0; i < 16; ++i) {
                    w[i] = (static_cast<std::uint32_t>(block[i * 4 + 0]) << 24) |
                           (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                           (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8)  |
                           (static_cast<std::uint32_t>(block[i * 4 + 3]));
                }
                for (int i = 16; i < 64; ++i) {
                    const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                    const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
                }

                std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
                std::uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

                for (int i = 0; i < 64; ++i) {
                    const std::uint32_t S1    = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
                    const std::uint32_t ch    = (e & f) ^ ((~e) & g);
                    const std::uint32_t temp1 = h + S1 + ch + kK[i] + w[i];
                    const std::uint32_t S0    = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
                    const std::uint32_t maj   = (a & b) ^ (a & c) ^ (b & c);
                    const std::uint32_t temp2 = S0 + maj;

                    h = g; g = f; f = e; e = d + temp1;
                    d = c; c = b; b = a; a = temp1 + temp2;
                }

                state[0] += a; state[1] += b; state[2] += c; state[3] += d;
                state[4] += e; state[5] += f; state[6] += g; state[7] += h;
            }

            void update(const std::uint8_t* data, std::size_t len) {
                bitCount += static_cast<std::uint64_t>(len) * 8ULL;
                std::size_t offset = 0;
                if (bufLen > 0) {
                    const std::size_t take = std::min(64 - bufLen, len);
                    std::memcpy(buf + bufLen, data, take);
                    bufLen += take;
                    offset += take;
                    if (bufLen == 64) {
                        processBlock(buf);
                        bufLen = 0;
                    }
                }
                while (offset + 64 <= len) {
                    processBlock(data + offset);
                    offset += 64;
                }
                if (offset < len) {
                    bufLen = len - offset;
                    std::memcpy(buf, data + offset, bufLen);
                }
            }

            std::string finishHex() {
                buf[bufLen++] = 0x80u;
                if (bufLen > 56) {
                    std::memset(buf + bufLen, 0, 64 - bufLen);
                    processBlock(buf);
                    bufLen = 0;
                }
                std::memset(buf + bufLen, 0, 56 - bufLen);
                for (int i = 0; i < 8; ++i) {
                    buf[56 + i] = static_cast<std::uint8_t>((bitCount >> ((7 - i) * 8)) & 0xFFu);
                }
                processBlock(buf);

                static constexpr char kHex[] = "0123456789abcdef";
                std::string hex;
                hex.reserve(64);
                for (int i = 0; i < 8; ++i) {
                    for (int s = 28; s >= 0; s -= 4) {
                        hex.push_back(kHex[(state[i] >> s) & 0xFu]);
                    }
                }
                return hex;
            }
        };

        std::string toLowerCopy(std::string s) {
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        std::string trimCopy(const std::string& s) {
            std::size_t b = 0;
            while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
            std::size_t e = s.size();
            while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
            return s.substr(b, e - b);
        }

        bool isAllDigits(const std::string& s) {
            if (s.empty()) return false;
            for (unsigned char c : s) {
                if (!std::isdigit(c)) return false;
            }
            return true;
        }

        bool parseNonNegInt(const std::string& s, int& out) {
            if (!isAllDigits(s) || s.size() > 9) return false;
            out = std::stoi(s);
            return true;
        }

        std::vector<std::string> splitChar(const std::string& s, char delim) {
            std::vector<std::string> parts;
            std::size_t start = 0;
            while (true) {
                const std::size_t pos = s.find(delim, start);
                if (pos == std::string::npos) {
                    parts.push_back(s.substr(start));
                    break;
                }
                parts.push_back(s.substr(start, pos - start));
                start = pos + 1;
            }
            return parts;
        }

        ReleaseAssetKind parseAssetKindString(const std::string& k) {
            const std::string low = toLowerCopy(k);
            if (low == "engine") return ReleaseAssetKind::Engine;
            if (low == "hub")    return ReleaseAssetKind::Hub;
            if (low == "sample") return ReleaseAssetKind::Sample;
            return ReleaseAssetKind::Unknown;
        }

        bool endsWith(const std::string& s, const std::string& suffix) {
            return s.size() >= suffix.size() &&
                   s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
        }

        bool startsWith(const std::string& s, const std::string& prefix) {
            return s.size() >= prefix.size() &&
                   s.compare(0, prefix.size(), prefix) == 0;
        }

        // Classifies GitHub Release asset filenames generated by scripts/package_dist.py.
        void classifyFilenameAsset(ReleaseAsset& asset) {
            const std::string& fn = asset.filename;
            auto detectPlatform = [&](const std::string& name) -> std::string {
                if (endsWith(name, "-win-x64.zip"))      return "win-x64";
                if (endsWith(name, "-linux-x64.tar.gz")) return "linux-x64";
                return {};
            };

            if (startsWith(fn, "CatSplatEngine-")) {
                asset.kind = ReleaseAssetKind::Engine;
                asset.platform = detectPlatform(fn);
                if (asset.displayName.empty()) asset.displayName = fn;
            } else if (startsWith(fn, "CatSplatHub-")) {
                asset.kind = ReleaseAssetKind::Hub;
                asset.platform = detectPlatform(fn);
                if (asset.displayName.empty()) asset.displayName = fn;
            } else if (startsWith(fn, "CatSplatSample-") && endsWith(fn, ".zip")) {
                asset.kind = ReleaseAssetKind::Sample;
                asset.platform = "any";
                const std::string rest = fn.substr(std::strlen("CatSplatSample-"));
                const std::size_t dash = rest.find('-');
                if (dash != std::string::npos) {
                    asset.sampleId = toLowerCopy(rest.substr(0, dash));
                }
                if (asset.displayName.empty()) asset.displayName = fn;
            }
        }

        bool isValidFolderSegment(const std::string& name) {
            if (name.empty() || name == "." || name == "..") return false;
            for (unsigned char c : name) {
                if (c < 32 || c == '/' || c == '\\' || c == ':' || c == '*' ||
                    c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
                    return false;
                }
            }
            return true;
        }

        // Unwraps a single top-level directory when an archive puts its payload
        // inside one wrapper folder instead of directly at archive root.
        fs::path unwrapSingleSubdirIfNeeded(const fs::path& dir, const char* expectedEntry) {
            std::error_code ec;
            if (fs::exists(dir / expectedEntry, ec)) return dir;
            fs::path onlyChild;
            int count = 0;
            for (const auto& e : fs::directory_iterator(dir, ec)) {
                ++count;
                if (e.is_directory(ec)) onlyChild = e.path();
            }
            if (count == 1 && !onlyChild.empty() && fs::exists(onlyChild / expectedEntry, ec)) {
                return onlyChild;
            }
            return dir;
        }

    } // namespace

    SemVer ParseSemVer(const std::string& raw) {
        SemVer out;
        std::string s = trimCopy(raw);
        if (s.empty()) return out;
        if (s[0] == 'v' || s[0] == 'V') s.erase(0, 1);

        // Strip +build metadata (ignored in SemVer 2.0.0 precedence)
        if (const std::size_t plus = s.find('+'); plus != std::string::npos) {
            s.resize(plus);
        }
        std::string pre;
        if (const std::size_t dash = s.find('-'); dash != std::string::npos) {
            pre = s.substr(dash + 1);
            s.resize(dash);
        }

        const auto nums = splitChar(s, '.');
        if (nums.size() < 2 || nums.size() > 3) return out;
        int maj = 0, min = 0, pat = 0;
        if (!parseNonNegInt(nums[0], maj) || !parseNonNegInt(nums[1], min)) return out;
        if (nums.size() == 3 && !parseNonNegInt(nums[2], pat)) return out;

        out.major      = maj;
        out.minor      = min;
        out.patch      = pat;
        out.prerelease = pre;
        out.valid      = true;
        return out;
    }

    int CompareSemVer(const SemVer& a, const SemVer& b) {
        if (a.major != b.major) return (a.major < b.major) ? -1 : 1;
        if (a.minor != b.minor) return (a.minor < b.minor) ? -1 : 1;
        if (a.patch != b.patch) return (a.patch < b.patch) ? -1 : 1;

        const bool aPre = !a.prerelease.empty();
        const bool bPre = !b.prerelease.empty();
        if (!aPre && !bPre) return 0;
        if (!aPre && bPre)  return 1;   // stable > prerelease
        if (aPre && !bPre)  return -1;  // prerelease < stable

        const auto ap = splitChar(a.prerelease, '.');
        const auto bp = splitChar(b.prerelease, '.');
        const std::size_t n = std::min(ap.size(), bp.size());
        for (std::size_t i = 0; i < n; ++i) {
            if (ap[i] == bp[i]) continue;
            int ai = 0, bi = 0;
            const bool aNum = parseNonNegInt(ap[i], ai);
            const bool bNum = parseNonNegInt(bp[i], bi);
            if (aNum && bNum) return (ai < bi) ? -1 : 1;
            if (aNum != bNum) return aNum ? -1 : 1; // numeric < non-numeric per SemVer 2.0.0
            return (ap[i] < bp[i]) ? -1 : 1;
        }
        if (ap.size() != bp.size()) return (ap.size() < bp.size()) ? -1 : 1;
        return 0;
    }

    bool IsNewerVersion(const std::string& current, const std::string& candidate) {
        const SemVer cur = ParseSemVer(current);
        const SemVer can = ParseSemVer(candidate);
        if (!cur.valid || !can.valid) return false;
        return CompareSemVer(can, cur) > 0;
    }

    std::string Sha256Hex(const void* data, std::size_t size) {
        Sha256Ctx ctx;
        if (data && size > 0) {
            ctx.update(static_cast<const std::uint8_t*>(data), size);
        }
        return ctx.finishHex();
    }

    std::string Sha256Hex(const std::string& text) {
        return Sha256Hex(text.data(), text.size());
    }

    bool Sha256FileHex(const fs::path& filePath, std::string& outHex, std::string& outError) {
        std::ifstream in(filePath, std::ios::binary);
        if (!in.is_open()) {
            outError = "Could not open file for SHA-256 verification: " + filePath.string();
            return false;
        }
        Sha256Ctx ctx;
        std::array<std::uint8_t, 65536> buf{};
        while (in.good()) {
            in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
            const std::streamsize got = in.gcount();
            if (got > 0) {
                ctx.update(buf.data(), static_cast<std::size_t>(got));
            }
        }
        if (in.bad()) {
            outError = "I/O error while hashing file: " + filePath.string();
            return false;
        }
        outHex = ctx.finishHex();
        return true;
    }

    const char* CurrentPlatformId() {
#ifdef _WIN32
        return "win-x64";
#else
        return "linux-x64";
#endif
    }

    const char* DefaultGitHubReleasesApiUrl() {
        return "https://api.github.com/repos/hisham-CSS/GameEngineFramework/releases";
    }

    bool ParseReleaseManifestJson(const std::string& jsonText,
                                  ReleaseInfo& outRelease,
                                  std::string& outError) {
        try {
            const nlohmann::json root = nlohmann::json::parse(jsonText);
            if (!root.is_object() || !root.contains("assets") || !root["assets"].is_array()) {
                outError = "release_manifest.json must be a JSON object with an 'assets' array.";
                return false;
            }
            ReleaseInfo rel;
            rel.version     = root.value("version", "");
            rel.tag         = root.value("tag", rel.version.empty() ? "" : ("v" + rel.version));
            rel.channel     = root.value("channel", "stable");
            rel.commit      = root.value("commit", "");
            rel.publishedAt = root.value("publishedAt", "");
            rel.prerelease  = (toLowerCopy(rel.channel) == "prerelease") ||
                              (rel.version.find('-') != std::string::npos);

            if (rel.version.empty()) {
                outError = "release_manifest.json is missing 'version'.";
                return false;
            }

            for (const auto& j : root["assets"]) {
                if (!j.is_object()) continue;
                ReleaseAsset a;
                a.kind        = parseAssetKindString(j.value("kind", ""));
                a.platform    = j.value("platform", "");
                a.sampleId    = toLowerCopy(j.value("sampleId", ""));
                a.displayName = j.value("displayName", "");
                a.filename    = j.value("filename", "");
                a.url         = j.value("url", "");
                a.sha256      = toLowerCopy(j.value("sha256", ""));
                a.sizeBytes   = j.value("sizeBytes", static_cast<std::uint64_t>(0));
                if (a.kind == ReleaseAssetKind::Unknown && !a.filename.empty()) {
                    classifyFilenameAsset(a);
                }
                if (!a.filename.empty() && !a.url.empty()) {
                    rel.assets.push_back(std::move(a));
                }
            }

            outRelease = std::move(rel);
            return true;
        } catch (const std::exception& ex) {
            outError = std::string("Failed parsing release_manifest.json: ") + ex.what();
            return false;
        }
    }

    bool ParseGitHubReleasesJson(const std::string& jsonText,
                                 ReleaseCatalog& outCatalog,
                                 std::string& outError) {
        try {
            const nlohmann::json root = nlohmann::json::parse(jsonText);

            // Auto-detect our static release_manifest.json format as well.
            if (root.is_object() && root.contains("schemaVersion") && root.contains("assets")) {
                ReleaseInfo single;
                if (!ParseReleaseManifestJson(jsonText, single, outError)) return false;
                outCatalog.releases.clear();
                outCatalog.releases.push_back(std::move(single));
                return true;
            }

            nlohmann::json arr = nlohmann::json::array();
            if (root.is_array()) {
                arr = root;
            } else if (root.is_object() && root.contains("tag_name")) {
                arr.push_back(root);
            } else {
                outError = "Unrecognized release catalog JSON format.";
                return false;
            }

            ReleaseCatalog cat;
            for (const auto& item : arr) {
                if (!item.is_object()) continue;
                if (item.value("draft", false)) continue;

                ReleaseInfo rel;
                rel.tag = item.value("tag_name", "");
                if (rel.tag.empty()) continue;
                rel.version = (!rel.tag.empty() && (rel.tag[0] == 'v' || rel.tag[0] == 'V'))
                    ? rel.tag.substr(1) : rel.tag;
                rel.prerelease  = item.value("prerelease", false) ||
                                  (rel.version.find('-') != std::string::npos);
                rel.channel     = rel.prerelease ? "prerelease" : "stable";
                rel.publishedAt = item.value("published_at", "");

                if (item.contains("assets") && item["assets"].is_array()) {
                    for (const auto& ja : item["assets"]) {
                        if (!ja.is_object()) continue;
                        const std::string name = ja.value("name", "");
                        const std::string dl   = ja.value("browser_download_url", "");
                        if (name.empty() || dl.empty()) continue;

                        if (name == "SHA256SUMS.txt") {
                            rel.sha256SumsUrl = dl;
                            continue;
                        }
                        ReleaseAsset asset;
                        asset.filename  = name;
                        asset.url       = dl;
                        asset.sizeBytes = ja.value("size", static_cast<std::uint64_t>(0));
                        classifyFilenameAsset(asset);
                        if (asset.kind != ReleaseAssetKind::Unknown) {
                            rel.assets.push_back(std::move(asset));
                        }
                    }
                }
                if (!rel.assets.empty()) {
                    cat.releases.push_back(std::move(rel));
                }
            }

            std::sort(cat.releases.begin(), cat.releases.end(),
                      [](const ReleaseInfo& a, const ReleaseInfo& b) {
                          const SemVer sa = ParseSemVer(a.version);
                          const SemVer sb = ParseSemVer(b.version);
                          if (sa.valid && sb.valid) return CompareSemVer(sa, sb) > 0;
                          return a.version > b.version;
                      });

            outCatalog = std::move(cat);
            return true;
        } catch (const std::exception& ex) {
            outError = std::string("Failed parsing releases JSON: ") + ex.what();
            return false;
        }
    }

    std::map<std::string, std::string> ParseSha256SumsText(const std::string& sumsText) {
        std::map<std::string, std::string> out;
        std::istringstream iss(sumsText);
        std::string line;
        while (std::getline(iss, line)) {
            line = trimCopy(line);
            if (line.empty() || line[0] == '#') continue;
            const std::size_t sp = line.find_first_of(" \t");
            if (sp == std::string::npos) continue;
            const std::string hex = toLowerCopy(line.substr(0, sp));
            if (hex.size() != 64) continue;
            std::string fn = trimCopy(line.substr(sp + 1));
            if (!fn.empty() && fn[0] == '*') fn.erase(0, 1);
            if (!fn.empty()) {
                out[fn] = hex;
            }
        }
        return out;
    }

    void ApplySha256Sums(ReleaseInfo& release, const std::string& sumsText) {
        const auto sums = ParseSha256SumsText(sumsText);
        for (auto& asset : release.assets) {
            const auto it = sums.find(asset.filename);
            if (it != sums.end()) {
                asset.sha256 = it->second;
            }
        }
    }

    bool LoadLocalReleaseDirectory(const fs::path& dir,
                                   ReleaseCatalog& outCatalog,
                                   std::string& outError) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) {
            outError = "Local release folder does not exist: " + dir.string();
            return false;
        }
        const fs::path manifestPath = dir / "release_manifest.json";
        if (!fs::is_regular_file(manifestPath, ec)) {
            outError = "Local release folder is missing release_manifest.json: " + dir.string();
            return false;
        }
        std::ifstream in(manifestPath);
        if (!in.is_open()) {
            outError = "Could not open " + manifestPath.string();
            return false;
        }
        std::ostringstream oss;
        oss << in.rdbuf();

        ReleaseInfo rel;
        if (!ParseReleaseManifestJson(oss.str(), rel, outError)) {
            return false;
        }

        const fs::path sumsPath = dir / "SHA256SUMS.txt";
        if (fs::is_regular_file(sumsPath, ec)) {
            std::ifstream sin(sumsPath);
            if (sin.is_open()) {
                std::ostringstream soss;
                soss << sin.rdbuf();
                ApplySha256Sums(rel, soss.str());
            }
        }

        // Rewrite asset URLs to local archive files when present beside release_manifest.json.
        for (auto& asset : rel.assets) {
            const fs::path localFile = dir / asset.filename;
            if (fs::is_regular_file(localFile, ec)) {
                const fs::path canon = fs::weakly_canonical(localFile, ec);
                asset.url = (ec ? localFile : canon).string();
            }
        }

        outCatalog.releases.clear();
        outCatalog.releases.push_back(std::move(rel));
        return true;
    }

    const ReleaseAsset* FindReleaseAsset(const ReleaseInfo& release,
                                         ReleaseAssetKind kind,
                                         const std::string& platform,
                                         const std::string& sampleId) {
        const std::string wantSample = toLowerCopy(sampleId);
        for (const auto& a : release.assets) {
            if (a.kind != kind) continue;
            if (kind == ReleaseAssetKind::Sample) {
                if (wantSample.empty() || toLowerCopy(a.sampleId) == wantSample) {
                    return &a;
                }
            } else {
                if (a.platform == platform) {
                    return &a;
                }
            }
        }
        return nullptr;
    }

    fs::path DefaultManagedInstallsDirectory() {
#ifdef _WIN32
        if (const char* localApp = std::getenv("LOCALAPPDATA"); localApp && *localApp) {
            return fs::path(localApp) / "CatSplatHub" / "Installs";
        }
        if (const char* userProfile = std::getenv("USERPROFILE"); userProfile && *userProfile) {
            return fs::path(userProfile) / "AppData" / "Local" / "CatSplatHub" / "Installs";
        }
#else
        if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
            return fs::path(xdg) / "CatSplatHub" / "installs";
        }
        if (const char* home = std::getenv("HOME"); home && *home) {
            return fs::path(home) / ".local" / "share" / "CatSplatHub" / "installs";
        }
#endif
        return fs::current_path() / "Installs";
    }

    fs::path DefaultSampleCacheDirectory() {
#ifdef _WIN32
        if (const char* localApp = std::getenv("LOCALAPPDATA"); localApp && *localApp) {
            return fs::path(localApp) / "CatSplatHub" / "Samples";
        }
        if (const char* userProfile = std::getenv("USERPROFILE"); userProfile && *userProfile) {
            return fs::path(userProfile) / "AppData" / "Local" / "CatSplatHub" / "Samples";
        }
#else
        if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
            return fs::path(xdg) / "CatSplatHub" / "samples";
        }
        if (const char* home = std::getenv("HOME"); home && *home) {
            return fs::path(home) / ".local" / "share" / "CatSplatHub" / "samples";
        }
#endif
        return fs::current_path() / "Samples";
    }

    fs::path SampleCacheArchivePath(const fs::path& sampleCacheDir, const std::string& filename) {
        std::string safe = fs::path(filename).filename().string();
        std::string cleaned;
        cleaned.reserve(safe.size());
        for (unsigned char c : safe) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.') {
                cleaned.push_back(static_cast<char>(c));
            } else {
                cleaned.push_back('_');
            }
        }
        while (!cleaned.empty() && cleaned.front() == '.') cleaned.erase(0, 1);
        if (cleaned.empty()) cleaned = "sample.zip";
        return sampleCacheDir / cleaned;
    }

    bool FindCachedSampleArchive(const fs::path& sampleCacheDir,
                                 const std::string& filename,
                                 const std::string& expectedSha256,
                                 fs::path& outArchivePath) {
        if (sampleCacheDir.empty() || filename.empty()) return false;
        std::error_code ec;
        const fs::path candidate = SampleCacheArchivePath(sampleCacheDir, filename);
        if (!fs::is_regular_file(candidate, ec)) return false;
        const auto sz = fs::file_size(candidate, ec);
        if (ec || sz == 0) return false;

        if (!expectedSha256.empty()) {
            std::string actualHex, hashErr;
            if (!Sha256FileHex(candidate, actualHex, hashErr)) return false;
            if (toLowerCopy(actualHex) != toLowerCopy(expectedSha256)) return false;
        }

        const fs::path canon = fs::weakly_canonical(candidate, ec);
        outArchivePath = ec ? candidate : canon;
        return true;
    }

    bool StoreSampleArchiveInCache(const fs::path& sourceArchivePath,
                                   const fs::path& sampleCacheDir,
                                   const std::string& filename,
                                   fs::path& outCachedPath,
                                   std::string& outError) {
        std::error_code ec;
        if (sourceArchivePath.empty() || !fs::is_regular_file(sourceArchivePath, ec)) {
            outError = "Source sample archive does not exist: " + sourceArchivePath.string();
            return false;
        }
        if (sampleCacheDir.empty()) {
            outError = "Sample cache directory is empty.";
            return false;
        }
        fs::create_directories(sampleCacheDir, ec);
        if (ec) {
            outError = "Could not create sample cache directory: " + sampleCacheDir.string();
            return false;
        }

        const std::string targetName = filename.empty() ? sourceArchivePath.filename().string() : filename;
        const fs::path dstPath = SampleCacheArchivePath(sampleCacheDir, targetName);

        if (fs::exists(dstPath, ec) && fs::equivalent(sourceArchivePath, dstPath, ec)) {
            const fs::path canon = fs::weakly_canonical(dstPath, ec);
            outCachedPath = ec ? dstPath : canon;
            return true;
        }

        const fs::path tmpPath = dstPath.string() + ".tmp";
        fs::remove(tmpPath, ec);
        ec.clear();
        fs::copy_file(sourceArchivePath, tmpPath, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            outError = "Failed copying sample archive into cache: " + dstPath.string();
            return false;
        }
        fs::remove(dstPath, ec);
        ec.clear();
        fs::rename(tmpPath, dstPath, ec);
        if (ec) {
            fs::remove(tmpPath, ec);
            outError = "Failed finalizing cached sample archive: " + dstPath.string();
            return false;
        }

        const fs::path canon = fs::weakly_canonical(dstPath, ec);
        outCachedPath = ec ? dstPath : canon;
        return true;
    }

    std::vector<CachedSampleInfo> ListCachedSamples(const fs::path& sampleCacheDir) {
        std::vector<CachedSampleInfo> out;
        std::error_code ec;
        if (sampleCacheDir.empty() || !fs::is_directory(sampleCacheDir, ec)) return out;

        for (const auto& entry : fs::directory_iterator(sampleCacheDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const fs::path p = entry.path();
            const std::string ext = toLowerCopy(p.extension().string());
            if (ext != ".zip") continue;

            const std::uint64_t sz = fs::file_size(p, ec);
            if (ec || sz == 0) continue;

            CachedSampleInfo info;
            info.filename    = p.filename().string();
            const fs::path canon = fs::weakly_canonical(p, ec);
            info.archivePath = (ec ? p : canon).string();
            info.sizeBytes   = sz;

            std::string hashErr;
            (void)Sha256FileHex(p, info.sha256, hashErr);

            // Parse CatSplatSample-<Name>-<Version>.zip when present
            if (startsWith(info.filename, "CatSplatSample-") && endsWith(info.filename, ".zip")) {
                const std::string inner = info.filename.substr(
                    std::strlen("CatSplatSample-"),
                    info.filename.size() - std::strlen("CatSplatSample-") - 4);
                const std::size_t dash = inner.find('-');
                if (dash != std::string::npos) {
                    const std::string slug = inner.substr(0, dash);
                    info.id      = toLowerCopy(slug);
                    info.version = inner.substr(dash + 1);
                    info.name    = "Cat Splat Sample: " + slug;
                } else {
                    info.id   = toLowerCopy(inner);
                    info.name = "Cat Splat Sample: " + inner;
                }
            } else {
                const std::string stem = p.stem().string();
                info.id   = toLowerCopy(stem);
                info.name = stem;
            }
            out.push_back(std::move(info));
        }

        std::sort(out.begin(), out.end(), [](const CachedSampleInfo& a, const CachedSampleInfo& b) {
            if (a.id != b.id) return a.id < b.id;
            const SemVer sa = ParseSemVer(a.version);
            const SemVer sb = ParseSemVer(b.version);
            if (sa.valid && sb.valid) return CompareSemVer(sa, sb) > 0;
            return a.filename > b.filename;
        });
        return out;
    }

    bool InstallStagedEngineDirectory(const fs::path& stagedDir,
                                      const fs::path& managedInstallsRoot,
                                      const std::string& version,
                                      HubModel& model,
                                      std::string& outInstallId,
                                      std::string& outError) {
        std::error_code ec;
        if (stagedDir.empty() || !fs::is_directory(stagedDir, ec)) {
            outError = "Staged Engine directory does not exist: " + stagedDir.string();
            return false;
        }
        if (!isValidFolderSegment(version)) {
            outError = "Invalid version folder name: '" + version + "'";
            return false;
        }

#ifdef _WIN32
        constexpr const char* kEditorBin = "Editor.exe";
#else
        constexpr const char* kEditorBin = "Editor";
#endif
        const fs::path payloadRoot = unwrapSingleSubdirIfNeeded(stagedDir, kEditorBin);
        if (!fs::is_regular_file(payloadRoot / kEditorBin, ec)) {
            outError = std::string("Extracted archive does not contain ") + kEditorBin + ".";
            return false;
        }

        fs::create_directories(managedInstallsRoot, ec);
        if (ec) {
            outError = "Could not create managed installs directory: " + managedInstallsRoot.string();
            return false;
        }

        const fs::path destDir = managedInstallsRoot / version;
        const fs::path tempDir = managedInstallsRoot / (version + ".installing");
        fs::remove_all(tempDir, ec);
        ec.clear();

        fs::create_directories(tempDir, ec);
        if (ec) {
            outError = "Could not create temporary install staging directory: " + tempDir.string();
            return false;
        }
        fs::copy(payloadRoot, tempDir,
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) {
            fs::remove_all(tempDir, ec);
            outError = "Failed copying Engine files into install directory.";
            return false;
        }

        if (fs::exists(destDir, ec)) {
            fs::remove_all(destDir, ec);
            if (ec) {
                fs::remove_all(tempDir, ec);
                outError = "Could not replace existing install at " + destDir.string() +
                           " (close any running Editor/Player first).";
                return false;
            }
        }
        fs::rename(tempDir, destDir, ec);
        if (ec) {
            fs::remove_all(tempDir, ec);
            outError = "Failed finalizing Engine install at " + destDir.string();
            return false;
        }

        return model.AddManagedInstall(destDir, outInstallId, outError);
    }

    bool UninstallManagedInstall(HubModel& model,
                                 const std::string& installId,
                                 std::string& outError) {
        const EngineInstall* inst = model.FindInstall(installId);
        if (!inst) {
            outError = "Unknown engine install id: " + installId;
            return false;
        }
        if (!inst->managedByHub) {
            outError = "Refusing to delete a non-Hub-managed local engine build from disk. "
                       "Use Remove to unregister it instead.";
            return false;
        }
        const fs::path dir(inst->binDir);
        std::error_code ec;
        if (fs::exists(dir, ec)) {
            fs::remove_all(dir, ec);
            if (ec) {
                outError = "Failed deleting install folder '" + dir.string() +
                           "' (make sure Editor/Player is closed).";
                return false;
            }
        }
        model.RemoveInstall(installId);
        return true;
    }

    bool ImportSampleProjectDirectory(const fs::path& stagedSampleDir,
                                      const fs::path& parentProjectsDir,
                                      const std::string& projectName,
                                      const std::string& installId,
                                      HubModel& model,
                                      std::string& outError,
                                      const std::string& renderBackend) {
        std::error_code ec;
        if (stagedSampleDir.empty() || !fs::is_directory(stagedSampleDir, ec)) {
            outError = "Staged sample directory does not exist: " + stagedSampleDir.string();
            return false;
        }
        if (!isValidFolderSegment(projectName)) {
            outError = "Invalid project name: '" + projectName + "'";
            return false;
        }

        const fs::path payloadRoot = unwrapSingleSubdirIfNeeded(stagedSampleDir, "Exported");
        if (!fs::is_directory(payloadRoot / "Exported", ec)) {
            outError = "Sample archive is missing Exported/ directory.";
            return false;
        }

        const fs::path projDir = parentProjectsDir / projectName;
        if (fs::exists(projDir, ec) && !fs::is_empty(projDir, ec)) {
            outError = "Target project folder already exists and is not empty: " + projDir.string();
            return false;
        }

        fs::create_directories(projDir, ec);
        if (ec) {
            outError = "Could not create project folder: " + projDir.string();
            return false;
        }

        fs::copy(payloadRoot, projDir,
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) {
            outError = "Failed copying sample files into " + projDir.string();
            return false;
        }

        std::string sampleDisplayName = "Sample Project";
        const fs::path sampleManifest = projDir / "sample_manifest.json";
        if (fs::is_regular_file(sampleManifest, ec)) {
            std::ifstream in(sampleManifest);
            if (in.is_open()) {
                try {
                    const nlohmann::json sj = nlohmann::json::parse(in);
                    if (sj.is_object()) {
                        const std::string n = sj.value("name", "");
                        if (!n.empty()) sampleDisplayName = n;
                    }
                } catch (...) {}
            }
        }

        if (!model.AddExistingProject(projDir, outError)) {
            return false;
        }

        // Newly added project sits at index 0. Stamp template label, apply user's
        // chosen renderer ("Vulkan" or "OpenGL") when provided, and bind to the
        // requested Engine Install (generating .sln / .csproj / CatSplat.SDK.props).
        if (!model.projects().empty()) {
            model.projects()[0].name         = projectName;
            model.projects()[0].templateName = sampleDisplayName;
            if (!renderBackend.empty()) {
                model.projects()[0].renderBackend    = renderBackend;
                model.projects()[0].enableRayTracing = (renderBackend == "Vulkan");
                if (!model.SyncProjectSettingsToDisk(0, outError)) {
                    return false;
                }
            }
            if (!model.SetProjectInstall(0, installId, outError)) {
                return false;
            }
        }
        return true;
    }

    DotnetSdkStatus ParseDotnetListSdks(const std::string& outputText) {
        DotnetSdkStatus st;
        st.rawOutput = outputText;

        SemVer best;
        std::istringstream iss(outputText);
        std::string line;
        while (std::getline(iss, line)) {
            line = trimCopy(line);
            if (line.empty()) continue;
            const std::size_t sp = line.find_first_of(" \t[");
            const std::string verStr = (sp == std::string::npos) ? line : line.substr(0, sp);
            const SemVer sv = ParseSemVer(verStr);
            if (!sv.valid) continue;
            st.found = true;
            if (sv.major >= 10) st.hasNet10 = true;
            if (!best.valid || CompareSemVer(sv, best) > 0) {
                best = sv;
                st.highestVersion = verStr;
            }
        }
        return st;
    }

    namespace {

        std::string normalizeWindowsBatchPath(const fs::path& p) {
            std::string s = p.string();
            std::replace(s.begin(), s.end(), '/', '\\');
            while (s.size() > 1 && s.back() == '\\') {
                // Keep drive root backslash such as "C:\".
                if (s.size() == 3 && s[1] == ':') break;
                s.pop_back();
            }
            std::string escaped;
            escaped.reserve(s.size());
            for (char c : s) {
                if (c == '%') escaped += "%%";
                else escaped.push_back(c);
            }
            return escaped;
        }

        std::string escapePosixSingleQuoted(const std::string& raw) {
            std::string out;
            out.reserve(raw.size() + 8);
            out.push_back('\'');
            for (char c : raw) {
                if (c == '\'') {
                    out += "'\\''";
                } else {
                    out.push_back(c);
                }
            }
            out.push_back('\'');
            return out;
        }

    } // namespace

    fs::path ResolveHubSelfUpdateCleanupDir(const fs::path& stagedHubDir) {
        if (stagedHubDir.empty()) return {};
        // Strip trailing path separators so filename() returns "extracted" rather than "".
        fs::path clean = stagedHubDir;
        while (clean.has_parent_path() && clean.filename().empty()) {
            clean = clean.parent_path();
        }
        if (clean.filename() == "extracted" && clean.has_parent_path()) {
            const fs::path parent = clean.parent_path();
            if (startsWith(parent.filename().string(), "CatSplatHub_selfupdate_")) {
                return parent;
            }
        }
        return clean;
    }

    std::string BuildWindowsSelfUpdateScript(const HubSelfUpdatePlan& plan) {
        const std::string payload  = normalizeWindowsBatchPath(plan.payloadDir);
        const std::string target   = normalizeWindowsBatchPath(plan.targetHubDir);
        const std::string relaunch = plan.relaunchExePath.empty()
            ? std::string{} : normalizeWindowsBatchPath(plan.relaunchExePath);
        const std::string cleanup  = plan.cleanupDir.empty()
            ? std::string{} : normalizeWindowsBatchPath(plan.cleanupDir);
        const std::string logPath  = plan.logFilePath.empty()
            ? std::string{} : normalizeWindowsBatchPath(plan.logFilePath);

        // Flat labels (no parenthesized `if (...)` blocks) avoid delayed-expansion
        // hazards and paths containing `)` or `!`. Always emit strict CRLF (`\r\n`)
        // and write the file in binary mode so MSVC CRT does not double CRs to `\r\r\n`.
        std::ostringstream oss;
        oss << "@echo off\r\n"
            << "setlocal\r\n";

        if (plan.waitPid != 0) {
            const std::string pidStr = std::to_string(plan.waitPid);
            oss << "set /a WAIT_TRIES=0\r\n"
                << ":waitloop\r\n"
                << "tasklist /FI \"PID eq " << pidStr << "\" /FO CSV /NH 2>nul | find \",\"\"" << pidStr << "\"\",\" >nul\r\n"
                << "if errorlevel 1 goto docopy\r\n"
                << "set /a WAIT_TRIES+=1\r\n"
                << "if %WAIT_TRIES% GEQ 60 goto docopy\r\n"
                << "ping -n 2 127.0.0.1 >nul\r\n"
                << "goto waitloop\r\n";
        }

        oss << ":docopy\r\n"
            << "set /a COPY_TRIES=0\r\n"
            << ":copyloop\r\n"
            << "xcopy /E /Y /I /R /Q \"" << payload << "\" \"" << target << "\" >nul 2>&1\r\n"
            << "if not errorlevel 1 goto copydone\r\n"
            << "set /a COPY_TRIES+=1\r\n"
            << "if %COPY_TRIES% GEQ 20 goto copyfail\r\n"
            << "ping -n 2 127.0.0.1 >nul\r\n"
            << "goto copyloop\r\n"
            << ":copydone\r\n";

        if (!relaunch.empty()) {
            oss << "start \"\" /D \"" << target << "\" \"" << relaunch << "\"\r\n";
        }
        if (!cleanup.empty()) {
            oss << "rmdir /S /Q \"" << cleanup << "\" 2>nul\r\n";
        }
        oss << "(goto) 2>nul & del /F /Q \"%~f0\" 2>nul\r\n"
            << ":copyfail\r\n";
        if (!logPath.empty()) {
            oss << "echo Cat Splat Hub self-update failed to overwrite \"" << target << "\" after 20 attempts.> \"" << logPath << "\"\r\n"
                << "xcopy /E /Y /I /R \"" << payload << "\" \"" << target << "\" >> \"" << logPath << "\" 2>&1\r\n";
        }
        oss << "(goto) 2>nul & del /F /Q \"%~f0\" 2>nul\r\n";
        return oss.str();
    }

    std::string BuildPosixSelfUpdateScript(const HubSelfUpdatePlan& plan) {
        std::string payloadRaw = plan.payloadDir.string();
        while (payloadRaw.size() > 1 && payloadRaw.back() == '/') payloadRaw.pop_back();
        std::string targetRaw = plan.targetHubDir.string();
        while (targetRaw.size() > 1 && targetRaw.back() == '/') targetRaw.pop_back();

        const std::string payloadQ  = escapePosixSingleQuoted(payloadRaw + "/.");
        const std::string targetQ   = escapePosixSingleQuoted(targetRaw);
        const std::string targetDirQ = escapePosixSingleQuoted(targetRaw + "/");
        const std::string relaunchQ = plan.relaunchExePath.empty()
            ? std::string{} : escapePosixSingleQuoted(plan.relaunchExePath.string());
        const std::string cleanupQ  = plan.cleanupDir.empty()
            ? std::string{} : escapePosixSingleQuoted(plan.cleanupDir.string());
        const std::string logQ      = plan.logFilePath.empty()
            ? std::string{} : escapePosixSingleQuoted(plan.logFilePath.string());

        std::ostringstream oss;
        oss << "#!/bin/sh\n";
        if (plan.waitPid != 0) {
            oss << "WAIT_TRIES=0\n"
                << "while kill -0 " << plan.waitPid << " 2>/dev/null; do\n"
                << "  WAIT_TRIES=$((WAIT_TRIES + 1))\n"
                << "  if [ \"$WAIT_TRIES\" -ge 100 ]; then break; fi\n"
                << "  sleep 0.3\n"
                << "done\n";
        }
        oss << "COPY_OK=0\n"
            << "COPY_TRIES=0\n"
            << "while [ \"$COPY_TRIES\" -lt 20 ]; do\n"
            << "  if cp -a " << payloadQ << " " << targetDirQ << " 2>/dev/null; then\n"
            << "    COPY_OK=1\n"
            << "    break\n"
            << "  fi\n"
            << "  COPY_TRIES=$((COPY_TRIES + 1))\n"
            << "  sleep 0.5\n"
            << "done\n"
            << "if [ \"$COPY_OK\" -eq 1 ]; then\n";
        if (!relaunchQ.empty()) {
            oss << "  chmod +x " << relaunchQ << " 2>/dev/null || true\n"
                << "  (cd " << targetQ << " && nohup " << relaunchQ << " >/dev/null 2>&1 &)\n";
        }
        if (!cleanupQ.empty()) {
            oss << "  rm -rf " << cleanupQ << "\n";
        }
        oss << "else\n";
        if (!logQ.empty()) {
            oss << "  printf 'Cat Splat Hub self-update failed to overwrite %s\\n' " << targetQ << " > " << logQ << "\n";
        } else {
            oss << "  :\n";
        }
        oss << "fi\n"
            << "rm -f \"$0\"\n";
        return oss.str();
    }

} // namespace hub
