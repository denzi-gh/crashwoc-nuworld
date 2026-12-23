#!/usr/bin/env python3
"""Compiler launcher: double arithmetic and C runtime float calls go through src/hle/eedouble.c, what processors answer
differently through src/hle/fpconv.c."""
from __future__ import annotations

import re
import subprocess
import sys
import tomllib
from pathlib import Path

CONSTRAINED = re.compile(r"@llvm\.experimental\.constrained\.(\w+)\.([\w.]+)\(")
HELPERS = {
    ("fadd", "f64"): ("nw_sd_add", 2),
    ("fsub", "f64"): ("nw_sd_sub", 2),
    ("fmul", "f64"): ("nw_sd_mul", 2),
    ("fdiv", "f64"): ("nw_sd_div", 2),
    ("fma", "f64"): ("nw_sd_fma", 3),
    ("fptrunc", "f32.f64"): ("nw_sd_to_f32", 1),
    ("sitofp", "f32.i64"): ("nw_sd_s64_to_f32", 1),
    ("uitofp", "f32.i64"): ("nw_sd_u64_to_f32", 1),
    ("fadd", "f32"): ("nw_fpu_add", 2),
    ("fsub", "f32"): ("nw_fpu_sub", 2),
    ("fdiv", "f32"): ("nw_fpu_div", 2),
    ("sqrt", "f32"): ("nw_fpu_sqrt", 1),
}
HELPER_DECLS = {
    "nw_sd_add": "double @nw_sd_add(double, double)",
    "nw_sd_sub": "double @nw_sd_sub(double, double)",
    "nw_sd_mul": "double @nw_sd_mul(double, double)",
    "nw_sd_div": "double @nw_sd_div(double, double)",
    "nw_sd_fma": "double @nw_sd_fma(double, double, double)",
    "nw_sd_to_f32": "float @nw_sd_to_f32(double)",
    "nw_sd_s64_to_f32": "float @nw_sd_s64_to_f32(i64)",
    "nw_sd_u64_to_f32": "float @nw_sd_u64_to_f32(i64)",
    "nw_fpu_add": "float @nw_fpu_add(float, float)",
    "nw_fpu_sub": "float @nw_fpu_sub(float, float)",
    "nw_fpu_div": "float @nw_fpu_div(float, float)",
    "nw_fpu_sqrt": "float @nw_fpu_sqrt(float)",
    "nw_fp_f64_flush": "double @nw_fp_f64_flush(double)",
}
for _f, _t in (("f32", "float"), ("f64", "double")):
    for _op in ("min", "max"):
        HELPERS[_op + "num", _f] = (f"nw_fp_{_f}_{_op}", 2)
        HELPER_DECLS[f"nw_fp_{_f}_{_op}"] = f"{_t} @nw_fp_{_f}_{_op}({_t}, {_t})"
    for _s, _n in ((s, n) for s in "su" for n in (8, 16, 32, 64)):
        _name = f"nw_fp_{_f}_{_s if _n > 16 else 'i'}{_n}"
        HELPERS[f"fpto{_s}i", f"i{_n}.{_f}"] = (_name, 1)
        HELPER_DECLS[_name] = f"i{_n} @{_name}({_t})"
# Exact in any rounding, and the same from every processor.
EXACT = {"fpext", "fcmp", "fcmps", "floor", "ceil", "trunc", "round"}
EXACT_INT = re.compile(r"f(32|64)\.i(8|16|32)$")
PLAIN = re.compile(r"=\s*(?:f(?:add|sub|mul|div|rem)\b[^=]*\bdouble\b|frem\b|fptrunc\s+(?:<[^>]*>\s*)?double\b|"
                   r"[su]itofp\s+(?:<[^>]*>\s*)?i64\b|fpto[su]i\b)|@llvm\.(?:m(?:in|ax)(?:num|imum)|fpto[su]i\.sat)\.")
# Lowered to C runtime calls after the rewrite.
LIBM = re.compile(r"@llvm\.(?:experimental\.constrained\.)?(?:sin|cos|tan|asin|acos|atan|atan2|sinh|cosh|tanh|exp|"
                  r"exp2|exp10|log|log2|log10|pow|powi|frem)\.")
DEFINE = re.compile(r"^define\b[^@]*@\"?([\w.$]+)\"?\(")
# Called as nw_host_<name>.
HOST_FP = ("sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sinh", "cosh", "tanh", "exp", "exp2", "expm1",
           "log", "log2", "log10", "log1p", "pow", "fmod", "remainder", "cbrt", "hypot")
