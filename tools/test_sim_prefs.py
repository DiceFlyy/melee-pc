#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Every local preference the game code reads must be pinned for netplay.

A pc_is_*/pc_get_* call in src/melee or src/sysdolphin reads a setting of
this machine. If it steers the simulation and differs between two peers,
they desync on the first frame it matters (UCF did exactly this before it
was forced on in sessions). So each one is listed here as either pinned (its
getter returns an agreed value while pc_net_deterministic() is true) or
presentation (it changes what is drawn, never sim state). A new call fails
this test until someone decides which it is."""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

PINNED = {
    "pc_is_ucf_enabled": "forced on in launcher.cpp",
    "pc_is_free_camera_enabled": "forced off in launcher.cpp",
    "pc_is_unlock_all_enabled": "RULES (pc_net_rules)",
    "pc_is_frozen_stadium_enabled": "RULES (pc_net_rules)",
}
PRESENTATION = {
    "pc_get_hud_mode": "widescreen HUD placement (ifall.c)",
    "pc_get_net_target": "prefills the connect-code entry (gmonlinemode.c)",
}

found = {}
for d in ("src/melee", "src/sysdolphin"):
    for path in (ROOT / d).rglob("*.c"):
        for m in re.finditer(r"\b(pc_(?:is|get)_[a-z0-9_]+)\s*\(", path.read_text(errors="replace")):
            found.setdefault(m.group(1), path.relative_to(ROOT))

unknown = sorted(n for n in found if n not in PINNED and n not in PRESENTATION)
for n in unknown:
    print(f"FAIL: {n} (first in {found[n]}) is neither pinned nor presentation-only")
if unknown:
    sys.exit(1)

# The pinned getters must actually consult the session.
launcher = (ROOT / "src/pc/launcher.cpp").read_text()
for name in ("pc_is_ucf_enabled", "pc_is_free_camera_enabled"):
    body = re.search(r'extern "C" bool ' + name + r"\(void\) \{(.*?)\n\}", launcher, re.S)
    if not body or "pc_net_deterministic()" not in body.group(1):
        print(f"FAIL: {name} no longer checks pc_net_deterministic()")
        sys.exit(1)

# Widescreen is presentation: the camera objects, every query of them and
# everything the simulation reads keep their 4:3 values, and the picture is
# only widened as it is drawn (setupNormalCamera). So every place game code
# touches the screen shape is listed here, keyed by (file, function), with
# what kind of use it is. Like the getters above, a new use fails until
# someone decides what it is; a listed use that disappears fails too.
# Helpers whose answer depends on the window's aspect count as uses too, so
# a caller is listed like any other site.
WIDE_HELPERS = ("ftDrawCommon_InWideFrame", "ifMagnify_InWideFrame")
ASPECT = re.compile(
    r"\b(pc_widescreen_\w+|PC_COBJ_FILL_FRAME|GXGetProjectionv|GXGetViewportv|AuroraGet\w*Size|"
    + "|".join(WIDE_HELPERS) + r")\b")
# A write into a camera object's projection: its address taken, or assigned.
CAMERA_WRITE = re.compile(
    r"&\s*\w+\s*->\s*projection_param\b|\b\w+\s*->\s*projection_param[\w.\[\]]*\s*[-+*/]?=(?!=)")
SITES = {
    # Draw code that has to agree with the widened projection.
    ("src/sysdolphin/baselib/cobj.c", "HSD_CObjEraseScreen"): "RENDER",
    ("src/sysdolphin/baselib/cobj.c", "setupNormalCamera"): "RENDER",
    ("src/sysdolphin/baselib/fog.c", "HSD_FogSet"): "RENDER",
    ("src/sysdolphin/baselib/fog.c", "HSD_FogInit"): "RENDER",
    ("src/sysdolphin/baselib/fog.c", "HSD_FogAdjInit"): "RENDER",
    ("src/sysdolphin/baselib/psdisp.c", "psDispParticles"): "RENDER",
    ("src/melee/lb/lbrefract.c", "lbRefract_8002247C"): "RENDER",
    ("src/melee/gr/grizumi.c", "grIzumi_801CCEA0"): "RENDER",
    ("src/melee/gr/grpstadium.c", "fn_801D2ED0"): "RENDER",
    ("src/melee/gr/grpstadium.c", "grStadium_801D2FD0"): "RENDER",
    ("src/melee/gr/grpstadium.c", "grStadium_801D3084"): "RENDER",
    ("src/melee/ft/ftdrawcommon.c", "ftDrawCommon_InWideFrame"): "RENDER",
    ("src/melee/ft/ftdrawcommon.c", "ftDrawCommon_80080E18"): "RENDER",
    ("src/melee/if/ifmagnify.c", "ifMagnify_InWideFrame"): "RENDER",
    ("src/melee/if/ifmagnify.c", "ifMagnify_802FB8C0"): "RENDER",
    # HUD anchors, written once as a fight scene starts.
    ("src/melee/if/ifall.c", "ifAll_802F343C"): "SCENE_ENTRY",
    ("src/melee/if/ifall.c", "ifAll_802F370C"): "SCENE_ENTRY",
    # Which scenes widen.
    ("src/melee/gm/gmscene.c", "gm_801A4B88"): "POLICY",
    # Menu art reshaped as it is built (on entry, and again on return from
    # Rules or Name Entry, which finds it done), so it reaches the widened
    # picture's edges: loaded vertex data, which nothing but drawing reads.
    ("src/melee/mn/mncharsel.c", "mnCharSel_802640A0"): "MODEL",
    # Cameras that must cover the whole frame: the bit is set unconditionally.
    ("src/melee/if/ifmagnify.c", "ifMagnify_802FC618"): "FLAG",
    ("src/melee/lb/lbbgflash.c", "lbBgFlash_800208EC"): "FLAG",
    ("src/melee/lb/lbbgflash.c", "lbBgFlash_800209F4"): "FLAG",
    ("src/melee/lb/lbspdisplay.c", "lb_800138EC"): "FLAG",
    ("src/melee/gm/gm_1832.c", "fn_80185A0C_Tail"): "FLAG",
    # No callers; kept listed rather than deleted.
    ("src/melee/if/ifnet.c", "ifNet_Create"): "DEAD",
}
# Fighter, item, player, camera, map and menu code is simulation (menus run
# in lockstep online): screen shape may appear there only where listed.
SIM_DIRS = ("src/melee/mn/", "src/melee/ft/", "src/melee/it/", "src/melee/pl/",
            "src/melee/cm/", "src/melee/mp/")
# Each exception gives its reason and, where the function does other work,
# the one shape its use of the screen shape may take.
SIM_DIR_EXCEPTIONS = {
    ("src/melee/mn/mncharsel.c", "mnCharSel_802640A0"): (
        "character select build: moves the menu frame's vertices, never its joints, which are "
        "what the cursor and the menu logic read",
        r"pc_widescreen_extend_frame\s*\(\s*mnCharSel_804D6CC0\s*,\s*"
        r"GET_COBJ\s*\(\s*mnCharSel_804D6CB8\s*\)\s*,\s*GS_CSS\s*\)\s*;"),
    ("src/melee/ft/ftdrawcommon.c", "ftDrawCommon_InWideFrame"): (
        "only answers whether a fighter is inside the widened picture", None),
    ("src/melee/ft/ftdrawcommon.c", "ftDrawCommon_80080E18"): (
        "fighter draw callback: only decides whether to draw, after the 4:3 test has run",
        r"if\s*\(\s*!\s*visible\s*&&\s*!\s*fp\s*->\s*is_sleeping\s*\)\s*\{\s*"
        r"visible\s*=\s*ftDrawCommon_InWideFrame\s*\(\s*fp\s*\)\s*;\s*\}"),
}
# What these return or write is read by the simulation; it must not depend
# on the screen shape.
SIM_READS = {
    "Camera_80029124", "Camera_800307D0", "Camera_80030BBC", "Camera_80030CD8",
    "Camera_80030CFC", "Camera_8003118C", "lbVector_WorldToScreen",
    "ftLib_UpdateScreenVisibility", "ftLib_IsOffscreen", "ifMagnify_802FB6E8",
    "ifMagnify_802FB73C", "ifMagnify_802FC998", "ifMagnify_IsOffscreenForDamage",
    "ifMagnify_802FB8C0", "ifMagnify_802FBBDC", "fn_8025A310",
}
SIM_READS_EXCEPTIONS = {
    ("src/melee/if/ifmagnify.c", "ifMagnify_802FB8C0"): (
        "only decides whether the bubble is drawn; state.edge and is_offscreen are written as before",
        r"if\s*\(\s*!\s*ifMagnify_InWideFrame\s*\(\s*&\s*\w+\s*\)\s*\)\s*\{\s*"
        r"HSD_GObj_JObjCallback\s*\(\s*\w+\s*,\s*\w+\s*\)\s*;\s*\}"),
}
C_KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "do", "else", "case",
              "goto", "defined", "_Static_assert", "__attribute__", "asm", "__asm__"}


def code_only(text):
    """The text with comments and string and character literals blanked,
    newlines kept, so offsets and line numbers still match the file."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j, n)
            if j < n and text[j] == c:
                j += 1
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


