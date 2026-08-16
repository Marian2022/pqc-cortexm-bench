# SPDX-License-Identifier: Apache-2.0
#
# Compiles the glue + the SELECTED pqm4 scheme straight out of the untouched
# ${WEST_TOPDIR}/pqm4 tree (never copied). One scheme per firmware image, chosen
# by -DSCHEME=... at build time.
#
# Verified against pqm4 @ cc2c1b9 (see west.yml):
#   crypto_kem/ml-kem-{512,768,1024}/{m4fspeed,m4fstack}
#   crypto_sign/ml-dsa-{44,65,87}/{m4f,m4fstack}
#   pqm4/common/keccakf1600.S        (asm Keccak permutation)
#   pqm4/mupq/common/fips202.c       (SHAKE sponge; from the mupq submodule)
# pqm4 ships NO portable-C ('clean'/'ref') impl for these schemes; the only
# non-speed variant is m4fstack (still Cortex-M asm) -> CONFIG_PQM4_GLUE_LOWRAM.

if(NOT DEFINED SCHEME)
  set(SCHEME "ml-kem-768" CACHE STRING "PQC scheme+level or classical baseline")
endif()

# Locate pqm4 + its mupq submodule as siblings of the manifest repo in the topdir.
set(PQM4_ROOT   "${WEST_TOPDIR}/pqm4"             CACHE PATH "Untouched pqm4 checkout")
set(PQM4_COMMON "${PQM4_ROOT}/common")            # asm Keccak, aes.c
set(MUPQ_COMMON "${PQM4_ROOT}/mupq/common")       # fips202.c/.h, randombytes.h (submodule)

# -------- glue base sources (my code) --------
zephyr_library()
zephyr_library_sources(
  ${CMAKE_CURRENT_SOURCE_DIR}/pqc_glue.c
  ${CMAKE_CURRENT_SOURCE_DIR}/hal_zephyr.c
)
# randombytes() provider - exactly one is compiled:
#   NISTKAT: scripted RNG that injects fixed ACVP seeds (official NIST KAT)
#   KAT:     deterministic 'surf' PRNG mirroring mupq testvectors.c
#   normal:  real CSPRNG
if(CONFIG_PQM4_GLUE_NISTKAT)
  zephyr_library_sources(${CMAKE_CURRENT_SOURCE_DIR}/randombytes_nistkat.c)
elseif(CONFIG_PQM4_GLUE_KAT)
  zephyr_library_sources(${CMAKE_CURRENT_SOURCE_DIR}/randombytes_kat.c)
else()
  zephyr_library_sources(${CMAKE_CURRENT_SOURCE_DIR}/randombytes.c)
endif()
zephyr_include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

# -------- pick the pqm4 implementation variant --------
if(CONFIG_PQM4_GLUE_LOWRAM)
  set(_kem_impl  "m4fstack")   # low-RAM Cortex-M asm
  set(_sign_impl "m4fstack")
else()
  set(_kem_impl  "m4fspeed")   # speed-optimized (default)
  set(_sign_impl "m4f")
endif()

# -------- map SCHEME -> {kind, pqm4 dir} --------
set(_kind "")
set(_pqdir "")

if(SCHEME MATCHES "^ml-kem-(512|768|1024)$")
  set(_kind "KEM")
  set(_pqdir "crypto_kem/${SCHEME}/${_kem_impl}")
elseif(SCHEME MATCHES "^ml-dsa-(44|65|87)$")
  set(_kind "SIGN")
  set(_pqdir "crypto_sign/${SCHEME}/${_sign_impl}")
elseif(SCHEME STREQUAL "rsa-2048")
  set(_kind "RSA")
elseif(SCHEME STREQUAL "ecdsa-p256")
  set(_kind "ECDSA")
elseif(SCHEME STREQUAL "ledtest")
  set(_kind "LEDS")   # board bring-up: LED light play, no crypto (src/led_play.c)
else()
  message(FATAL_ERROR "Unknown SCHEME='${SCHEME}'. Use ml-kem-512|768|1024, "
                      "ml-dsa-44|65|87, rsa-2048, ecdsa-p256, ledtest.")
endif()

zephyr_library_compile_definitions(PQC_SCHEME_NAME=\"${SCHEME}\")
# Global so the app (src/main.c, src/baseline_classic.c) sees the selected kind too.
zephyr_compile_definitions(SCHEME_KIND_${_kind})

# -------- pull in the pqm4 scheme sources (PQC only) --------
if(_kind STREQUAL "KEM" OR _kind STREQUAL "SIGN")
  set(_scheme_path "${PQM4_ROOT}/${_pqdir}")
  if(NOT EXISTS "${_scheme_path}")
    message(FATAL_ERROR
      "pqm4 scheme path not found: ${_scheme_path}\n"
      "Did `west update` run (with submodules)? Check the impl name "
      "(m4fspeed/m4fstack/m4f) and dir naming in your pinned pqm4 commit.")
  endif()
  if(NOT EXISTS "${MUPQ_COMMON}/fips202.c")
    message(FATAL_ERROR
      "Missing ${MUPQ_COMMON}/fips202.c - the pqm4 'mupq' submodule was not "
      "checked out. Ensure west.yml has `submodules: true` and re-run `west update`.")
  endif()

  # Scheme C + assembly (includes the scheme's own symmetric-fips202.c).
  file(GLOB _scheme_c   "${_scheme_path}/*.c")
  file(GLOB _scheme_asm "${_scheme_path}/*.S" "${_scheme_path}/*.s")

  # Shared Keccak: asm permutation from pqm4/common + SHAKE sponge from mupq/common.
  # Do NOT also compile mupq/common/keccakf1600.c (portable) - it would duplicate
  # the KeccakF1600_StatePermute symbol provided by the asm file.
  zephyr_library_sources(
    ${_scheme_c}
    ${_scheme_asm}
    ${PQM4_COMMON}/keccakf1600.S
    ${MUPQ_COMMON}/fips202.c
  )
  # Include order: scheme dir first, then mupq/common (fips202.h, randombytes.h),
  # then pqm4/common. Our own include/ (hal.h, pqc_api.h) is already on the path.
  zephyr_include_directories(${_scheme_path} ${MUPQ_COMMON} ${PQM4_COMMON})

  # pqm4 sources are warning-heavy; don't let them fail a -Werror Zephyr build.
  # -std=gnu17: pqm4 uses GNU C extensions (the `asm` keyword in matacc.h, etc.)
  # that strict ISO -std=c17 (Zephyr's default) rejects. Appended after Zephyr's
  # -std=c17, so the last -std wins for THIS library only. (-fgnu-keywords is
  # C++-only and does not help C.)
  zephyr_library_compile_options(-Wno-unused-function -Wno-unused-variable
                                 -Wno-unused-but-set-variable
                                 -std=gnu17)

  # On-device OFFICIAL NIST KAT. The expected vectors (nistkat_mlkem768.h) are
  # embedded for ml-kem-768 only, so refuse any other scheme up front.
  if(CONFIG_PQM4_GLUE_NISTKAT)
    if(NOT SCHEME STREQUAL "ml-kem-768")
      message(FATAL_ERROR
        "CONFIG_PQM4_GLUE_NISTKAT: NIST KAT vectors are embedded only for "
        "ml-kem-768 (got SCHEME=${SCHEME}).")
    endif()
    zephyr_library_sources(${CMAKE_CURRENT_SOURCE_DIR}/nistkat.c)
  endif()
endif()

# Note: RSA/ECDSA (kind RSA/ECDSA) pull nothing from pqm4 - they build from
# Zephyr's Mbed TLS module and are driven by src/baseline_classic.c.
