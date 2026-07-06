# SPDX-License-Identifier: Apache-2.0
#
# Compiles the glue + the SELECTED pqm4 scheme out of the untouched ../../../pqm4
# tree. One scheme per firmware image, chosen by -DSCHEME=... at build time.
#
# NOTE: pqm4 scheme directory names and impl subdir names differ across commits
# (recent: mlkem/mldsa; older: kyber/dilithium; impls: m4fspeed/m4fstack/m4f/ref).
# The maps below assume a recent layout - VERIFY against your pinned pqm4 commit
# and adjust PQM4_DIR / PQM4_IMPL if a path doesn't exist.

if(NOT DEFINED SCHEME)
  set(SCHEME "ml-kem-768" CACHE STRING "PQC scheme+level or classical baseline")
endif()

# Locate pqm4 as a sibling of the manifest repo in the west topdir.
set(PQM4_ROOT "${WEST_TOPDIR}/pqm4" CACHE PATH "Path to untouched pqm4 checkout")

zephyr_library()
zephyr_library_sources(
  ${CMAKE_CURRENT_SOURCE_DIR}/pqc_glue.c
  ${CMAKE_CURRENT_SOURCE_DIR}/hal_zephyr.c
  ${CMAKE_CURRENT_SOURCE_DIR}/randombytes.c
)
zephyr_include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

# Portable-C fallback selects the 'clean'/'ref' impl instead of M4 asm.
if(CONFIG_PQM4_GLUE_FORCE_PORTABLE_C)
  set(_kem_impl  "clean")
  set(_sign_impl "clean")
else()
  set(_kem_impl  "m4fspeed")   # or m4fstack for the low-RAM variant
  set(_sign_impl "m4f")
endif()

# -------- map SCHEME -> {kind, pqm4 dir, impl, human name} --------
set(_kind "")
set(_pqdir "")
set(_impl "")

if(SCHEME MATCHES "^ml-kem-(512|768|1024)$")
  set(_kind "KEM")
  set(_pqdir "crypto_kem/${SCHEME}/${_kem_impl}")
  set(_impl ${_kem_impl})
elseif(SCHEME MATCHES "^ml-dsa-(44|65|87)$")
  set(_kind "SIGN")
  set(_pqdir "crypto_sign/${SCHEME}/${_sign_impl}")
  set(_impl ${_sign_impl})
elseif(SCHEME STREQUAL "rsa-2048")
  set(_kind "RSA")
elseif(SCHEME STREQUAL "ecdsa-p256")
  set(_kind "ECDSA")
else()
  message(FATAL_ERROR "Unknown SCHEME='${SCHEME}'. Use ml-kem-512|768|1024, "
                      "ml-dsa-44|65|87, rsa-2048, ecdsa-p256.")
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
      "Check the impl name (m4fspeed/m4fstack/m4f/clean) and dir naming "
      "(ml-kem-* vs kyber*) in your pinned pqm4 commit, then adjust this file.")
  endif()

  # Scheme C + assembly sources.
  file(GLOB _scheme_c   "${_scheme_path}/*.c")
  file(GLOB _scheme_asm "${_scheme_path}/*.S" "${_scheme_path}/*.s")

  # pqm4 shared primitives (Keccak/fips202 etc.). Compile the M4 asm Keccak when
  # present; scheme sources include <fips202.h> from common/.
  set(_common "${PQM4_ROOT}/common")
  set(_common_srcs
    ${_common}/fips202.c
    ${_common}/randombytes.h   # header only; our randombytes.c provides the symbol
  )
  file(GLOB _keccak_asm "${_common}/keccakf1600.S")

  zephyr_library_sources(${_scheme_c} ${_scheme_asm} ${_common}/fips202.c ${_keccak_asm})
  zephyr_include_directories(${_scheme_path} ${_common})

  # Match the flags pqm4 asm expects; Zephyr already sets the M7 arch flags.
  zephyr_library_compile_options(-Wno-unused-function -Wno-unused-variable)
endif()

# Note: RSA/ECDSA (kind RSA/ECDSA) pull nothing from pqm4 - they build from
# Zephyr's Mbed TLS module and are driven by src/baseline_classic.c.
