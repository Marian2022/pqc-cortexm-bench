# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)

# Register the in-repo glue module (the pqm4 registry, HAL, randombytes, KATs)
# without touching zephyr/. Must be set BEFORE find_package(Zephyr).
list(APPEND ZEPHYR_EXTRA_MODULES ${CMAKE_CURRENT_SOURCE_DIR}/modules/pqm4_glue)

# ---------------------------------------------------------------------------
# Image selection - driven entirely by images.json
# ---------------------------------------------------------------------------
#
#   west build -b nucleo_h753zi . -d build/<image> -p always -- -DIMAGE=<image>
#
# An image is a list of features; a feature brings Kconfig overlays and
# sources. This file knows no image names: adding an image is one entry in
# images.json, which host/pqbench/catalog.py reads as well.

set(PQC_IMAGES_FILE ${CMAKE_CURRENT_SOURCE_DIR}/images.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PQC_IMAGES_FILE})
file(READ ${PQC_IMAGES_FILE} PQC_IMAGES_JSON)

if(DEFINED SCHEME AND NOT DEFINED IMAGE)
  message(FATAL_ERROR
    "-DSCHEME was replaced by -DIMAGE (per-scheme images were removed; every "
    "image now selects schemes at run time). Use -DIMAGE=<name>, see images.json.")
endif()

if(NOT DEFINED IMAGE)
  string(JSON IMAGE GET "${PQC_IMAGES_JSON}" default_image)
endif()
set(IMAGE ${IMAGE} CACHE STRING "Firmware image from images.json" FORCE)

string(JSON _image_entry ERROR_VARIABLE _image_error
       GET "${PQC_IMAGES_JSON}" images ${IMAGE})
if(_image_error)
  string(JSON _replacement ERROR_VARIABLE _removed_error
         GET "${PQC_IMAGES_JSON}" removed_images ${IMAGE})
  string(JSON _image_count LENGTH "${PQC_IMAGES_JSON}" images)
  set(_known "")
  math(EXPR _last "${_image_count} - 1")
  foreach(_i RANGE ${_last})
    string(JSON _name MEMBER "${PQC_IMAGES_JSON}" images ${_i})
    string(APPEND _known " ${_name}")
  endforeach()
  if(NOT _removed_error)
    message(FATAL_ERROR
      "IMAGE='${IMAGE}' was removed: per-scheme images are gone and schemes are "
      "selected at run time. Build -DIMAGE=${_replacement} instead.")
  endif()
  message(FATAL_ERROR "Unknown IMAGE='${IMAGE}'. Known images:${_known}")
endif()

# Every feature is defined as 0 or 1 for C (-Wundef catches typos) and as a
# PQC_FEATURE_<X> CMake boolean for this file and the glue module.
set(PQC_ALL_FEATURES pqm4 wolf classic net kat leds handshake)
foreach(_feature ${PQC_ALL_FEATURES})
  string(TOUPPER ${_feature} _upper)
  set(PQC_FEATURE_${_upper} OFF)
endforeach()

string(JSON _feature_count LENGTH "${_image_entry}" features)
math(EXPR _last "${_feature_count} - 1")
set(PQC_IMAGE_FEATURES "")
foreach(_i RANGE ${_last})
  string(JSON _feature GET "${_image_entry}" features ${_i})
  if(NOT _feature IN_LIST PQC_ALL_FEATURES)
    message(FATAL_ERROR "images.json: image ${IMAGE} uses unknown feature '${_feature}'")
  endif()
  string(TOUPPER ${_feature} _upper)
  set(PQC_FEATURE_${_upper} ON)
  list(APPEND PQC_IMAGE_FEATURES ${_feature})
endforeach()
message(STATUS "pqc image: ${IMAGE} (features: ${PQC_IMAGE_FEATURES})")

# Kconfig overlays per feature. Appended BEFORE find_package(Zephyr) so Kconfig
# sees them; a user -DEXTRA_CONF_FILE (e.g. conf/net-debug.conf) stays first.
foreach(_feature ${PQC_IMAGE_FEATURES})
  string(JSON _conf_count LENGTH "${PQC_IMAGES_JSON}" features ${_feature} conf)
  if(_conf_count GREATER 0)
    math(EXPR _conf_last "${_conf_count} - 1")
    foreach(_j RANGE ${_conf_last})
      string(JSON _conf GET "${PQC_IMAGES_JSON}" features ${_feature} conf ${_j})
      list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_SOURCE_DIR}/${_conf})
    endforeach()
  endif()
endforeach()

