#!/usr/bin/env python3
"""gen_nistkat.py - embed official NIST ACVP known-answer vectors for the
on-device KAT (IMAGE=kat).

  python modules/pqm4_glue/kat/gen_nistkat.py                # download + write
  python modules/pqm4_glue/kat/gen_nistkat.py --acvp-dir D   # use local JSON
  python modules/pqm4_glue/kat/gen_nistkat.py --check        # verify header

Source: usnistgov/ACVP-Server, gen-val/json-files/*/internalProjection.json,
pinned to ACVP_COMMIT below so the embedded bytes are reproducible. The chosen
test-case ids are written into the header, so every vector is traceable back to
one tcId in one NIST file.

Selection per parameter set (kept small on purpose - the whole matrix of every
test case would not fit a sensible KAT image, and one well-chosen case per
path already proves byte-exact conformance):

  ML-KEM  keyGen          first AFT case                         (d, z -> ek, dk)
          encapsulation   first AFT case                         (ek, m -> c, K)
                          and decapsulation of that c with its dk (-> K)
          decapsulation   first VAL case with reason
                          "modified ciphertext"                  (implicit rejection)
  ML-DSA  keyGen          first AFT case                         (seed -> pk, sk)
          sigGen          external/pure, deterministic and hedged: the case with
                          the shortest message among those with a NON-EMPTY
                          context, so the context path is exercised
          sigVer          external/pure: one case expected to verify and one
                          "modified signature - z" case expected to fail

Continuity with the original hand-embedded nistkat_mlkem768.h (tcId 26 for both
paths): the ML-KEM-768 keyGen case is byte-identical. The encapsulation case is
not - NIST's encapDecap file is flagged isSample and has been regenerated since,
so tcId 26 now holds different (equally official) bytes. Pinning ACVP_COMMIT is
what keeps the embedded set reproducible from here on.

Not covered, and why: the encapsulationKeyCheck / decapsulationKeyCheck groups
test FIPS 203 input validation, which pqm4's crypto_kem_* API does not expose;
the internal and preHash ML-DSA interfaces are not exposed by pqm4 either.
"""
from __future__ import annotations

import argparse
import json
import pathlib
import sys
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "nistkat_vectors.h"

ACVP_COMMIT = "975de31eb83d87039ec88934fdc47d8c312b892d"
ACVP_URL = ("https://raw.githubusercontent.com/usnistgov/ACVP-Server/"
            f"{ACVP_COMMIT}/gen-val/json-files/{{name}}/internalProjection.json")
FILES = [
    "ML-KEM-keyGen-FIPS203",
    "ML-KEM-encapDecap-FIPS203",
    "ML-DSA-keyGen-FIPS204",
    "ML-DSA-sigGen-FIPS204",
    "ML-DSA-sigVer-FIPS204",
]

KEM_SETS = ["ML-KEM-512", "ML-KEM-768", "ML-KEM-1024"]
DSA_SETS = ["ML-DSA-44", "ML-DSA-65", "ML-DSA-87"]


# ---- loading -----------------------------------------------------------------

def load(acvp_dir: pathlib.Path | None) -> dict:
    data = {}
    for name in FILES:
        if acvp_dir is not None:
            text = (acvp_dir / f"{name}.json").read_text()
        else:
            url = ACVP_URL.format(name=name)
            print(f"  fetching {name}")
            with urllib.request.urlopen(url, timeout=120) as response:
                text = response.read().decode("utf-8")
        data[name] = json.loads(text)
    return data


def groups(doc: dict, **match) -> list:
    return [g for g in doc["testGroups"]
            if all(g.get(k) == v for k, v in match.items())]


def one_group(doc: dict, **match) -> dict:
    found = groups(doc, **match)
    if len(found) != 1:
        raise SystemExit(f"expected exactly one group for {match}, got {len(found)}")
    return found[0]


# ---- selection ---------------------------------------------------------------

def select_kem(data: dict, parameter_set: str) -> dict:
    keygen = one_group(data["ML-KEM-keyGen-FIPS203"],
                       parameterSet=parameter_set)["tests"][0]
    encap_doc = data["ML-KEM-encapDecap-FIPS203"]
    encap = one_group(encap_doc, parameterSet=parameter_set,
                      function="encapsulation")["tests"][0]
    decap_group = one_group(encap_doc, parameterSet=parameter_set,
                            function="decapsulation")
    reject = next(t for t in decap_group["tests"]
                  if t["reason"] == "modified ciphertext")
    return dict(keygen=keygen, encap=encap, reject=reject)


