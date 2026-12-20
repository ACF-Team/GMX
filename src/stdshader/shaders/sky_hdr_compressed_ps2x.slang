// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

// ps20 has no WRITE_DEPTH_TO_DESTALPHA combo, the generator defines it as 0 there

DX9_SAMPLER( 0 ) Sampler2D ExposureTextureSampler0;
DX9_SAMPLER( 1 ) Sampler2D ExposureTextureSampler1;
DX9_SAMPLER( 2 ) Sampler2D ExposureTextureSampler2;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	HALF3 color0 = 0.25*tex2D( ExposureTextureSampler0, i.baseTexCoord.xy ).xyz;
	HALF3 color1 = 2.0*tex2D( ExposureTextureSampler1, i.baseTexCoord.xy ).xyz;
	HALF3 color2 = 16.0*tex2D( ExposureTextureSampler2, i.baseTexCoord.xy ).xyz;

	// This is never fogged.
//	return FinalOutput( float4( max(max(color0,color1),color2), 1.0f ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR, WRITE_DEPTH_TO_DESTALPHA, 1e20 ); //when writing depth to dest alpha, write a value guaranteed to saturate
	return dx9_output( FinalOutput( float4(1,0,0,1 ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR, WRITE_DEPTH_TO_DESTALPHA != 0, 1e20 ), i.fragCoord, i.fog ); //when writing depth to dest alpha, write a value guaranteed to saturate
}
