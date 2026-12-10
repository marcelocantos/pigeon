# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20)
project(pigeon C)

set(CMAKE_C_STANDARD 11)
# Position-independent objects, so the library links into PIE executables
# and shared objects without text relocations (🎯T97.5).
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# option() is for booleans: a value given to it is a help string's
# default and the variable becomes ON/OFF. These are values, so cache
# strings (🎯T73.12; PIGEON_MAX_MSG used to come out as OFF).
set(PIGEON_MAX_MSG "1048576" CACHE STRING "Maximum frame size in bytes (docs/protocol-v2.md section 4)")
set(PIGEON_CRYPTO_BACKEND "libsodium" CACHE STRING "Crypto backend (libsodium is the only one)")
set_property(CACHE PIGEON_CRYPTO_BACKEND PROPERTY STRINGS libsodium)
if(NOT PIGEON_MAX_MSG MATCHES "^[0-9]+$")
    message(FATAL_ERROR "PIGEON_MAX_MSG must be a number of bytes, not '${PIGEON_MAX_MSG}'")
endif()

add_library(pigeon STATIC
    src/pigeon.c
    src/crypto.c
    src/noise.c
    src/record.c
    src/session.c
    src/loopback.c
    src/pairingceremony_gen.c
    src/session_gen.c
    src/session_handshake.c
    src/listener.c
    src/pairing.c
    src/pairing_driver_fsm.c
    src/wire_gen.c
)

target_include_directories(pigeon PUBLIC include)
target_include_directories(pigeon PRIVATE include/pigeon src)

target_compile_definitions(pigeon PRIVATE
    PIGEON_MAX_MSG=${PIGEON_MAX_MSG}
)

# Baseline warnings and hardening (🎯T73.12). The core is clean under
# -Wall -Wextra -Wconversion; _FORTIFY_SOURCE needs optimisation, so it
# is off in Debug.
target_compile_options(pigeon PRIVATE
    -Wall -Wextra -Wconversion
    -fstack-protector-strong
    $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=2>
)
find_package(Threads REQUIRED)
target_link_libraries(pigeon PUBLIC Threads::Threads)

if(PIGEON_CRYPTO_BACKEND STREQUAL "libsodium")
    # Vendored static lib: c/vendor/build/lib/libsodium.a, built by
    # `bash c/vendor/build.sh libsodium` (or `make build-vendor-deps`).
    set(SODIUM_VENDOR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/vendor/build")
    set(SODIUM_VENDOR_LIB "${SODIUM_VENDOR_ROOT}/lib/libsodium.a")
    set(SODIUM_VENDOR_INC "${SODIUM_VENDOR_ROOT}/include")
    if(NOT EXISTS "${SODIUM_VENDOR_LIB}")
        message(FATAL_ERROR
            "vendored libsodium not built: ${SODIUM_VENDOR_LIB}\n"
            "run: bash c/vendor/build.sh libsodium")
    endif()
    target_compile_definitions(pigeon PRIVATE PIGEON_CRYPTO_LIBSODIUM)
    target_include_directories(pigeon PRIVATE "${SODIUM_VENDOR_INC}")
    target_link_libraries(pigeon PRIVATE "${SODIUM_VENDOR_LIB}")
else()
    # crypto.c, noise.c and record.c are written against libsodium only.
    message(FATAL_ERROR "unsupported PIGEON_CRYPTO_BACKEND '${PIGEON_CRYPTO_BACKEND}' (use libsodium)")
endif()
