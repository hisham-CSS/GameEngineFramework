#!/usr/bin/env python3
"""Redistributable binary and sample packager for Cat Splat Hub & Engine.

Implements ADR-027 / ROADMAP EV2.19. Standard library only (Python 3.10+),
works on both Windows and Linux, and builds four release artefacts:

  1. CatSplatEngine-<version>-<platform>.{zip,tar.gz}
     Title-free Editor, Player, PlayerDebug (if built), AssetCooker, Engine +
     runtime shared libraries, Scripting/ (CatSplat.SDK + Roslyn Generators),
     licence-clean starter Exported/ (honouring Player/unshipped_assets.txt
     and excluding Games/UntitledFighter), and engine_manifest.json.
  2. CatSplatHub-<version>-<platform>.{zip,tar.gz}
     Lightweight Launcher executable, minimal UI runtime libraries (GLFW/GLAD/
     ImGui only -- never Engine.dll / libEngine.so / Assimp / Slang / PhysX),
     bundled Roboto font for cross-platform fallback, and hub_version.json.
  3. CatSplatSample-Platformer-<version>.zip
     Standalone, source-free 3D Platformer project archive (project.json,
     scene.json, C# scripts, models, HDRI, credits, sample_manifest.json)
     with zero engine shaders or unlicensed assets (engine-install asset
     fallback provides shaders/fonts at runtime).
  4. release_manifest.json + SHA256SUMS.txt
     Machine-readable catalog consumed by Cat Splat Hub's updater (EV2.20).

Usage:
  python scripts/package_dist.py engine   --bin-dir DIR --out-dir DIR --version 2.0.0 --platform win-x64 [options]
  python scripts/package_dist.py hub      --bin-dir DIR --out-dir DIR --version 2.0.0 --platform win-x64 [options]
  python scripts/package_dist.py sample   --out-dir DIR --version 2.0.0 [options]
  python scripts/package_dist.py manifest --dist-dir DIR --version 2.0.0 [options]
  python scripts/package_dist.py all      --bin-dir DIR --out-dir DIR --version 2.0.0 --platform win-x64 [options]
  python scripts/package_dist.py --self-test
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import posixpath
import re
import stat
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from datetime import datetime, timezone
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_REPO_SLUG = "hisham-CSS/GameEngineFramework"
SUPPORTED_PLATFORMS = ("win-x64", "linux-x64")

REQUIRED_SDK_FILES = (
    "CatSplat.SDK.dll",
    "CatSplat.SDK.runtimeconfig.json",
    "CatSplat.SDK.deps.json",
    "CatSplat.Generators.dll",
)
OPTIONAL_SDK_FILES = (
    "CatSplat.SDK.xml",
)

EXCLUDED_ENGINE_EXTENSIONS = frozenset({
    ".pdb", ".lib", ".exp", ".ilk", ".ini", ".a", ".cmake", ".log",
})
EXCLUDED_EXPORT_EXTENSIONS = frozenset({
    ".import",
})
EXCLUDED_EXPORT_FILENAMES = frozenset({
    "build.json", ".csebuild",
})
EXCLUDED_TITLE_TOP_DIRS = frozenset({
    "untitledfighter", "characters",
})
# Platformer demo files belong exclusively in CatSplatSample-Platformer-<ver>.zip
# so default Engine installs always start with a clean blank starter scene on both
# Vulkan and OpenGL.
ENGINE_SAMPLE_ONLY_ASSETS = frozenset({
    "scene.json",
    "model/platformer_hero.gltf",
    "model/platformer_enemy.gltf",
    "scripts/platformerherocontroller.cs",
    "scripts/platformerenemyai.cs",
    "scripts/starcrystalspin.cs",
})
HUB_ALLOWED_LIB_PREFIXES = (
    "glfw3", "libglfw", "glad", "libglad", "imgui", "libimgui",
)
HUB_FORBIDDEN_SUBSTRINGS = (
    "engine", "editor", "player", "assetcooker", "assimp", "slang",
    "physx", "jolt", "wasmtime", "lua", "draco", "meshoptimizer",
)


class PackageError(Exception):
    """Raised when packaging inputs or archive verification fail."""


def _utc_now_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _detect_git_short_sha() -> str:
    try:
        out = subprocess.check_output(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=str(REPO_ROOT),
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        if out:
            return out
    except Exception:
        pass
    return "unknown"


def _norm_rel(path_str: str) -> str:
    s = path_str.replace("\\", "/").strip()
    while s.startswith("./"):
        s = s[2:]
    if s.lower().startswith("exported/"):
        s = s[len("exported/"):]
    return s.strip("/")


def load_unshipped_assets(unshipped_file: Path) -> Set[str]:
    if not unshipped_file.is_file():
        raise PackageError(f"Unshipped assets list not found: {unshipped_file}")
    entries: Set[str] = set()
    for raw_line in unshipped_file.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        entries.add(_norm_rel(line).lower())
    return entries


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _archive_ext(platform: str) -> str:
    if platform == "win-x64":
        return "zip"
    if platform == "linux-x64":
        return "tar.gz"
    raise PackageError(f"Unsupported platform: {platform} (expected one of {SUPPORTED_PLATFORMS})")


def _is_shared_lib(name: str, platform: str) -> bool:
    low = name.lower()
    if platform == "win-x64":
        return low.endswith(".dll")
    return low.endswith(".so") or ".so." in low


def _is_legacy_lua_lib(name: str) -> bool:
    low = name.lower()
    return low.startswith("lua") or low.startswith("liblua")


def _is_hub_runtime_lib(name: str, platform: str) -> bool:
    if not _is_shared_lib(name, platform):
        return False
    low = name.lower()
    return any(low.startswith(prefix) for prefix in HUB_ALLOWED_LIB_PREFIXES)


def _is_executable_member(member: str, platform: str) -> bool:
    if platform != "linux-x64":
        return False
    if "/" not in member:
        if member in ("Editor", "Player", "PlayerDebug", "AssetCooker", "Launcher"):
            return True
        if _is_shared_lib(member, platform):
            return True
    return member.endswith(".sh")


def _write_archive(
    out_path: Path,
    platform: str,
    file_entries: Dict[str, Path],
    bytes_entries: Dict[str, bytes],
) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    all_keys = sorted(set(file_entries.keys()) | set(bytes_entries.keys()))

    if out_path.name.endswith(".zip"):
        with zipfile.ZipFile(out_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for arcname in all_keys:
                if arcname in bytes_entries:
                    zi = zipfile.ZipInfo(arcname)
                    zi.compress_type = zipfile.ZIP_DEFLATED
                    zi.external_attr = 0o644 << 16
                    zf.writestr(zi, bytes_entries[arcname])
                else:
                    src = file_entries[arcname]
                    zf.write(src, arcname=arcname)
        return

    if out_path.name.endswith(".tar.gz"):
        with tarfile.open(out_path, "w:gz") as tf:
            for arcname in all_keys:
                if arcname in bytes_entries:
                    data = bytes_entries[arcname]
                    ti = tarfile.TarInfo(name=arcname)
                    ti.size = len(data)
                    ti.mode = 0o755 if _is_executable_member(arcname, platform) else 0o644
                    ti.uid = 0
                    ti.gid = 0
                    ti.uname = ""
                    ti.gname = ""
                    tf.addfile(ti, io.BytesIO(data))
                else:
                    src = file_entries[arcname]
                    if src.is_symlink():
                        link_target = os.readlink(src)
                        if not os.path.isabs(link_target):
                            ti = tarfile.TarInfo(name=arcname)
                            ti.type = tarfile.SYMTYPE
                            ti.linkname = link_target
                            ti.mode = 0o777
                            ti.uid = 0
                            ti.gid = 0
                            ti.uname = ""
                            ti.gname = ""
                            tf.addfile(ti)
                            continue
                    data = src.read_bytes()
                    ti = tarfile.TarInfo(name=arcname)
                    ti.size = len(data)
                    ti.mode = 0o755 if _is_executable_member(arcname, platform) else 0o644
                    ti.uid = 0
                    ti.gid = 0
                    ti.uname = ""
                    ti.gname = ""
                    tf.addfile(ti, io.BytesIO(data))
        return

    raise PackageError(f"Unsupported archive suffix for {out_path}")


def _resolve_sdk_files(bin_dir: Path, sdk_dir: Optional[Path]) -> Dict[str, Path]:
    search_dirs: List[Path] = []
    if sdk_dir is not None:
        search_dirs.append(sdk_dir)
    search_dirs.append(bin_dir / "Scripting")
    search_dirs.extend([
        REPO_ROOT / "Scripting" / "CatSplat.SDK" / "bin" / "Release" / "net10.0",
        REPO_ROOT / "Scripting" / "CatSplat.SDK" / "bin" / "Debug" / "net10.0",
        REPO_ROOT / "Scripting" / "CatSplat.Generators" / "bin" / "Release" / "netstandard2.0",
        REPO_ROOT / "Scripting" / "CatSplat.Generators" / "bin" / "Debug" / "netstandard2.0",
    ])

    resolved: Dict[str, Path] = {}
    for fname in REQUIRED_SDK_FILES + OPTIONAL_SDK_FILES:
        for d in search_dirs:
            candidate = d / fname
            if candidate.is_file():
                resolved[fname] = candidate
                break

    missing = [f for f in REQUIRED_SDK_FILES if f not in resolved]
    if missing:
        searched = ", ".join(str(d) for d in search_dirs)
        raise PackageError(
            f"Missing required C# SDK file(s): {', '.join(missing)} (searched: {searched})"
        )
    return resolved


def _is_excluded_export_rel(rel_posix: str, unshipped: Set[str]) -> bool:
    norm = _norm_rel(rel_posix)
    if not norm:
        return True
    low = norm.lower()
    top = low.split("/", 1)[0]
    if top in EXCLUDED_TITLE_TOP_DIRS:
        return True
    fname = low.rsplit("/", 1)[-1]
    if fname in EXCLUDED_EXPORT_FILENAMES:
        return True
    if any(fname.endswith(ext) for ext in EXCLUDED_EXPORT_EXTENSIONS):
        return True
    if low in unshipped:
        return True
    return False


def _blank_starter_scene_json() -> dict:
    return {
        "version": 1,
        "entities": [
            {
                "name": "Ground",
                "model": "Exported/Model/plane.obj",
                "noShadow": True,
                "transform": {
                    "position": [0.0, 0.0, 0.0],
                    "rotation": [0.0, 0.0, 0.0],
                    "scale": [30.0, 1.0, 30.0],
                },
            },
            {
                "name": "Main Camera",
                "transform": {
                    "position": [0.0, 3.0, 10.0],
                    "rotation": [-10.0, 0.0, 0.0],
                    "scale": [1.0, 1.0, 1.0],
                },
                "camera": {
                    "fovDeg": 55.0,
                    "nearClip": 0.1,
                    "farClip": 1000.0,
                    "priority": 0,
                    "enabled": True,
                },
            },
        ],
        "settings": {
            "ao": 1.0,
            "aoMapEnabled": True,
            "iblEnabled": True,
            "iblIntensity": 1.0,
            "instancingEnabled": True,
            "lightColor": [1.0, 1.0, 1.0],
            "lightDir": [0.282, -0.941, 0.188],
            "lightIntensity": 3.0,
            "lodDistanceScale": 1.0,
            "lodEnabled": True,
            "metallic": 0.0,
            "metallicMapEnabled": True,
            "normalMapEnabled": True,
            "pbrEnabled": True,
            "roughness": 0.5,
            "roughnessMapEnabled": True,
        },
    }


def package_engine(
    *,
    bin_dir: Path,
    out_dir: Path,
    version: str,
    platform: str,
    channel: str = "stable",
    commit: str = "unknown",
    assets_dir: Optional[Path] = None,
    sdk_dir: Optional[Path] = None,
    unshipped_file: Optional[Path] = None,
    extra_lib_dirs: Optional[Sequence[Path]] = None,
) -> Path:
    ext = _archive_ext(platform)
    if not bin_dir.is_dir():
        raise PackageError(f"Engine bin directory not found: {bin_dir}")

    unshipped_path = unshipped_file or (REPO_ROOT / "Player" / "unshipped_assets.txt")
    unshipped = load_unshipped_assets(unshipped_path)

    src_assets = assets_dir
    if src_assets is None:
        candidate = REPO_ROOT / "Editor" / "src" / "Exported"
        src_assets = candidate if candidate.is_dir() else (bin_dir / "Exported")
    if not src_assets.is_dir():
        raise PackageError(f"Engine starter Exported/ directory not found: {src_assets}")

    required_bins = (
        ("Editor.exe", "Player.exe", "AssetCooker.exe", "Engine.dll")
        if platform == "win-x64"
        else ("Editor", "Player", "AssetCooker", "libEngine.so")
    )
    optional_bins = ("PlayerDebug.exe",) if platform == "win-x64" else ("PlayerDebug",)
    excluded_bins = frozenset({"launcher.exe", "launcher"})

    file_entries: Dict[str, Path] = {}
    for entry in sorted(bin_dir.iterdir(), key=lambda p: p.name.lower()):
        if entry.is_dir():
            continue
        name = entry.name
        low = name.lower()
        if low in excluded_bins:
            continue
        if any(low.endswith(bad_ext) for bad_ext in EXCLUDED_ENGINE_EXTENSIONS):
            continue
        if _is_legacy_lua_lib(name):
            continue
        if name in required_bins or name in optional_bins or _is_shared_lib(name, platform):
            file_entries[name] = entry

    for lib_dir in extra_lib_dirs or ():
        if not lib_dir.is_dir():
            continue
        for entry in sorted(lib_dir.iterdir(), key=lambda p: p.name.lower()):
            if entry.is_dir():
                continue
            name = entry.name
            low = name.lower()
            if any(low.endswith(bad_ext) for bad_ext in EXCLUDED_ENGINE_EXTENSIONS):
                continue
            if _is_legacy_lua_lib(name):
                continue
            if _is_shared_lib(name, platform) and name not in file_entries:
                file_entries[name] = entry

    for req in required_bins:
        if req not in file_entries:
            raise PackageError(f"Missing required Engine binary in {bin_dir}: {req}")

    sdk_files = _resolve_sdk_files(bin_dir, sdk_dir)
    for fname, fpath in sdk_files.items():
        file_entries[f"Scripting/{fname}"] = fpath

    for root_dir, _dirs, files in os.walk(src_assets):
        for fname in files:
            fpath = Path(root_dir) / fname
            rel = fpath.relative_to(src_assets).as_posix()
            if _is_excluded_export_rel(rel, unshipped):
                continue
            if _norm_rel(rel).lower() in ENGINE_SAMPLE_ONLY_ASSETS:
                continue
            file_entries[f"Exported/{rel}"] = fpath

    has_vulkan = (
        any("slang" in k.lower() for k in file_entries)
        or "Exported/Shaders/rt_scene_v2.slang" in file_entries
    )
    manifest = {
        "schemaVersion": 1,
        "name": f"Cat Splat Engine {version}",
        "version": version,
        "channel": channel,
        "platform": platform,
        "commit": commit,
        "builtAt": _utc_now_iso(),
        "capabilities": {
            "vulkan": has_vulkan,
            "csharp": "Scripting/CatSplat.SDK.dll" in file_entries
                      and "Scripting/CatSplat.Generators.dll" in file_entries,
            "player": ("Player.exe" if platform == "win-x64" else "Player") in file_entries,
            "assetCooker": ("AssetCooker.exe" if platform == "win-x64" else "AssetCooker") in file_entries,
        },
    }
    bytes_entries = {
        "engine_manifest.json": (json.dumps(manifest, indent=2) + "\n").encode("utf-8"),
        "Exported/scene.json": (json.dumps(_blank_starter_scene_json(), indent=2) + "\n").encode("utf-8"),
    }

    out_path = out_dir / f"CatSplatEngine-{version}-{platform}.{ext}"
    _write_archive(out_path, platform, file_entries, bytes_entries)
    validate_engine_archive(out_path, platform, unshipped)
    return out_path


def package_hub(
    *,
    bin_dir: Path,
    out_dir: Path,
    version: str,
    platform: str,
    channel: str = "stable",
    commit: str = "unknown",
    assets_dir: Optional[Path] = None,
    extra_lib_dirs: Optional[Sequence[Path]] = None,
) -> Path:
    ext = _archive_ext(platform)
    if not bin_dir.is_dir():
        raise PackageError(f"Hub bin directory not found: {bin_dir}")

    launcher_name = "Launcher.exe" if platform == "win-x64" else "Launcher"
    launcher_path = bin_dir / launcher_name
    if not launcher_path.is_file():
        raise PackageError(f"Missing Hub executable in {bin_dir}: {launcher_name}")

    file_entries: Dict[str, Path] = {launcher_name: launcher_path}

    for lib_dir in [bin_dir, *(extra_lib_dirs or ())]:
        if not lib_dir.is_dir():
            continue
        for entry in sorted(lib_dir.iterdir(), key=lambda p: p.name.lower()):
            if entry.is_dir():
                continue
            if _is_hub_runtime_lib(entry.name, platform) and entry.name not in file_entries:
                file_entries[entry.name] = entry

    src_assets = assets_dir
    if src_assets is None:
        candidate = REPO_ROOT / "Editor" / "src" / "Exported"
        src_assets = candidate if candidate.is_dir() else (bin_dir / "Exported")

    roboto = src_assets / "Fonts" / "Roboto.ttf"
    roboto_lic = src_assets / "Fonts" / "LICENSE-Roboto.txt"
    if roboto.is_file():
        file_entries["Exported/Fonts/Roboto.ttf"] = roboto
    elif platform == "linux-x64":
        raise PackageError(f"Linux Hub package requires fallback font: {roboto}")
    if roboto_lic.is_file():
        file_entries["Exported/Fonts/LICENSE-Roboto.txt"] = roboto_lic

    hub_meta = {
        "schemaVersion": 1,
        "name": "Cat Splat Hub",
        "version": version,
        "channel": channel,
        "platform": platform,
        "commit": commit,
        "builtAt": _utc_now_iso(),
    }
    bytes_entries = {
        "hub_version.json": (json.dumps(hub_meta, indent=2) + "\n").encode("utf-8"),
    }

    out_path = out_dir / f"CatSplatHub-{version}-{platform}.{ext}"
    _write_archive(out_path, platform, file_entries, bytes_entries)
    validate_hub_archive(out_path, platform)
    return out_path


def _extract_scene_asset_refs(scene_doc: dict) -> Set[str]:
    refs: Set[str] = set()
    env = ((scene_doc.get("settings") or {}).get("environment") or {})
    hdri = env.get("hdriPath")
    if isinstance(hdri, str) and hdri.strip():
        refs.add(_norm_rel(hdri))
    for ent in scene_doc.get("entities", []):
        if not isinstance(ent, dict):
            continue
        model = ent.get("model")
        if isinstance(model, str) and model.strip():
            refs.add(_norm_rel(model))
        script = ent.get("script")
        if isinstance(script, dict):
            sp = script.get("path")
            if isinstance(sp, str) and sp.strip():
                refs.add(_norm_rel(sp))
    return refs


def package_platformer_sample(
    *,
    out_dir: Path,
    version: str,
    assets_dir: Optional[Path] = None,
    unshipped_file: Optional[Path] = None,
    commit: str = "unknown",
) -> Path:
    src_assets = assets_dir or (REPO_ROOT / "Editor" / "src" / "Exported")
    unshipped_path = unshipped_file or (REPO_ROOT / "Player" / "unshipped_assets.txt")
    unshipped = load_unshipped_assets(unshipped_path)

    scene_path = src_assets / "scene.json"
    if not scene_path.is_file():
        raise PackageError(f"Platformer sample scene not found: {scene_path}")

    scene_doc = json.loads(scene_path.read_text(encoding="utf-8"))
    refs = _extract_scene_asset_refs(scene_doc)

    # Always include referenced scene assets plus companion .mtl, white.png,
    # CREDITS.md files, and all Platformer C# scripts under Exported/Scripts/.
    rel_candidates: Set[str] = {"scene.json"}
    rel_candidates.update(refs)

    for ref in list(refs):
        if ref.lower().endswith(".obj"):
            mtl = ref[:-4] + ".mtl"
            if (src_assets / mtl).is_file():
                rel_candidates.add(mtl)
        parent = posixpath.dirname(ref)
        if parent:
            credits = f"{parent}/CREDITS.md"
            if (src_assets / credits).is_file():
                rel_candidates.add(credits)

    for helper in ("Model/plane.obj", "Model/plane.mtl", "Model/white.png", "Model/CREDITS.md", "Env/CREDITS.md"):
        if (src_assets / helper).is_file():
            rel_candidates.add(helper)

    scripts_dir = src_assets / "Scripts"
    if scripts_dir.is_dir():
        for cs in scripts_dir.rglob("*.cs"):
            rel_candidates.add(cs.relative_to(src_assets).as_posix())

    file_entries: Dict[str, Path] = {}
    for rel in sorted(rel_candidates):
        if _is_excluded_export_rel(rel, unshipped):
            raise PackageError(f"Platformer sample references an excluded/unlicensed asset: {rel}")
        if rel.lower().startswith("shaders/") or rel.lower().startswith("fonts/"):
            continue
        full = src_assets / rel
        if not full.is_file():
            raise PackageError(f"Platformer sample asset missing on disk: {full}")
        file_entries[f"Exported/{rel}"] = full

    project_json = {
        "startupScene": "Exported/scene.json",
        "masterVolume": 1.0,
        "startupSceneFromBuild": False,
        "scriptBackend": "CSharp",
        "renderBackend": "Vulkan",
        "enableRayTracing": True,
    }
    sample_manifest = {
        "schemaVersion": 1,
        "id": "platformer",
        "name": "3D Platformer Demo",
        "version": version,
        "commit": commit,
        "builtAt": _utc_now_iso(),
        "description": (
            "Standalone 3D platformer showcase with animated hero and patrol enemy, "
            "collectible star crystals, C# scripts, and Vulkan PBR + Ray Tracing lighting."
        ),
        "recommendedRenderer": "Vulkan",
        "scriptBackend": "CSharp",
        "startupScene": "Exported/scene.json",
    }
    bytes_entries = {
        "Exported/project.json": (json.dumps(project_json, indent=2) + "\n").encode("utf-8"),
        "sample_manifest.json": (json.dumps(sample_manifest, indent=2) + "\n").encode("utf-8"),
    }

    out_path = out_dir / f"CatSplatSample-Platformer-{version}.zip"
    _write_archive(out_path, "win-x64", file_entries, bytes_entries)
    validate_sample_archive(out_path, unshipped)
    return out_path


def _classify_dist_archive(filename: str) -> Optional[Dict[str, str]]:
    m = re.match(r"^CatSplatEngine-(.+)-(win-x64|linux-x64)\.(zip|tar\.gz)$", filename)
    if m:
        return {
            "kind": "engine",
            "platform": m.group(2),
            "displayName": f"Cat Splat Engine {m.group(1)} ({m.group(2)})",
        }
    m = re.match(r"^CatSplatHub-(.+)-(win-x64|linux-x64)\.(zip|tar\.gz)$", filename)
    if m:
        return {
            "kind": "hub",
            "platform": m.group(2),
            "displayName": f"Cat Splat Hub {m.group(1)} ({m.group(2)})",
        }
    m = re.match(r"^CatSplatSample-([A-Za-z0-9_-]+)-(.+)\.zip$", filename)
    if m:
        sample_slug = m.group(1)
        return {
            "kind": "sample",
            "platform": "any",
            "sampleId": sample_slug.lower(),
            "displayName": f"Cat Splat Sample: {sample_slug} ({m.group(2)})",
        }
    return None


def generate_manifests(
    *,
    dist_dir: Path,
    version: str,
    channel: str = "stable",
    commit: str = "unknown",
    tag: Optional[str] = None,
    repo_slug: str = DEFAULT_REPO_SLUG,
    base_url: Optional[str] = None,
) -> Tuple[Path, Path]:
    if not dist_dir.is_dir():
        raise PackageError(f"Distribution directory not found: {dist_dir}")

    effective_tag = tag or (version if version.startswith("v") else f"v{version}")
    url_prefix = (
        base_url.rstrip("/")
        if base_url
        else f"https://github.com/{repo_slug}/releases/download/{effective_tag}"
    )

    assets = []
    sum_lines = []
    for entry in sorted(dist_dir.iterdir(), key=lambda p: p.name):
        if not entry.is_file():
            continue
        meta = _classify_dist_archive(entry.name)
        if meta is None:
            continue
        digest = sha256_file(entry)
        size_bytes = entry.stat().st_size
        rec = {
            "kind": meta["kind"],
            "platform": meta["platform"],
            "displayName": meta["displayName"],
            "filename": entry.name,
            "sha256": digest,
            "sizeBytes": size_bytes,
            "url": f"{url_prefix}/{entry.name}",
        }
        if "sampleId" in meta:
            rec["sampleId"] = meta["sampleId"]
        assets.append(rec)
        sum_lines.append(f"{digest}  {entry.name}")

    if not assets:
        raise PackageError(f"No release archives found in {dist_dir}")

    manifest_doc = {
        "schemaVersion": 1,
        "version": version,
        "tag": effective_tag,
        "channel": channel,
        "commit": commit,
        "publishedAt": _utc_now_iso(),
        "repository": repo_slug,
        "assets": assets,
    }

    manifest_path = dist_dir / "release_manifest.json"
    sums_path = dist_dir / "SHA256SUMS.txt"
    manifest_path.write_text(json.dumps(manifest_doc, indent=2) + "\n", encoding="utf-8")
    sums_path.write_text("\n".join(sum_lines) + "\n", encoding="utf-8")
    return manifest_path, sums_path


def _list_archive_members(archive_path: Path) -> Set[str]:
    if archive_path.name.endswith(".zip"):
        with zipfile.ZipFile(archive_path, "r") as zf:
            return {m.rstrip("/") for m in zf.namelist() if not m.endswith("/")}
    with tarfile.open(archive_path, "r:gz") as tf:
        return {m.name.lstrip("./") for m in tf.getmembers() if not m.isdir()}


def _read_archive_json(archive_path: Path, member: str) -> dict:
    if archive_path.name.endswith(".zip"):
        with zipfile.ZipFile(archive_path, "r") as zf:
            return json.loads(zf.read(member).decode("utf-8"))
    with tarfile.open(archive_path, "r:gz") as tf:
        f = tf.extractfile(member)
        if f is None:
            raise PackageError(f"Archive member not readable: {member}")
        return json.loads(f.read().decode("utf-8"))


def validate_engine_archive(archive_path: Path, platform: str, unshipped: Set[str]) -> None:
    members = _list_archive_members(archive_path)
    required = (
        ("Editor.exe", "Player.exe", "AssetCooker.exe", "Engine.dll", "engine_manifest.json")
        if platform == "win-x64"
        else ("Editor", "Player", "AssetCooker", "libEngine.so", "engine_manifest.json")
    )
    missing = [r for r in required if r not in members]
    missing += [f"Scripting/{s}" for s in REQUIRED_SDK_FILES if f"Scripting/{s}" not in members]
    if missing:
        raise PackageError(f"{archive_path.name}: missing required engine file(s): {', '.join(missing)}")

    for m in members:
        low = m.lower()
        base = low.rsplit("/", 1)[-1]
        if base in ("launcher.exe", "launcher"):
            raise PackageError(f"{archive_path.name}: Hub executable leaked into Engine archive: {m}")
        if _is_legacy_lua_lib(base):
            raise PackageError(f"{archive_path.name}: legacy Lua library leaked into Engine archive: {m}")
        if any(base.endswith(ext) for ext in EXCLUDED_ENGINE_EXTENSIONS):
            if not low.startswith("exported/layouts/"):
                raise PackageError(f"{archive_path.name}: dev/symbol file leaked into Engine archive: {m}")
        if low.startswith("exported/"):
            rel = low[len("exported/"):]
            if _is_excluded_export_rel(rel, unshipped):
                raise PackageError(f"{archive_path.name}: excluded or unlicensed asset leaked: {m}")
            if rel != "scene.json" and rel in ENGINE_SAMPLE_ONLY_ASSETS:
                raise PackageError(f"{archive_path.name}: sample-only platformer asset leaked into engine: {m}")


def validate_hub_archive(archive_path: Path, platform: str) -> None:
    members = _list_archive_members(archive_path)
    launcher = "Launcher.exe" if platform == "win-x64" else "Launcher"
    for req in (launcher, "hub_version.json"):
        if req not in members:
            raise PackageError(f"{archive_path.name}: missing required Hub file: {req}")
    if platform == "linux-x64" and "Exported/Fonts/Roboto.ttf" not in members:
        raise PackageError(f"{archive_path.name}: Linux Hub archive missing Exported/Fonts/Roboto.ttf")

    for m in members:
        low = m.lower()
        base = low.rsplit("/", 1)[-1]
        if base == "hub_version.json" or low.startswith("exported/fonts/"):
            continue
        for bad in HUB_FORBIDDEN_SUBSTRINGS:
            if bad in base:
                raise PackageError(f"{archive_path.name}: forbidden engine/title file in Hub archive: {m}")


def validate_sample_archive(archive_path: Path, unshipped: Set[str]) -> None:
    members = _list_archive_members(archive_path)
    for req in ("sample_manifest.json", "Exported/project.json", "Exported/scene.json"):
        if req not in members:
            raise PackageError(f"{archive_path.name}: missing required sample file: {req}")

    for m in members:
        low = m.lower()
        if low.startswith("exported/shaders/"):
            raise PackageError(f"{archive_path.name}: sample should rely on engine shader fallback, found {m}")
        if low.startswith("exported/"):
            rel = low[len("exported/"):]
            if _is_excluded_export_rel(rel, unshipped):
                raise PackageError(f"{archive_path.name}: excluded/unlicensed asset leaked into sample: {m}")

    scene_doc = _read_archive_json(archive_path, "Exported/scene.json")
    lower_members = {m.lower() for m in members}
    for ref in _extract_scene_asset_refs(scene_doc):
        expected = f"exported/{ref}".lower()
        if expected not in lower_members:
            raise PackageError(f"{archive_path.name}: scene.json references missing asset: Exported/{ref}")


def _create_synthetic_tree(root: Path, platform: str) -> Tuple[Path, Path, Path, Path, List[Path]]:
    bin_dir = root / f"bin_{platform}"
    assets_dir = root / "Exported"
    sdk_dir = bin_dir / "Scripting"
    unshipped_file = root / "unshipped_assets.txt"
    extra_libs: List[Path] = []

    bin_dir.mkdir(parents=True)
    sdk_dir.mkdir(parents=True)
    if platform == "win-x64":
        for name in (
            "Editor.exe", "Player.exe", "PlayerDebug.exe", "AssetCooker.exe",
            "Launcher.exe", "Engine.dll", "glfw3.dll", "slang.dll", "assimp.dll",
            "Editor.pdb", "Engine.lib", "lua.dll", "imgui.ini",
        ):
            (bin_dir / name).write_bytes(f"synthetic-{name}".encode("utf-8"))
    else:
        # Mirror real Linux build layout: executables in build/bin/<Cfg>,
        # libEngine.so in build/lib/<Cfg>, vcpkg .so in separate lib dir.
        lib_dir = root / "lib_linux"
        vcpkg_lib_dir = root / "vcpkg_lib_linux"
        lib_dir.mkdir(parents=True)
        vcpkg_lib_dir.mkdir(parents=True)
        extra_libs = [lib_dir, vcpkg_lib_dir]
        for name in ("Editor", "Player", "PlayerDebug", "AssetCooker", "Launcher", "imgui.ini"):
            p = bin_dir / name
            p.write_bytes(f"synthetic-{name}".encode("utf-8"))
            p.chmod(0o755)
        (lib_dir / "libEngine.so").write_bytes(b"synthetic-libEngine.so")
        for name in ("libglfw.so.3", "libslang.so", "libassimp.so", "liblua.so"):
            (vcpkg_lib_dir / name).write_bytes(f"synthetic-{name}".encode("utf-8"))

    for sdk_name in REQUIRED_SDK_FILES + OPTIONAL_SDK_FILES:
        (sdk_dir / sdk_name).write_bytes(f"sdk-{sdk_name}".encode("utf-8"))

    files = {
        "project.json": json.dumps({
            "startupScene": "Exported/scene.json",
            "masterVolume": 1.0,
            "startupSceneFromBuild": False,
            "scriptBackend": "CSharp",
            "renderBackend": "Vulkan",
            "enableRayTracing": True,
        }),
        "scene.json": json.dumps({"version": 1, "entities": []}),
        "Shaders/vertex.glsl": "// vertex",
        "Shaders/rt_scene_v2.slang": "// slang",
        "Fonts/Roboto.ttf": "TTF",
        "Fonts/LICENSE-Roboto.txt": "Apache 2.0",
        "Icon/icon.png": "PNG",
        "Layouts/DefaultLayout.ini": "[Window]",
        "Env/kloofendal_puresky_2k.hdr": "HDR",
        "Env/CREDITS.md": "CC0",
        "Model/cube.obj": "o cube",
        "Model/cube.mtl": "newmtl m",
        "Model/plane.obj": "o plane",
        "Model/plane.mtl": "newmtl m",
        "Model/white.png": "PNG",
        "Model/platformer_hero.gltf": "{}",
        "Model/platformer_enemy.gltf": "{}",
        "Model/CREDITS.md": "MIT",
        "Model/backpack.obj": "UNLICENSED",
        "Model/backpack.mtl": "UNLICENSED",
        "Model/source_attribution.txt": "UNLICENSED",
        "Model/cube.obj.import": "sidecar",
        "Scripts/PlatformerHeroController.cs": "namespace SampleGame {}",
        "Scripts/PlatformerEnemyAI.cs": "namespace SampleGame {}",
        "Scripts/StarCrystalSpin.cs": "namespace SampleGame {}",
        "UntitledFighter/menu.json": "{}",
        "Characters/fighter_a.json": "{}",
    }
    for rel, content in files.items():
        dst = assets_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_text(content, encoding="utf-8")

    unshipped_file.write_text(
        "# comment\nModel/backpack.obj\nModel/backpack.mtl\nModel/source_attribution.txt\n",
        encoding="utf-8",
    )
    return bin_dir, assets_dir, sdk_dir, unshipped_file, extra_libs


def run_self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="cse_pkg_selftest_") as tmp:
        root = Path(tmp)
        dist = root / "dist"
        dist.mkdir()

        for platform in SUPPORTED_PLATFORMS:
            bin_dir, assets_dir, sdk_dir, unshipped_file, extra_libs = _create_synthetic_tree(root / platform, platform)
            unshipped = load_unshipped_assets(unshipped_file)
            assert "model/backpack.obj" in unshipped, "load_unshipped_assets missed backpack.obj"

            eng = package_engine(
                bin_dir=bin_dir,
                out_dir=dist,
                version="2.1.0",
                platform=platform,
                channel="stable",
                commit="abc1234",
                assets_dir=assets_dir,
                sdk_dir=sdk_dir,
                unshipped_file=unshipped_file,
                extra_lib_dirs=extra_libs,
            )
            validate_engine_archive(eng, platform, unshipped)
            eng_members = _list_archive_members(eng)
            assert "engine_manifest.json" in eng_members
            assert "Scripting/CatSplat.SDK.dll" in eng_members
            assert "Scripting/CatSplat.Generators.dll" in eng_members
            assert "Exported/Shaders/vertex.glsl" in eng_members
            assert "Exported/Layouts/DefaultLayout.ini" in eng_members
            assert not any("backpack" in m.lower() for m in eng_members), "unlicensed backpack leaked into engine"
            assert not any("untitledfighter" in m.lower() for m in eng_members), "fighter leaked into engine"
            assert not any("platformer" in m.lower() or "starcrystal" in m.lower() for m in eng_members), (
                "platformer sample assets leaked into default engine archive"
            )
            eng_scene = _read_archive_json(eng, "Exported/scene.json")
            eng_entity_names = [e.get("name") for e in eng_scene.get("entities", [])]
            assert eng_entity_names == ["Ground", "Main Camera"], (
                f"Engine default scene.json should be a blank starter scene, got {eng_entity_names}"
            )
            assert not any(m.lower().startswith("launcher") for m in eng_members), "Launcher leaked into engine"
            assert not any(m.lower().endswith((".pdb", ".lib", ".import")) for m in eng_members), "dev file leaked"
            assert not any("lua" in Path(m).name.lower() for m in eng_members), "legacy lua lib leaked"
            em = _read_archive_json(eng, "engine_manifest.json")
            assert em["version"] == "2.1.0" and em["platform"] == platform

            if platform == "linux-x64":
                with tarfile.open(eng, "r:gz") as tf:
                    ed_info = tf.getmember("Editor")
                    assert (ed_info.mode & 0o111) == 0o111, "Linux Editor missing executable bit"

            hub = package_hub(
                bin_dir=bin_dir,
                out_dir=dist,
                version="2.1.0",
                platform=platform,
                channel="stable",
                commit="abc1234",
                assets_dir=assets_dir,
                extra_lib_dirs=extra_libs,
            )
            validate_hub_archive(hub, platform)
            hub_members = _list_archive_members(hub)
            assert "hub_version.json" in hub_members
            if platform == "linux-x64":
                assert "libglfw.so.3" in hub_members, "Linux Hub missing libglfw.so.3 from extra_lib_dirs"
                assert "Exported/Fonts/Roboto.ttf" in hub_members, "Linux Hub missing fallback font"
            else:
                assert "glfw3.dll" in hub_members, "Windows Hub missing glfw3.dll"
            assert not any("engine" in Path(m).name.lower() for m in hub_members), "Engine lib leaked into Hub"
            assert not any("assimp" in Path(m).name.lower() for m in hub_members), "Assimp leaked into Hub"
            assert not any("slang" in Path(m).name.lower() for m in hub_members), "Slang leaked into Hub"
            hm = _read_archive_json(hub, "hub_version.json")
            assert hm["version"] == "2.1.0" and hm["platform"] == platform

        # Sample package from real repository assets (proves real repo tree is clean!)
        real_unshipped = load_unshipped_assets(REPO_ROOT / "Player" / "unshipped_assets.txt")
        sample = package_platformer_sample(
            out_dir=dist,
            version="2.1.0",
            assets_dir=REPO_ROOT / "Editor" / "src" / "Exported",
            unshipped_file=REPO_ROOT / "Player" / "unshipped_assets.txt",
            commit="abc1234",
        )
        validate_sample_archive(sample, real_unshipped)
        sample_members = _list_archive_members(sample)
        assert "sample_manifest.json" in sample_members
        assert "Exported/project.json" in sample_members
        assert "Exported/scene.json" in sample_members
        assert "Exported/Scripts/PlatformerHeroController.cs" in sample_members
        assert "Exported/Model/platformer_hero.gltf" in sample_members
        assert not any(m.startswith("Exported/Shaders/") for m in sample_members), "engine shaders should rely on fallback"
        assert not any("backpack" in m.lower() for m in sample_members), "unlicensed backpack leaked into sample"
        assert not any("untitledfighter" in m.lower() for m in sample_members), "fighter leaked into sample"

        # Manifests + SHA-256 verification
        manifest_path, sums_path = generate_manifests(
            dist_dir=dist,
            version="2.1.0",
            channel="stable",
            commit="abc1234",
            tag="v2.1.0",
        )
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        assert manifest["version"] == "2.1.0"
        assert manifest["tag"] == "v2.1.0"
        assert len(manifest["assets"]) == 5, f"expected 5 assets, got {len(manifest['assets'])}"
        sums_lines = [l.strip() for l in sums_path.read_text(encoding="utf-8").splitlines() if l.strip()]
        assert len(sums_lines) == 5
        for asset in manifest["assets"]:
            p = dist / asset["filename"]
            assert p.is_file()
            actual_hash = sha256_file(p)
            assert actual_hash == asset["sha256"]
            assert p.stat().st_size == asset["sizeBytes"]
            assert f"{actual_hash}  {asset['filename']}" in sums_lines

        # Negative tests: validators MUST refuse tampered archives
        bad_eng = root / "bad_engine.zip"
        with zipfile.ZipFile(bad_eng, "w") as zf:
            zf.writestr("Editor.exe", "x")
            zf.writestr("Player.exe", "x")
            zf.writestr("AssetCooker.exe", "x")
            zf.writestr("Engine.dll", "x")
            zf.writestr("engine_manifest.json", "{}")
            for s in REQUIRED_SDK_FILES:
                zf.writestr(f"Scripting/{s}", "x")
            zf.writestr("Exported/Model/backpack.obj", "UNLICENSED")
        try:
            validate_engine_archive(bad_eng, "win-x64", real_unshipped)
            raise AssertionError("validate_engine_archive accepted unlicensed backpack.obj!")
        except PackageError:
            pass

        bad_hub = root / "bad_hub.zip"
        with zipfile.ZipFile(bad_hub, "w") as zf:
            zf.writestr("Launcher.exe", "x")
            zf.writestr("hub_version.json", "{}")
            zf.writestr("Engine.dll", "SHOULD NOT BE HERE")
        try:
            validate_hub_archive(bad_hub, "win-x64")
            raise AssertionError("validate_hub_archive accepted Engine.dll!")
        except PackageError:
            pass

        bad_sample = root / "bad_sample.zip"
        with zipfile.ZipFile(bad_sample, "w") as zf:
            zf.writestr("sample_manifest.json", "{}")
            zf.writestr("Exported/project.json", "{}")
            zf.writestr("Exported/scene.json", json.dumps({
                "entities": [{"model": "Exported/Model/missing_mesh.obj"}]
            }))
        try:
            validate_sample_archive(bad_sample, real_unshipped)
            raise AssertionError("validate_sample_archive accepted broken scene asset reference!")
        except PackageError:
            pass

    print("package_dist self-test OK: Engine (win-x64/linux-x64), Hub (win-x64/linux-x64), "
          "real Platformer sample, manifests/SHA256SUMS, and negative licence/isolation/ref guards verified.")
    return 0


def _build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Package Cat Splat Hub, Engine, and sample releases.")
    p.add_argument("--self-test", action="store_true", help="Run built-in verification suite.")
    sub = p.add_subparsers(dest="command")

    def add_common(sp: argparse.ArgumentParser) -> None:
        sp.add_argument("--out-dir", type=Path, required=True, help="Output directory for archives.")
        sp.add_argument("--version", required=True, help="Semantic version without leading v (e.g. 2.0.0).")
        sp.add_argument("--channel", default="stable", help="Release channel (stable or prerelease).")
        sp.add_argument("--commit", default=None, help="Git short SHA (auto-detected when omitted).")

    sp_eng = sub.add_parser("engine", help="Package title-free Cat Splat Engine archive.")
    add_common(sp_eng)
    sp_eng.add_argument("--bin-dir", type=Path, required=True)
    sp_eng.add_argument("--platform", choices=SUPPORTED_PLATFORMS, required=True)
    sp_eng.add_argument("--assets-dir", type=Path, default=None)
    sp_eng.add_argument("--sdk-dir", type=Path, default=None)
    sp_eng.add_argument("--unshipped-file", type=Path, default=None)
    sp_eng.add_argument("--extra-lib-dir", type=Path, action="append", default=[])

    sp_hub = sub.add_parser("hub", help="Package lightweight Cat Splat Hub archive.")
    add_common(sp_hub)
    sp_hub.add_argument("--bin-dir", type=Path, required=True)
    sp_hub.add_argument("--platform", choices=SUPPORTED_PLATFORMS, required=True)
    sp_hub.add_argument("--assets-dir", type=Path, default=None)
    sp_hub.add_argument("--extra-lib-dir", type=Path, action="append", default=[])

    sp_sample = sub.add_parser("sample", help="Package standalone Platformer sample project zip.")
    add_common(sp_sample)
    sp_sample.add_argument("--assets-dir", type=Path, default=None)
    sp_sample.add_argument("--unshipped-file", type=Path, default=None)

    sp_mf = sub.add_parser("manifest", help="Generate release_manifest.json and SHA256SUMS.txt.")
    sp_mf.add_argument("--dist-dir", type=Path, required=True)
    sp_mf.add_argument("--version", required=True)
    sp_mf.add_argument("--channel", default="stable")
    sp_mf.add_argument("--commit", default=None)
    sp_mf.add_argument("--tag", default=None)
    sp_mf.add_argument("--repo-slug", default=DEFAULT_REPO_SLUG)
    sp_mf.add_argument("--base-url", default=None)

    sp_all = sub.add_parser("all", help="Package Engine, Hub, optional sample, and manifests.")
    add_common(sp_all)
    sp_all.add_argument("--bin-dir", type=Path, required=True)
    sp_all.add_argument("--platform", choices=SUPPORTED_PLATFORMS, required=True)
    sp_all.add_argument("--assets-dir", type=Path, default=None)
    sp_all.add_argument("--sdk-dir", type=Path, default=None)
    sp_all.add_argument("--unshipped-file", type=Path, default=None)
    sp_all.add_argument("--extra-lib-dir", type=Path, action="append", default=[])
    sp_all.add_argument("--skip-sample", action="store_true")
    sp_all.add_argument("--skip-manifest", action="store_true")
    sp_all.add_argument("--tag", default=None)
    sp_all.add_argument("--repo-slug", default=DEFAULT_REPO_SLUG)
    sp_all.add_argument("--base-url", default=None)

    return p


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()
    if not args.command:
        parser.print_help()
        return 2

    commit = getattr(args, "commit", None) or _detect_git_short_sha()
    try:
        if args.command == "engine":
            out = package_engine(
                bin_dir=args.bin_dir,
                out_dir=args.out_dir,
                version=args.version,
                platform=args.platform,
                channel=args.channel,
                commit=commit,
                assets_dir=args.assets_dir,
                sdk_dir=args.sdk_dir,
                unshipped_file=args.unshipped_file,
                extra_lib_dirs=args.extra_lib_dir,
            )
            print(f"Packaged Engine: {out}")
        elif args.command == "hub":
            out = package_hub(
                bin_dir=args.bin_dir,
                out_dir=args.out_dir,
                version=args.version,
                platform=args.platform,
                channel=args.channel,
                commit=commit,
                assets_dir=args.assets_dir,
                extra_lib_dirs=args.extra_lib_dir,
            )
            print(f"Packaged Hub:    {out}")
        elif args.command == "sample":
            out = package_platformer_sample(
                out_dir=args.out_dir,
                version=args.version,
                assets_dir=args.assets_dir,
                unshipped_file=args.unshipped_file,
                commit=commit,
            )
            print(f"Packaged Sample: {out}")
        elif args.command == "manifest":
            mf, sums = generate_manifests(
                dist_dir=args.dist_dir,
                version=args.version,
                channel=args.channel,
                commit=commit,
                tag=args.tag,
                repo_slug=args.repo_slug,
                base_url=args.base_url,
            )
            print(f"Generated: {mf} and {sums}")
        elif args.command == "all":
            eng = package_engine(
                bin_dir=args.bin_dir,
                out_dir=args.out_dir,
                version=args.version,
                platform=args.platform,
                channel=args.channel,
                commit=commit,
                assets_dir=args.assets_dir,
                sdk_dir=args.sdk_dir,
                unshipped_file=args.unshipped_file,
                extra_lib_dirs=args.extra_lib_dir,
            )
            print(f"Packaged Engine: {eng}")
            hub = package_hub(
                bin_dir=args.bin_dir,
                out_dir=args.out_dir,
                version=args.version,
                platform=args.platform,
                channel=args.channel,
                commit=commit,
                assets_dir=args.assets_dir,
                extra_lib_dirs=args.extra_lib_dir,
            )
            print(f"Packaged Hub:    {hub}")
            if not args.skip_sample:
                sample = package_platformer_sample(
                    out_dir=args.out_dir,
                    version=args.version,
                    assets_dir=args.assets_dir,
                    unshipped_file=args.unshipped_file,
                    commit=commit,
                )
                print(f"Packaged Sample: {sample}")
            if not args.skip_manifest:
                mf, sums = generate_manifests(
                    dist_dir=args.out_dir,
                    version=args.version,
                    channel=args.channel,
                    commit=commit,
                    tag=args.tag,
                    repo_slug=args.repo_slug,
                    base_url=args.base_url,
                )
                print(f"Generated: {mf} and {sums}")
        return 0
    except PackageError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
