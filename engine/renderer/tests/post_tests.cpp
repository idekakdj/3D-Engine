// Post effects and terrain materials (ADR-0024): the CPU mirror of the exposure / fog / depth-of-field
// arithmetic, and which passes a frame gets.
#include "mock_device.h"
#include "post_math.h"

#include "aether/renderer/renderer.h"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <vector>

using namespace aether;
using namespace aether::renderer;

TEST_CASE("post: exposure histogram bins and percentile average") {
    CHECK(exposure_bin(0.0f) == 0);
    CHECK(exposure_bin(1e9f) == kExposureBins - 1);
    CHECK(exposure_bin_log(exposure_bin(0.18f)) == doctest::Approx(std::log2(0.18f)).epsilon(0.05));

    std::array<u32, kExposureBins> bins{};
    bins[exposure_bin(0.001f)] = 500; // dark half: ignored below the 50th percentile
    bins[exposure_bin(1.0f)] = 450;
    bins[exposure_bin(1000.0f)] = 50; // highlights: ignored above the 95th
    CHECK(histogram_average_log(bins, 0.5f, 0.95f) == doctest::Approx(0.0).epsilon(0.1));
    CHECK(histogram_average_log(bins, 0.0f, 0.5f) == doctest::Approx(std::log2(0.001f)).epsilon(0.05));
    const std::array<u32, kExposureBins> empty{};
    CHECK(histogram_average_log(empty, 0.5f, 0.95f) == doctest::Approx(std::log2(kMiddleGrey)));

    CHECK(exposure_target_ev(std::log2(kMiddleGrey) + 2.0f, -4.0f, 4.0f) == doctest::Approx(2.0f));
    CHECK(exposure_target_ev(20.0f, -4.0f, 3.0f) == 3.0f);
    CHECK(adapt_ev(0.0f, 1.0f, 0.5f, 0.1f) == doctest::Approx(0.5f));  // brighter: up speed
    CHECK(adapt_ev(0.0f, -1.0f, 0.5f, 0.1f) == doctest::Approx(-0.1f)); // darker: down speed
    CHECK(adapt_blend(0.0f, 3.0f) == 0.0f);
}

TEST_CASE("post: height fog, circle of confusion, white balance") {
    PostProcessSettings s;
    s.fog_density = 0.05f;
    s.fog_height_falloff = 0.0f;
    const Vec3 eye(0.0f, 2.0f, 0.0f);
    CHECK(fog_opacity(s, eye, Vec3(0.0f, 2.0f, -20.0f)) == doctest::Approx(1.0f - std::exp(-1.0f)));
    s.fog_start = 20.0f;
    CHECK(fog_opacity(s, eye, Vec3(0.0f, 2.0f, -20.0f)) == doctest::Approx(0.0f));
    s.fog_start = 0.0f;
    s.fog_height_falloff = 0.3f;
    CHECK(fog_opacity(s, eye, Vec3(0.0f, 30.0f, -20.0f)) < fog_opacity(s, eye, Vec3(0.0f, -10.0f, -20.0f)));
    CHECK(fog_opacity(s, eye, Vec3(0.0f, 1.0e5f, 0.0f)) < 1.0f); // straight up: finite optical depth
    s.fog_max_opacity = 0.25f;
    CHECK(fog_opacity(s, eye, Vec3(0.0f, 2.0f, -1000.0f)) == doctest::Approx(0.25f));

    CHECK(circle_of_confusion(10.0f, 10.0f, 8.0f, 16.0f) == 0.0f);
    CHECK(circle_of_confusion(1e6f, 10.0f, 8.0f, 16.0f) == doctest::Approx(8.0f));
    CHECK(circle_of_confusion(0.5f, 10.0f, 8.0f, 16.0f) == -16.0f);

    const Vec3 neutral = white_balance(0.0f, 0.0f);
    CHECK(neutral.r == doctest::Approx(1.0f));
    CHECK(neutral.b == doctest::Approx(1.0f));
    const Vec3 warm = white_balance(1.0f, 0.0f);
    CHECK(warm.r > warm.b);
    CHECK(glm::dot(warm, Vec3(0.2126f, 0.7152f, 0.0722f)) == doctest::Approx(1.0f));

    CHECK(make_tonemap_post(s).flags == 0u);
    s.color_grading = true;
    s.auto_exposure = true;
    CHECK(make_tonemap_post(s).flags == (kPostFlagAutoExposure | kPostFlagGrading));
    CHECK(make_tonemap_post(s).inv_gamma.g == 1.0f);
}

TEST_CASE("post: a frame has no extra passes unless an effect is on") {
    test::MockDevice device;
    auto             created = Renderer::create(RendererDesc{ &device, UVec2(160, 90) });
    REQUIRE(created);
    Renderer&    r = *created.value();
    RenderTarget target{ device.make_target(160, 90), rhi::Format::BGRA8Unorm, UVec2(160, 90),
                         rhi::ResourceState::Undefined, rhi::ResourceState::ColorAttachment };
    auto         passes = [&](const PostProcessSettings& post) {
        RenderScene s;
        s.post = post;
        device.state.texture_state[target.texture.value] = rhi::ResourceState::Undefined;
        r.render(s, device.cmd_, target);
        CHECK(device.cmd_.balanced());
        return r.stats().render_passes;
    };
    const u32 base = passes({});
    REQUIRE(base > 0);
    PostProcessSettings post;
    post.fog = true; // in the existing shaders
    post.color_grading = true; // in the tonemap pass
    CHECK(passes(post) == base);
    post.auto_exposure = true;
    CHECK(passes(post) == base + 3); // clear, histogram, adapt
    post.depth_of_field = true;
    CHECK(passes(post) == base + 3 + 5);
    CHECK(passes({}) == base);
    // Screen-space reflections: nothing to reflect from on the first frame, so only the colour is
    // kept; the trace joins from the second. Off again: no passes.
    PostProcessSettings reflections;
    reflections.screen_space_reflections = true;
    CHECK(passes(reflections) == base + 1);
    CHECK(passes(reflections) == base + 2);
    CHECK(passes({}) == base);
    CHECK(passes(reflections) == base + 1); // the old history is not used
    CHECK(passes({}) == base);
    r.settings().ssr = true; // the renderer-wide switch
    passes({});
    CHECK(passes({}) == base + 2);
}