# What the PC build defines (CMakeLists.txt) and leaves undefined; any other
# condition is unknown, and then its first arm is taken.
DEFINED = {"TARGET_PC", "MELEE_PC", "__GNUC__"}
UNDEFINED = {"MUST_MATCH", "M2C", "LINT", "__MWERKS__", "__cplusplus"}
CONDITIONAL = re.compile(r"[ \t]*#[ \t]*(if|ifdef|ifndef|elif|elifdef|elifndef|else|endif)\b")
PARAMS = r"\([^;{}()]*(?:\([^;{}()]*\)[^;{}()]*)*\)"
HEADER = re.compile(r"(?:\(\s*([A-Za-z_]\w*)\s*\)|\b([A-Za-z_]\w*))\s*" + PARAMS + r"\s*$")


def macro(name):
    return True if name in DEFINED else False if name in UNDEFINED else None


def condition(expr):
    """Whether an #if expression holds in the PC build: True, False or None."""
    expr = expr.strip()
    if "||" in expr:
        values = [condition(part) for part in expr.split("||")]
        return True if True in values else False if all(v is False for v in values) else None
    if "&&" in expr:
        values = [condition(part) for part in expr.split("&&")]
        return False if False in values else True if all(v is True for v in values) else None
    if expr.startswith("!"):
        value = condition(expr[1:])
        return None if value is None else not value
    if expr.startswith("(") and expr.endswith(")"):
        return condition(expr[1:-1])
    m = re.fullmatch(r"defined\s*\(?\s*(\w+)\s*\)?", expr)
    if m:
        return macro(m.group(1))
    if re.fullmatch(r"\d+", expr):
        return expr != "0"
    if re.fullmatch(r"[A-Za-z_]\w*", expr):
        return macro(expr)
    return None


