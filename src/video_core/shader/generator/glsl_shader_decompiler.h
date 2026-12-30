// Copyright 2017 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#pragma once

#include <functional>
#include <optional>
#include <string>
#include "video_core/pica/shader_setup.h"

namespace Pica::Shader::Generator::GLSL {

using RegGetter = std::function<std::string(u32)>;

std::string DecompileProgram(const Pica::ProgramCode& program_code,
                             const Pica::SwizzleData& swizzle_data, u32 main_offset,
                             const RegGetter& inputreg_getter, const RegGetter& outputreg_getter,
                             bool sanitize_mul);

/// Returns a mask of the bool uniforms that the program may read.
u16 GetUsedBoolUniforms(const Pica::ProgramCode& program_code, u32 main_offset);

struct InlinedProgram {
    std::string functions; ///< Helper functions, to be placed before main.
    std::string body;      ///< Statements that run the program, to be placed inside of main.
};

/**
 * Decompiles a program for a single set of bool uniforms. Code that those uniforms disable is left
 * out, subroutines are inlined and the registers are local variables. Drivers build pipelines a lot
 * faster with this than with the output of DecompileProgram.
 * @return nothing if the program can't be written this way.
 */
std::optional<InlinedProgram> DecompileInlinedProgram(const Pica::ProgramCode& program_code,
                                                      const Pica::SwizzleData& swizzle_data,
                                                      u32 main_offset, u16 bool_uniforms,
                                                      const RegGetter& inputreg_getter,
                                                      const RegGetter& outputreg_getter,
                                                      bool sanitize_mul);

} // namespace Pica::Shader::Generator::GLSL
