// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]
// STATIC: "PASS"				"0..1"

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

// CENTROID: TEXCOORD1

DX9_SAMPLER( 0 ) Sampler2D BaseSampler;
DX9_SAMPLER( 1 ) Sampler2D LightmapSampler;
DX9_SAMPLER( 2 ) Sampler2D LightmapAlphaSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseCoord				: TEXCOORD0;
	centroid float4 lightmapCoord	: TEXCOORD1;
};

float4 main( PS_INPUT i ) : SV_Target
{
	bool bAlphaPass = PASS ? true : false;

	float4 base = tex2D( BaseSampler, i.baseCoord.xy );
	float4 lightmap = tex2D( LightmapSampler, i.lightmapCoord.xy );
	float4 alpha = tex2D( LightmapAlphaSampler, i.lightmapCoord.xy );

	float4 color;

	base.a = dot( base.xyz, HALF3( HALF_CONSTANT(0.33333f), HALF_CONSTANT(0.33333f), HALF_CONSTANT(0.33333f) ) );
	color = 2.0f * base * lightmap; // The 2x is for an assumed overbright 2 (it's always 2 on dx9)

	if( bAlphaPass )
	{
		// Don't care about color, just return pre-multiplied alpha
		return dx9_output( FinalOutput( float4( 0.0f, 0.0f, 1.0f, (1.0f - alpha.a) * color.a ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
	}
	else
	{
		return dx9_output( FinalOutput( float4( color.rgb, (1.0f - alpha.a) ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
	}
}