HOST = {*HOST_FP, *(f + "f" for f in HOST_FP), "atof", "strtod", "strtof"}
HOST_REF = re.compile(r"@(" + "|".join(sorted(HOST, key=len, reverse=True)) + r")(?![\w.$])")
# Every one of those calls stands in this list with its reason; a unit that differs from it does not build.
HOST_LIST = Path(__file__).resolve().parent / "host_calls.toml"
HOST_SITE = re.compile(r"(?<![\w.])(?<!->)(" + "|".join(sorted(HOST, key=len, reverse=True)) + r")\s*\(")
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
# One system's headers send a call through another name: Windows' hypot through _hypot, glibc's atof through strtod.
TWIN = re.compile(r"(?<!\w)@_(hypotf?)(?![\w.$])")
THROUGH = {"atof": "strtod"}
# -fmath-errno keeps these calls on every system.
LIBC = re.compile(r"@(sqrtf|lroundf)(?![\w.$])")


FPU = {"fadd", "fsub", "fdiv", "sqrt"}
PLAIN_FLOAT = re.compile(r"=\s*f(?:add|sub|div)\b[^=]*\bfloat\b|@llvm\.sqrt\.v\d+f32\(")
SQRT = "@llvm.sqrt.f32("
VU0 = re.compile(r"vu0", re.I)
# src/hle/libm.c sets their mode, in which a denormal does not compare as 0.
LIBM_UNIT = re.compile(r"/newlib/libm/")
DOUBLE = {"fadd", "fsub", "fmul", "fdiv"}
COMPARE = re.compile(r"@llvm\.experimental\.constrained\.fcmps?\.f64\(")


class Unsupported(Exception):
    pass


def operands(text: str, start: int) -> tuple[list[str], int]:
    depth, args, cur = 0, [], start + 1
    for i in range(start, len(text)):
        c = text[i]
        if c in "([{<":
            depth += 1
        elif c in ")]}>":
            depth -= 1
            if depth == 0:
                args.append(text[cur:i].strip())
                return args, i + 1
        elif c == "," and depth == 1:
            args.append(text[cur:i].strip())
            cur = i + 1
    raise Unsupported("unterminated call")


def rewrite_line(line: str, fn: str, used: set[str], fpu: bool = True, double: bool = True) -> str:
    out, pos = [], 0
    for m in CONSTRAINED.finditer(line):
        op, over = m.group(1), m.group(2)
        helper = HELPERS.get((op, over))
        if op in FPU and over == "f32" and not fpu or op in DOUBLE and over == "f64" and not double:
            continue
        if helper is None:
            if fpu and op in FPU and over.endswith("f32"):
                raise Unsupported(f"{fn}: no EE float for {op}.{over}")
            if op not in EXACT and not (op in ("sitofp", "uitofp") and EXACT_INT.search(over)) and not (
                    op in {"fmul", *FPU} and over.endswith("f32")):
                raise Unsupported(f"{fn}: no helper for {op}.{over}")
            continue
        name, n = helper
        args, end = operands(line, m.end() - 1)
        out.append(line[pos:m.start()])
        out.append(f"@{name}({', '.join(args[:n])})")
        pos = end
        used.add(name)
    out.append(line[pos:])
    return "".join(out)


def flush(line: str, i: int, used: set[str]) -> str:
    m = COMPARE.search(line)
    args, end = operands(line, m.end() - 1)
    calls = []
    for k in (0, 1):
        if "%" in args[k]:
            calls.append(f"  %nw.flush.{i}.{k} = call double @nw_fp_f64_flush({args[k]})\n")
            args[k] = f"double %nw.flush.{i}.{k}"
            used.add("nw_fp_f64_flush")
    return f"{''.join(calls)}{line[:m.end()]}{', '.join(args)}{line[end - 1:]}"


def rewrite(ir: str, fpu: bool = True, hosts: set[str] | None = None, double: bool = True) -> str:
    lines = ir.split("\n")
    defined = {m.group(1) for line in lines if (m := DEFINE.match(line))}
    used: set[str] = set()
    fn = None

    def wrap(h: re.Match) -> str:
        if h.group(1) in defined:
            return h.group(0)
        # Windows names a string constant after its text (??_C@_03JGHBODFD@pow?$AA@): renamed as ever, but no call.
        if hosts is not None and not h.string[h.start() - 1:h.start()].isalnum():
            hosts.add(h.group(1))
        return "@nw_host_" + h.group(1)

    for i, line in enumerate(lines):
        if m := DEFINE.match(line):
            fn = m.group(1)
        elif line.startswith("}"):
            fn = None
        elif fn is not None:
            if PLAIN.search(line) or LIBM.search(line):
                raise Unsupported(f"{fn}: no software double for {line.strip()}")
            if fpu and PLAIN_FLOAT.search(line):
                raise Unsupported(f"{fn}: no EE float for {line.strip()}")
            if fpu and SQRT in line:
                lines[i] = line = line.replace(SQRT, "@nw_fpu_sqrt(")
                used.add("nw_fpu_sqrt")
            if "@llvm.experimental.constrained." in line:
                lines[i] = line = rewrite_line(line, fn, used, fpu, double)
                if not double and COMPARE.search(line):
                    lines[i] = line = flush(line, i, used)
        if "@" in line:
            host = HOST_REF.sub(wrap, LIBC.sub(r"@nw_fp_\1", line))
            if hosts is not None:
                hosts.update(TWIN.findall(line))
            if host != line and line.startswith("declare dllimport "):
                host = "declare " + host[len("declare dllimport "):]
            lines[i] = host
    declared = {m.group(1) for line in lines if (m := re.match(r"declare\b[^@]*@([\w.$]+)\(", line))}
    lines += [f"declare {HELPER_DECLS[n]}" for n in sorted(used - declared)]
    return "\n".join(lines)


