#!/usr/bin/env python3
"""Compile the real menu-frame stretch with aurora's matrix code and check
where each vertex of a small model ends up."""
import json
from pathlib import Path
from net_test_support import build_dir, standalone_compile_args
import subprocess
import tempfile

root = Path(__file__).resolve().parent.parent
entries = json.loads((build_dir(root) / "compile_commands.json").read_text())
entry = next(e for e in entries if e["file"].endswith("/pc/vtxstretch.c"))
assert "melee_game.dir" in entry["command"], "vtxstretch.c needs the disc-aware game compiler"
args = standalone_compile_args(entry)
mtx = root / "extern/aurora/lib/dolphin/mtx"
libm = root / "src/pc/libm"
# The game's own trig, which compat.h (pc_trig.h) puts behind sinf, cosf and tanf.
trig = [libm / f"pc_{name}.c" for name in
        ("tanf", "tandf", "sinf", "sindf", "cosf", "cosdf", "rem_pio2f", "rem_pio2_large")]
with tempfile.TemporaryDirectory(prefix="melee-vtxstretch-test-") as directory:
    exe = Path(directory) / "vtxstretch_test"
    subprocess.run(args + ["-UNDEBUG", "-no-pie", str(root / "tools/test_vtxstretch.c"),
                          str(mtx / "mtx.c"), str(mtx / "mtxvec.c"), str(mtx / "vec.c")]
                   + [str(source) for source in trig] + ["-lm", "-o", str(exe)],
                   cwd=entry["directory"], check=True)
    subprocess.run([str(exe)], check=True)
