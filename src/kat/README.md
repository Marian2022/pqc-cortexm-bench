# On-device KAT vectors (O1)

Drop host-generated NIST Known-Answer Test data here (one small `.c`/`.h` per scheme+level) and
wire it into `pqc_kat_selftest()` in `../../modules/pqm4_glue/pqc_glue.c`.

Generate the expected vectors on the **host** (liboqs / PQClean), not on-device:
- fixed seed -> run KeyGen (+ Encap for KEM / Sign for SIGN)
- store the expected output (or its SHA-256) as `kat_expected_<scheme>`
- self-test reproduces the run on-device with the same seed and compares.

Keep vectors small (compiled into flash). This closes O1: "PQC validated on the hardware target."
