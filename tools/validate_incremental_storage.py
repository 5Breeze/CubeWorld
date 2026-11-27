#!/usr/bin/env python3
"""Static validation for the v14.6 incremental NAND storage integration."""

from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def require(path: str, needle: str) -> None:
    file_path = ROOT / path
    if not file_path.is_file():
        raise RuntimeError(f"missing file: {path}")
    text = file_path.read_text(encoding="utf-8", errors="strict")
    if needle not in text:
        raise RuntimeError(f"{path} does not contain: {needle}")


def reject(path: str, needle: str) -> None:
    file_path = ROOT / path
    if not file_path.is_file():
        return
    text = file_path.read_text(encoding="utf-8", errors="strict")
    if needle in text:
        raise RuntimeError(f"{path} still contains forbidden text: {needle}")


def main() -> int:
    require("tools/templates/bareiron_storage.h", "BAREIRON_STORAGE_PAGE_SIZE       2048U")
    require("tools/templates/bareiron_storage.h", "BAREIRON_STORAGE_IO_BUFFER_SIZE  (32U * 1024U)")
    require("tools/templates/bareiron_storage.c", "JOURNAL_COMPACT_BYTES (256U * 1024U)")
    require("tools/templates/bareiron_storage.c", "JOURNAL_FSYNC_BATCHES 4U")
    require("tools/templates/serialize_esp.c", "bareiron_storage_flush_on_interval")
    require("tools/bootstrap_bareiron.py", "_patch_serialize")
    require("tools/bootstrap_bareiron.py", "bareiron_storage.c")
    require("src/external_world.c", "WORLD_NAND_MAX_TRANSFER_SIZE (32 * 1024)")
    require("src/external_world.c", "SPI_NAND_IO_MODE_QIO")
    require("src/world_admin.c", "BAREIRON_STORAGE_ADMIN_DMA_SIZE")
    require("sdkconfig.defaults", "CONFIG_FATFS_PER_FILE_CACHE=y")
    require("sdkconfig.defaults", "CONFIG_FATFS_ALLOC_PREFER_EXTRAM=n")
    require("sdkconfig.defaults", "CONFIG_FATFS_IMMEDIATE_FSYNC=n")
    require("sdkconfig.defaults", "CONFIG_NAND_FLASH_VERIFY_WRITE=n")
    reject("src/CMakeLists.txt", "EMBED_FILES")
    reject("src/external_world.c", "const spi_nand_flash_config_t")

    generated = ROOT / "components" / "bareiron"
    if generated.is_dir():
        require("components/bareiron/src/bareiron_storage.c", "JOURNAL_MAGIC")
        require("components/bareiron/include/bareiron_storage.h", "BAREIRON_STORAGE_PAGE_SIZE")
        require("components/bareiron/src/serialize.c", "bareiron_storage_mark_blocks")

    print("v14.6 incremental storage static validation passed")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except RuntimeError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
