# aether.gameplay — the engine ASSEMBLY layer (Layer 4b, ADR-0003).
#
# Owns the Application (services + frame loop + subsystem registry), the asset->render bridge
# (AssetManager -> Renderer registration, ECS -> RenderScene), input action mapping, camera
# controllers, scene instantiation, module component codecs and the Layer-4a Lua bindings.
#
# Optional Layer-4a modules are integrated only when their targets exist, so gameplay builds
# before (and without) them:
#   aether.animation -> AE_WITH_ANIMATION=1   (AnimationSubsystem, skinning palettes)
#   aether.scripting -> AE_WITH_SCRIPTING=1   (ScriptingSubsystem, physics Lua bindings)

set(_gameplay_private_deps aether::physics imgui nlohmann_json::nlohmann_json aether_stb)
set(_gameplay_private_defines "AE_VERSION_STRING=\"${PROJECT_VERSION}\"")

if(TARGET aether.animation)
    list(APPEND _gameplay_private_deps aether::animation)
    list(APPEND _gameplay_private_defines AE_WITH_ANIMATION=1)
else()
    list(APPEND _gameplay_private_defines AE_WITH_ANIMATION=0)
endif()

if(TARGET aether.audio)
    list(APPEND _gameplay_private_deps aether::audio)
    list(APPEND _gameplay_private_defines AE_WITH_AUDIO=1)
else()
    list(APPEND _gameplay_private_defines AE_WITH_AUDIO=0)
endif()

if(TARGET aether.scripting)
    # scripting_lua = aether::scripting + sol2 with the module's exact configuration; only
    # src/*lua_bindings.cpp include lua_integration.h.
    list(APPEND _gameplay_private_deps aether::scripting_lua)
    list(APPEND _gameplay_private_defines AE_WITH_SCRIPTING=1)
else()
    list(APPEND _gameplay_private_defines AE_WITH_SCRIPTING=0)
endif()

aether_add_module(gameplay
    SOURCES
        src/application.cpp
        src/app_identity.cpp
        src/command_line.cpp
        src/input_map.cpp
        src/camera_controller.cpp
        src/render_bridge.cpp
        src/animation_bridge.cpp
        src/scene_instantiation.cpp
        src/component_codecs.cpp
        src/material_instance.cpp
        src/procedural_mesh.cpp
        src/environment.cpp
        src/asset_hot_reload.cpp
        src/lua_bindings.cpp
        src/audio_lua_bindings.cpp
        src/game_lua_bindings.cpp
        src/game_subsystem.cpp
        src/game_ui.cpp
        src/save_game.cpp
        src/imgui_panels.cpp
        src/terrain.cpp
        src/terrain_edit.cpp
        src/terrain_mesh.cpp
        src/terrain_render.cpp
        src/terrain_scene.cpp
        src/terrain_lua_bindings.cpp
        src/post_lua_bindings.cpp
    PUBLIC_DEPS
        aether::core
        aether::scene
        aether::rhi
        aether::renderer
        aether::assets
    PRIVATE_DEPS
        ${_gameplay_private_deps}
    PRIVATE_DEFINES
        ${_gameplay_private_defines})

aether_add_test(gameplay
    tests/test_command_line.cpp
    tests/test_input_map.cpp
    tests/test_fixed_step.cpp
    tests/test_render_bridge.cpp
    tests/test_scene_instantiation.cpp
    tests/test_component_codecs.cpp
    tests/test_material_instance.cpp
    tests/test_camera_controller.cpp
    tests/test_audio_lua.cpp
    tests/test_game.cpp
    tests/test_mouse_capture.cpp
    tests/test_terrain.cpp)

if(TARGET test.gameplay)
    # Tests build physics components / query the private test seams.
    target_link_libraries(test.gameplay PRIVATE aether::physics nlohmann_json::nlohmann_json)
    target_include_directories(test.gameplay PRIVATE src)
    target_compile_definitions(test.gameplay PRIVATE ${_gameplay_private_defines}
        AE_TEST_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content")
    if(TARGET aether.animation)
        target_link_libraries(test.gameplay PRIVATE aether::animation)
    endif()
    if(TARGET aether.audio)
        target_link_libraries(test.gameplay PRIVATE aether::audio)
        if(TARGET aether.scripting)
            target_link_libraries(test.gameplay PRIVATE aether::scripting)
        endif()
    endif()
endif()
