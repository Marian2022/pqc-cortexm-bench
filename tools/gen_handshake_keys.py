#!/usr/bin/env python3
"""gen_handshake_keys.py - mint the WP5 handshake server's static ML-DSA keys.

One keypair per security-level profile (pqc-512/768/1024, docs/wp5-protocol-
spec.md SS2), generated with `pqcrypto` (an independent, Rust-backed
implementation of FIPS 204 - see host/requirements.txt) so this never calls
back into the firmware's own vendored pqm4 for the keys it will later verify
against pqm4's signatures (T5.4.2's independent-implementation spirit, even
before a liboqs-grade interop oracle exists).

This is a DEV/TEST key, not a secret: docs/wp5-protocol-spec.md SS8 already
disclaims any real security property of this protocol, so there is nothing
to protect by keeping it out of git. The secret halves are tracked in
host/pqbench/handshake_dev_keys.json (deliberately NOT under host/pqbench/data/,
which this repo's .gitignore excludes wholesale) purely so a fresh clone can
run the server without regenerating anything; the public halves are pasted
into src/handshake.c's handshake_pinned_keys[] by hand after running this
(kept manual, rather than scripted, so that edit stays small and reviewable).

This script itself is NOT tracked (tools/ is gitignored in this repo, same as
tools/gen_classic_kat.py already is) - only its output is. Re-run it only if
you want a different key; the committed one is already what src/handshake.c
and host/pqbench/handshake_server.py agree on.

Run from the repo root:

  python tools/gen_handshake_keys.py

Prints the three public keys as C byte arrays (for src/handshake.c) and
writes/overwrites the JSON file both halves live in.
"""
from __future__ import annotations

import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "host"))

from pqcrypto.sign import ml_dsa_44, ml_dsa_65, ml_dsa_87  # noqa: E402

OUTPUT = pathlib.Path(__file__).resolve().parent.parent / "host" / "pqbench" / "handshake_dev_keys.json"

# profile name -> (ml-dsa module, level index, scheme name) - must match
# src/handshake.c's handshake_profiles[] exactly (name, kem, sign, levelIndex).
PROFILES = {
    "pqc-512": (ml_dsa_44, 0, "ml-dsa-44"),
    "pqc-768": (ml_dsa_65, 1, "ml-dsa-65"),
    "pqc-1024": (ml_dsa_87, 2, "ml-dsa-87"),
}


def c_byte_array(name: str, data: bytes) -> str:
    lines = [f"static const uint8_t {name}[{len(data)}] = {{"]
    for i in range(0, len(data), 12):
        row = ", ".join(f"0x{b:02x}U" for b in data[i:i + 12])
        lines.append(f"      {row},")
    lines.append("};")
    return "\n".join(lines)


def main() -> int:
    document = {}
    print("/* Paste into src/handshake.c, replacing the handshake_pinned_pqc_*_public_key arrays */")
    print()
    for profile, (module, level, scheme) in PROFILES.items():
        public_key, secret_key = module.keygen()
        document[profile] = {
            "scheme": scheme,
            "level_index": level,
            "public_key_hex": public_key.hex(),
            "secret_key_hex": secret_key.hex(),
        }
        var = "handshake_pinned_" + profile.replace("-", "_") + "_public_key"
        print(c_byte_array(var, public_key))
        print()

    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(document, indent=2) + "\n")
    print(f"wrote {OUTPUT}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
