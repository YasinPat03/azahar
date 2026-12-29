// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "audio_core/codec.h"
#include "audio_core/interpolate.h"
#include "audio_core/polyphase_tables.h"
#include "common/scope_exit.h"
#include "common/settings.h"
#include "core/arm/fastinterp/fastinterp_cache.h"
#include "core/core_timing.h"
#include "core/frontend/framebuffer_layout.h"
#include "video_core/pica/regs_internal.h"
#include "video_core/shader/generator/pica_fs_config.h"
#include "video_core/texture/etc1.h"

#ifdef ENABLE_VULKAN
#include <spirv-tools/libspirv.hpp>
#include "video_core/shader/generator/spv_fs_shader_gen.h"
#endif

TEST_CASE("FastInterp invalidation includes blocks starting on an earlier page", "[core]") {
    auto cache = std::make_unique<Core::FastInterp::BlockCache>();
    bool hit{};
    auto* block = cache->LookupOrAllocate(0x1ff8, hit);
    block->end_pc = 0x2004;
    block->inst_count = 1;
    block->chain_target = block;
    cache->InvalidateRange(0x2004, 4);
    REQUIRE(cache->Lookup(0x1ff8) == block);
    cache->InvalidateRange(0x2000, 1);
    REQUIRE(cache->Lookup(0x1ff8) == nullptr);
    REQUIRE(block->inst_count == 0);
    REQUIRE(block->chain_target == nullptr);
    cache->Clear();
    block = cache->LookupOrAllocate(0xfffffff0, hit);
    block->end_pc = 0xfffffffc;
    cache->InvalidateRange(0xfffffff8, 32);
    REQUIRE(cache->Lookup(0xfffffff0) == nullptr);
}

TEST_CASE("Timing cancellation removes duplicates and retains equal-time FIFO", "[core]") {
    Core::Timing timing(2, 100);
    std::vector<std::uintptr_t> observed;
    auto record = [&](std::uintptr_t id, s64) { observed.push_back(id); };
    auto* event = timing.RegisterEvent("keep", record);
    auto* other = timing.RegisterEvent("remove", record);
    for (std::size_t i = 0; i < 2; ++i) {
        timing.SetCurrentTimer(i);
        timing.GetTimer(i)->Advance();
        timing.GetTimer(i)->SetNextSlice();
        for (auto id : {1, 2, 3, 2, 4}) {
            timing.ScheduleEvent(10, event, id, i);
        }
        timing.ScheduleEvent(10, other, 5, i);
    }
    timing.RemoveEvent(other);
    timing.UnscheduleEvent(event, 2);
    for (std::size_t i = 0; i < 2; ++i) {
        timing.SetCurrentTimer(i);
        timing.GetTimer(i)->AddTicks(10);
        timing.GetTimer(i)->Advance();
    }
    const std::vector<std::uintptr_t> expected{1, 3, 4, 1, 3, 4};
    REQUIRE(observed == expected);
}

TEST_CASE("ADPCM whole frames match individual nibble decoding", "[audio_core]") {
    using namespace AudioCore;
    std::array<u8, 112> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<u8>(i * 47 + 9);
    }
    const std::array<s16, 16> coefficients{1024, -512, -34, 999, 1023, -12, 1700, -500};
    for (std::size_t offset = 0; offset < 14; ++offset) {
        StereoFrame16 full{}, split{};
        Codec::ADPCMState a{123, -345}, b = a;
        Codec::DecodeADPCM(bytes.data(), offset, full, coefficients, a);
        for (std::size_t i = 0; i < split.size(); ++i) {
            Codec::DecodeADPCM(bytes.data(), offset + i, std::span{split}.subspan(i, 1),
                               coefficients, b);
        }
        REQUIRE(full == split);
        REQUIRE(a.yn1 == b.yn1);
        REQUIRE(a.yn2 == b.yn2);
    }
}

TEST_CASE("Unity polyphase keeps phase, channel history and fixed point taps", "[audio_core]") {
    using namespace AudioCore;
    using namespace AudioCore::AudioInterp;
    for (u8 table = 0; table < PolyphaseTables.size(); ++table) {
        for (u32 phase = 0; phase < 128; ++phase) {
            State state{{123, -456}, {567, 78}, {-1234, 4321}, phase << 17};
            SampleQueue queue;
            auto in = queue.Append(2);
            in[0] = {32767, -32768};
            in[1] = {5, 6};
            const auto history = queue.WithHistory(state);
            const auto& taps = PolyphaseTables[table][phase];
            Sample expected{};
            for (std::size_t ch = 0; ch < 2; ++ch) {
                s32 sum = 0;
                for (std::size_t i = 0; i < 4; ++i) {
                    sum += taps[i] * history[i][ch];
                }
                expected[ch] = static_cast<s16>(std::clamp(sum >> 15, -32768, 32767));
            }
            StereoFrame16 frame{};
            std::size_t index = 0;
            Polyphase(state, queue, 1 << 24, table, frame, index);
            REQUIRE(frame[0] == expected);
            REQUIRE(index == 2);
            REQUIRE(queue.empty());
            REQUIRE(state.fposition == (phase << 17));
            REQUIRE(state.xn1 == in[1]);
        }
    }
}