def holds(kind, expr):
    name = (expr.split() or [""])[0]
    if kind in ("ifdef", "elifdef"):
        return macro(name)
    if kind in ("ifndef", "elifndef"):
        value = macro(name)
        return None if value is None else not value
    return condition(expr)


def pc_code(code):
    """The code as the PC build compiles it: every preprocessor line, with its
    continuations, and every arm of a conditional that is not taken blanked
    (newlines kept, so offsets still match)."""
    out, stack, active, cont = [], [], True, False
    for line in code.splitlines(keepends=True):
        body = line.rstrip("\r\n")
        blank = " " * len(body) + line[len(body):]
        if cont or body.lstrip().startswith("#"):
            m = None if cont else CONDITIONAL.match(body)
            if m:
                kind, expr = m.group(1), body[m.end():]
                if kind in ("if", "ifdef", "ifndef"):
                    take = active and holds(kind, expr) is not False
                    stack.append([active, take])
                    active = take
                elif stack and kind == "endif":
                    active = stack.pop()[0]
                elif stack:
                    parent, taken = stack[-1]
                    take = parent and not taken and (kind == "else" or holds(kind, expr) is not False)
                    stack[-1][1] = taken or take
                    active = take
            cont = body.endswith("\\")
            out.append(blank)
        else:
            out.append(line if active else blank)
    return "".join(out)