def shortest(tests: list) -> dict:
    return min(tests, key=lambda t: (len(t["message"]), t["tcId"]))


def select_dsa(data: dict, parameter_set: str) -> dict:
    keygen = one_group(data["ML-DSA-keyGen-FIPS204"],
                       parameterSet=parameter_set)["tests"][0]

    siggen = {}
    for deterministic in (True, False):
        group = one_group(data["ML-DSA-sigGen-FIPS204"],
                          parameterSet=parameter_set,
                          deterministic=deterministic,
                          signatureInterface="external", preHash="pure")
        with_context = [t for t in group["tests"] if t["context"]]
        siggen[deterministic] = shortest(with_context)

    group = one_group(data["ML-DSA-sigVer-FIPS204"],
                      parameterSet=parameter_set,
                      signatureInterface="external", preHash="pure")
    valid = shortest([t for t in group["tests"] if t["testPassed"]])
    invalid = shortest([t for t in group["tests"]
                        if not t["testPassed"]
                        and t["reason"] == "modified signature - z"])
    return dict(keygen=keygen, siggen_det=siggen[True],
                siggen_hedged=siggen[False], sigver_valid=valid,
                sigver_invalid=invalid)


# ---- emission ----------------------------------------------------------------

class Emitter:
    """Collects byte arrays and returns the C expressions that reference them."""

    def __init__(self):
        self.arrays = []

    def bytes_ref(self, name: str, hex_text: str) -> str:
        raw = bytes.fromhex(hex_text)
        if not raw:
            return "{ NULL, 0U }"
        lines = [f"static const uint8_t {name}[{len(raw)}] = {{"]
        for offset in range(0, len(raw), 12):
            chunk = ", ".join(f"0x{b:02x}" for b in raw[offset:offset + 12])
            lines.append(f"\t{chunk},")
        lines.append("};")
        self.arrays.append("\n".join(lines))
        return f"{{ {name}, {len(raw)}U }}"


def c_ident(scheme: str) -> str:
    return scheme.replace("-", "_")


