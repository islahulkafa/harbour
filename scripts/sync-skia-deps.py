#!/usr/bin/env python3
"""Sync only required Skia DEPS entries reliably with retries and shallow clones."""

import os
import shutil
import subprocess
import sys


REQUIRED_KEYS = [
    "third_party/externals/d3d12allocator",
    "third_party/externals/spirv-cross",
    "third_party/externals/spirv-headers",
    "third_party/externals/spirv-tools",
    "third_party/externals/zlib",
    "third_party/externals/libpng",
    "third_party/externals/wuffs",
    "third_party/externals/expat",
    "third_party/externals/vulkan-headers",
    "third_party/externals/vulkanmemoryallocator",
    "third_party/externals/partition_alloc",
]


def parse_deps(path: str) -> dict:
    ns: dict = {}
    with open(path, "r", encoding="utf-8") as f:
        code = "def Var(x): return vars[x]\n" + f.read()
    exec(code, ns)
    return ns.get("deps", {})


def is_valid_commit(directory: str, commit: str) -> bool:
    if not os.path.isdir(os.path.join(directory, ".git")):
        return False
    res = subprocess.run(
        ["git", "rev-parse", "HEAD"],
        cwd=directory,
        capture_output=True,
        text=True,
    )
    return res.returncode == 0 and res.stdout.strip().lower() == commit.lower()


def sync_one(skia_root: str, rel_dir: str, spec: str) -> None:
    repo, commit = spec.split("@", 1)
    dst = os.path.join(skia_root, rel_dir)
    if is_valid_commit(dst, commit):
        print(f"ok  {rel_dir} @ {commit[:12]}")
        return

    for attempt in range(1, 4):
        if os.path.exists(dst) and not os.path.isdir(os.path.join(dst, ".git", "objects")):
            shutil.rmtree(dst, ignore_errors=True)
        try:
            if not os.path.isdir(dst):
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                subprocess.run(
                    ["git", "clone", "--quiet", "--depth=1", "--no-checkout", repo, dst],
                    check=True,
                )
            subprocess.run(
                ["git", "fetch", "--quiet", "--depth=1", "origin", commit],
                cwd=dst,
                check=True,
            )
            subprocess.run(
                ["git", "checkout", "--quiet", commit],
                cwd=dst,
                check=True,
            )
            print(f"synced {rel_dir} @ {commit[:12]}")
            return
        except subprocess.CalledProcessError as exc:
            print(f"retry {attempt}/3 for {rel_dir}: {exc}", file=sys.stderr)
            shutil.rmtree(dst, ignore_errors=True)

    raise RuntimeError(f"Failed to sync {rel_dir} from {repo}")


def clean_broken_dirs(skia_root: str) -> None:
    ext_root = os.path.join(skia_root, "third_party", "externals")
    if os.path.isdir(ext_root):
        for name in os.listdir(ext_root):
            full = os.path.join(ext_root, name)
            if os.path.isdir(full):
                res = subprocess.run(
                    ["git", "rev-parse", "HEAD"],
                    cwd=full,
                    capture_output=True,
                    text=True,
                )
                if res.returncode != 0:
                    shutil.rmtree(full, ignore_errors=True)


def main() -> int:
    skia_root = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.getcwd()
    deps_path = os.path.join(skia_root, "DEPS")
    deps = parse_deps(deps_path)

    clean_broken_dirs(skia_root)

    keys = sys.argv[2:] if len(sys.argv) > 2 else REQUIRED_KEYS
    for key in keys:
        if key not in deps or not isinstance(deps[key], str):
            continue
        sync_one(skia_root, key, deps[key])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
