# SPDX-License-Identifier: Apache-2.0
#
# pqm4 glue: compiles the vendored pqm4 library (modules/pqc_core) as a run-time
# registry of all six schemes, plus the platform contract pqm4 expects
# (randombytes, HAL) and the on-device KATs.
#
# Image selection happens in the top-level CMakeLists from images.json, which
# sets PQC_FEATURE_PQM4 / PQC_FEATURE_KAT before this module is processed.
# There is no per-scheme build any more: every pqm4 image carries all six
# schemes, each namespaced by its generated rename header, and picks one at run
# time through gen/pqc_registry.h.
#
# Sources are compiled from modules/pqc_core/src, where vendor.py resolved every
# pqm4 symlink into a byte-identical real file (see pqc_core/UPSTREAM.md). pqm4
# ships no portable-C implementation for these schemes; the two variants are
# both Cortex-M assembly:
#   default   ML-KEM m4fspeed, ML-DSA m4f
#   LOWRAM    m4fstack for both (CONFIG_PQM4_GLUE_LOWRAM)

set(PQC_CORE_DIR    "${CMAKE_CURRENT_SOURCE_DIR}/../pqc_core")
set(PQC_CORE_SRC    "${PQC_CORE_DIR}/src")
set(PQC_CORE_GEN    "${PQC_CORE_DIR}/gen")
set(PQC_COMMON      "${PQC_CORE_SRC}/common")

# Headers only (object sizes, registry types, KAT types) - safe to expose to
# every image, including those that link no pqm4 code.
zephyr_include_directories(
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/kat
  ${PQC_CORE_GEN}
)

# A deterministic RNG in an image that benchmarks would publish numbers taken
# under a predictable, non-representative entropy path. Refuse at build time.
if(NOT CONFIG_PQM4_GLUE_RNG_CSPRNG AND NOT PQC_FEATURE_KAT)
  message(FATAL_ERROR
    "A scripted/deterministic randombytes() was selected for IMAGE=${IMAGE}, "
    "which benchmarks. Deterministic RNGs are only allowed in IMAGE=kat.")
endif()

if(NOT PQC_FEATURE_PQM4)
  return()
endif()

if(NOT EXISTS "${PQC_COMMON}/fips202.c")
  message(FATAL_ERROR
    "Vendored pqm4 library missing (${PQC_COMMON}/fips202.c). Run:\n"
    "  python modules/pqc_core/vendor.py")
endif()

# -------- glue: platform contract + KATs --------
zephyr_library()
zephyr_library_sources(${CMAKE_CURRENT_SOURCE_DIR}/hal_zephyr.c)

# Exactly one randombytes() provider:
#   CSPRNG         real Zephyr CSPRNG, seeded from the STM32 TRNG (benchmarks)
#   NIST_SCRIPTED  replays fixed ACVP inputs (IMAGE=kat, official NIST KAT)
#   SURF           pqm4 testvectors' deterministic PRNG (IMAGE=kat, digest)
if(CONFIG_PQM4_GLUE_RNG_NIST_SCRIPTED)
  zephyr_library_sources(
    ${CMAKE_CURRENT_SOURCE_DIR}/randombytes_nistkat.c
    ${CMAKE_CURRENT_SOURCE_DIR}/kat/nistkat.c
  )
elseif(CONFIG_PQM4_GLUE_RNG_SURF)
  zephyr_library_sources(
    ${CMAKE_CURRENT_SOURCE_DIR}/randombytes_kat.c
    ${CMAKE_CURRENT_SOURCE_DIR}/kat/surfkat.c
  )
  zephyr_library_include_directories(${PQC_COMMON})   # fips202.h
else()
  zephyr_library_sources(${CMAKE_CURRENT_SOURCE_DIR}/randombytes.c)
endif()

# -------- pick the pqm4 implementation variant --------
if(CONFIG_PQM4_GLUE_LOWRAM)
  set(_kem_impl  "m4fstack")
  set(_sign_impl "m4fstack")
else()
  set(_kem_impl  "m4fspeed")
  set(_sign_impl "m4f")
endif()

# pqm4 sources are warning-heavy; don't let them fail a -Werror Zephyr build.
# -std=gnu17: pqm4 uses GNU C extensions (the `asm` keyword in matacc.h) that
# Zephyr's default strict -std=c17 rejects. Appended after Zephyr's flag, so the
# last -std wins for these libraries only.
set(_pqc_warn -Wno-unused-function -Wno-unused-variable
              -Wno-unused-but-set-variable -std=gnu17)

# Shared symmetric primitives: one copy, unrenamed, linked by every scheme.
# Only the assembly permutation is compiled - keccakf1600.c would duplicate the
# KeccakF1600_StatePermute symbol.
zephyr_library_named(pqc_shared)
zephyr_library_sources(${PQC_COMMON}/keccakf1600.S ${PQC_COMMON}/fips202.c)
zephyr_library_include_directories(${PQC_COMMON})
zephyr_library_compile_options(${_pqc_warn})

# One library per scheme, compiled from the SAME vendored sources with that
# scheme's generated rename header (-include), which namespaces its symbols.
# That is what lets six schemes - which all define crypto_kem_keypair,
# poly_ntt, indcpa_enc, ... - coexist in one link. The per-scheme library is
# also what host/pqbench/footprint.py attributes flash and RAM to.
foreach(_s ml-kem-512 ml-kem-768 ml-kem-1024 ml-dsa-44 ml-dsa-65 ml-dsa-87)
  if(_s MATCHES "^ml-kem")
    set(_v "${_kem_impl}")
  else()
    set(_v "${_sign_impl}")
  endif()
  set(_p "${PQC_CORE_SRC}/${_s}/${_v}")
  if(NOT EXISTS "${_p}")
    message(FATAL_ERROR "vendored scheme missing: ${_p}")
  endif()
  string(REPLACE "-" "_" _lib "${_s}")
  file(GLOB _sc "${_p}/*.c")
  file(GLOB _sa "${_p}/*.S" "${_p}/*.s")

  zephyr_library_named(pqc_${_lib})
  zephyr_library_sources(${_sc} ${_sa})
  # Our glue include dir FIRST so its randombytes.h wins: the platform
  # contract is a plain `randombytes`, and any PQClean-derived header on the
  # path would redirect it to PQCLEAN_randombytes, which nothing defines.
  # Then the scheme dir, whose params.h/api.h must beat any sibling's.
  zephyr_library_include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/include ${_p} ${PQC_COMMON})
  zephyr_library_compile_options(
    -include "${PQC_CORE_GEN}/${_s}_syms.h" ${_pqc_warn})
endforeach()

# The dispatch tables. Compiled with NO rename header - they refer to the
# namespaced symbols directly.
zephyr_library_named(pqc_registry)
zephyr_library_sources(${PQC_CORE_GEN}/pqc_registry.c)
zephyr_library_include_directories(${PQC_CORE_GEN})
