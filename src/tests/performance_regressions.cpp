// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "audio_core/codec.h"
#include "audio_core/interpolate.h"
#include "audio_core/polyphase_tables.h"
#include "core/arm/fastinterp/fastinterp_cache.h"
#include "core/core_timing.h"
#include "video_core/texture/etc1.h"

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