TEST_CASE("ETC1 endpoint lookup respects flip, selectors and signed deltas", "[video_core]") {
    using Pica::Texture::SampleETC1Subtile;
    for (unsigned x = 0; x < 4; ++x) {
        for (unsigned y = 0; y < 4; ++y) {
            // Red base 16, delta -4, modifier +2. Check both subblocks.
            REQUIRE(SampleETC1Subtile(0x8400000200000000ULL, x, y).x == (x < 2 ? 134 : 101));
            const u64 bit = u64{1} << (4 * x + y);
            REQUIRE(SampleETC1Subtile(0, x, y).x == 2);
            REQUIRE(SampleETC1Subtile(bit, x, y).x == 8);
            REQUIRE(SampleETC1Subtile(bit << 16, x, y).x == 0);
            REQUIRE(SampleETC1Subtile(0xf000000000000000ULL, x, y).x == (x < 2 ? 255 : 2));
            REQUIRE(SampleETC1Subtile(0xf000000100000000ULL, x, y).x == (y < 2 ? 255 : 2));
        }
    }
}

TEST_CASE("Secondary fit, touch boundaries and swaps are independent", "[handheld]") {
    auto& settings = Settings::values;
    const auto mode = settings.secondary_display_layout.GetValue();
    const auto fit = settings.secondary_screen_fit.GetValue();
    const auto swap = settings.swap_screen.GetValue();
    const auto upright = settings.upright_screen.GetValue();
    const auto render_3d = settings.render_3d.GetValue();
    SCOPE_EXIT({
        settings.secondary_display_layout.SetValue(mode);
        settings.secondary_screen_fit.SetValue(fit);
        settings.swap_screen.SetValue(swap);
        settings.upright_screen.SetValue(upright);
        settings.render_3d.SetValue(render_3d);
    });
    // Android defaults to side by side, which EmuWindow turns off for displays without 3D.
    settings.render_3d.SetValue(Settings::StereoRenderOption::Off);
    settings.secondary_display_layout.SetValue(
        Settings::SecondaryDisplayLayout::OppositeScreenOnly);
    settings.swap_screen.SetValue(false);
    settings.upright_screen.SetValue(false);
    settings.secondary_screen_fit.SetValue(2);
    auto layout = Layout::AndroidSecondaryLayout(1000, 730);
    CHECK(layout.bottom_screen.GetWidth() == 960);
    CHECK(layout.bottom_screen.GetHeight() == 720);
    CHECK_FALSE(layout.IsWithinTouchscreen(19, 5));
    CHECK_FALSE(layout.IsWithinTouchscreen(20, 4));
    for (int fit_mode = 0; fit_mode <= 7; ++fit_mode) {
        settings.secondary_screen_fit.SetValue(fit_mode);
        for (bool rotated : {false, true}) {
            settings.upright_screen.SetValue(rotated);
            layout = Layout::AndroidSecondaryLayout(1000, 730);
            const auto& r = layout.bottom_screen;
            CHECK(layout.IsWithinTouchscreen(r.left, r.top));
            CHECK(layout.IsWithinTouchscreen(r.right - 1, r.top));
            CHECK(layout.IsWithinTouchscreen(r.left, r.bottom - 1));
            CHECK(layout.IsWithinTouchscreen(r.right - 1, r.bottom - 1));
            CHECK(layout.IsWithinTouchscreen(500, 365));
            CHECK_FALSE(layout.IsWithinTouchscreen(r.right, r.top));
            CHECK_FALSE(layout.IsWithinTouchscreen(r.left, r.bottom));
        }
    }
    settings.swap_screen.SetValue(true);
    layout = Layout::AndroidSecondaryLayout(1000, 730);
    CHECK(layout.top_screen_enabled);
    CHECK_FALSE(layout.IsWithinTouchscreen(500, 365));
}

