#!/usr/bin/env python3
"""Host-side validation for the v14.7 Bareiron chunk optimizations."""

from __future__ import annotations

import importlib.util
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TEMPLATES = ROOT / "tools" / "templates"


def require(path: Path, *needles: str) -> None:
    if not path.exists():
        raise RuntimeError(f"missing file: {path.relative_to(ROOT)}")
    text = path.read_text(encoding="utf-8")
    for needle in needles:
        if needle not in text:
            raise RuntimeError(
                f"{path.relative_to(ROOT)} does not contain: {needle}"
            )


def run(command: list[str], cwd: Path | None = None) -> None:
    subprocess.run(command, cwd=cwd, check=True)


def write_stubs(root: Path) -> None:
    (root / "freertos").mkdir(parents=True)
    (root / "globals.h").write_text(
        """#pragma once
#include <stdint.h>
#define MAX_PLAYERS 16
#define MAX_BLOCK_CHANGES 20000
#define ALLOW_CHESTS 1
typedef struct { short x; uint8_t y; short z; uint8_t block; } BlockChange;
typedef struct { int client_fd; } PlayerData;
extern BlockChange block_changes[MAX_BLOCK_CHANGES];
extern int block_changes_count;
extern PlayerData player_data[MAX_PLAYERS];
extern uint32_t world_seed;
""",
        encoding="utf-8",
    )
    (root / "registries.h").write_text(
        "#pragma once\n#define B_chest 2\n#define B_torch 3\n",
        encoding="utf-8",
    )
    (root / "esp_heap_caps.h").write_text(
        """#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
#define MALLOC_CAP_DMA 8
static inline void *heap_caps_malloc(size_t n, unsigned caps)
{ (void)caps; return malloc(n); }
""",
        encoding="utf-8",
    )
    (root / "esp_log.h").write_text(
        """#pragma once
#define ESP_LOGI(tag,fmt,...) ((void)0)
#define ESP_LOGW(tag,fmt,...) ((void)0)
#define ESP_LOGE(tag,fmt,...) ((void)0)
""",
        encoding="utf-8",
    )
    (root / "freertos" / "FreeRTOS.h").write_text(
        "#pragma once\n#define portMAX_DELAY 0xffffffffu\n#define pdTRUE 1\n",
        encoding="utf-8",
    )
    (root / "freertos" / "semphr.h").write_text(
        """#pragma once
#include <stdlib.h>
typedef void *SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void){return malloc(1);}
static inline int xSemaphoreTake(SemaphoreHandle_t s,unsigned t)
{(void)s;(void)t;return 1;}
static inline int xSemaphoreGive(SemaphoreHandle_t s){(void)s;return 1;}
""",
        encoding="utf-8",
    )
    (root / "tools.h").write_text(
        """#pragma once
#include <sys/types.h>
ssize_t send_all(int fd, const void *buf, ssize_t len);
""",
        encoding="utf-8",
    )


