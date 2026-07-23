#!/usr/bin/env python3
"""Generate Minecraft 1.21.8 registry C sources required by bareiron."""

from __future__ import annotations

import hashlib
import json
import shutil
import subprocess
import sys
import urllib.request
from pathlib import Path

from bootstrap_bareiron import CACHE_ROOT, ensure_bareiron

MINECRAFT_VERSION = "1.21.8"
VERSION_MANIFEST_URL = (
    "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"
)


def download_json(url: str) -> dict:
    request = urllib.request.Request(
        url,
        headers={"User-Agent": "bareiron-esp32s3-registry-generator/1.0"},
    )
    with urllib.request.urlopen(request, timeout=120) as response:
        return json.load(response)


def download_file(url: str, destination: Path) -> None:
    request = urllib.request.Request(
        url,
        headers={"User-Agent": "bareiron-esp32s3-registry-generator/1.0"},
    )
    with urllib.request.urlopen(request, timeout=300) as response:
        with destination.open("wb") as output:
            shutil.copyfileobj(response, output)


def sha1(path: Path) -> str:
    digest = hashlib.sha1()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def require_program(name: str) -> str:
    path = shutil.which(name)
    if path is None:
        raise RuntimeError(f"required program not found: {name}")
    return path


def main() -> int:
    java = require_program("java")
    node = require_program("node")
    bareiron = ensure_bareiron()
    CACHE_ROOT.mkdir(parents=True, exist_ok=True)

    manifest = download_json(VERSION_MANIFEST_URL)
    version_entry = next(
        (entry for entry in manifest["versions"]
         if entry["id"] == MINECRAFT_VERSION),
        None,
    )
    if version_entry is None:
        raise RuntimeError(f"Minecraft {MINECRAFT_VERSION} not found in manifest")
    version_meta = download_json(version_entry["url"])
    server_meta = version_meta["downloads"]["server"]

    cached_jar = CACHE_ROOT / f"minecraft-{MINECRAFT_VERSION}-server.jar"
    if not cached_jar.exists() or sha1(cached_jar) != server_meta["sha1"]:
        print(f"Downloading official Minecraft {MINECRAFT_VERSION} server.jar ...")
        download_file(server_meta["url"], cached_jar)
    if sha1(cached_jar) != server_meta["sha1"]:
        raise RuntimeError("server.jar SHA-1 verification failed")

    notchian = bareiron / "notchian"
    notchian.mkdir(exist_ok=True)
    server_jar = notchian / "server.jar"
    shutil.copy2(cached_jar, server_jar)

    print("Running Mojang data generator; this can take several minutes ...")
    subprocess.run(
        [
            java,
            "-DbundlerMainClass=net.minecraft.data.Main",
            "-jar",
            "server.jar",
            "--all",
        ],
        cwd=notchian,
        check=True,
    )

    print("Converting registries to C source ...")
    subprocess.run([node, "build_registries.js"], cwd=bareiron, check=True)

    expected = [bareiron / "src" / "registries.c",
                bareiron / "include" / "registries.h"]
    missing = [str(path) for path in expected if not path.exists()]
    if missing:
        raise RuntimeError("registry generation did not create: " + ", ".join(missing))

    print("Registry generation complete.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:  # noqa: BLE001
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