# The west workspace topdir, where `west update` puts the pulled projects. In
# the documented in-tree layout that is this directory; a workspace initialized
# out-of-tree puts them one level up. Resolved by walking up to the nearest
# .west/ - the same rule west uses - because this runs before
# find_package(Zephyr), which is what would otherwise define WEST_TOPDIR.
set(PQC_TOPDIR ${CMAKE_CURRENT_SOURCE_DIR})
set(_dir ${CMAKE_CURRENT_SOURCE_DIR})
while(TRUE)
  if(EXISTS ${_dir}/.west)
    set(PQC_TOPDIR ${_dir})
    break()
  endif()
  get_filename_component(_parent ${_dir} DIRECTORY)
  if(_parent STREQUAL _dir)
    break()
  endif()
  set(_dir ${_parent})
endwhile()

# wolfSSL is GPL-2.0 and referenced, not vendored.
if(PQC_FEATURE_WOLF)
  set(PQC_WOLFSSL_DIR "")
  foreach(_candidate ${CMAKE_CURRENT_SOURCE_DIR}/wolfssl ${PQC_TOPDIR}/wolfssl)
    if(EXISTS ${_candidate}/zephyr/module.yml)
      set(PQC_WOLFSSL_DIR ${_candidate})
      break()
    endif()
  endforeach()
  if(NOT PQC_WOLFSSL_DIR)
    message(FATAL_ERROR
      "IMAGE=${IMAGE} needs wolfSSL, which is missing. It is GPL-2.0, so it is "
      "referenced rather than vendored. Looked in "
      "${CMAKE_CURRENT_SOURCE_DIR}/wolfssl and ${PQC_TOPDIR}/wolfssl.\n"
      "  west update\n"
      "or, without west:\n"
      "  git clone --depth 1 https://github.com/wolfSSL/wolfssl.git "
      "${PQC_TOPDIR}/wolfssl")
  endif()
  message(STATUS "pqc wolfssl: ${PQC_WOLFSSL_DIR}")
endif()

# src/handshake.c links the pqm4 registry directly (ML-KEM/ML-DSA) and needs
# the TCP transport - both are other features' sources, not this one's own,
# so a missing one is a link error with no obvious cause unless caught here.
if(PQC_FEATURE_HANDSHAKE AND NOT PQC_FEATURE_PQM4)
  message(FATAL_ERROR
    "IMAGE=${IMAGE} carries 'handshake' without 'pqm4': the handshake client "
    "calls into the pqm4 registry (ML-KEM/ML-DSA) directly. Add 'pqm4' to "
    "this image's features in images.json.")
endif()
if(PQC_FEATURE_HANDSHAKE AND NOT PQC_FEATURE_NET)
  message(FATAL_ERROR
    "IMAGE=${IMAGE} carries 'handshake' without 'net': the handshake client "
    "needs the TCP transport. Add 'net' to this image's features in images.json.")
endif()

# ---------------------------------------------------------------------------
# Measurement-experiment knobs (all optional)
# ---------------------------------------------------------------------------

# -DPQC_CACHE=off: the deterministic configuration, comparable with Cortex-M4
# literature. The banner reports the cache state read from SCB->CCR either way.
if(DEFINED PQC_CACHE)
  if(PQC_CACHE STREQUAL "off")
    list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conf/cache-off.conf)
  elseif(NOT PQC_CACHE STREQUAL "on")
    message(FATAL_ERROR "PQC_CACHE must be 'on' or 'off' (got '${PQC_CACHE}')")
  endif()
endif()

# -DPQC_RELOCATE_LIB=<library> -DPQC_RELOCATE_TO=ITCM|DTCM: move one library's
# code (ITCM) or data (DTCM) into tightly-coupled memory, to measure how much
# of a result is memory placement rather than the algorithm.
if(DEFINED PQC_RELOCATE_LIB)
  if(NOT PQC_RELOCATE_TO MATCHES "^(ITCM|DTCM)$")
    message(FATAL_ERROR "PQC_RELOCATE_TO must be ITCM or DTCM (got '${PQC_RELOCATE_TO}')")
  endif()
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conf/relocate.conf)
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(pqc_cortexm_bench LANGUAGES C ASM)

# ---------------------------------------------------------------------------
# Sources
# ---------------------------------------------------------------------------

target_sources(app PRIVATE
  src/main.c
  src/bench.c
  src/bench_stats.c
  src/command.c
  src/fault.c
  src/rng_bench.c
)

foreach(_feature ${PQC_IMAGE_FEATURES})
  string(JSON _source_count LENGTH "${PQC_IMAGES_JSON}" features ${_feature} sources)
  if(_source_count GREATER 0)
    math(EXPR _source_last "${_source_count} - 1")
    foreach(_j RANGE ${_source_last})
      string(JSON _source GET "${PQC_IMAGES_JSON}" features ${_feature} sources ${_j})
      target_sources(app PRIVATE ${_source})
    endforeach()
  endif()
endforeach()

target_include_directories(app PRIVATE src)

# conf/mbedtls.conf points TF_PSA_CRYPTO_USER_CONFIG_FILE at a header in src/.
# That header is included by the Mbed TLS sources, which are a different target
# from `app`, so the directory has to be visible Zephyr-wide rather than just
# to this application.
if(PQC_FEATURE_CLASSIC)
  zephyr_include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()

