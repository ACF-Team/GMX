// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

// ps20 has no WRITE_DEPTH_TO_DESTALPHA combo, the generator defines it as 0 there

DX9_SAMPLER( 0 ) Sampler2D RGBSTextureSampler;
#define InputScale c[0]

#define texWidthHeight c[1].xy

#define texOffsets c[2]

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord00 : TEXCOORD0;
	float4 baseTexCoord01 : TEXCOORD1;
	float4 baseTexCoord10 : TEXCOORD2;
	float4 baseTexCoord11 : TEXCOORD3;
	float4 baseTexCoord_In_Pixels: TEXCOORD4;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float3 result;
	
	float4 s00 = tex2D(RGBSTextureSampler, i.baseTexCoord00.xy); 
	float4 s10 = tex2D(RGBSTextureSampler, i.baseTexCoord10.xy); 
	float4 s01 = tex2D(RGBSTextureSampler, i.baseTexCoord01.xy); 
	float4 s11 = tex2D(RGBSTextureSampler, i.baseTexCoord11.xy); 
	
	float2 fracCoord = frac(i.baseTexCoord_In_Pixels.xy);

	s00.rgb*=s00.a;
	s10.rgb*=s10.a;

	s00.xyz = lerp(s00, s10, fracCoord.x).xyz; 
	
	s01.rgb*=s01.a;
	s11.rgb*=s11.a;
	s01.xyz = lerp(s01, s11, fracCoord.x).xyz; 
	
	result = lerp(s00, s01, fracCoord.y).xyz; 
 
	// This is never fogged.
	return dx9_output( FinalOutput( float4( InputScale.xyz*result, 1.0f ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR, WRITE_DEPTH_TO_DESTALPHA != 0, 1e20 ), i.fragCoord, i.fog ); //when writing depth to dest alpha, write a value guaranteed to saturate
}
