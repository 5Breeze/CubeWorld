#!/usr/bin/env python3
"""Fetch and patch the pinned bareiron source for ESP-IDF integration."""

from __future__ import annotations

import io
import re
import shutil
import sys
import tempfile
import urllib.request
import zipfile
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
COMPONENT_ROOT = PROJECT_ROOT / "components" / "bareiron"
CACHE_ROOT = PROJECT_ROOT / "tools" / ".cache"
PINNED_COMMIT = "ddb071c36f686832c580fc9b7b2fbfae8100bb32"
ARCHIVE_URL = f"https://codeload.github.com/p2r3/bareiron/zip/{PINNED_COMMIT}"
MARKER_FILE = COMPONENT_ROOT / ".esp32_integration_commit"


def _download(url: str) -> bytes:
    request = urllib.request.Request(
        url,
        headers={"User-Agent": "bareiron-esp32s3-platformio-bootstrap/1.0"},
    )
    with urllib.request.urlopen(request, timeout=120) as response:
        return response.read()


def _replace_once(text: str, old: str, new: str, label: str) -> str:
    if old not in text:
        if new in text:
            return text
        raise RuntimeError(f"bareiron patch point not found: {label}")
    return text.replace(old, new, 1)


def _patch_main(path: Path) -> None:
    text = path.read_text(encoding="utf-8")
    text = _replace_once(
        text,
        '#include "serialize.h"',
        '#include "serialize.h"\n#include "app_settings.h"\n#include "bareiron_esp.h"',
        "main include",
    )
    text, count = re.subn(
        r"\bint\s+main\s*\(\s*\)",
        "int bareiron_server_main (void)",
        text,
        count=1,
    )
    if count != 1 and "int bareiron_server_main (void)" not in text:
        raise RuntimeError("could not rename bareiron main()")

    # Upstream uses process-wide exit() on startup failures. In ESP-IDF this
    # server runs inside a managed FreeRTOS task, so return to the wrapper and
    # let server_runtime retry instead of terminating the firmware.
    text = text.replace("exit(EXIT_FAILURE);", "return EXIT_FAILURE;")

    login_line = "if (cs_loginStart(client_fd, uuid, name)) break;"
    login_guard_code = login_line + "\n" + r'''            char checked_name[17];
            memcpy(checked_name, name, 16);
            checked_name[16] = '\0';

            app_settings_t login_settings;
            app_settings_get(&login_settings);
            if (!app_settings_username_allowed(checked_name)) {
                printf("Rejected user %.16s: banned or not whitelisted\n", checked_name);
                recv_count = 0;
                return;
            }
            if (bareiron_esp_reserved_player_count() >= login_settings.max_players) {
                printf("Rejected user %.16s: configured player limit %u reached\n",
                       checked_name, (unsigned)login_settings.max_players);
                recv_count = 0;
                return;
            }'''
    if "bareiron_esp_reserved_player_count()" not in text:
        text = _replace_once(text, login_line, login_guard_code,
                             "login whitelist and capacity guard")

    if "bareiron_esp_mark_ready();" not in text:
        ready_pattern = re.compile(
            r"(for\s*\(\s*int\s+i\s*=\s*0\s*;\s*"
            r"i\s*<\s*MAX_PLAYERS\s*;\s*i\s*\+\+\s*\)\s*\{"
            r"\s*clients\[i\]\s*=\s*-1\s*;"
            r"\s*client_states\[i\s*\*\s*2\]\s*=\s*-1\s*;"
            r"\s*player_data\[i\]\.client_fd\s*=\s*-1\s*;"
            r"\s*\})",
            re.DOTALL,
        )
        text, ready_count = ready_pattern.subn(
            r"\1\n    bareiron_esp_mark_ready();", text, count=1
        )
        if ready_count != 1:
            raise RuntimeError("could not install bareiron readiness hook")

    text = text.replace(
        'printf("Rejected non-whitelisted user: %.16s\\n", checked_name);',
        'printf("Rejected user %.16s: banned or not whitelisted\\n", checked_name);',
    )

    # Remove bareiron's own ESP-IDF entry point.  This integration provides
    # src/app_main.c, so leaving the upstream app_main() would create a second
    # firmware entry point.  Locate the final ESP_PLATFORM block that contains
    # app_main instead of relying on the function formatting.
    app_main_index = text.rfind("void app_main")
    if app_main_index >= 0:
        marker_index = text.rfind("#ifdef ESP_PLATFORM", 0, app_main_index)
        if marker_index < 0:
            raise RuntimeError("could not locate upstream ESP app_main guard")
        text = text[:marker_index].rstrip() + "\n"

    path.write_text(text, encoding="utf-8", newline="\n")



