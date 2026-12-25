# cmake/deps/audio.cmake - miniaudio (single header, public domain / MIT-0)
# OWNER: the audio module agent. Included by cmake/Dependencies.cmake only when engine/audio
# is enabled. aether.audio links it PRIVATELY: no miniaudio type appears in a public header.
#
# The repository also carries stb_vorbis (public domain / MIT) in extras/, which is what gives
# miniaudio its OGG Vorbis decoder; WAV, FLAC and MP3 are built into miniaudio.h.

# SOURCE_SUBDIR points nowhere on purpose: only the sources are wanted, not upstream's targets.
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG        0.11.25
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  aether-headers-only
    SYSTEM)
FetchContent_MakeAvailable(miniaudio)

find_package(Threads REQUIRED)
add_library(aether_miniaudio INTERFACE)
target_include_directories(aether_miniaudio SYSTEM INTERFACE "${miniaudio_SOURCE_DIR}")
# Struct layouts depend on these: every TU that includes miniaudio.h must see the same set.
target_compile_definitions(aether_miniaudio INTERFACE MA_NO_ENCODING MA_NO_GENERATION MA_NO_JACK)
# Device backends are loaded at runtime (dlopen / LoadLibrary), so no audio SDK is needed.
target_link_libraries(aether_miniaudio INTERFACE Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX)
    target_link_libraries(aether_miniaudio INTERFACE m)
endif()
