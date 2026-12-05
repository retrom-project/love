/* Copyright (C) 2026 Retrom Project
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 */

#ifndef LOVE_RETROM_GLSL_LOWER_H
#define LOVE_RETROM_GLSL_LOWER_H

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "libraries/glslang/glslang/Public/ShaderLang.h"

namespace love
{
namespace graphics
{

struct RetromUniformDefault
{
	enum BaseType
	{
		TYPE_FLOAT,
		TYPE_INT,
		TYPE_UINT,
		TYPE_BOOL,
	};

	std::string name;
	BaseType baseType = TYPE_FLOAT;
	int components = 1; /* vector components (1..4) or matrix rows*cols */
	int count = 1;      /* array element count (1 for non-arrays) */
	std::vector<float> floats;
	std::vector<int32_t> ints;
	std::vector<uint32_t> uints;
};

struct RetromLoweredShader
{
	std::string essl300Source;
	std::vector<RetromUniformDefault> uniformDefaults;
	/* Maps lowered ESSL 3.00 GL uniform name -> original Lua-visible uniform name
	 * (e.g. "retrom_u_textureSize" -> "textureSize").
	 */
	std::unordered_map<std::string, std::string> uniformRenames;
};

/* Lower a desktop GLSL shader (wrapped by LÖVE for ESSL 3.00 or GLSL) into
 * strict `#version 300 es` GLSL using LÖVE's bundled glslang AST frontend,
 * making all implicit conversions explicit and extracting desktop uniform
 * default initializers for post-link glUniform* upload.
 *
 * Returns true on success and populates `out`. Returns false and sets `err`
 * if desktop parsing or lowering fails.
 */
bool retromLowerDesktopGlslToEssl300(
	EShLanguage stage,
	const std::string &source,
	const TBuiltInResource *resources,
	RetromLoweredShader &out,
	std::string &err);

} // namespace graphics
} // namespace love

#endif /* LOVE_RETROM_GLSL_LOWER_H */