def compile_and_run_modules(temp: Path) -> None:
    test = temp / "module_test.c"
    test.write_text(
        """#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "globals.h"
#include "bareiron_block_index.h"
#include "bareiron_chunk_cache.h"
#include "bareiron_recent_chunks.h"
BlockChange block_changes[MAX_BLOCK_CHANGES];
int block_changes_count;
PlayerData player_data[MAX_PLAYERS];
uint32_t world_seed=1234;
int main(void){
 memset(block_changes,0xff,sizeof(block_changes));
 block_changes_count=4;
 block_changes[0]=(BlockChange){.x=1,.y=2,.z=3,.block=9};
 block_changes[1]=(BlockChange){.x=17,.y=5,.z=2,.block=10};
 block_changes[2]=(BlockChange){.x=-1,.y=6,.z=-17,.block=11};
 block_changes[3]=(BlockChange){.x=2,.y=7,.z=4,.block=12};
 assert(bareiron_block_index_get(1,2,3)==9);
 assert(bareiron_block_index_get(-1,6,-17)==11);
 bareiron_block_index_iter_t it; int idx,count=0;
 bareiron_block_index_iter_begin(0,0,&it);
 while(bareiron_block_index_iter_next(&it,&idx)){assert(idx==0||idx==3);count++;}
 assert(count==2);
 block_changes[0].block=13;
 bareiron_block_index_invalidate(1,3);
 assert(bareiron_block_index_get(1,2,3)==13);
 uint8_t in[4096],out[4096],biome=0; memset(in,0x5a,sizeof(in));
 bareiron_chunk_cache_store(0,0,0,in,4);
 assert(bareiron_chunk_cache_load(0,0,0,out,&biome));
 assert(biome==4 && memcmp(in,out,sizeof(in))==0);
 bareiron_chunk_cache_invalidate_block(1,1);
 assert(!bareiron_chunk_cache_load(0,0,0,out,&biome));
 player_data[0].client_fd=7; bareiron_recent_chunks_reset(&player_data[0]);
 assert(!bareiron_recent_chunks_seen_or_add(&player_data[0],1,1));
 assert(bareiron_recent_chunks_seen_or_add(&player_data[0],1,1));
 for(int i=0;i<64;i++)
   (void)bareiron_recent_chunks_seen_or_add(&player_data[0],(short)(100+i),0);
 assert(!bareiron_recent_chunks_seen_or_add(&player_data[0],1,1));
 puts("module tests ok"); return 0;
}
""",
        encoding="utf-8",
    )
    executable = temp / "module_test"
    run(
        [
            "gcc", "-std=gnu11", "-O2",
            f"-I{temp}", f"-I{TEMPLATES}",
            str(test),
            str(TEMPLATES / "bareiron_chunk_cache.c"),
            str(TEMPLATES / "bareiron_block_index.c"),
            str(TEMPLATES / "bareiron_recent_chunks.c"),
            "-o", str(executable),
        ]
    )
    run([str(executable)])


def compile_and_run_stream(temp: Path) -> None:
    test = temp / "stream_test.c"
    test.write_text(
        """#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "bareiron_chunk_stream.h"
static uint8_t sink[100000]; static size_t sink_used;
ssize_t send_all(int fd,const void *buf,ssize_t len){
 ssize_t b=bareiron_chunk_stream_write(fd,buf,len);
 if(b!=BAREIRON_CHUNK_STREAM_BYPASS) return b;
 memcpy(sink+sink_used,buf,(size_t)len); sink_used+=(size_t)len; return len;
}
int main(void){
 uint8_t a[12000],b[23000];
 for(size_t i=0;i<sizeof(a);i++)a[i]=(uint8_t)i;
 for(size_t i=0;i<sizeof(b);i++)b[i]=(uint8_t)(255-i);
 assert(bareiron_chunk_stream_begin(3));
 assert(send_all(3,a,sizeof(a))==(ssize_t)sizeof(a));
 assert(send_all(3,b,sizeof(b))==(ssize_t)sizeof(b));
 assert(sink_used==32768);
 assert(bareiron_chunk_stream_end(3)==0);
 assert(sink_used==sizeof(a)+sizeof(b));
 assert(memcmp(sink,a,sizeof(a))==0);
 assert(memcmp(sink+sizeof(a),b,sizeof(b))==0);
 puts("stream test ok"); return 0;
}
""",
        encoding="utf-8",
    )
    executable = temp / "stream_test"
    run(
        [
            "gcc", "-std=gnu11", "-O2",
            f"-I{temp}", f"-I{TEMPLATES}",
            str(test), str(TEMPLATES / "bareiron_chunk_stream.c"),
            "-o", str(executable),
        ]
    )
    run([str(executable)])


