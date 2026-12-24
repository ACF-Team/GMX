#pragma once

// The sun and the sky's light for the shaders gmx.dll compiles itself, a literal to put among theirs. SunRegisters gives
// c16 on, and GmxShaderApi's SunForShaders s8 on, or s0 on of a vertex shader's with SUN_BY_VERTEX

#include "shaderapi/gmx_shaderapi.h"

#include <cstring>

#include <d3d9.h>

#define GMX_SUN_LIGHT_HLSL R"(
// the sun: the way to it, w 1 while its shadow maps are bound; its light; each cascade's three rows, taking a point of
// the view's frame to its u, v and depth; each cascade's texel in units; x 1 / the maps' size, y the cascades drawn,
// z 1 when the baked light leaves the sun out
float4 sunDirection : register(c16);
float4 sunColour : register(c17);
float4 sunCascades[12] : register(c18);
float4 sunTexel : register(c30);
float4 sunTerms : register(c31);
// the sky's light on a face turned up and the ground's on one turned down, 0 when the cubes have the ambient light
float4 skyLight : register(c32);
float4 groundLight : register(c33);
#ifdef SUN_BY_VERTEX
sampler2D sunCascade0 : register(s0);
sampler2D sunCascade1 : register(s1);
sampler2D sunCascade2 : register(s2);
sampler2D sunCascade3 : register(s3);
#else
sampler2D sunCascade0 : register(s8);
sampler2D sunCascade1 : register(s9);
sampler2D sunCascade2 : register(s10);
sampler2D sunCascade3 : register(s11);
#endif

// Where a point is in a cascade, off its surface by a texel or two. False outside it
bool SunCascadeAt(int c, float3 position, float3 normal, float facing, out float3 uvd)
{
	float texel = sunTexel[c];
	float3 p = position + normal * texel * (1.0 + 1.5 * (1.0 - facing));
	float4 row0 = sunCascades[c * 3], row1 = sunCascades[c * 3 + 1], row2 = sunCascades[c * 3 + 2];
	uvd = float3(dot(row0.xyz, p) + row0.w, dot(row1.xyz, p) + row1.w, dot(row2.xyz, p) + row2.w);
	float margin = 2.0 * sunTerms.x;
	bool inside = c < sunTerms.y && uvd.x >= margin && uvd.y >= margin && uvd.x <= 1.0 - margin && uvd.y <= 1.0 - margin && uvd.z <= 1.0;
	uvd.z -= texel * length(row2.xyz);
	return inside;
}

// Four taps round a point of a shadow map, each compared with the point's depth. One for what's small and there's much of
float SunTaps(sampler2D map, float3 uvd)
{
#ifdef SUN_ONE_TAP
	return step(uvd.z, tex2Dlod(map, float4(uvd.xy, 0, 0)).r);
#else
	float reach = 1.5 * sunTerms.x;
	float lit = step(uvd.z, tex2Dlod(map, float4(uvd.xy + float2(-0.6, -0.2) * reach, 0, 0)).r);
	lit += step(uvd.z, tex2Dlod(map, float4(uvd.xy + float2(0.2, -0.6) * reach, 0, 0)).r);
	lit += step(uvd.z, tex2Dlod(map, float4(uvd.xy + float2(0.6, 0.2) * reach, 0, 0)).r);
	lit += step(uvd.z, tex2Dlod(map, float4(uvd.xy + float2(-0.2, 0.6) * reach, 0, 0)).r);
	return lit * 0.25;
#endif
}

float3 SkyLight(float3 normal)
{
	return lerp(groundLight.rgb, skyLight.rgb, normal.z * 0.5 + 0.5);
}

// The sun's light on a point of the view's frame, by the nearest cascade that has it. Nothing when the baked light
// has the sun in it
float3 SunLight(float3 position, float3 normal)
{
	if (sunTerms.z < 0.5)
		return float3(0, 0, 0);
	float facing = saturate(dot(normal, sunDirection.xyz));
	if (facing <= 0)
		return float3(0, 0, 0);
	float lit = 1.0;
	if (sunDirection.w > 0.5)
	{
		float3 uvd;
		[branch] if (SunCascadeAt(0, position, normal, facing, uvd))
			lit = SunTaps(sunCascade0, uvd);
		else [branch] if (SunCascadeAt(1, position, normal, facing, uvd))
			lit = SunTaps(sunCascade1, uvd);
		else [branch] if (SunCascadeAt(2, position, normal, facing, uvd))
			lit = SunTaps(sunCascade2, uvd);
		else [branch] if (SunCascadeAt(3, position, normal, facing, uvd))
			lit = SunTaps(sunCascade3, uvd);
	}
	return sunColour.rgb * (facing * lit);
}
)"

namespace gmx::client
{
	inline constexpr unsigned SunFirstRegister = 16;
	inline constexpr unsigned SunRegisterCount = 18;
	inline constexpr int SunFirstSampler = 8;
	inline constexpr int SunFirstVertexSampler = D3DVERTEXTEXTURESAMPLER0;

	/// GMX_SUN_LIGHT_HLSL's registers. cascades: whether its shadow maps are there to read
	inline void SunRegisters(const GmxSunConstants& sun, bool cascades, float (&constants)[SunRegisterCount][4])
	{
		std::memcpy(constants[0], sun.direction, sizeof(sun.direction));
		constants[0][3] = cascades ? 1.0f : 0.0f;
		std::memcpy(constants[1], sun.colour, sizeof(sun.colour));
		std::memcpy(constants[2], sun.cascades, sizeof(sun.cascades));
		std::memcpy(constants[14], sun.texel, sizeof(sun.texel));
		constants[15][0] = sun.quality[0];
		constants[15][1] = sun.quality[2];
		constants[15][2] = sun.mode[1];
		std::memcpy(constants[16], sun.sky, sizeof(sun.sky));
		std::memcpy(constants[17], sun.ground, sizeof(sun.ground));
	}
}
