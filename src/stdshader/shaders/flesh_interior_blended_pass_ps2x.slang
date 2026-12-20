// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#include "common_vertexlitgeneric_dx9.slang"

// Texture Samplers ===============================================================================
DX9_SAMPLER( 0 ) Sampler2D g_tBaseSampler;
DX9_SAMPLER( 1 ) Sampler2D g_tNoiseSampler;
DX9_SAMPLER( 2 ) Sampler2D g_tBorder1DSampler;
DX9_SAMPLER( 3 ) Sampler2D g_tNormalSampler;
DX9_SAMPLER( 4 ) Sampler2D g_tSubsurfaceSampler;
DX9_SAMPLER( 5 ) SamplerCube g_tCubeSampler;

// Shaders Constants and Globals ==================================================================
#define g_cSubsurfaceTint  c[0].xyz
#define g_flBorderWidth    c[1].xy //{ 1.0f / g_flBorderWidthFromVmt, ( 1.0f / g_flBorderWidthFromVmt ) - 1.0f };
#define g_flBorderSoftness c[2].x
#define g_cBorderTint      c[3].xyz
#define g_flGlobalOpacity  c[4].x
#define g_flGlossBrightness c[5].x

// Interpolated values ============================================================================
struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;

	float4 vTexCoord0 : TEXCOORD0;
	float4 flDistanceToEffectCenter_flFresnelEffect	: TEXCOORD1;
	float4 vNoiseTexCoord		: TEXCOORD2;
	float4 vTangentViewVector	: TEXCOORD3;
	float4 cVertexLight         : TEXCOORD4;
	float4 mTangentSpaceTranspose0	: TEXCOORD5;
	float4 mTangentSpaceTranspose1	: TEXCOORD6;
	float4 mTangentSpaceTranspose2	: TEXCOORD7;
};

// Main ===========================================================================================
float4 main( PS_INPUT i ) : SV_Target
{
	float3x3 mTangentSpaceTranspose = float3x3( i.mTangentSpaceTranspose0.xyz, i.mTangentSpaceTranspose1.xyz, i.mTangentSpaceTranspose2.xyz );

	// Color texture
	float4 cBaseColor = tex2D( g_tBaseSampler, i.vTexCoord0.xy );
	float flFleshMaskFromTexture = cBaseColor.a;

	// Subsurface colors
	float4 cSubsurfaceColor = tex2D( g_tSubsurfaceSampler, i.vTexCoord0.xy );
	cBaseColor.rgb += cBaseColor.rgb * cSubsurfaceColor.rgb * g_cSubsurfaceTint.rgb;

	// Scroll noise textures to ripple border of opening
	float flNoise0 = tex2D( g_tNoiseSampler, i.vNoiseTexCoord.xy ).g; // Use green so we can DXT1 if we want
	float flNoise1 = tex2D( g_tNoiseSampler, i.vNoiseTexCoord.wz ).g; // Use green so we can DXT1 if we want
	float flNoise = ( flNoise0 + flNoise1 ) * 0.5f;

	// Generate 0-1 mask from distance computed in the VS
	float flClampedInputMask = 0.0f;
	flClampedInputMask = 1.0f - saturate( i.flDistanceToEffectCenter_flFresnelEffect.x );
	flClampedInputMask *= i.flDistanceToEffectCenter_flFresnelEffect.y;
	flClampedInputMask *= flFleshMaskFromTexture;

	// Noise mask - Only apply noise around border of sphere
	float flBorderMask = saturate( ( 1.0f - flClampedInputMask ) * g_flBorderWidth.x - g_flBorderWidth.y );
	float flNoiseMask = 1.0f - abs( ( flBorderMask * 2.0f ) - 1.0f );

	// This is used to lerp in the 1D border texture over the flesh color
	float flBorderMaskWithNoise = ( 1.0f - smoothstep( flNoiseMask - g_flBorderSoftness, flNoiseMask + g_flBorderSoftness, flNoise ) ) * flNoiseMask;

	// Border color
	float vBorderUv = ( sign( flBorderMask - 0.5 ) * (1.0f - dx_pow4( flBorderMaskWithNoise )) * 0.5f ) + 0.5f;
	float4 cBorderColor = 2.0f * tex2D( g_tBorder1DSampler, float2( vBorderUv, vBorderUv ) );
	cBorderColor.rgb *= g_cBorderTint;
	cBorderColor.rgb *= flNoise;

	// Normal map
	float4 vNormalMapValue = tex2D( g_tNormalSampler, i.vTexCoord0.xy );
	float3 vTangentNormal = ( vNormalMapValue.xyz * 2.0f ) - 1.0f;
	vTangentNormal.xy += ( flNoise * 1.5f ) - 0.75f; // NOTE: This will denormalize the normal.
	//float3 vWorldNormal = mul( i.mTangentSpaceTranspose, vTangentNormal.xyz );

	// Specular gloss layer
	float3 vTangentReflectionVector = reflect( i.vTangentViewVector.xyz, vTangentNormal.xyz );
	//vTangentReflectionVector.xy += ( flNoise * 1.5f ) - 0.75f;
	float3 vWorldReflectionVector = mul( mTangentSpaceTranspose, vTangentReflectionVector.xyz );
	float3 cGlossLayer = ENV_MAP_SCALE * texCUBE( g_tCubeSampler, vWorldReflectionVector.xyz ).rgb;
	cGlossLayer.rgb *= g_flGlossBrightness;

	// Gloss mask is just hard-coded fresnel for now
	float flGlossMask = pow( saturate( dot( vTangentNormal.xyz, -i.vTangentViewVector.xyz ) ), 8.0f );

	// Opacity
	float flOpacity = 1.0f;
	flOpacity = max( flBorderMaskWithNoise, step( flBorderMask, 0.5f ) );

	// Apply global opacity
	flOpacity *= g_flGlobalOpacity;

	//===============//
	// Combine terms //
	//===============//
	float4 result;
	result.rgb = cBaseColor.rgb * i.cVertexLight.rgb;
	result.rgb += cGlossLayer.rgb * flGlossMask;
	result.rgb *= pow( 1.0f - flBorderMaskWithNoise, 2.0f ); // Darken near border
	result.rgb = lerp( result.rgb, cBorderColor.rgb, saturate( vBorderUv * 2.0f ) ); // bring in transition 1D texture

	// Set alpha for blending
	result.a = flOpacity;
	//result.a = 1.0f;

	return dx9_output( FinalOutput( result, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