def _patch_packets(path: Path) -> None:
    text = path.read_text(encoding="utf-8")
    if '#include "app_settings.h"' not in text:
        text = _replace_once(
            text,
            '#include "packets.h"',
            '#include "packets.h"\n#include "app_settings.h"',
            "packets settings include",
        )
    if '#include "bareiron_status.h"' not in text:
        text = _replace_once(
            text,
            '#include "app_settings.h"',
            '#include "app_settings.h"\n#include "bareiron_status.h"',
            "status module include",
        )

    # Delegate the server-list status response to a small integration module.
    # This keeps the pinned upstream packet code simple while reporting the
    # live online count and the runtime-configured maximum to Minecraft/PCL.
    status_marker = "// S->C Status Response (server list ping)"
    handshake_marker = "// C->S Handshake"
    status_start = text.find(status_marker)
    handshake_start = text.find(handshake_marker, status_start + 1)
    if status_start < 0 or handshake_start < 0:
        raise RuntimeError("could not locate status response function")
    status_impl = '''// S->C Status Response (server list ping)
int sc_statusResponse (int client_fd) {
    return bareiron_status_send(client_fd);
}

'''
    text = text[:status_start] + status_impl + text[handshake_start:]

    function_start = "int sc_loginPlay (int client_fd) {"
    runtime_setup = function_start + "\n    app_settings_t runtime_settings;\n    app_settings_get(&runtime_settings);"
    if "app_settings_t runtime_settings;" not in text:
        text = _replace_once(text, function_start, runtime_setup,
                             "runtime max-player settings")

    text = text.replace(
        "writeVarInt(client_fd, 47 + sizeVarInt(MAX_PLAYERS) + "
        "sizeVarInt(VIEW_DISTANCE) * 2);",
        "writeVarInt(client_fd, 47 + sizeVarInt(runtime_settings.max_players) + "
        "sizeVarInt(VIEW_DISTANCE) * 2);",
        1,
    )
    max_line = "writeVarInt(client_fd, MAX_PLAYERS);"
    runtime_line = "writeVarInt(client_fd, runtime_settings.max_players);"
    if runtime_line not in text:
        text = _replace_once(text, max_line, runtime_line,
                             "login packet runtime max players")

    required = (
        "return bareiron_status_send(client_fd);",
        "sizeVarInt(runtime_settings.max_players)",
        "writeVarInt(client_fd, runtime_settings.max_players);",
    )
    if not all(item in text for item in required):
        raise RuntimeError("could not patch status/max players into packets")
    path.write_text(text, encoding="utf-8", newline="\n")

