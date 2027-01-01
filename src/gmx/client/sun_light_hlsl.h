#pragma once

// The sun and the sky's light for the shaders gmx.dll compiles itself, a literal to put among theirs. SunRegisters gives
// c16 on, and GmxShaderApi's SunForShaders s8 on, or s0 on of a vertex shader's with SUN_BY_VERTEX. That leaves the last
// cascade out, which is for what's further away, for the lamps' light

#include "shaderapi/gmx_shaderapi.h"

#include <cstring>

#include <d3d9.h>

#define GMX_SUN_LIGHT_HLSL R"(
// the sun: the way to it, w 1 while its shadow maps are bound and 2 with plants' leaves apart; its light; each cascade's three rows, taking a point of
// the view's frame to its u, v and depth; each cascade's texel in units; x 1 / the maps' size, y the cascades drawn,
// z 1 when the baked light leaves the sun out, w how much of a map's side goes over into the next
float4 sunDirection : register(c16);
float4 sunColour : register(c17);
float4 sunCascades[12] : register(c18);
float4 sunTerms : register(c31);
// the sky's light on a face turned up and the ground's on one turned down, 0 when the cubes have the ambient light
float4 skyLight : register(c32);
float4 groundLight : register(c33);
// c30 is the tone mapping scale, which the air goes by
float4 sunTexel : register(c34);
#ifdef SUN_BY_VERTEX
sampler2D sunCascade0 : register(s0);
sampler2D sunCascade1 : register(s1);
sampler2D sunCascade2 : register(s2);
sampler2D lampLight : register(s3);
#else
sampler2D sunCascade0 : register(s8);
sampler2D sunCascade1 : register(s9);
sampler2D sunCascade2 : register(s10);
sampler2D sunCascade3 : register(s11);
sampler2D lampLight : register(s12);
#endif

// Where a point is in a cascade, off its surface by a texel or two, and how much of its light is this one's to say. False
// outside it
bool SunCascadeAt(int c, float3 position, float3 normal, float facing, out float3 uvd, out float share)
{
	float texel = sunTexel[c];
	float3 p = position + normal * texel * (1.0 + 1.5 * (1.0 - facing));
	float4 row0 = sunCascades[c * 3], row1 = sunCascades[c * 3 + 1], row2 = sunCascades[c * 3 + 2];
	uvd = float3(dot(row0.xyz, p) + row0.w, dot(row1.xyz, p) + row1.w, dot(row2.xyz, p) + row2.w);
	float2 inward = min(uvd.xy, 1.0 - uvd.xy);
	float edge = min(inward.x, inward.y) - 2.0 * sunTerms.x;
	bool inside = c < sunTerms.y && edge >= 0 && uvd.z <= 1.0;
	share = smoothstep(0.0, sunTerms.w, edge);
	uvd.z -= texel * length(row2.xyz);
	return inside;
}

// Four taps round a point of a shadow map, each compared with the point's depth
float SunTaps(sampler2D map, float3 uvd)
{
#ifdef SUN_ONCE
	// three texels wide and smooth, for what gets it once for all of it
	float2 place = uvd.xy / sunTerms.x, corner = floor(place), off = place - corner - 0.5;
	float2 before = 0.5 * (0.5 - off) * (0.5 - off), after = before + off, middle = 1.0 - before - after;
	float lit = 0;
	for (int y = -1; y <= 1; y++)
	{
		float3 row;
		for (int x = -1; x <= 1; x++)
			row[x + 1] = step(uvd.z, tex2Dlod(map, float4((corner + 0.5 + float2(x, y)) * sunTerms.x, 0, 0)).r);
		lit += dot(row, float3(before.x, middle.x, after.x)) * (y < 0 ? before.y : y > 0 ? after.y : middle.y);
	}
	return lit;
#else
	float reach = 1.5 * sunTerms.x;
	float lit = step(uvd.z, tex2Dlod(map, float4(uvd.xy + float2(-0.6, -0.2) * reach, 0, 0)).r);
	lit += step(uvd.z, tex2Dlod(map, float4(uvd.xy + float2(0.2, -0.6) * reach, 0, 0)).r);
	lit += step(uvd.z, tex2Dlod(map, float4(uvd.xy + float2(0.6, 0.2) * reach, 0, 0)).r);
	lit += step(uvd.z, tex2Dlod(map, float4(uvd.xy + float2(-0.2, 0.6) * reach, 0, 0)).r);
	return lit * 0.25;
#endif
}

