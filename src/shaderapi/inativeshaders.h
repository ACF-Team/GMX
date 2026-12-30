// How stdshader hands its native shaders to a shaderapi. A native shader stands in for the .vcs
// of the same name (sprite_ps20b, ...), its combos are specialization constants.
// Every backend gets its own code blob, all made from the same Slang source.

#pragma once

#include <stdint.h>
#include <stddef.h>

#define NATIVE_SHADERS_INTERFACE_VERSION "NativeShaders004"

enum NativeShaderTarget_t
{
	NATIVE_TARGET_SPIRV,		// Vulkan
	NATIVE_TARGET_GLSL330,		// OpenGL 3.3, combos are SPIRV_CROSS_CONSTANT_ID_n defines
	NATIVE_TARGET_METAL,		// combos are function constants
	NATIVE_TARGET_COUNT,
};

// Constant id is the combo's index in the table. Index layout is the one Valve's .inc headers use.
struct NativeShaderCombo_t
{
	const char *name;
	int lo, hi;
	int scale;
};

// D3DDECLUSAGE + usage index, what the vertex declaration has to feed this location
struct NativeShaderInput_t
{
	int location;
	int usage;
	int usageIndex;
};

// sampler register and type: 1 2d, 2 cube, 3 volume
struct NativeShaderSampler_t
{
	int reg;
	int type;
};

// null when the shader wasn't built for that target
struct NativeShaderCode_t
{
	const void *data;
	size_t size;
};

// One compile. Most shaders have a single one, VARIANT combos (ones that change declarations)
// get a compile per value. A ps with a depth sampler has two for each, without then with a depth
// texture on it.
struct NativeShaderVariant_t
{
	const NativeShaderInput_t *inputs;		// vs only
	int nInputs;
	const NativeShaderSampler_t *samplers;
	int nSamplers;
	uint32_t varyings;		// varying locations a vs writes or a ps reads, see DxsoVaryingLocation
	NativeShaderCode_t code[NATIVE_TARGET_COUNT];
};

struct NativeShader_t
{
	const char *name;
	bool bPixel;
	const NativeShaderCombo_t *combos;
	int nCombos;
	int nDynamicCombos;
	int nTotalCombos;
	const int *variantCombos;		// indices into combos, the variant index is their values mixed radix, first fastest
	int nVariantCombos;
	uint32_t depthSamplers;			// ps: the register a depth texture can be on, d3d9 compares there
	const NativeShaderVariant_t *variants;
	int nVariants;
	bool bLamps;					// the street lamps light it (gmx_lamps.slang)
};

// Where a piece of code starts in the blob a stdshader carries its code in, filled in when it loads
struct NativeCodeFixup_t
{
	NativeShaderCode_t *code;
	size_t offset;
};

class INativeShaders
{
public:
	virtual int GetShaderCount() = 0;
	virtual const NativeShader_t *GetShader( int i ) = 0;
};
