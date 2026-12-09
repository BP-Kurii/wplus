# Monocypher 4.0.2 (https://monocypher.org), BSD-2-Clause or CC0 (LICENCE.md), by Loup
# Vaillant, Michael Savage and Fabio Scotoni. Unmodified sources of the release; checked
# against the SHA-512 of monocypher.org and the GitHub release. Used for the encrypted
# vault of the API secrets (Argon2id, XChaCha20-Poly1305; ADR-048).
add_library(monocypher STATIC monocypher.c monocypher.h)
target_include_directories(monocypher PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(monocypher PROPERTIES POSITION_INDEPENDENT_CODE ON C_STANDARD 99)
if(MSVC)
    target_compile_options(monocypher PRIVATE /wd4244) # upstream code, left unmodified
endif()
