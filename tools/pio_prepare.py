"""PlatformIO pre-build hook: fetch bareiron and verify generated registries."""

from __future__ import annotations

import sys
from pathlib import Path

# PlatformIO executes extra_scripts through SCons' exec(), where __file__ may
# be absent. Import the PlatformIO environment first and derive the tools path
# from PROJECT_DIR instead of relying unconditionally on __file__.
try:
    Import("env")  # type: ignore[name-defined]  # noqa: F821
except NameError:
    env = None

if "__file__" in globals():
    SCRIPT_DIR = Path(__file__).resolve().parent
elif env is not None:
    SCRIPT_DIR = Path(env.subst("$PROJECT_DIR")).resolve() / "tools"
else:
    SCRIPT_DIR = Path.cwd().resolve() / "tools"

if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from bootstrap_bareiron import ensure_bareiron  # noqa: E402


def prepare() -> None:
    component = ensure_bareiron()
    missing = [
        path for path in (
            component / "src" / "registries.c",
            component / "include" / "registries.h",
        )
        if not path.exists()
    ]
    if missing:
        print("\nERROR: bareiron registry sources have not been generated.")
        print("Run this once from the project directory:")
        print("    python tools/generate_registries.py\n")
        raise RuntimeError("run python tools/generate_registries.py before building")


if env is not None:
    prepare()
