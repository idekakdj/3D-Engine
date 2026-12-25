# aether.audio — sound playback on miniaudio (Layer 4a). miniaudio stays PRIVATE: no ma_* type
# appears in include/aether/audio/*.
aether_add_module(audio
    SOURCES
        src/miniaudio_impl.cpp
        src/audio_engine.cpp
        src/audio_subsystem.cpp
    PUBLIC_DEPS
        aether::core
        aether::scene
    PRIVATE_DEPS
        aether_miniaudio)

# The third-party implementation TU is not held to the engine's warning level.
if(MSVC)
    set_source_files_properties(src/miniaudio_impl.cpp PROPERTIES COMPILE_OPTIONS "/w")
else()
    set_source_files_properties(src/miniaudio_impl.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()

aether_add_test(audio tests/audio_tests.cpp)

if(TARGET test.audio)
    # The shipped sample sounds are checked in place.
    target_compile_definitions(test.audio PRIVATE AE_TEST_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content")
endif()
