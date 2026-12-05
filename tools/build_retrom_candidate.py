#!/usr/bin/env python3
"""Build the Retrom LÖVE 12.0 WebAssembly ABI candidate and deterministic corresponding source archive."""
from __future__ import annotations

import gzip
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FORBIDDEN_DIALOG_RE = re.compile(
    r"(?:\bwindow\s*\.\s*|\bglobalThis\s*\.\s*|\bself\s*\.\s*|\b)(?:alert|confirm|prompt)\s*\("
)


def run(*args, **kwargs):
    return subprocess.run(args, cwd=ROOT, check=True, **kwargs)


def git(*args, cwd: Path = ROOT) -> str:
    if not (ROOT / ".git").exists():
        identity = json.loads((ROOT / ".retrom-source.json").read_text(encoding="utf-8"))
        dirty = identity["dirty"] or source_rows() != identity["rows"]
        return {
            ("branch", "--show-current"): identity["branch"],
            ("rev-parse", "HEAD"): identity["commit"],
            ("rev-parse", "--short", "HEAD"): identity["commit"][:7],
            ("status", "--porcelain"): "modified source snapshot" if dirty else "",
        }[args]
    return subprocess.check_output(["git", *args], cwd=cwd).decode().strip()


def digest(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def collect_git_files(repo_dir: Path, prefix: str = "") -> set[str]:
    files: set[str] = set()
    raw = subprocess.check_output(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
        cwd=repo_dir,
    ).decode()
    for item in raw.split("\0"):
        if not item:
            continue
        full = repo_dir / item
        rel = f"{prefix}{item}"
        if full.is_dir() and (full / ".git").exists():
            files.update(collect_git_files(full, f"{rel}/"))
        elif full.is_file():
            files.add(rel)
    return files


def sources() -> list[str]:
    if not (ROOT / ".git").exists():
        return json.loads((ROOT / ".retrom-source.json").read_text(encoding="utf-8"))["files"]
    return sorted(collect_git_files(ROOT))


def source_rows() -> list[dict]:
    rows = {} if (ROOT / ".git").exists() else {
        r["path"]: r for r in json.loads((ROOT / ".retrom-source.json").read_text(encoding="utf-8"))["rows"]
    }
    for name in sources():
        path = ROOT / name
        if path.is_file():
            rows[name] = {
                "path": name,
                "mode": "100755" if path.stat().st_mode & 0o111 else "100644",
                "sha256": digest(path),
            }
        else:
            rows.pop(name, None)
    return [rows[name] for name in sorted(rows)]


def tree_digest() -> str:
    payload = json.dumps(source_rows(), sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()
    return hashlib.sha256(payload).hexdigest()


def resolve_emsdk_env() -> dict[str, str]:
    env = dict(os.environ)
    emsdk_root = env.get("EMSDK")
    if not emsdk_root:
        for parent in ROOT.parents:
            cand = parent / "tools/kirikiroid2-runtime-linux-x64/emsdk-6.0.9"
            if (cand / "upstream/emscripten/emcc").is_file():
                emsdk_root = str(cand)
                break
    if emsdk_root:
        emsdk_path = Path(emsdk_root)
        em_dir = emsdk_path / "upstream/emscripten"
        env["EMSDK"] = str(emsdk_path)
        env["PATH"] = f"{emsdk_path}:{em_dir}:{env.get('PATH', '')}"
        node_bins = sorted((emsdk_path / "node").glob("*/bin/node"))
        if node_bins:
            env["EMSDK_NODE"] = str(node_bins[-1])
    if not shutil.which("emcmake", path=env.get("PATH", "")):
        raise RuntimeError("LOVE12_EMSDK_NOT_FOUND")
    return env


def build_input(name: str) -> bool:
    if name.startswith(("platform/retrom/node_modules/", "build/", "dist/", "target/")):
        return False
    if "/__pycache__/" in f"/{name}" or name.endswith(".pyc"):
        return False
    return (
        name.startswith((
            "src/",
            "extra/cmake/",
            "platform/retrom/",
            "tools/",
            ".github/rpg-runtime/",
        ))
        or name in {
            "CMakeLists.txt",
            "LICENSE",
            "license.txt",
            "readme.md",
            "changes.txt",
            "THIRD-PARTY-NOTICES.md",
            "retrom-fork.json",
            "AGENTS.md",
        }
    )


def write_source_archive(output: Path):
    files = [name for name in sources() if build_input(name) and (ROOT / name).is_file()]
    rows = source_rows()
    identity = {
        "files": files,
        "rows": rows,
        "branch": git("branch", "--show-current"),
        "commit": git("rev-parse", "HEAD"),
        "dirty": bool(git("status", "--porcelain")),
    }
    entries: dict[str, tuple[Path | None, bytes | None]] = {
        name: (ROOT / name, None) for name in files
    }
    entries[".retrom-source.json"] = (
        None,
        (json.dumps(identity, sort_keys=True, indent=2) + "\n").encode(),
    )
    with output.open("wb") as raw_file, gzip.GzipFile(
        filename="", mode="wb", fileobj=raw_file, mtime=0
    ) as gz, tarfile.open(fileobj=gz, mode="w|") as tar:
        for name, (path, content) in sorted(entries.items()):
            payload = content if content is not None else path.read_bytes()
            info = tarfile.TarInfo("love12/" + name)
            info.size = len(payload)
            info.mtime = 0
            info.uid = 0
            info.gid = 0
            info.uname = ""
            info.gname = ""
            info.mode = 0o755 if path and (path.stat().st_mode & 0o111) else 0o644
            tar.addfile(info, io.BytesIO(payload))


def verify_no_native_dialogs(path: Path):
    text = path.read_text(encoding="utf-8")
    match = FORBIDDEN_DIALOG_RE.search(text)
    if match:
        raise RuntimeError(f"LOVE12_FORBIDDEN_NATIVE_DIALOG_IN_{path.name}: {match.group(0)}")


def main():
    output = Path(sys.argv[1])
    if not output.is_absolute() or output.is_symlink() or (output.exists() and any(output.iterdir())):
        raise ValueError("LOVE12_EMPTY_ABSOLUTE_OUTPUT_REQUIRED")
    output.mkdir(parents=True, exist_ok=True)

    run("npm", "ci", "--prefix", "platform/retrom")
    run("npm", "test", "--prefix", "platform/retrom")

    source = tree_digest()
    env = resolve_emsdk_env()
    build_dir = ROOT / "build/retrom"
    download_dir = ROOT / "dist/retrom-inputs/deps"
    install_dir = build_dir / "install"
    jobs = os.environ.get("LOVE_BUILD_JOBS", "4")

    cmake_cmd = [
        "emcmake",
        "cmake",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DLOVE_SOURCE_DIR={ROOT}",
        f"-DLOVE_DOWNLOAD_DIR={download_dir}",
        f"-DLOVE_INSTALL_DIR={install_dir}",
        "-S",
        str(ROOT / "platform/retrom/deps"),
        "-B",
        str(build_dir),
    ]
    if shutil.which("ninja", path=env.get("PATH", "")):
        cmake_cmd[2:2] = ["-G", "Ninja"]

    run(*cmake_cmd, env=env)
    run("cmake", "--build", str(build_dir), "--parallel", str(jobs), env=env)

    esbuild = str(ROOT / "platform/retrom/node_modules/.bin/esbuild")
    banner = "/*! love12 (Retrom Web Core): Zlib; see LICENSE, THIRD-PARTY-NOTICES.md and love12-source.tar.gz. */"
    run(
        esbuild,
        "platform/retrom/bridge.mjs",
        "--bundle",
        "--format=esm",
        "--target=es2022",
        "--legal-comments=inline",
        "--minify",
        f"--banner:js={banner}",
        f"--outfile={output / 'love-bridge.mjs'}",
    )

    shutil.copyfile(install_dir / "love.js", output / "love.js")
    shutil.copyfile(install_dir / "love.wasm", output / "love.wasm")
    shutil.copyfile(ROOT / "LICENSE", output / "LICENSE")
    shutil.copyfile(ROOT / "THIRD-PARTY-NOTICES.md", output / "THIRD-PARTY-NOTICES.md")
    write_source_archive(output / "love12-source.tar.gz")

    verify_no_native_dialogs(output / "love-bridge.mjs")
    verify_no_native_dialogs(output / "love.js")

    if tree_digest() != source:
        raise ValueError("LOVE12_SOURCE_CHANGED_DURING_BUILD")

    descriptor = {
        "schemaVersion": 1,
        "kind": "RETROM_CORE_CANDIDATE_V1",
        "coreId": "love12",
        "repository": "https://github.com/retrom-project/love",
        "branch": git("branch", "--show-current"),
        "commit": git("rev-parse", "HEAD"),
        "dirty": bool(git("status", "--porcelain")),
        "sourceTreeSha256": source,
        "adapterAbi": "love-host-v1",
        "files": [
            {"filename": p.name, "sizeBytes": p.stat().st_size, "sha256": digest(p)}
            for p in sorted(output.iterdir())
        ],
    }
    (output / "retrom-core-candidate.json").write_text(
        json.dumps(descriptor, sort_keys=True, indent=2) + "\n", encoding="utf-8"
    )


if __name__ == "__main__":
    main()
