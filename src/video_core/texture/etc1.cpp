// Copyright 2017 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#include <algorithm>
#include <array>
#include "common/bit_field.h"
#include "common/color.h"
#include "common/common_types.h"
#include "common/vector_math.h"
#include "video_core/texture/etc1.h"

namespace Pica::Texture {

namespace {

constexpr std::array<std::array<u8, 2>, 8> etc1_modifier_table = {{
    {2, 8},
    {5, 17},
    {9, 29},
    {13, 42},
    {18, 60},
    {24, 80},
    {33, 106},
    {47, 183},
}};

union ETC1Tile {
    u64 raw;

    // Each of these two is a collection of 16 bits (one per lookup value)
    BitField<0, 16, u64> table_subindexes;
    BitField<16, 16, u64> negation_flags;

    unsigned GetTableSubIndex(unsigned index) const {
        return (table_subindexes >> index) & 1;
    }

    bool GetNegationFlag(unsigned index) const {
        return ((negation_flags >> index) & 1) == 1;
    }

    BitField<32, 1, u64> flip;
    BitField<33, 1, u64> differential_mode;

    BitField<34, 3, u64> table_index_2;
    BitField<37, 3, u64> table_index_1;

    Common::Vec3<u8> GetRGB(unsigned int x, unsigned int y) const {
        const unsigned texel = 4 * x + y;
        const bool second = (flip ? y : x) >= 2;
        // Each header byte packs both endpoints of one color channel. Decode
        // all 256 encodings once, including the original u8 wrap for invalid deltas.
        static constexpr auto endpoints = [] {
            std::array<std::array<u8, 256>, 4> result{};
            for (int byte = 0; byte < 256; ++byte) {
                const int base = byte >> 3;
                const int delta = ((byte & 7) ^ 4) - 4;
                result[0][byte] = Common::Color::Convert4To8(static_cast<u8>(byte >> 4));
                result[1][byte] = Common::Color::Convert4To8(static_cast<u8>(byte & 15));
                result[2][byte] = Common::Color::Convert5To8(static_cast<u8>(base));
                result[3][byte] = Common::Color::Convert5To8(static_cast<u8>(base + delta));
            }
            return result;
        }();
        const auto& colors = endpoints[2 * differential_mode.Value() + second];
        Common::Vec3<int> ret{colors[static_cast<u8>(raw >> 56)],
                              colors[static_cast<u8>(raw >> 48)],
                              colors[static_cast<u8>(raw >> 40)]};
        const auto table_index = second ? table_index_2.Value() : table_index_1.Value();

        int modifier = etc1_modifier_table[table_index][GetTableSubIndex(texel)];
        if (GetNegationFlag(texel))
            modifier *= -1;

        ret.r() = std::clamp(ret.r() + modifier, 0, 255);
        ret.g() = std::clamp(ret.g() + modifier, 0, 255);
        ret.b() = std::clamp(ret.b() + modifier, 0, 255);

        return ret.Cast<u8>();
    }
};

} // anonymous namespace

Common::Vec3<u8> SampleETC1Subtile(u64 value, unsigned int x, unsigned int y) {
    ETC1Tile tile{value};
    return tile.GetRGB(x, y);
}

} // namespace Pica::Texture
