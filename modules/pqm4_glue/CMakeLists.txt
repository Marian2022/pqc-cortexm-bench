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

# Crypto sources. Preferred: the vendored library in modules/pqc_core/src, where
# every pqm4 symlink has been resolved into a real file (see pqc_core/vendor.py).
# That is what makes ml-kem-512/1024 and every ml-dsa level buildable on native
# Windows, where git leaves symlinks as unusable text stubs. Falls back to the
# raw pqm4 checkout if the tree has not been vendored yet.
set(PQC_CORE_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../pqc_core/src")
set(PQM4_ROOT   "${WEST_TOPDIR}/pqm4"             CACHE PATH "Untouched pqm4 checkout")

if(EXISTS "${PQC_CORE_SRC}/common/fips202.c")
  set(_use_vendored TRUE)
  set(PQC_COMMON "${PQC_CORE_SRC}/common")        # asm Keccak + SHAKE sponge
else()
  set(_use_vendored FALSE)
  set(PQC_COMMON "${PQM4_ROOT}/mupq/common")
  message(WARNING
    "modules/pqc_core/src not found - falling back to the raw pqm4 checkout. "
    "Only ml-kem-768 builds this way on native Windows. Run: "
    "python modules/pqc_core/vendor.py")
endif()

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
  set(_vendir "${SCHEME}/${_kem_impl}")
elseif(SCHEME MATCHES "^ml-dsa-(44|65|87)$")
  set(_kind "SIGN")
  set(_pqdir "crypto_sign/${SCHEME}/${_sign_impl}")
  set(_vendir "${SCHEME}/${_sign_impl}")
elseif(SCHEME STREQUAL "rsa-2048")
  set(_kind "RSA")
elseif(SCHEME STREQUAL "ecdsa-p256")
  set(_kind "ECDSA")
elseif(SCHEME STREQUAL "ledtest")
  set(_kind "LEDS")   # board bring-up: LED light play, no crypto (src/led_play.c)
elseif(SCHEME STREQUAL "all")
  set(_kind "ALL")    # every PQC scheme in one image, selected at run time
elseif(SCHEME MATCHES "^wolf-")
  set(_kind "WOLF")   # wolfSSL/wolfCrypt image - pulls nothing from pqm4
elseif(SCHEME STREQUAL "net-test")
  set(_kind "NET")    # Ethernet transport bring-up - no crypto at all
else()
  message(FATAL_ERROR "Unknown SCHEME='${SCHEME}'. Use all, ml-kem-512|768|1024, "
                      "ml-dsa-44|65|87, rsa-2048, ecdsa-p256, wolf-all, net-test, "
                      "ledtest.")
endif()

zephyr_library_compile_definitions(PQC_SCHEME_NAME=\"${SCHEME}\")
# Global so the app (src/main.c, src/baseline_classic.c) sees the selected kind too.
zephyr_compile_definitions(SCHEME_KIND_${_kind})

# -------- SCHEME=all: every scheme in one image --------
# Each scheme becomes its own library compiled from the SAME vendored sources
# with its own generated rename header (-include), which namespaces that
# scheme's symbols. That is what lets six schemes - which all define
# crypto_kem_keypair, poly_ntt, indcpa_enc, ... - coexist in one link.
# The shared Keccak is compiled once and deliberately NOT renamed.
if(_kind STREQUAL "ALL")
  if(NOT _use_vendored)
    message(FATAL_ERROR
      "SCHEME=all needs the vendored library. Run:\n"
      "  python modules/pqc_core/vendor.py")
  endif()

  set(PQC_CORE_GEN "${CMAKE_CURRENT_SOURCE_DIR}/../pqc_core/gen")
  set(_pqc_warn -Wno-unused-function -Wno-unused-variable
                -Wno-unused-but-set-variable -std=gnu17)

  # Shared symmetric primitives: one copy, unrenamed, linked by every scheme.
  zephyr_library_named(pqc_shared)
  zephyr_library_sources(${PQC_COMMON}/keccakf1600.S ${PQC_COMMON}/fips202.c)
  zephyr_library_include_directories(${PQC_COMMON})
  zephyr_library_compile_options(${_pqc_warn})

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

  # The dispatch tables. Compiled with NO rename header - it refers to the
  # namespaced symbols directly.
  zephyr_library_named(pqc_registry)
  zephyr_library_sources(${PQC_CORE_GEN}/pqc_registry.c)
  zephyr_library_include_directories(${PQC_CORE_GEN})
  zephyr_include_directories(${PQC_CORE_GEN})   # app sees pqc_registry.h
endif()

# -------- pull in the pqm4 scheme sources (PQC only) --------
if(_kind STREQUAL "KEM" OR _kind STREQUAL "SIGN")
  if(_use_vendored)
    set(_scheme_path "${PQC_CORE_SRC}/${_vendir}")
    set(_missing_hint "Run: python modules/pqc_core/vendor.py")
  else()
    set(_scheme_path "${PQM4_ROOT}/${_pqdir}")
    set(_missing_hint "Did `west update` run (with submodules)?")
  endif()
  if(NOT EXISTS "${_scheme_path}")
    message(FATAL_ERROR
      "scheme sources not found: ${_scheme_path}\n${_missing_hint}")
  endif()
  if(NOT EXISTS "${PQC_COMMON}/fips202.c")
    message(FATAL_ERROR
      "Missing ${PQC_COMMON}/fips202.c (SHAKE sponge). ${_missing_hint}")
  endif()

  # Scheme C + assembly (includes the scheme's own symmetric-fips202.c).
  file(GLOB _scheme_c   "${_scheme_path}/*.c")
  file(GLOB _scheme_asm "${_scheme_path}/*.S" "${_scheme_path}/*.s")

  # Shared Keccak: the asm permutation plus the SHAKE sponge. Do NOT also
  # compile keccakf1600.c (portable) - it would duplicate the
  # KeccakF1600_StatePermute symbol the asm file provides.
  zephyr_library_sources(
    ${_scheme_c}
    ${_scheme_asm}
    ${PQC_COMMON}/keccakf1600.S
    ${PQC_COMMON}/fips202.c
  )
  # Include order: scheme dir first (its params.h/api.h win), then the shared
  # headers. Our own include/ (hal.h, pqc_api.h) is already on the path.
  zephyr_include_directories(${_scheme_path} ${PQC_COMMON})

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
