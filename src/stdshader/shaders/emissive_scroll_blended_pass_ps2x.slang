// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps30][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b ps30

#include "common_vertexlitgeneric_dx9.slang"

// Texture Samplers ===============================================================================
DX9_SAMPLER( 0 ) Sampler2D g_tBaseSampler;
DX9_SAMPLER( 1 ) Sampler2D g_tFlowSampler;
DX9_SAMPLER( 2 ) Sampler2D g_tSelfIllumSampler;

// Shaders Constants and Globals ==================================================================
#define g_vPackedConst0 c[0]
#define g_flBlendStrength   g_vPackedConst0.x
#define g_flTime			g_vPackedConst0.y

#define g_vEmissiveScrollVector c[1].xy
#define g_cSelfIllumTint c[2].xyz

// Interpolated values ============================================================================
struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;

	float4 vTexCoord0	: TEXCOORD0;
};

// Main ===========================================================================================
//float4 main( PS_INPUT i ) : COLOR // Non-HDR for debugging
float4 main( PS_INPUT i ) : SV_Target
{
	// Color texture
	float4 cBaseColor = tex2D( g_tBaseSampler, i.vTexCoord0.xy );

	// Fetch from dudv map and then fetch from emissive texture with new uv's & scroll
	float4 vFlowValue = tex2D( g_tFlowSampler, i.vTexCoord0.xy );
	float2 vEmissiveTexCoord = vFlowValue.xy + ( g_vEmissiveScrollVector.xy * g_flTime );
	float4 cEmissiveColor = tex2D( g_tSelfIllumSampler, vEmissiveTexCoord.xy );

	//===============//
	// Combine terms //
	//===============//
	float4 result;
	result.rgb = cBaseColor.rgb * cEmissiveColor.rgb * g_cSelfIllumTint.rgb;
	result.rgb *= g_flBlendStrength;

	// Set alpha to 0.0f so it doesn't change dest alpha (I should probably disable dest alpha writes)
	result.a = 0.0f;

	return dx9_output( FinalOutput( result, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