def _remove_guarded_block_containing(
    text: str, needle: str, guard_token: str, label: str
) -> str:
    """Remove the preprocessor block containing *needle*.

    Upstream indents preprocessor directives inside functions, so matching a
    literal ``\n#ifdef`` is fragile.  Track nested #if/#endif directives
    instead and remove the nearest active block whose opener contains the
    requested guard token.
    """
    if needle not in text:
        return text

    lines = text.splitlines(keepends=True)
    target_index = next(
        (index for index, line in enumerate(lines) if needle in line),
        None,
    )
    if target_index is None:
        return text

    directive = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")
    stack: list[tuple[int, str]] = []
    for index, line in enumerate(lines[: target_index + 1]):
        match = directive.match(line)
        if not match:
            continue
        kind = match.group(1)
        if kind in {"if", "ifdef", "ifndef"}:
            stack.append((index, line))
        elif kind == "endif" and stack:
            stack.pop()

    opener_index = next(
        (index for index, line in reversed(stack) if guard_token in line),
        None,
    )
    if opener_index is None:
        raise RuntimeError(f"could not locate guarded block: {label}")

    depth = 0
    end_index = None
    for index in range(opener_index, len(lines)):
        match = directive.match(lines[index])
        if not match:
            continue
        kind = match.group(1)
        if kind in {"if", "ifdef", "ifndef"}:
            depth += 1
        elif kind == "endif":
            depth -= 1
            if depth == 0:
                end_index = index
                break

    if end_index is None:
        raise RuntimeError(f"unterminated guarded block: {label}")

    del lines[opener_index : end_index + 1]
    result = "".join(lines)
    if needle in result:
        raise RuntimeError(f"could not remove guarded block: {label}")
    return result


def _patch_serialize(path: Path) -> None:
    text = path.read_text(encoding="utf-8")
    text = re.sub(
        r'^\s*#\s*include\s+"esp_littlefs\.h"\s*$',
        "",
        text,
        count=1,
        flags=re.MULTILINE,
    )
    text, path_count = re.subn(
        r'^\s*#\s*define\s+FILE_PATH\s+"/littlefs/world\.bin"\s*$',
        '#define FILE_PATH "/world/world.bin"',
        text,
        count=1,
        flags=re.MULTILINE,
    )
    if path_count != 1 and '#define FILE_PATH "/world/world.bin"' not in text:
        raise RuntimeError("could not redirect upstream world file path")

    text = _remove_guarded_block_containing(
        text,
        "esp_vfs_littlefs_register",
        "ESP_PLATFORM",
        "upstream LittleFS mount",
    )
    path.write_text(text, encoding="utf-8", newline="\n")


def _patch_globals_header(path: Path) -> None:
    text = path.read_text(encoding="utf-8")
    text, count = re.subn(r"^#define MAX_PLAYERS\s+\d+\s*$",
                          "#define MAX_PLAYERS 16", text,
                          count=1, flags=re.MULTILINE)
    if count != 1 and "#define MAX_PLAYERS 16" not in text:
        raise RuntimeError("could not set MAX_PLAYERS")

    feature_block = r'''
#ifdef ESP_PLATFORM
#ifndef SYNC_WORLD_TO_DISK
#define SYNC_WORLD_TO_DISK
#endif
#ifndef DISK_SYNC_BLOCKS_ON_INTERVAL
#define DISK_SYNC_BLOCKS_ON_INTERVAL
#endif
#endif
'''
    if "#ifndef DISK_SYNC_BLOCKS_ON_INTERVAL" not in text:
        guard = "#define H_GLOBALS\n"
        text = _replace_once(text, guard, guard + feature_block,
                             "globals feature block")
    path.write_text(text, encoding="utf-8", newline="\n")


def _patch_globals_source(path: Path) -> None:
    text = path.read_text(encoding="utf-8")
    attr_block = r'''
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define BAREIRON_EXT_RAM EXT_RAM_BSS_ATTR
#else
#define BAREIRON_EXT_RAM
#endif
'''
    if "#define BAREIRON_EXT_RAM" not in text:
        text = _replace_once(text, '#include "globals.h"',
                             '#include "globals.h"\n' + attr_block,
                             "PSRAM attribute include")
    text = text.replace("#define TASK_YIELD_INTERVAL 1000 * 1000",
                        "#define TASK_YIELD_INTERVAL 2000")
    replacements = {
        "BlockChange block_changes[MAX_BLOCK_CHANGES];":
            "BAREIRON_EXT_RAM BlockChange block_changes[MAX_BLOCK_CHANGES];",
        "PlayerData player_data[MAX_PLAYERS];":
            "BAREIRON_EXT_RAM PlayerData player_data[MAX_PLAYERS];",
        "MobData mob_data[MAX_MOBS];":
            "BAREIRON_EXT_RAM MobData mob_data[MAX_MOBS];",
    }
    for old, new in replacements.items():
        if new not in text:
            text = _replace_once(text, old, new, old)
    path.write_text(text, encoding="utf-8", newline="\n")