foreach(_feature ${PQC_ALL_FEATURES})
  string(TOUPPER ${_feature} _upper)
  if(PQC_FEATURE_${_upper})
    zephyr_compile_definitions(PQC_FEATURE_${_upper}=1)
  else()
    zephyr_compile_definitions(PQC_FEATURE_${_upper}=0)
  endif()
endforeach()
zephyr_compile_definitions(PQC_IMAGE_NAME="${IMAGE}")

# wolfSSL keeps a legacy `#define RNG WC_RNG` alias, which collides with the
# STM32 HAL's `#define RNG ((RNG_TypeDef *) RNG_BASE)` peripheral macro - the
# two arrive together because wolfSSL's settings.h includes <zephyr/kernel.h>.
# NO_OLD_RNGNAME is wolfSSL's own documented opt-out for exactly this clash.
if(PQC_FEATURE_WOLF)
  zephyr_compile_definitions(NO_OLD_RNGNAME)
endif()

if(PQC_FEATURE_NET)
  # Where host/echo_server.py is running. Override per machine:
  #   west build ... -- -DIMAGE=net-test -DPEER_IP=192.168.1.23
  if(NOT DEFINED PEER_IP)
    set(PEER_IP "192.168.1.100")
  endif()
  if(NOT DEFINED PEER_PORT)
    set(PEER_PORT 5001)
  endif()
  # Catch a mangled address at BUILD time. A stray space splits the argument
  # and PEER_IP silently becomes "192", which only surfaces as a runtime
  # "bad peer address" after a flash - an expensive way to find a typo.
  if(NOT PEER_IP MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR
      "PEER_IP='${PEER_IP}' is not a dotted-quad IPv4 address.\n"
      "Pass it with no spaces, e.g. -DPEER_IP=192.168.1.100")
  endif()
  zephyr_compile_definitions(PQC_PEER_IP="${PEER_IP}" PQC_PEER_PORT=${PEER_PORT})
  message(STATUS "net peer: ${PEER_IP}:${PEER_PORT}")
endif()

# ---------------------------------------------------------------------------
# Build identity, printed in the boot banner
# ---------------------------------------------------------------------------
#
# Captured at CONFIGURE time: an incremental rebuild after new commits keeps the
# old values. host/pqbench always builds pristine (-p always), so its images
# are exact; by hand, reconfigure (or build pristine) before a measured run.

execute_process(COMMAND git rev-parse --short=12 HEAD
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE PQC_BUILD_GIT OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE _git_rc ERROR_QUIET)
if(NOT _git_rc EQUAL 0 OR PQC_BUILD_GIT STREQUAL "")
  set(PQC_BUILD_GIT "unknown")
endif()
execute_process(COMMAND git status --porcelain
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE _git_status RESULT_VARIABLE _git_status_rc
                ERROR_QUIET)
if(NOT _git_status_rc EQUAL 0)
  set(PQC_BUILD_DIRTY 2)            # unknown
elseif(_git_status STREQUAL "")
  set(PQC_BUILD_DIRTY 0)
else()
  set(PQC_BUILD_DIRTY 1)
endif()
zephyr_compile_definitions(
  PQC_BUILD_GIT="${PQC_BUILD_GIT}"
  PQC_BUILD_DIRTY=${PQC_BUILD_DIRTY}
  PQC_BUILD_CC="${CMAKE_C_COMPILER_ID}-${CMAKE_C_COMPILER_VERSION}"
)

# ---------------------------------------------------------------------------
# Optional analysis builds
# ---------------------------------------------------------------------------

# -DPQC_STACK_USAGE=ON: per-function static stack estimates (.su files next to
# each object), a cross-check on the measured stack column. Adds no code.
if(PQC_STACK_USAGE)
  zephyr_compile_options(-fstack-usage)
endif()

if(DEFINED PQC_RELOCATE_LIB)
  if(NOT TARGET ${PQC_RELOCATE_LIB})
    message(FATAL_ERROR "PQC_RELOCATE_LIB='${PQC_RELOCATE_LIB}' is not a library "
                        "in this image (e.g. pqc_ml_kem_768, pqc_ml_dsa_65)")
  endif()
  if(PQC_RELOCATE_TO STREQUAL "ITCM")
    zephyr_code_relocate(LIBRARY ${PQC_RELOCATE_LIB} LOCATION ITCM_TEXT)
  else()
    zephyr_code_relocate(LIBRARY ${PQC_RELOCATE_LIB} LOCATION DTCM_DATA_BSS)
  endif()
  zephyr_compile_definitions(PQC_RELOCATION="${PQC_RELOCATE_LIB}->${PQC_RELOCATE_TO}")
  message(STATUS "relocating ${PQC_RELOCATE_LIB} to ${PQC_RELOCATE_TO}")
endif()
