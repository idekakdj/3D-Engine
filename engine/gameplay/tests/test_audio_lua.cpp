// The script-side `audio` module on an offline (deviceless) mixer.
#if AE_WITH_AUDIO && AE_WITH_SCRIPTING

#    include "aether/audio/audio_subsystem.h"
#    include "aether/scene/transform_utils.h"
#    include "aether/scene/world.h"
#    include "aether/scripting/script_vm.h"
#    include "audio_lua_bindings.h"

#    include <doctest/doctest.h>

using namespace aether;

TEST_CASE("scripts play, control and follow sounds; missing files are inert") {
    World world;
    audio::AudioConfig config;
    config.content_root = AE_TEST_CONTENT_DIR;
    config.output       = audio::AudioOutput::Offline;
    audio::AudioSubsystem audio(config);
    const Entity          e = world.create("Speaker");
    scene::set_local_position(world, e, Vec3(2.0f, 0.0f, 0.0f));
    world.update_transforms();

    scripting::ScriptVM vm(world);
    gameplay::register_audio_lua_bindings(vm, &audio);

    auto ok = vm.run_string(R"(
        h = audio.play("sounds/ambient_loop.wav", { loop = true, volume = 0.5, pitch = 1.2, group = "music" })
        assert(h:playing())
        h:set_volume(0.1); h:set_pitch(0.9); h:set_position(Vec3(1, 0, 0))
        h:stop()
        assert(not h:playing())
        h:stop()

        local missing = audio.play("sounds/nope.wav", { position = Vec3(0, 0, 0) })
        assert(not missing:playing())
        missing:set_volume(1); missing:stop()

        f = audio.play_at(world.find("Speaker"), "sounds/ambient_loop.wav", { loop = true })
        assert(f:playing())
        audio.set_group_volume("sfx", 0.25)
        assert(audio.group_volume("sfx") == 0.25)
        assert(getmetatable(f) == false)
    )");
    CHECK_MESSAGE(ok.has_value(), (ok ? "" : ok.error().message));
    CHECK(audio.engine().group_volume(audio::AudioGroup::Sfx) == 0.25f);
    CHECK(audio.engine().voice_count() == 1);

    CHECK_FALSE(vm.run_string("audio.play('sounds/hop.wav', { group = 'voice' })").has_value());
    CHECK_FALSE(vm.run_string("audio.play('sounds/hop.wav', { volume = 'loud' })").has_value());
    CHECK_FALSE(vm.run_string("audio.play_at(nil, 'sounds/hop.wav')").has_value());
}

#endif