def _write_component_cmake(root: Path) -> None:
    """Write an ESP-IDF-safe component CMake file.

    ESP-IDF reads component CMakeLists.txt once in CMake script mode while
    discovering requirements. CONFIGURE_DEPENDS is not valid in that mode,
    so use a plain glob rooted at the component directory.
    """
    (root / "CMakeLists.txt").write_text(
        '''file(GLOB BAREIRON_SOURCES "${CMAKE_CURRENT_LIST_DIR}/src/*.c")

idf_component_register(
    SRCS ${BAREIRON_SOURCES}
    INCLUDE_DIRS "include"
    REQUIRES app_settings freertos esp_timer lwip nvs_flash esp_wifi esp_event esp_netif esp_system
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -O2
    -Wno-format
    -Wno-sign-compare
    -Wno-unused-variable
)
target_link_libraries(${COMPONENT_LIB} PUBLIC m)
''',
        encoding="utf-8",
        newline="\n",
    )


def _write_adapter_files(root: Path) -> None:
    (root / "include" / "bareiron_esp.h").write_text(
        '''#pragma once

#include <stdbool.h>
#include <stdint.h>

void bareiron_esp_run(void);
void bareiron_esp_mark_ready(void);
bool bareiron_esp_is_ready(void);
uint8_t bareiron_esp_player_count(void);
uint8_t bareiron_esp_reserved_player_count(void);
''', encoding="utf-8", newline="\n")

    (root / "src" / "bareiron_esp.c").write_text(
        '''#include "bareiron_esp.h"

#include "globals.h"

extern int bareiron_server_main(void);

static volatile bool s_ready;

void bareiron_esp_run(void)
{
    s_ready = false;
    (void)bareiron_server_main();
    s_ready = false;
}

void bareiron_esp_mark_ready(void)
{
    s_ready = true;
}

bool bareiron_esp_is_ready(void)
{
    return s_ready;
}

uint8_t bareiron_esp_reserved_player_count(void)
{
    if (!s_ready) {
        return 0;
    }

    uint8_t count = 0;
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (player_data[i].client_fd != -1) {
            ++count;
        }
    }
    return count;
}

uint8_t bareiron_esp_player_count(void)
{
    if (!s_ready) {
        return 0;
    }

    uint8_t count = 0;
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (player_data[i].client_fd == -1) {
            continue;
        }
        if ((player_data[i].flags & 0x20U) != 0U) {
            continue;
        }
        ++count;
    }
    return count;
}
''', encoding="utf-8", newline="\n")

    (root / "include" / "bareiron_status.h").write_text(
        '''#pragma once

int bareiron_status_send(int client_fd);
''', encoding="utf-8", newline="\n")

    (root / "src" / "bareiron_status.c").write_text(
        '''#include "bareiron_status.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_settings.h"
#include "bareiron_esp.h"
#include "globals.h"
#include "tools.h"
#include "varnum.h"

/*
 * Minecraft server-list status response.
 *
 * Keep the JSON in small chunks so the ESP32 does not need a large temporary
 * allocation. The launcher/client reads players.online and players.max and
 * renders them as the familiar "online / maximum" value in the server list.
 */
int bareiron_status_send(int client_fd)
{
    static const char version_json[] =
        "{\\\"version\\\":{\\\"name\\\":\\\"1.21.8\\\",\\\"protocol\\\":772},";
    static const char description_json[] =
        "\\\"description\\\":{\\\"text\\\":\\\"";
    static const char footer_json[] = "\\\"}}";

    app_settings_t settings;
    app_settings_get(&settings);

    const unsigned online = (unsigned)bareiron_esp_player_count();
    const unsigned maximum = (unsigned)settings.max_players;

    char players_json[64];
    const int players_len = snprintf(
        players_json,
        sizeof(players_json),
        "\\\"players\\\":{\\\"max\\\":%u,\\\"online\\\":%u},",
        maximum,
        online
    );
    if (players_len < 0 || (size_t)players_len >= sizeof(players_json)) {
        return 1;
    }

    const size_t json_len =
        (sizeof(version_json) - 1U) +
        (size_t)players_len +
        (sizeof(description_json) - 1U) +
        (size_t)motd_len +
        (sizeof(footer_json) - 1U);

    if (json_len > UINT16_MAX) {
        return 1;
    }

    writeVarInt(client_fd, 1 + (int)json_len + sizeVarInt((int)json_len));
    writeByte(client_fd, 0x00);
    writeVarInt(client_fd, (int)json_len);
    send_all(client_fd, version_json, sizeof(version_json) - 1U);
    send_all(client_fd, players_json, (size_t)players_len);
    send_all(client_fd, description_json, sizeof(description_json) - 1U);
    send_all(client_fd, motd, (size_t)motd_len);
    send_all(client_fd, footer_json, sizeof(footer_json) - 1U);
    return 0;
}
''', encoding="utf-8", newline="\n")

    _write_component_cmake(root)

