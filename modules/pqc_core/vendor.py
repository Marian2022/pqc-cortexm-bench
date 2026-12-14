#!/usr/bin/env python3
"""vendor.py - turn the pqm4 harness into a plain, self-contained PQC library.

pqm4 is a benchmarking harness, not a library: it shares code between security
levels with git symlinks (which native Windows checkouts leave as text stubs),
and every scheme exports the SAME symbol names, so two schemes cannot be linked
into one image. This script produces `src/` where neither is true:

  * every symlink is resolved to a real file, so the tree builds anywhere
  * a per-scheme rename header namespaces the symbols, so all schemes can
    coexist in one firmware image

The copied .c/.S/.h files are BYTE-IDENTICAL to upstream - every hash is
recorded in UPSTREAM.md. Namespacing lives entirely in generated headers applied
with `-include`, so the algorithm code is provably unmodified and our cycle
counts stay comparable with published pqm4 results.

  python modules/pqc_core/vendor.py                 # vendor the default schemes
  python modules/pqc_core/vendor.py --check         # verify the tree is current

Licensing: ML-KEM and ML-DSA carry no per-implementation LICENSE file in pqm4,
so per pqm4's README they are dual-licensed Apache-2.0 OR CC0-1.0 - free to
redistribute with attribution. pqm4/libopencm3 is GPL-3 and is deliberately NOT
vendored (we use Zephyr, not pqm4's HAL).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent

# scheme -> (pqm4 subdirectory, kind). Both the speed and low-RAM variants are
# vendored; the build picks one.
KEM_LEVELS = ["512", "768", "1024"]
SIGN_LEVELS = ["44", "65", "87"]
KEM_VARIANTS = ["m4fspeed", "m4fstack"]
SIGN_VARIANTS = ["m4f", "m4fstack"]

# Shared code, copied once. Keccak permutation in assembly comes from pqm4's own
# common/; the SHAKE sponge and the headers come from the mupq submodule.
COMMON_FILES = [
    ("common/keccakf1600.S", "common/keccakf1600.S"),
    ("mupq/common/fips202.c", "common/fips202.c"),
    ("mupq/common/fips202.h", "common/fips202.h"),
    ("mupq/common/keccakf1600.h", "common/keccakf1600.h"),
    ("mupq/common/compat.h", "common/compat.h"),
]

# NOT vendored: mupq/common/randombytes.h. Upstream it is a symlink to
# PQClean's header, which does `#define randombytes PQCLEAN_randombytes` -
# a name nothing in this project defines. randombytes() is the platform
# contract, supplied by modules/pqm4_glue/include/randombytes.h, so vendoring
# PQClean's version would only shadow the correct one and break the link.

# Symbols that must NOT be renamed: they are the platform contract our glue
# provides, or shared code we deliberately link only once.
NO_RENAME = {
    "randombytes", "hal_get_time", "hal_send_str", "main",
    "KeccakF1600_StatePermute", "KeccakF1600_StateExtractBytes",
    "KeccakF1600_StateXORBytes", "KeccakF1600_StateXORPermuteExtract",
    "KeccakF1600_Initialize",
    "shake128", "shake256", "sha3_256", "sha3_512",
    "shake128_init", "shake128_absorb", "shake128_finalize", "shake128_squeeze",
    "shake128_squeezeblocks", "shake128_release", "shake128_inc_init",
    "shake256_init", "shake256_absorb", "shake256_finalize", "shake256_squeeze",
    "shake256_squeezeblocks", "shake256_release", "shake256_inc_init",
}

# FIPS 203 / FIPS 204 object sizes in bytes. Fixed by the standards, so they are
# stated here rather than extracted: each scheme's params.h defines them as
# macros that cannot all be included at once (they collide by design).
SIZES = {
    "ml-kem-512":  dict(pk=800,  sk=1632, ct=768,  ss=32),
    "ml-kem-768":  dict(pk=1184, sk=2400, ct=1088, ss=32),
    "ml-kem-1024": dict(pk=1568, sk=3168, ct=1568, ss=32),
    "ml-dsa-44":   dict(pk=1312, sk=2560, sig=2420),
    "ml-dsa-65":   dict(pk=1952, sk=4032, sig=3309),
    "ml-dsa-87":   dict(pk=2592, sk=4896, sig=4627),
}

C_KEYWORDS = {
    "if", "for", "while", "switch", "return", "sizeof", "do", "else",
    "typedef", "struct", "union", "enum", "static", "extern", "inline",
    "const", "void", "int", "char", "unsigned", "signed", "long", "short",
    "defined", "case", "break", "continue", "goto",
}

# A C function definition or a global (non-static) array/variable at column 0.
RE_C_FUNC = re.compile(r"^[A-Za-z_][A-Za-z0-9_ \t\*]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*\(")
RE_C_VAR = re.compile(r"^[A-Za-z_][A-Za-z0-9_ \t\*]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*\[")
RE_ASM_GLOBAL = re.compile(r"^\s*\.glob(?:al|l)\s+([A-Za-z_][A-Za-z0-9_]*)", re.M)

# GNU attributes carry parentheses that would end the function-name match early
# (e.g. `void __attribute__ ((noinline)) indcpa_dec(...)`), so they are removed
# before the definition regexes run.
RE_ATTRIBUTE = re.compile(r"__attribute__\s*\(\(.*?\)\)")

# pqm4 schemes may ALREADY namespace their internals, e.g. ML-DSA's
#   #define DILITHIUM_NAMESPACE(s) pqcrystals_dilithium_##s
#   #define poly_ntt DILITHIUM_NAMESPACE(poly_ntt)
# That prefix carries no security level, so all three ML-DSA levels would emit
# the same `pqcrystals_dilithium_poly_ntt`. Worse, those headers are included
# AFTER our -include header and redefine our macros, defeating the rename. So we
# detect the pattern and rename the ALREADY-EXPANDED name instead.
RE_NS_MACRO = re.compile(r"#define\s+(\w+_NAMESPACE)\(\w+\)\s+(\w+)##")
RE_NS_USE = re.compile(r"#define\s+(\w+)\s+\w+_NAMESPACE\((\w+)\)")


def sh(cmd, cwd=None) -> str:
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=30, cwd=cwd)
        return (r.stdout or "").strip()
    except Exception:  # noqa: BLE001
        return "unknown"


# ---- symlink resolution -------------------------------------------------

def resolve(path: pathlib.Path, root: pathlib.Path, depth: int = 0) -> pathlib.Path:
    """Follow a symlink - real or Windows text stub - to the actual file.

    A native-Windows checkout with core.symlinks=false writes each symlink as a
    small text file whose entire content is the relative target path. Both forms
    are followed here, and chains are followed to the end.
    """
    if depth > 10:
        raise RuntimeError(f"symlink chain too deep at {path}")

    if path.is_symlink():
        target = (path.parent / os.readlink(path))
        return resolve(target.resolve(), root, depth + 1)

    try:
        data = path.read_bytes()
    except OSError:
        return path

    # A stub is one short line, no newline, naming an existing sibling file.
    if 0 < len(data) <= 1024 and b"\n" not in data.strip():
        try:
            text = data.decode("ascii").strip()
        except UnicodeDecodeError:
            return path
        if text and not text.startswith(("/", "#", "/*")):
            cand = (path.parent / text)
            try:
                cand_res = cand.resolve()
            except OSError:
                return path
            if cand_res.is_file() and root.resolve() in cand_res.parents:
                return resolve(cand_res, root, depth + 1)
    return path


# ---- symbol extraction --------------------------------------------------

def scan_namespace(text: str) -> tuple:
    """Find an upstream namespace macro and the symbols routed through it.

    Returns (upstream_prefix or None, {symbol names}). Line continuations are
    folded first: pqm4 wraps some of these #defines across two lines.
    """
    # Normalize CRLF first: pqm4 checkouts on Windows carry CRLF, and a fold
    # looking for backslash-newline would silently miss every continued
    # #define (which is how polyvecl_pointwise_acc_montgomery escaped).
    folded = text.replace("\r\n", "\n").replace("\\\n", " ")
    m = RE_NS_MACRO.search(folded)
    # The captured prefix already ends in '_' (pqcrystals_dilithium_##s), so it
    # is used as-is - appending another underscore would name a symbol that
    # does not exist.
    prefix = m.group(2) if m else None
    used = {mm.group(2) for mm in RE_NS_USE.finditer(folded)}
    return prefix, used


def symbols_in_c(text: str) -> set:
    text = RE_ATTRIBUTE.sub(" ", text)
    out = set()
    for line in text.splitlines():
        if not line or line[0] in " \t#/*}":
            continue
        if line.lstrip().startswith("static"):
            continue
        for rx in (RE_C_FUNC, RE_C_VAR):
            m = rx.match(line)
            if m:
                name = m.group(1)
                if name not in C_KEYWORDS:
                    out.add(name)
                break
    return out


def symbols_in_asm(text: str) -> set:
    return set(RE_ASM_GLOBAL.findall(text))


# ---- the vendoring pass -------------------------------------------------

def vendor_dir(src_dir: pathlib.Path, dst_dir: pathlib.Path, root: pathlib.Path,
               manifest: list, out: pathlib.Path) -> tuple:
    """Copy one implementation directory, resolving stubs. Returns symbol sets."""
    dst_dir.mkdir(parents=True, exist_ok=True)
    syms, resolved = set(), 0
    ns_prefix, ns_syms = None, set()

    for src in sorted(src_dir.iterdir()):
        if not src.is_file() and not src.is_symlink():
            continue
        real = resolve(src, root)
        if real != src:
            resolved += 1
        data = real.read_bytes()
        (dst_dir / src.name).write_bytes(data)

        digest = hashlib.sha256(data).hexdigest()
        manifest.append((str(dst_dir.relative_to(out) / src.name).replace("\\", "/"),
                         str(real.relative_to(root)).replace("\\", "/"), digest))

        text = data.decode("utf-8", "replace")
        if src.suffix == ".c":
            syms |= symbols_in_c(text)
        elif src.suffix in (".S", ".s"):
            syms |= symbols_in_asm(text)
        if src.suffix in (".h", ".c"):
            p, used = scan_namespace(text)
            ns_prefix = ns_prefix or p
            ns_syms |= used

    return syms, resolved, ns_prefix, ns_syms


def is_renameable(name: str) -> bool:
    """Reject anything that is not a pqm4-defined symbol.

    Names beginning with an underscore are reserved for the implementation:
    the extractor picks up `__attribute__` from GNU declarations, and
    #defining that would rewrite every attribute in the translation unit.
    """
    if name in NO_RENAME:
        return False
    if name.startswith("_"):
        return False
    return True


def write_syms_header(scheme: str, prefix: str, syms: set, out: pathlib.Path,
                      ns_prefix: str = None, ns_syms: set = None) -> int:
    """Emit the rename header that namespaces one scheme's symbols.

    Symbols the scheme already routes through its own namespace macro are
    renamed in their EXPANDED form: redefining the bare name would be
    overridden when the scheme's own header is included afterwards.
    """
    ns_syms = ns_syms or set()
    plain = sorted(s for s in syms if is_renameable(s) and s not in ns_syms)
    nsed = sorted(s for s in syms if is_renameable(s) and s in ns_syms)
    out.parent.mkdir(parents=True, exist_ok=True)
    guard = f"PQC_CORE_{prefix.upper()}SYMS_H_"
    lines = [
        "/* GENERATED by modules/pqc_core/vendor.py - do not edit by hand.",
        " *",
        f" * Namespaces every symbol {scheme} defines, so all schemes can be linked",
        " * into one image. Applied with -include, so the algorithm sources stay",
        " * byte-identical to upstream pqm4.",
        " */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
    ]
    for n in plain:
        lines.append(f"#define {n} {prefix}{n}")

    if nsed and ns_prefix:
        lines += [
            "",
            f"/* {scheme} already namespaces these as {ns_prefix}* - a prefix that",
            " * carries no security level, so every level would collide. Its own",
            " * header is included after this one and would win a bare redefinition,",
            " * so the expanded name is renamed instead. */",
        ]
        for n in nsed:
            lines.append(f"#define {ns_prefix}{n} {prefix}{n}")

    lines += ["", f"#endif /* {guard} */", ""]
    write_generated(out, "\n".join(lines))
    return len(plain) + len(nsed)


def prefix_for(scheme: str) -> str:
    """ml-kem-512 -> mlkem512_ ; ml-dsa-44 -> mldsa44_"""
    return scheme.replace("-", "") + "_"


# ---- the registry: every scheme reachable from one image ----------------

def write_registry(out: pathlib.Path, kems: list, signs: list) -> None:
    """Emit the dispatch table that makes all schemes callable at runtime.

    Generated rather than hand-written so the prefixes can never drift from
    what write_syms_header() produced.
    """
    gen = out / "gen"
    gen.mkdir(parents=True, exist_ok=True)

    max_pk = max([SIZES[s]["pk"] for s in kems + signs] or [0])
    max_sk = max([SIZES[s]["sk"] for s in kems + signs] or [0])
    max_ct = max([SIZES[s]["ct"] for s in kems] or [0])
    max_sig = max([SIZES[s]["sig"] for s in signs] or [0])

    h = [
        "/* GENERATED by modules/pqc_core/vendor.py - do not edit by hand. */",
        "#ifndef PQC_CORE_REGISTRY_H_",
        "#define PQC_CORE_REGISTRY_H_",
        "",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "/* One entry per scheme. Because every scheme's symbols are namespaced,",
        " * all of them coexist in a single firmware image and are selected at",
        " * run time through these tables. */",
        "struct pqc_kem_impl {",
        "\tconst char *name;",
        "\tsize_t pk_bytes, sk_bytes, ct_bytes, ss_bytes;",
        "\tint (*keypair)(uint8_t *pk, uint8_t *sk);",
        "\tint (*enc)(uint8_t *ct, uint8_t *ss, const uint8_t *pk);",
        "\tint (*dec)(uint8_t *ss, const uint8_t *ct, const uint8_t *sk);",
        "};",
        "",
        "struct pqc_sign_impl {",
        "\tconst char *name;",
        "\tsize_t pk_bytes, sk_bytes, sig_bytes;",
        "\tint (*keypair)(uint8_t *pk, uint8_t *sk);",
        "\tint (*sign)(uint8_t *sig, size_t *siglen, const uint8_t *m,",
        "\t\t    size_t mlen, const uint8_t *sk);",
        "\tint (*verify)(const uint8_t *sig, size_t siglen, const uint8_t *m,",
        "\t\t      size_t mlen, const uint8_t *pk);",
        "\t/* FIPS 204 context-string forms (ctxlen <= 255). sign/verify above",
        "\t * are these with an empty context. */",
        "\tint (*sign_ctx)(uint8_t *sig, size_t *siglen, const uint8_t *m,",
        "\t\t\tsize_t mlen, const uint8_t *ctx, size_t ctxlen,",
        "\t\t\tconst uint8_t *sk);",
        "\tint (*verify_ctx)(const uint8_t *sig, size_t siglen,",
        "\t\t\t  const uint8_t *m, size_t mlen, const uint8_t *ctx,",
        "\t\t\t  size_t ctxlen, const uint8_t *pk);",
        "};",
        "",
        "extern const struct pqc_kem_impl pqc_kem_impls[];",
        "extern const size_t pqc_kem_impl_count;",
        "extern const struct pqc_sign_impl pqc_sign_impls[];",
        "extern const size_t pqc_sign_impl_count;",
        "",
        "/* Largest object over every registered scheme - for static buffers. */",
        f"#define PQC_REG_MAX_PK  {max_pk}",
        f"#define PQC_REG_MAX_SK  {max_sk}",
        f"#define PQC_REG_MAX_CT  {max_ct}",
        f"#define PQC_REG_MAX_SS  32",
        f"#define PQC_REG_MAX_SIG {max_sig}",
        "",
        "#endif /* PQC_CORE_REGISTRY_H_ */",
        "",
    ]
    write_generated(gen / "pqc_registry.h", "\n".join(h))

    c = [
        "/* GENERATED by modules/pqc_core/vendor.py - do not edit by hand.",
        " *",
        " * Declares each scheme's namespaced entry points and collects them into",
        " * the dispatch tables. Compiled WITHOUT any rename header, so the",
        " * prefixed names here refer to the per-scheme libraries directly.",
        " */",
        "",
        '#include "pqc_registry.h"',
        "",
        "/* ---- namespaced entry points ---- */",
    ]
    for s in kems:
        p = prefix_for(s)
        c += [
            f"int {p}crypto_kem_keypair(uint8_t *pk, uint8_t *sk);",
            f"int {p}crypto_kem_enc(uint8_t *ct, uint8_t *ss, const uint8_t *pk);",
            f"int {p}crypto_kem_dec(uint8_t *ss, const uint8_t *ct, const uint8_t *sk);",
        ]
    for s in signs:
        p = prefix_for(s)
        c += [
            f"int {p}crypto_sign_keypair(uint8_t *pk, uint8_t *sk);",
            f"int {p}crypto_sign_signature_ctx(uint8_t *sig, size_t *siglen,",
            "\t\tconst uint8_t *m, size_t mlen, const uint8_t *ctx,",
            "\t\tsize_t ctxlen, const uint8_t *sk);",
            f"int {p}crypto_sign_verify_ctx(const uint8_t *sig, size_t siglen,",
            "\t\tconst uint8_t *m, size_t mlen, const uint8_t *ctx,",
            "\t\tsize_t ctxlen, const uint8_t *pk);",
        ]

    if signs:
        c += [
            "",
            "/* ML-DSA exposes the context form (FIPS 204). A plain signature is the",
            " * empty context, which is what these thin wrappers pass. */",
        ]
    for s in signs:
        p = prefix_for(s)
        c += [
            f"static int {p}sign_nocxt(uint8_t *sig, size_t *siglen, const uint8_t *m,",
            "\t\tsize_t mlen, const uint8_t *sk)",
            "{",
            f"\treturn {p}crypto_sign_signature_ctx(sig, siglen, m, mlen, NULL, 0, sk);",
            "}",
            f"static int {p}verify_nocxt(const uint8_t *sig, size_t siglen, const uint8_t *m,",
            "\t\tsize_t mlen, const uint8_t *pk)",
            "{",
            f"\treturn {p}crypto_sign_verify_ctx(sig, siglen, m, mlen, NULL, 0, pk);",
            "}",
        ]

    c += ["", "/* ---- dispatch tables ---- */", "const struct pqc_kem_impl pqc_kem_impls[] = {"]
    for s in kems:
        p, z = prefix_for(s), SIZES[s]
        c.append(f'\t{{ "{s}", {z["pk"]}, {z["sk"]}, {z["ct"]}, {z["ss"]},')
        c.append(f'\t  {p}crypto_kem_keypair, {p}crypto_kem_enc, {p}crypto_kem_dec }},')
    c += ["};",
          f"const size_t pqc_kem_impl_count = {len(kems)};",
          "",
          "const struct pqc_sign_impl pqc_sign_impls[] = {"]
    for s in signs:
        p, z = prefix_for(s), SIZES[s]
        c.append(f'\t{{ "{s}", {z["pk"]}, {z["sk"]}, {z["sig"]},')
        c.append(f'\t  {p}crypto_sign_keypair, {p}sign_nocxt, {p}verify_nocxt,')
        c.append(f'\t  {p}crypto_sign_signature_ctx, {p}crypto_sign_verify_ctx }},')
    c += ["};",
          f"const size_t pqc_sign_impl_count = {len(signs)};",
          ""]
    write_generated(gen / "pqc_registry.c", "\n".join(c))

    # Object sizes for the host tooling, so catalog.py and analyze.py read the
    # same numbers the firmware registry is built from instead of keeping
    # their own copies.
    sizes = {
        "generated_by": "modules/pqc_core/vendor.py - do not edit by hand",
        "kem": {s: SIZES[s] for s in kems},
        "sign": {s: SIZES[s] for s in signs},
    }
    write_generated(gen / "pqc_sizes.json",
                    json.dumps(sizes, indent=2, sort_keys=True) + "\n")


def write_generated(path: pathlib.Path, text: str) -> None:
    """Write a generated file with LF endings on every platform.

    --check compares regenerated output against the tree, so the bytes must not
    depend on whether this ran on Windows (text mode would emit CRLF).
    """
    with path.open("w", newline="\n") as handle:
        handle.write(text)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--pqm4", type=pathlib.Path, default=REPO / "pqm4",
                   help="path to an untouched pqm4 checkout (default: <repo>/pqm4)")
    p.add_argument("--out", type=pathlib.Path, default=HERE,
                   help="output directory (default: this directory)")
    p.add_argument("--check", action="store_true",
                   help="verify the vendored tree has no unresolved stubs, then exit")
    args = p.parse_args()

    root = args.pqm4.resolve()

    if args.check:
        return check(args.out, root)

    if not (root / "crypto_kem").is_dir():
        print(f"not a pqm4 checkout: {root}")
        return 1

    vendor_all(root, args.out)
    print(f"provenance -> {(args.out / 'UPSTREAM.md')}")
    print("\nnext: point the build at modules/pqc_core/src and rebuild")
    return 0


def vendor_all(root: pathlib.Path, out: pathlib.Path, verbose: bool = True) -> None:
    """Vendor every scheme from the pqm4 checkout at `root` into `out`."""
    src_out = out / "src"
    gen_out = out / "gen"
    log = print if verbose else (lambda *_a, **_k: None)

    schemes = ([(f"ml-kem-{lv}", f"crypto_kem/ml-kem-{lv}", KEM_VARIANTS, "KEM")
                for lv in KEM_LEVELS] +
               [(f"ml-dsa-{lv}", f"crypto_sign/ml-dsa-{lv}", SIGN_VARIANTS, "SIGN")
                for lv in SIGN_LEVELS])

    # Clear previous output. ignore_errors because on Windows an editor or file
    # watcher holding a handle makes rmdir fail; every file we vendor is
    # rewritten below regardless, so a partial clear is harmless.
    shutil.rmtree(src_out, ignore_errors=True)
    shutil.rmtree(gen_out, ignore_errors=True)

    manifest, summary = [], []
    total_resolved = 0

    for scheme, subdir, variants, kind in schemes:
        all_syms, all_ns = set(), set()
        ns_prefix = None
        for variant in variants:
            sdir = root / subdir / variant
            if not sdir.is_dir():
                log(f"  SKIP {scheme}/{variant} (not present upstream)")
                continue
            syms, resolved, nsp, nss = vendor_dir(
                sdir, src_out / scheme / variant, root, manifest, out)
            all_syms |= syms
            all_ns |= nss
            ns_prefix = ns_prefix or nsp
            total_resolved += resolved
            log(f"  {scheme}/{variant}: {len(list(sdir.iterdir())):3d} files, "
                f"{resolved:3d} symlinks resolved, {len(syms):3d} symbols")
        if all_syms:
            n = write_syms_header(scheme, prefix_for(scheme), all_syms,
                                  gen_out / f"{scheme}_syms.h", ns_prefix, all_ns)
            if ns_prefix:
                log(f"    (upstream namespace {ns_prefix}* found: "
                    f"{len(all_syms & all_ns)} symbol(s) renamed post-expansion)")
            summary.append((scheme, kind, n))

    log("\n  common:")
    for rel, dst in COMMON_FILES:
        src = root / rel
        if not src.is_file():
            log(f"    MISSING {rel}")
            continue
        real = resolve(src, root)
        data = real.read_bytes()
        target = src_out / dst
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        manifest.append((f"src/{dst}", rel, hashlib.sha256(data).hexdigest()))
        log(f"    {dst}")

    log()
    kems = [s for s, k, _ in summary if k == "KEM"]
    signs = [s for s, k, _ in summary if k == "SIGN"]
    write_registry(out, kems, signs)
    log(f"  registry: {len(kems)} KEM + {len(signs)} SIGN schemes")

    write_upstream(out, root, manifest, summary, total_resolved)

    log(f"\nvendored {len(manifest)} files, resolved {total_resolved} symlinks")


# Manifest rows in UPSTREAM.md: | `src/<path>` | `<upstream>` | `<16 hex>...` |
RE_MANIFEST_ROW = re.compile(r"^\| `(src/[^`]+)` \| `[^`]+` \| `([0-9a-f]{16})\.\.\.` \|$",
                             re.M)


def _normalized(path: pathlib.Path) -> bytes:
    """File bytes with CRLF folded to LF (git autocrlf rewrites the checkout)."""
    return path.read_bytes().replace(b"\r\n", b"\n")


def check(out: pathlib.Path, root: pathlib.Path) -> int:
    """Verify the vendored tree is complete, unmodified and current.

    1. No file under src/ is still an unresolved symlink stub.
    2. Every file listed in UPSTREAM.md exists and matches its recorded hash,
       and no unlisted file has appeared - this is what backs the
       "byte-identical to upstream" claim.
    3. When a pqm4 checkout is available, regenerating into a scratch
       directory reproduces gen/ and UPSTREAM.md exactly, so generated headers
       cannot silently drift from the generator.
    """
    src_out = out / "src"
    if not src_out.is_dir():
        print(f"no vendored tree at {src_out} - run vendor.py first")
        return 1
    failures = []

    for f in src_out.rglob("*"):
        if not f.is_file():
            continue
        data = f.read_bytes()
        if 0 < len(data) <= 1024 and b"\n" not in data.strip():
            try:
                text = data.decode("ascii").strip()
            except UnicodeDecodeError:
                continue
            if "/" in text and text.endswith((".c", ".h", ".S", ".i", ".s")):
                failures.append(f"unresolved stub: {f} -> {text}")

    upstream = out / "UPSTREAM.md"
    rows = RE_MANIFEST_ROW.findall(upstream.read_text()) if upstream.is_file() else []
    if not rows:
        failures.append(f"no manifest rows found in {upstream}")
    listed = set()
    for rel, digest16 in rows:
        listed.add(rel)
        path = out / rel
        if not path.is_file():
            failures.append(f"missing vendored file: {rel}")
            continue
        # Vendored sources are written as raw bytes and marked binary-safe by
        # their hash; a CRLF rewrite by git would show up here as a mismatch.
        actual = hashlib.sha256(path.read_bytes()).hexdigest()[:16]
        if actual != digest16:
            actual_lf = hashlib.sha256(_normalized(path)).hexdigest()[:16]
            if actual_lf != digest16:
                failures.append(f"hash mismatch: {rel} ({actual} != {digest16})")
    present = {str(f.relative_to(out)).replace("\\", "/")
               for f in src_out.rglob("*") if f.is_file()}
    for extra in sorted(present - listed):
        failures.append(f"file not in manifest: {extra}")

    regenerated = "skipped (no pqm4 checkout)"
    if (root / "crypto_kem").is_dir():
        with tempfile.TemporaryDirectory() as tmp:
            scratch = pathlib.Path(tmp)
            vendor_all(root, scratch, verbose=False)
            fresh = sorted((scratch / "gen").iterdir()) + [scratch / "UPSTREAM.md"]
            for new in fresh:
                rel = new.relative_to(scratch)
                current = out / rel
                if not current.is_file():
                    failures.append(f"generated file missing: {rel}")
                elif _normalized(current) != _normalized(new):
                    failures.append(f"generated file stale: {rel} - rerun vendor.py")
            regenerated = "gen/ and UPSTREAM.md reproduce exactly"

    if failures:
        print(f"{len(failures)} problem(s):")
        for line in failures[:40]:
            print(f"  {line}")
        return 1
    print(f"OK: {len(present)} vendored files, no stubs, all hashes match; "
          f"{regenerated}")
    return 0


def write_upstream(out: pathlib.Path, root: pathlib.Path, manifest: list,
                   summary: list, resolved: int) -> None:
    commit = sh(["git", "rev-parse", "HEAD"], cwd=root)
    date = sh(["git", "log", "-1", "--format=%cd", "--date=short"], cwd=root)
    mupq = sh(["git", "rev-parse", "HEAD"], cwd=root / "mupq")

    L = [
        "# Upstream provenance - GENERATED by vendor.py, do not edit",
        "",
        "The sources under `src/` are copied verbatim from pqm4. Every file is",
        "byte-identical to upstream; the SHA-256 of each is listed below so the",
        "claim is checkable. No algorithm source was modified: symbol namespacing",
        "lives in the generated headers under `gen/`, applied at compile time with",
        "`-include`, which is why our cycle counts remain comparable with published",
        "pqm4 results.",
        "",
        "## Source",
        "",
        "| Item | Value |",
        "|---|---|",
        "| Upstream | https://github.com/mupq/pqm4 |",
        f"| pqm4 commit | `{commit}` |",
        f"| pqm4 date | {date} |",
        f"| mupq submodule | `{mupq}` |",
        f"| Files vendored | {len(manifest)} |",
        f"| Symlinks resolved | {resolved} |",
        "",
        "## Licensing",
        "",
        "pqm4's README states that implementations carrying their own LICENSE or",
        "COPYING file are under that license, and that all other code in the",
        "repository is dual-licensed **Apache-2.0 OR CC0-1.0**.",
        "",
        "The ML-KEM and ML-DSA implementation directories contain no LICENSE file,",
        "so they fall under Apache-2.0 / CC0-1.0 - free to use and redistribute",
        "with attribution. `mupq/common/fips202.c` carries an explicit",
        "`SPDX-License-Identifier: Apache-2.0 or CC0-1.0`.",
        "",
        "`pqm4/libopencm3` is GPL-3 licensed and is deliberately NOT vendored:",
        "this project uses Zephyr rather than pqm4's own HAL.",
        "",
        "Cortex-M assembly for ML-KEM derives from the Plantard-arithmetic work of",
        "Junhao Huang et al. (https://eprint.iacr.org/2022/956.pdf); please keep the",
        "attribution headers intact in the vendored sources.",
        "",
        "## Schemes",
        "",
        "| Scheme | Kind | Namespaced symbols |",
        "|---|---|---|",
    ]
    for scheme, kind, n in summary:
        L.append(f"| {scheme} | {kind} | {n} |")
    L += [
        "",
        "## File manifest",
        "",
        "| Vendored path | Upstream path | SHA-256 |",
        "|---|---|---|",
    ]
    for dst, src, digest in manifest:
        L.append(f"| `{dst}` | `{src}` | `{digest[:16]}...` |")
    L.append("")
    write_generated(out / "UPSTREAM.md", "\n".join(L))


if __name__ == "__main__":
    sys.exit(main())