def functions(code):
    """(start, end, name) of every top-level function body as the PC build
    compiles the file, and what kept the file from parsing cleanly."""
    code = pc_code(code)
    spans, issues = [], []
    depth, start, name, boundary = 0, 0, None, 0
    for i, c in enumerate(code):
        if c == "{":
            if depth == 0:
                m = HEADER.search(code[boundary:i])
                name = None
                if m and "=" not in code[boundary:boundary + m.start()]:
                    name = m.group(1) or m.group(2)
                    if name in C_KEYWORDS:
                        issues.append(f"line {code.count(chr(10), 0, i) + 1}: "
                                      f"a top-level brace follows '{name}'")
                        name = None
                start = i
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                if name:
                    spans.append((start, i, name))
                boundary = i + 1
            elif depth < 0:
                issues.append(f"line {code.count(chr(10), 0, i) + 1}: unmatched '}}'")
                depth = 0
        elif c == ";" and depth == 0:
            boundary = i + 1
    if depth != 0:
        issues.append(f"{depth} brace(s) still open at the end")
    return spans, issues


def shaped(body, base, shape, positions):
    """Whether every one of positions lies inside a match of shape in body."""
    ranges = [(base + m.start(), base + m.end()) for m in re.finditer(shape, body)]
    return bool(ranges) and all(any(s <= p < e for s, e in ranges) for p in positions)


hits = {}
problems = []
for d in ("src/melee", "src/sysdolphin"):
    for path in sorted((ROOT / d).rglob("*")):
        if path.suffix not in (".c", ".h"):
            continue
        rel = path.relative_to(ROOT).as_posix()
        code = code_only(path.read_text(errors="replace"))
        spans, issues = functions(code)
        found_here = {}
        for m in ASPECT.finditer(code):
            func = next((f for s, e, f in spans if s < m.start() < e), None)
            if func is None and m.group(1) in WIDE_HELPERS:
                continue
            func = func or "<file>"
            line = code.count("\n", 0, m.start()) + 1
            hits.setdefault((rel, func), []).append((line, m.group(1)))
            found_here.setdefault(func, []).append(m.start())
            start = max(code.rfind(c, 0, m.start()) for c in ";{}") + 1
            end = code.find(";", m.start())
            stmt = code[start:end if end >= 0 else len(code)]
            if re.search(r"\bHSD_CObjSet\w*\s*\([^;]*\bpc_widescreen_", stmt) or (
                    m.group(1).startswith("pc_widescreen_") and CAMERA_WRITE.search(stmt)):
                problems.append(f"{rel}:{line}: a camera object is given a widescreen value")
        if found_here and issues:
            problems.append(f"{rel}: cannot tell its functions apart ({'; '.join(issues)})")
        for s, e, f in spans:
            body = code[s:e]
            if SITES.get((rel, f)) == "FLAG" and re.search(r"\b(pc_widescreen_\w+|pc_get_hud_mode)\b", body):
                problems.append(f"{rel} {f}: a fill-frame camera must set its flag unconditionally")
            for table in (SIM_DIR_EXCEPTIONS, SIM_READS_EXCEPTIONS):
                shape = table.get((rel, f), (None, None))[1]
                if shape and f in found_here and not shaped(body, s, shape, found_here[f]):
                    problems.append(f"{rel} {f}: the screen shape is used other than as listed")

for key, uses in sorted(hits.items()):
    rel, func = key
    where = f"{rel}:{uses[0][0]} ({func})"
    if key not in SITES:
        problems.append(f"{where}: {uses[0][1]} is not listed in SITES; classify it")
    if func in SIM_READS and key not in SIM_READS_EXCEPTIONS:
        problems.append(f"{where}: the simulation reads what {func} computes")
    if rel.startswith(SIM_DIRS) and key not in SIM_DIR_EXCEPTIONS:
        problems.append(f"{where}: screen shape in simulation code")
    if SITES.get(key) == "FLAG":
        for line, token in uses:
            text = code_only((ROOT / rel).read_text(errors="replace")).splitlines()[line - 1]
            if token != "PC_COBJ_FILL_FRAME" or not re.search(r"\bHSD_CObjSetFlags\s*\(", text):
                problems.append(f"{rel}:{line}: a FLAG site may only set PC_COBJ_FILL_FRAME")
for key in sorted(set(SITES) - set(hits)):
    problems.append(f"{key[0]} ({key[1]}): listed in SITES but no longer touches the screen shape")
if "pc_get_hud_mode" in PINNED:
    problems.append("pc_get_hud_mode moved to PINNED: the HUD layout is presentation")

for problem in problems:
    print(f"FAIL: {problem}")
if problems:
    sys.exit(1)
print(f"test_sim_prefs: ok ({len(found)} getters, all classified; "
      f"{len(hits)} screen-shape sites, all listed)")
