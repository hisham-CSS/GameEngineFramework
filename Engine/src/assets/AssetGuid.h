#pragma once
// Persistent 128-bit Asset GUID value type.
//
// Stored inside .import sidecars so scenes, prefabs, and .pak archives can
// reference assets by stable identity across file moves and renames.

#include "../core/Core.h"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <random>
#include <string>

namespace MyCoreEngine {

    struct AssetGuid {
        uint64_t hi = 0;
        uint64_t lo = 0;

        constexpr bool IsValid() const { return hi != 0 || lo != 0; }
        constexpr bool operator==(const AssetGuid& o) const { return hi == o.hi && lo == o.lo; }
        constexpr bool operator!=(const AssetGuid& o) const { return !(*this == o); }
        constexpr bool operator<(const AssetGuid& o) const {
            return (hi != o.hi) ? (hi < o.hi) : (lo < o.lo);
        }

        // Standard lowercase 36-char UUID string: 8-4-4-4-12 hex.
        std::string ToString() const {
            char buf[37];
            std::snprintf(buf, sizeof(buf),
                          "%08x-%04x-%04x-%04x-%012llx",
                          static_cast<unsigned>((hi >> 32) & 0xFFFFFFFFu),
                          static_cast<unsigned>((hi >> 16) & 0xFFFFu),
                          static_cast<unsigned>(hi & 0xFFFFu),
                          static_cast<unsigned>((lo >> 48) & 0xFFFFu),
                          static_cast<unsigned long long>(lo & 0x0000FFFFFFFFFFFFull));
            return std::string(buf);
        }

        static bool Parse(const std::string& text, AssetGuid& out) {
            uint64_t h = 0, l = 0;
            int nibbles = 0;
            for (char c : text) {
                if (c == '-') continue;
                int v = -1;
                if (c >= '0' && c <= '9')      v = c - '0';
                else if (c >= 'a' && c <= 'f') v = 10 + (c - 'a');
                else if (c >= 'A' && c <= 'F') v = 10 + (c - 'A');
                else return false;

                if (nibbles < 16) {
                    h = (h << 4) | static_cast<uint64_t>(v);
                } else if (nibbles < 32) {
                    l = (l << 4) | static_cast<uint64_t>(v);
                } else {
                    return false;
                }
                ++nibbles;
            }
            if (nibbles != 32) return false;
            out.hi = h;
            out.lo = l;
            return out.IsValid();
        }

        // RFC 4122 v4 random GUID.
        static AssetGuid Generate() {
            static thread_local std::mt19937_64 rng([] {
                std::random_device rd;
                return (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
            }());
            AssetGuid g;
            g.hi = rng();
            g.lo = rng();
            // Set version 4 and RFC 4122 variant bits.
            g.hi = (g.hi & 0xFFFFFFFFFFFF0FFFull) | 0x0000000000004000ull;
            g.lo = (g.lo & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;
            if (!g.IsValid()) g.lo = 1;
            return g;
        }

        // Deterministic 128-bit FNV-1a-derived GUID from a canonical string
        // (useful for cooked/virtual assets without a disk sidecar).
        static AssetGuid FromDeterministicSeed(const std::string& seed) {
            auto fnv64 = [](const std::string& s, uint64_t basis) {
                uint64_t h = basis;
                for (unsigned char c : s) {
                    h ^= c;
                    h *= 1099511628211ull;
                }
                return h;
            };
            AssetGuid g;
            g.hi = fnv64(seed, 14695981039346656037ull);
            g.lo = fnv64(seed + "#cse-guid", 14695981039346656037ull ^ 0x9E3779B97F4A7C15ull);
            if (!g.IsValid()) g.lo = 1;
            return g;
        }
    };

} // namespace MyCoreEngine

namespace std {
    template <>
    struct hash<MyCoreEngine::AssetGuid> {
        std::size_t operator()(const MyCoreEngine::AssetGuid& g) const noexcept {
            return static_cast<std::size_t>(g.hi ^ (g.lo * 0x9E3779B97F4A7C15ull));
        }
    };
} // namespace std