def _patch_component(root: Path) -> None:
    _patch_main(root / "src" / "main.c")
    _patch_packets(root / "src" / "packets.c")
    _patch_serialize(root / "src" / "serialize.c")
    _patch_globals_header(root / "include" / "globals.h")
    _patch_globals_source(root / "src" / "globals.c")
    _write_adapter_files(root)
    marker = root / ".esp32_integration_commit"
    marker.write_text(PINNED_COMMIT + "\n", encoding="ascii")


def ensure_bareiron(force: bool = False) -> Path:
    if not force and MARKER_FILE.exists():
        if MARKER_FILE.read_text(encoding="ascii").strip() == PINNED_COMMIT:
            # Repair integration-owned files in place. This upgrades projects
            # generated by older bundles without redownloading Bareiron or
            # regenerating the Minecraft registries.
            _patch_main(COMPONENT_ROOT / "src" / "main.c")
            _patch_packets(COMPONENT_ROOT / "src" / "packets.c")
            _write_adapter_files(COMPONENT_ROOT)
            return COMPONENT_ROOT

    CACHE_ROOT.mkdir(parents=True, exist_ok=True)
    archive_path = CACHE_ROOT / f"bareiron-{PINNED_COMMIT}.zip"
    if not archive_path.exists():
        print(f"Downloading bareiron {PINNED_COMMIT} ...")
        archive_path.write_bytes(_download(ARCHIVE_URL))

    with tempfile.TemporaryDirectory(prefix="bareiron-bootstrap-") as temp_dir:
        temp_root = Path(temp_dir)
        with zipfile.ZipFile(archive_path) as archive:
            archive.extractall(temp_root)
        extracted_dirs = [path for path in temp_root.iterdir() if path.is_dir()]
        if len(extracted_dirs) != 1:
            raise RuntimeError("unexpected bareiron archive layout")
        extracted = extracted_dirs[0]
        _patch_component(extracted)

        if COMPONENT_ROOT.exists():
            shutil.rmtree(COMPONENT_ROOT)
        COMPONENT_ROOT.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(extracted, COMPONENT_ROOT)

    print(f"bareiron component ready at {COMPONENT_ROOT}")
    return COMPONENT_ROOT


if __name__ == "__main__":
    try:
        ensure_bareiron(force="--force" in sys.argv)
    except Exception as exc:  # noqa: BLE001 - CLI should print actionable errors
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