def test_bootstrap_send_all_patch(temp: Path) -> None:
    """Regression test for #ifdef branches inside upstream send_all()."""
    spec = importlib.util.spec_from_file_location(
        "bootstrap_bareiron_test", ROOT / "tools" / "bootstrap_bareiron.py"
    )
    if spec is None or spec.loader is None:
        raise RuntimeError("could not load bootstrap_bareiron.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)

    source = temp / "tools_patch_test.c"
    source.write_text(
        r'''#include "tools.h"
ssize_t send_all (int client_fd, const void *buf, ssize_t len) {
    ssize_t sent = 0;
    while (sent < len) {
#ifdef _WIN32
        if (client_fd >= 0) {
#else
        if (client_fd >= 0) {
#endif
            sent = len;
        }
    }
    return sent;
}
''',
        encoding="utf-8",
    )
    module._patch_tools(source)
    module._patch_tools(source)
    patched = source.read_text(encoding="utf-8")
    if patched.count('#include "bareiron_chunk_stream.h"') != 1:
        raise RuntimeError("tools include patch is not idempotent")
    if patched.count("bareiron_chunk_stream_write(client_fd, buf, len)") != 1:
        raise RuntimeError("send_all hook patch is not idempotent")



def test_bootstrap_procedures_patch(temp: Path) -> None:
    """Regression test for repeated fast-chunk patching of procedures.c."""
    spec = importlib.util.spec_from_file_location(
        "bootstrap_bareiron_procedures_test",
        ROOT / "tools" / "bootstrap_bareiron.py",
    )
    if spec is None or spec.loader is None:
        raise RuntimeError("could not load bootstrap_bareiron.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)

    source = temp / "procedures_patch_test.c"
    source.write_text(
        r'''#include "procedures.h"
void resetPlayerData (PlayerData *player) { (void)player; }
int reservePlayerData (int client_fd, uint8_t *uuid, char *name) {
    for (int i = 0; i < MAX_PLAYERS; i ++) {
        if (client_fd) {
            // Reset their recently visited chunk list
            for (int j = 0; j < VISITED_HISTORY; j ++) {
                player_data[i].visited_x[j] = 32767;
                player_data[i].visited_z[j] = 32767;
            }
            return 0;
        }
        if (uuid && name) {
            resetPlayerData(&player_data[i]);
            return 0;
        }
    }
    return 1;
}
uint8_t getBlockChange (short x, uint8_t y, short z) {
    (void)x; (void)y; (void)z; return 0xff;
}
uint8_t makeBlockChange (short x, uint8_t y, short z, uint8_t block) {
    (void)x; (void)y; (void)z;
    if (block) return 0;
    return 1;
}
void spawnPlayer (PlayerData *player) {
    float spawn_x = 0, spawn_y = 0, spawn_z = 0;
    float spawn_yaw = 0, spawn_pitch = 0;
    short _x = 0, _z = 0;
    sc_synchronizePlayerPosition(player->client_fd, spawn_x, spawn_y,
                                 spawn_z, spawn_yaw, spawn_pitch);
    task_yield();
    // Send spawn chunk first
    sc_chunkDataAndUpdateLight(player->client_fd, _x, _z);
    for (int i = -VIEW_DISTANCE; i <= VIEW_DISTANCE; i ++) {
        for (int j = -VIEW_DISTANCE; j <= VIEW_DISTANCE; j ++) {
            if (i == 0 && j == 0) continue;
            sc_chunkDataAndUpdateLight(player->client_fd, _x + i, _z + j);
        }
    }
    // Re-teleport player after all chunks have been sent
    sc_synchronizePlayerPosition(player->client_fd, spawn_x, spawn_y,
                                 spawn_z, spawn_yaw, spawn_pitch);
    task_yield(); // Check task timer between packets
}
''',
        encoding="utf-8",
    )

    module._patch_procedures(source)
    first = source.read_text(encoding="utf-8")
    if "BAREIRON_FAST_CHUNK_SPAWN_BEGIN" not in first:
        raise RuntimeError("procedures fast-chunk sequence was not inserted")

    # The generated comment contains "player's". The function-span scanner
    # must ignore apostrophes and braces inside comments on the second run.
    module._patch_procedures(source)
    second = source.read_text(encoding="utf-8")
    if first != second:
        raise RuntimeError("procedures patch is not idempotent")

    # Simulate an older v14.7 variant without explicit version markers and
    # with a non-const initial_radius. It must be recognized, not injected again.
    legacy = second.replace("/* BAREIRON_FAST_CHUNK_SPAWN_BEGIN", "/*")
    legacy = legacy.replace("    /* BAREIRON_FAST_CHUNK_SPAWN_END */\\n", "")
    legacy = legacy.replace("const int initial_radius", "int initial_radius")
    source.write_text(legacy, encoding="utf-8")
    module._patch_procedures(source)
    if source.read_text(encoding="utf-8") != legacy:
        raise RuntimeError("legacy fast-chunk procedures patch was duplicated")

def syntax_check_worldgen(temp: Path) -> None:
    source = temp / "worldgen_test.c"
    prefix = """#include <stdbool.h>
#include <stdint.h>
#define CHUNK_SIZE 8
#define B_torch 3
#define B_chest 2
#define ALLOW_CHESTS 1
typedef struct { short x,z; uint32_t hash; uint8_t biome; } ChunkAnchor;
typedef struct { int x,z; uint8_t y,variant; } ChunkFeature;
typedef struct { short x; uint8_t y; short z; uint8_t block; } BlockChange;
BlockChange block_changes[20000];
uint32_t getChunkHash(short x,short z){return (uint32_t)x^(uint32_t)z;}
uint8_t getChunkBiome(short x,short z){(void)x;(void)z;return 0;}
ChunkFeature getFeatureFromAnchor(ChunkAnchor a){(void)a;return (ChunkFeature){0};}
uint8_t getHeightAtFromAnchors(int x,int z,ChunkAnchor*a)
{(void)x;(void)z;(void)a;return 64;}
uint8_t getTerrainAtFromCache(int x,int y,int z,int rx,int rz,
 ChunkAnchor a,ChunkFeature f,uint8_t h)
{(void)x;(void)y;(void)z;(void)rx;(void)rz;(void)a;(void)f;(void)h;return 1;}
int div_floor(int x,int y){int q=x/y,r=x%y;return q-((r!=0)&&((r<0)!=(y<0)));}
#include "bareiron_chunk_cache.h"
#include "bareiron_block_index.h"
"""
    source.write_text(
        prefix + (TEMPLATES / "worldgen_tail_esp.c").read_text(encoding="utf-8"),
        encoding="utf-8",
    )
    run(
        [
            "gcc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
            "-fsyntax-only", f"-I{TEMPLATES}", str(source),
        ]
    )


def main() -> None:
    required = {
        "tools/bootstrap_bareiron.py": (
            "_patch_worldgen", "_patch_procedures", "_patch_tools",
            "bareiron_chunk_stream_begin", "bareiron_block_index_iter_begin",
        ),
        "tools/templates/worldgen_tail_esp.c": (
            "prepareChunkColumn", "bareiron_chunk_cache_load",
            "bareiron_block_index_iter_begin",
        ),
        "tools/templates/bareiron_chunk_cache.c": (
            "BAREIRON_CHUNK_CACHE_ENTRIES", "MALLOC_CAP_SPIRAM",
        ),
        "tools/templates/bareiron_block_index.c": (
            "BLOCK_INDEX_BUCKETS", "bareiron_chunk_cache_invalidate_block",
        ),
        "tools/templates/bareiron_chunk_stream.c": (
            "CHUNK_STREAM_PREFERRED_BYTES", "xSemaphoreTake",
        ),
        "tools/templates/bareiron_recent_chunks.c": (
            "BAREIRON_RECENT_CHUNK_HISTORY", "owner_fd",
        ),
    }
    for relative, needles in required.items():
        require(ROOT / relative, *needles)

    gcc = shutil.which("gcc")
    if gcc is None:
        print("Static project checks passed; gcc unavailable, host C tests skipped.")
        return

    with tempfile.TemporaryDirectory(prefix="bareiron-v147-test-") as directory:
        temp = Path(directory)
        write_stubs(temp)
        compile_and_run_modules(temp)
        compile_and_run_stream(temp)
        test_bootstrap_send_all_patch(temp)
        test_bootstrap_procedures_patch(temp)
        syntax_check_worldgen(temp)

    print("v14.7.2 chunk-loading validation passed")


if __name__ == "__main__":
    main()
