# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)

# Register the in-repo glue module (which pulls selected pqm4 sources) without
# touching zephyr/. Must be set BEFORE find_package(Zephyr).
list(APPEND ZEPHYR_EXTRA_MODULES ${CMAKE_CURRENT_SOURCE_DIR}/modules/pqm4_glue)

# Classical baselines (O3) need Mbed TLS PSA crypto; layer that config in ONLY
# for the rsa-2048 / ecdsa-p256 images so PQC / ledtest builds stay lean. Must
# be appended BEFORE find_package(Zephyr) so Kconfig picks it up.
if(SCHEME STREQUAL "rsa-2048" OR SCHEME STREQUAL "ecdsa-p256")
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conf/mbedtls.conf)
endif()

# wolfSSL images (SCHEME=wolf-*): the second crypto provider, used for the TLS
# work and for comparing a production stack's PQC against pqm4's hand-optimized
# assembly. It ships its own Zephyr module, so it only needs registering.
# Kept OUT of every other image - Mbed TLS and wolfSSL must not share one build.
if(SCHEME MATCHES "^wolf-")
  # wolfSSL is a west project (see manifest/west.yml), so Zephyr discovers it
  # as a module automatically - no ZEPHYR_EXTRA_MODULES entry needed. Its own
  # CMakeLists is guarded by CONFIG_WOLFSSL, so non-wolf images compile none of
  # it even though the module is registered.
  if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/wolfssl/zephyr/module.yml)
    message(FATAL_ERROR
      "wolfSSL is missing. It is GPL-2.0, so it is referenced rather than "
      "vendored:\n  west config manifest.path manifest\n  west update")
  endif()
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conf/wolfssl.conf)
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(pqc_cortexm_bench LANGUAGES C ASM)

target_sources(app PRIVATE
  src/main.c
  src/bench.c
  src/baseline_classic.c
  src/led_play.c
)

# wolfCrypt driver: only in the wolf-* images, since it includes wolfSSL headers
# that exist on the include path only when that module is registered.
if(SCHEME MATCHES "^wolf-")
  target_sources(app PRIVATE src/wolf_bench.c)

  # wolfSSL keeps a legacy `#define RNG WC_RNG` alias, which collides with the
  # STM32 HAL's `#define RNG ((RNG_TypeDef *) RNG_BASE)` peripheral macro - the
  # two arrive together because wolfSSL's settings.h includes <zephyr/kernel.h>.
  # NO_OLD_RNGNAME is wolfSSL's own documented opt-out for exactly this clash
  # (see wolfssl/wolfcrypt/random.h). Global, so it also covers their sources.
  zephyr_compile_definitions(NO_OLD_RNGNAME)
endif()

target_include_directories(app PRIVATE src)