// What a cascade has to say about a point, for what the nearer ones left
void SunCascade(int c, sampler2D map, float3 position, float3 normal, float facing, inout float left, inout float lit)
{
	[branch] if (left > 0)
	{
		float3 uvd;
		float share;
		[branch] if (SunCascadeAt(c, position, normal, facing, uvd, share))
		{
			lit -= left * share * (1.0 - SunTaps(map, uvd));
			left *= 1.0 - share;
		}
	}
}

// The lamps' light and the windows', IGmxShaderApi's LampsForShaders
float3 LampLight(float3 position, float3 normal)
{
	return tex2Dlod(lampLight, float4(position, dot(floor(saturate(normal * 0.5 + 0.5) * 255.0 + 0.5), float3(65536.0, 256.0, 1.0)))).rgb;
}

// On models, whose light parts would go white where the ground doesn't
float3 LampModelLight(float3 position, float3 normal)
{
	float3 light = LampLight(position, normal);
	return light / (1.0 + 0.4 * max(light.r, max(light.g, light.b)));
}

float3 SkyLight(float3 normal)
{
	return lerp(groundLight.rgb, skyLight.rgb, normal.z * 0.5 + 0.5);
}

// The sun's light on a point of the view's frame, by the nearest cascade that has it, and the next near its edge. Nothing
// when the baked light has the sun in it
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
		float left = 1.0;
		SunCascade(0, sunCascade0, position, normal, facing, left, lit);
		SunCascade(1, sunCascade1, position, normal, facing, left, lit);
		SunCascade(2, sunCascade2, position, normal, facing, left, lit);
#ifndef SUN_BY_VERTEX
		SunCascade(3, sunCascade3, position, normal, facing, left, lit);
#endif
		// IGmxShaderApi's LampsForShaders has that as well
		[branch] if (sunDirection.w > 1.5 && lit > 0)
			lit *= tex2Dlod(lampLight, float4(position, -1)).r;
	}
	return sunColour.rgb * (facing * lit);
}
)"

namespace gmx::client
{
	inline constexpr unsigned SunFirstRegister = 16;
	inline constexpr unsigned SunRegisterCount = 19;
	/// The one of them that's the game's own: a pixel shader's tone mapping scale
	inline constexpr unsigned ToneMappingRegister = 30;
	inline constexpr int SunFirstSampler = 8;
	inline constexpr int SunFirstVertexSampler = D3DVERTEXTEXTURESAMPLER0;
	inline constexpr int LampSampler = 12;
	inline constexpr int LampVertexSampler = D3DVERTEXTEXTURESAMPLER3;

	/// GMX_SUN_LIGHT_HLSL's registers. cascades: whether its shadow maps are there to read
	inline void SunRegisters(const GmxSunConstants& sun, bool cascades, float (&constants)[SunRegisterCount][4])
	{
		std::memcpy(constants[0], sun.direction, sizeof(sun.direction));
		constants[0][3] = !cascades ? 0.0f : sun.mode[3] > 0.5f ? 2.0f : 1.0f;
		std::memcpy(constants[1], sun.colour, sizeof(sun.colour));
		std::memcpy(constants[2], sun.cascades, sizeof(sun.cascades));
		std::memcpy(constants[18], sun.texel, sizeof(sun.texel));
		constants[15][0] = sun.quality[0];
		constants[15][1] = sun.quality[2];
		constants[15][2] = sun.mode[1];
		constants[15][3] = sun.quality[3];
		std::memcpy(constants[16], sun.sky, sizeof(sun.sky));
		std::memcpy(constants[17], sun.ground, sizeof(sun.ground));
	}

	/// Into a pixel shader, all but the game's own
	inline void SetSunRegisters(IDirect3DDevice9& device, const float (&constants)[SunRegisterCount][4])
	{
		constexpr unsigned before = ToneMappingRegister - SunFirstRegister;
		device.SetPixelShaderConstantF(SunFirstRegister, constants[0], before);
		device.SetPixelShaderConstantF(ToneMappingRegister + 1, constants[before + 1], SunRegisterCount - before - 1);
	}
}