def unit(src: str) -> str:
    """A source's name in the list of host calls: its path from the last src or gen folder on."""
    parts = Path(src).as_posix().split("/")
    start = max((i for i, p in enumerate(parts[:-1]) if p in ("src", "gen")), default=len(parts) - 1)
    return "/".join(parts[start:])


def host_sites(text: str) -> dict[str, int]:
    """The call sites of each C runtime float function in a source's text, comments left out."""
    sites: dict[str, int] = {}
    for m in HOST_SITE.finditer(COMMENT.sub(" ", text)):
        sites[m.group(1)] = sites.get(m.group(1), 0) + 1
    return sites


def host_list(path: Path = HOST_LIST) -> dict[str, dict[str, int]]:
    """The listed host calls by unit. Every entry says whether the simulation has the call, and why that holds."""
    with path.open("rb") as f:
        units = tomllib.load(f).get("unit", [])
    for u in units:
        if not isinstance(u.get("simulation"), bool) or not u.get("why"):
            raise Unsupported(f"{path.name}: {u.get('source')} needs simulation = true or false, and a why")
    return {u["source"]: dict(u["calls"]) for u in units}


def check_host(src: str, hosts: set[str], listed: dict[str, dict[str, int]]) -> None:
    """A unit's calls into the system's C library are the listed ones, name by name and site by site."""
    want = listed.get(unit(src), {})
    if not hosts and not want:
        return
    sites = host_sites(Path(src).read_text(encoding="utf-8", errors="replace"))
    found = {name: n for name, n in sites.items() if name in hosts or THROUGH.get(name) in hosts}
    # Reached through a header or a macro: no site in the text, listed as 0.
    found.update(dict.fromkeys(hosts - found.keys() - {THROUGH.get(name) for name in found}, 0))
    if found != want:
        def say(calls: dict[str, int]) -> str:
            return ", ".join(f"{name} {n}" for name, n in sorted(calls.items())) or "none"
        raise Unsupported(f"{unit(src)} calls the system's C library ({say(found)}), {HOST_LIST.name} lists "
                          f"{say(want)}. No two systems' libraries agree to the bit: the list's head says what "
                          "a new call needs")


def split(args: list[str]) -> tuple[str, str]:
    obj = src = None
    for i, a in enumerate(args[:-1]):
        if a == "-o":
            obj = args[i + 1]
        elif a == "-c":
            src = args[i + 1]
    if obj is None or src is None:
        raise SystemExit(f"softdouble: expected -o <obj> -c <src> in {args}")
    return obj, src


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        raise SystemExit("usage: softdouble.py <clang> <args...> -o <obj> -c <src>")
    cc, args = argv[0], argv[1:]
    obj, src = split(args)
    ll = Path(obj + ".ll")
    first = []
    for i, a in enumerate(args):
        if a == "-c":
            first += ["-S", "-emit-llvm"]
        elif i > 0 and args[i - 1] == "-o":
            first.append(str(ll))
        else:
            first.append(a)
    r = subprocess.run([cc, *first])
    if r.returncode:
        return r.returncode
    hosts: set[str] = set()
    try:
        ll.write_text(rewrite(ll.read_text(encoding="utf-8"), not VU0.search(Path(src).name), hosts,
                              not LIBM_UNIT.search(Path(src).as_posix())), encoding="utf-8", newline="\n")
        check_host(src, hosts, host_list())
    except Unsupported as e:
        print(f"{src}: softdouble: {e}", file=sys.stderr)
        return 1
    opt = [a for a in args if re.fullmatch(r"-O[0-3sz]?", a)][-1:]
    codegen = [a for a in args if a.startswith(("-m", "--target", "-ffunction-sections", "-fdata-sections"))
               or a in ("-fPIC", "-fpic", "-fPIE", "-fpie", "-fno-pic", "-fno-pie")]
    r = subprocess.run([cc, *opt, *codegen, "-Wno-unused-command-line-argument", "-Xclang", "-disable-llvm-passes",
                        "-c", str(ll), "-o", obj])
    if r.returncode == 0:
        ll.unlink()
    return r.returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