def emit(data: dict) -> str:
    em = Emitter()
    kem_entries, dsa_entries = [], []

    for parameter_set in KEM_SETS:
        scheme = parameter_set.lower()
        p = f"nistkat_{c_ident(scheme)}"
        v = select_kem(data, parameter_set)
        kg, en, rj = v["keygen"], v["encap"], v["reject"]
        kem_entries.append("\n".join([
            "\t{",
            f'\t\t.scheme_name = "{scheme}",',
            f"\t\t.keygen_tcid = {kg['tcId']}U,",
            f"\t\t.keygen_d = {em.bytes_ref(p + '_kg_d', kg['d'])},",
            f"\t\t.keygen_z = {em.bytes_ref(p + '_kg_z', kg['z'])},",
            f"\t\t.keygen_ek = {em.bytes_ref(p + '_kg_ek', kg['ek'])},",
            f"\t\t.keygen_dk = {em.bytes_ref(p + '_kg_dk', kg['dk'])},",
            f"\t\t.encap_tcid = {en['tcId']}U,",
            f"\t\t.encap_ek = {em.bytes_ref(p + '_en_ek', en['ek'])},",
            f"\t\t.encap_dk = {em.bytes_ref(p + '_en_dk', en['dk'])},",
            f"\t\t.encap_m = {em.bytes_ref(p + '_en_m', en['m'])},",
            f"\t\t.encap_c = {em.bytes_ref(p + '_en_c', en['c'])},",
            f"\t\t.encap_k = {em.bytes_ref(p + '_en_k', en['k'])},",
            f"\t\t.reject_tcid = {rj['tcId']}U,",
            f"\t\t.reject_dk = {em.bytes_ref(p + '_rj_dk', rj['dk'])},",
            f"\t\t.reject_c = {em.bytes_ref(p + '_rj_c', rj['c'])},",
            f"\t\t.reject_k = {em.bytes_ref(p + '_rj_k', rj['k'])},",
            "\t},",
        ]))

    for parameter_set in DSA_SETS:
        scheme = parameter_set.lower()
        p = f"nistkat_{c_ident(scheme)}"
        v = select_dsa(data, parameter_set)
        kg = v["keygen"]

        def siggen(tag: str, t: dict, deterministic: bool) -> str:
            rnd = "00" * 32 if deterministic else t["rnd"]
            return "\n".join([
                "{",
                f"\t\t\t.tcid = {t['tcId']}U,",
                f"\t\t\t.is_deterministic = {'true' if deterministic else 'false'},",
                f"\t\t\t.sk = {em.bytes_ref(p + tag + '_sk', t['sk'])},",
                f"\t\t\t.message = {em.bytes_ref(p + tag + '_msg', t['message'])},",
                f"\t\t\t.context = {em.bytes_ref(p + tag + '_ctx', t['context'])},",
                f"\t\t\t.rnd = {em.bytes_ref(p + tag + '_rnd', rnd)},",
                f"\t\t\t.signature = {em.bytes_ref(p + tag + '_sig', t['signature'])},",
                "\t\t}",
            ])

        def sigver(tag: str, t: dict) -> str:
            return "\n".join([
                "{",
                f"\t\t\t.tcid = {t['tcId']}U,",
                f"\t\t\t.is_expected_valid = {'true' if t['testPassed'] else 'false'},",
                f"\t\t\t.pk = {em.bytes_ref(p + tag + '_pk', t['pk'])},",
                f"\t\t\t.message = {em.bytes_ref(p + tag + '_msg', t['message'])},",
                f"\t\t\t.context = {em.bytes_ref(p + tag + '_ctx', t['context'])},",
                f"\t\t\t.signature = {em.bytes_ref(p + tag + '_sig', t['signature'])},",
                "\t\t}",
            ])

        dsa_entries.append("\n".join([
            "\t{",
            f'\t\t.scheme_name = "{scheme}",',
            f"\t\t.keygen_tcid = {kg['tcId']}U,",
            f"\t\t.keygen_seed = {em.bytes_ref(p + '_kg_seed', kg['seed'])},",
            f"\t\t.keygen_pk = {em.bytes_ref(p + '_kg_pk', kg['pk'])},",
            f"\t\t.keygen_sk = {em.bytes_ref(p + '_kg_sk', kg['sk'])},",
            f"\t\t.siggen_deterministic = {siggen('_sgd', v['siggen_det'], True)},",
            f"\t\t.siggen_hedged = {siggen('_sgh', v['siggen_hedged'], False)},",
            f"\t\t.sigver_valid = {sigver('_svv', v['sigver_valid'])},",
            f"\t\t.sigver_invalid = {sigver('_svi', v['sigver_invalid'])},",
            "\t},",
        ]))

    header = [
        "/*******************************************************************************",
        " * File name:   nistkat_vectors.h",
        " *",
        " * Description: GENERATED by modules/pqm4_glue/kat/gen_nistkat.py - do not edit",
        " *              by hand. Official NIST ACVP known-answer vectors for ML-KEM",
        " *              (FIPS 203) and ML-DSA (FIPS 204), one selected test case per",
        " *              path per parameter set. Source: usnistgov/ACVP-Server",
        f" *              commit {ACVP_COMMIT[:12]}, internalProjection.json files.",
        " *              Include from exactly one translation unit (nistkat.c).",
        " *",
        " * SPDX-License-Identifier: Apache-2.0",
        " ******************************************************************************/",
        "#ifndef PQM4_GLUE_NISTKAT_VECTORS_H_",
        "#define PQM4_GLUE_NISTKAT_VECTORS_H_",
        "",
        "#include <stdbool.h>",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        '#include "nistkat.h"',
        "",
    ]
    body = "\n\n".join(em.arrays)
    tables = [
        "",
        "static const NistKat_KemVector_t nistkat_kem_vectors[] = {",
        *kem_entries,
        "};",
        "",
        "static const NistKat_SignVector_t nistkat_sign_vectors[] = {",
        *dsa_entries,
        "};",
        "",
        "#endif /* PQM4_GLUE_NISTKAT_VECTORS_H_ */",
        "",
    ]
    return "\n".join(header) + body + "\n" + "\n".join(tables)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--acvp-dir", type=pathlib.Path,
                   help="directory holding the five <name>.json files "
                        "(default: download the pinned commit)")
    p.add_argument("--check", action="store_true",
                   help="regenerate in memory and fail if the header differs")
    args = p.parse_args()

    text = emit(load(args.acvp_dir))
    if args.check:
        current = OUT.read_text() if OUT.exists() else ""
        if current != text:
            print(f"{OUT} is stale - rerun without --check")
            return 1
        print(f"OK: {OUT.name} matches ACVP commit {ACVP_COMMIT[:12]}")
        return 0

    # newline="\n": the header is compared byte-for-byte by --check, so it must
    # not pick up CRLF when regenerated on Windows.
    OUT.write_text(text, newline="\n")
    print(f"wrote {OUT} ({len(text.encode())} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
