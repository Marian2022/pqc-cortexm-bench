# On-device KAT validation (O1)

Phase B proves the imported pqm4 scheme produces the **exact** outputs pqm4's authors validate,
not merely that a round-trip is self-consistent. It works by replaying pqm4's own `testvectors`
sequence on the board under a deterministic RNG and comparing a digest against the host.

## How it works

- `CONFIG_PQM4_GLUE_KAT=y` swaps `randombytes.c` (real CSPRNG) for
  [`randombytes_kat.c`](../../modules/pqm4_glue/randombytes_kat.c) - a verbatim copy of the `surf`
  PRNG (pi-digit seed) from pqm4's `crypto_{kem,sign}/testvectors.c`.
- `pqc_kat_selftest()` in [`../../modules/pqm4_glue/pqc_glue.c`](../../modules/pqm4_glue/pqc_glue.c)
  replays the same loop pqm4's testvectors uses and absorbs the emitted byte stream into SHAKE256:
  - **KEM** (`NTESTS=2`): per iteration `pk || sk || ct || key_b || key_a`.
  - **SIGN** (message length `0,1,2,...,1024`): per iteration `pk || sk || sm` (attached
    `crypto_sign` / `crypto_sign_open`).
- The board prints `KAT digest <scheme> = <64 hex chars>` over UART. In a KAT image the device runs
  **only** the KAT (no round-trip, no benchmark) so the PRNG stream stays aligned with the host.

> If pqm4 changes its testvectors `NTESTS` / `MAXMLEN` defaults, update the matching `#define`s in
> `pqc_glue.c` or the digests won't line up.

## Produce the host reference and compare

1. Build + flash a KAT image and capture the printed digest:
   ```sh
   west build -b nucleo_h753zi pqc-cortexm-bench -p -- -DSCHEME=ml-kem-768 -DCONFIG_PQM4_GLUE_KAT=y
   west flash    # read: KAT digest ml-kem-768 = <hex>
   ```

2. Build pqm4's host test-vector binary for the same scheme in a plain pqm4 checkout (see pqm4's
   README - the `mupq` host platform, e.g. `make PLATFORM=host .../testvectors`), run it, and save
   its hex output:
   ```sh
   ./testvectors-host > tv_ml-kem-768.txt      # exact target name per pqm4 docs
   ```

3. Reduce that hex stream to the same SHAKE256-32 digest the device computes:
   ```sh
   python3 - "$@" <<'PY' < tv_ml-kem-768.txt
   import sys, hashlib
   hexstr = ''.join(l.strip() for l in sys.stdin if l.strip() and not l.startswith('#'))
   print(hashlib.shake_256(bytes.fromhex(hexstr)).hexdigest(32))
   PY
   ```

4. The two 64-char digests must be identical -> **KAT PASS** for that scheme+level. Record the pair
   in this folder (e.g. `kat_ml-kem-768.txt`) as the O1 evidence for the thesis.

Repeat for each `-DSCHEME` (ml-kem-512/768/1024, ml-dsa-44/65/87). The device path and the host
path run the identical pqm4 source under the identical seed, so a match is authoritative.
