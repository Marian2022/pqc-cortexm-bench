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

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(pqc_cortexm_bench LANGUAGES C ASM)

target_sources(app PRIVATE
  src/main.c
  src/bench.c
  src/baseline_classic.c
  src/led_play.c
)

target_include_directories(app PRIVATE src)
