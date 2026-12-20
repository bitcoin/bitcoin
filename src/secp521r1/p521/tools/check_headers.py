#!/usr/bin/env python3
"""Verify consistency, C89 style, and symbol export hygiene across p521/include/secp521r1*.h.

Checks:
1. All 10 public headers exist under p521/include/.
2. No C++ // comments in C89 headers, proper include guards, and extern "C" guards.
3. Optional `--check-exports <nm> <libsecp521r1.a>`: verifies every declared
   SECP521R1_API symbol is exported and NO unexpected global symbols leak.
"""

import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
P521_DIR = os.path.dirname(HERE)
INC_DIR = os.path.join(P521_DIR, "include")

SUFFIXES = [
    ".h",
    "_preallocated.h",
    "_ecdh.h",
    "_recovery.h",
    "_extrakeys.h",
    "_hd.h",
    "_schnorrsig.h",
    "_musig.h",
    "_ellsq.h",
    "_silentpayments.h",
]


def strip_comments(text):
    return re.sub(r"/\*.*?\*/", "", text, flags=re.S)


def check_style(path, text):
    errors = []
    guard = os.path.basename(path).upper().replace(".", "_")
    if ("#ifndef %s" % guard) not in text or ("#define %s" % guard) not in text:
        errors.append("%s: missing expected include guard %s" % (path, guard))
    if 'extern "C"' not in text:
        errors.append("%s: missing extern \"C\" C++ guard" % path)
    for idx, line in enumerate(text.splitlines(), 1):
        if "//" in line and "https://" not in line and "http://" not in line:
            errors.append("%s:%d: C++ // comment forbidden in C89 header" % (path, idx))
    return errors


def declared_api_symbols():
    sym_re = re.compile(r"\b(secp521r1_[a-zA-Z0-9_]+)\s*(?:\(|;)")
    syms = set()
    for suf in SUFFIXES:
        path = os.path.join(INC_DIR, "secp521r1" + suf)
        with open(path) as f:
            code = strip_comments(f.read())
        code = re.sub(r"(?m)^\s*#.*$", "", code)
        for m in re.finditer(r"\bSECP521R1_API\b[^;]*;", code, flags=re.S):
            sm = sym_re.search(m.group(0))
            if sm:
                syms.add(sm.group(1))
    return syms


def check_archive_exports(nm_bin, lib):
    errors = []
    res = subprocess.run([nm_bin, "-g", "--defined-only", lib],
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if res.returncode != 0:
        return ["%s failed on %s: %s" % (nm_bin, lib, res.stderr.strip())]
    exported = set()
    internal_tables = {
        "p521_pre_g",
        "p521_pre_g_261",
        "p521_ecmult_gen_prec_table",
    }
    for line in res.stdout.splitlines():
        parts = line.split()
        if len(parts) < 3:
            continue
        sym_type, sym_name = parts[-2], parts[-1]
        if len(sym_type) != 1 or not ("A" <= sym_type <= "Z"):
            continue
        if sym_name.startswith(".refptr.") or re.match(r"^_?__odr_asan(\.|_gen_)", sym_name) or "__x86.get_pc_thunk." in sym_name:
            continue
        norm = sym_name[1:] if (sym_name.startswith("_secp521r1_") or sym_name.startswith("_p521_")) else sym_name
        if norm in internal_tables:
            continue
        if not norm.startswith("secp521r1_"):
            errors.append("%s: unexpected global symbol %s (%s)" % (lib, sym_name, sym_type))
        else:
            exported.add(norm)
    declared = declared_api_symbols()
    missing = sorted(declared - exported)
    extra = sorted(exported - declared)
    if missing:
        errors.append("%s: missing declared API symbols: %s" % (lib, ", ".join(missing)))
    if extra:
        errors.append("%s: exported symbols not declared in public headers: %s" % (lib, ", ".join(extra)))
    return errors


def main():
    errors = []
    for suf in SUFFIXES:
        p = os.path.join(INC_DIR, "secp521r1" + suf)
        if not os.path.exists(p):
            errors.append("Missing header: %s" % p)
            continue
        with open(p) as f:
            errors.extend(check_style(p, f.read()))
    if len(sys.argv) == 4 and sys.argv[1] == "--check-exports":
        errors.extend(check_archive_exports(sys.argv[2], sys.argv[3]))
    elif len(sys.argv) > 1:
        print("Usage: check_headers.py [--check-exports <nm> <libsecp521r1.a>]", file=sys.stderr)
        return 2
    if errors:
        for e in errors:
            print("FAIL:", e, file=sys.stderr)
        return 1
    print("check_headers: all %d secp521r1 public headers clean" % len(SUFFIXES))
    return 0


if __name__ == "__main__":
    sys.exit(main())