TEST_CASE("The default layout shows one screen per display only when it would repeat one",
          "[handheld]") {
    using Settings::LayoutOption;
    using Settings::SecondaryDisplayLayout;
    auto& settings = Settings::values;
    const auto mode = settings.secondary_display_layout.GetValue();
    const auto enabled = settings.one_screen_per_display.GetValue();
    SCOPE_EXIT({
        settings.secondary_display_layout.SetValue(mode);
        settings.one_screen_per_display.SetValue(enabled);
    });
    settings.one_screen_per_display.SetValue(true);
    settings.secondary_display_layout.SetValue(SecondaryDisplayLayout::OppositeScreenOnly);
    CHECK(Layout::AndroidPrimaryLayoutOption(LayoutOption::LargeScreen, true) ==
          LayoutOption::SingleScreen);
    // Without a second display both screens have to stay on the first one.
    CHECK(Layout::AndroidPrimaryLayoutOption(LayoutOption::LargeScreen, false) ==
          LayoutOption::LargeScreen);
    // Layouts the user picked are never replaced.
    for (const auto chosen : {LayoutOption::Default, LayoutOption::SingleScreen,
                              LayoutOption::SideScreen, LayoutOption::CustomLayout}) {
        CHECK(Layout::AndroidPrimaryLayoutOption(chosen, true) == chosen);
    }
    // The second display is not showing the opposite screen, so nothing is repeated.
    settings.secondary_display_layout.SetValue(SecondaryDisplayLayout::SideBySide);
    CHECK(Layout::AndroidPrimaryLayoutOption(LayoutOption::LargeScreen, true) ==
          LayoutOption::LargeScreen);
    settings.secondary_display_layout.SetValue(SecondaryDisplayLayout::OppositeScreenOnly);
    settings.one_screen_per_display.SetValue(false);
    CHECK(Layout::AndroidPrimaryLayoutOption(LayoutOption::LargeScreen, true) ==
          LayoutOption::LargeScreen);
}

#ifdef ENABLE_VULKAN
TEST_CASE("Fragment shaders only write the depth when the depth map changes it", "[video_core]") {
    using Pica::RasterizerRegs;
    using Pica::TexturingRegs;

    constexpr u32 MinusOne = 0xbf0000; // float24
    constexpr u32 ExecutionModeOp = 16;
    constexpr u32 DepthReplacing = 12;
    Pica::Shader::Profile profile{};
    profile.is_vulkan = true;

    const auto regs = std::make_unique<Pica::RegsInternal>();
    auto& rasterizer = regs->rasterizer;
    rasterizer.depthmap_enable.Assign(RasterizerRegs::DepthBuffering::ZBuffering);
    rasterizer.viewport_depth_range.Assign(MinusOne);
    rasterizer.viewport_depth_near_plane.Assign(0);

    const auto writes_depth = [&] {
        const Pica::Shader::FSConfig config{*regs};
        const auto code = Pica::Shader::Generator::SPIRV::GenerateFragmentShader(config, profile);
        spvtools::SpirvTools tools{SPV_ENV_VULKAN_1_1};
        std::string message;
        tools.SetMessageConsumer([&](spv_message_level_t, const char*, const spv_position_t&,
                                     const char* text) { message += text; });
        INFO(message);
        REQUIRE(tools.Validate(code));
        for (std::size_t i = 5; i < code.size(); i += code[i] >> 16) {
            if ((code[i] & 0xffff) == ExecutionModeOp && code[i + 2] == DepthReplacing) {
                return true;
            }
        }
        return false;
    };

    // The fog reads the depth, whether it is written or not
    for (const auto fog : {TexturingRegs::FogMode::None, TexturingRegs::FogMode::Fog}) {
        regs->texturing.fog_mode.Assign(fog);
        REQUIRE_FALSE(writes_depth());

        rasterizer.viewport_depth_near_plane.Assign(1);
        REQUIRE(writes_depth());
        rasterizer.viewport_depth_near_plane.Assign(0);

        rasterizer.viewport_depth_range.Assign(MinusOne + 1);
        REQUIRE(writes_depth());
        rasterizer.viewport_depth_range.Assign(MinusOne);

        rasterizer.depthmap_enable.Assign(RasterizerRegs::DepthBuffering::WBuffering);
        REQUIRE(writes_depth());
        rasterizer.depthmap_enable.Assign(RasterizerRegs::DepthBuffering::ZBuffering);

        profile.has_minus_one_to_one_range = true;
        REQUIRE(writes_depth());
        profile.has_minus_one_to_one_range = false;
    }
}
#endif

TEST_CASE("Only Vulkan leaves the scissor box to the scissor of the draw", "[video_core]") {
    using ScissorMode = Pica::RasterizerRegs::ScissorMode;

    const auto regs = std::make_unique<Pica::RegsInternal>();
    const auto shader_mode = [&](ScissorMode mode, bool is_vulkan) {
        regs->rasterizer.scissor_test.mode.Assign(mode);
        Pica::Shader::Profile profile{};
        profile.is_vulkan = is_vulkan;
        Pica::Shader::FramebufferConfig config{*regs};
        config.ApplyProfile(profile);
        return config.scissor_test_mode.Value();
    };
    REQUIRE(shader_mode(ScissorMode::Include, true) == ScissorMode::Disabled);
    REQUIRE(shader_mode(ScissorMode::Exclude, true) == ScissorMode::Exclude);
    REQUIRE(shader_mode(ScissorMode::Include, false) == ScissorMode::Include);
    REQUIRE(shader_mode(ScissorMode::Exclude, false) == ScissorMode::Exclude);
}
