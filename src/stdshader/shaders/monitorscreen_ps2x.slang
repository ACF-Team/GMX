// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]
// STATIC: "TEXTURE2"					"0..1"
// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]

// TARGETS: ps20 ps20b

// ps20 has no WRITE_DEPTH_TO_DESTALPHA combo, the generator defines it as 0 there

#include "shader_constant_register_map.slang"
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D SecondaryTextureSampler;


#define g_Contrast				c[1]
#define g_Saturation			c[2]
#define g_Tint					c[3]
#define g_FogParams				c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent	c[PSREG_EYEPOS_SPEC_EXPONENT]

#define g_Grey float4( 0.33333f, 0.33333f, 0.33333f, 0.33333f )

struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;
	float4 vTexCoord0	: TEXCOORD0;
	float4 vTexCoord1	: TEXCOORD1;
	
	float4 vColor		: COLOR0;
	
	float4 worldPos_projPosZ		: TEXCOORD7;
};

float4 main( PS_INPUT i ) : SV_Target
{	
	float4 resultColor = tex2D( BaseTextureSampler, i.vTexCoord0.xy ) * i.vColor; // base texture modulated with vertex color
		
	if (TEXTURE2 == 1)
	{
		resultColor = tex2D( SecondaryTextureSampler, i.vTexCoord1.xy ) * resultColor; // modulate base color by another texture
	}

	float3 tempColor = resultColor.rgb * resultColor.rgb;								//base * base
	resultColor.rgb = lerp( resultColor.rgb, tempColor.rgb, g_Contrast.rgb );			// blend between color and color * color
	tempColor = dot( resultColor.rgb, g_Grey.xyz );						// color greyscaled
	resultColor.rgb = lerp( tempColor.rgb, resultColor.rgb, g_Saturation.rgb );			// blend between color and greyscale
	resultColor.rgb = resultColor.rgb * g_Tint.rgb;										// tint
	
	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( resultColor, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_NONE, (WRITE_DEPTH_TO_DESTALPHA != 0), i.worldPos_projPosZ.w ), i.fragCoord, i.fog );
}
