// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]
// STATIC: "HASALPHAMASK"		"0..1"
// STATIC: "HASSTATICTEXTURE"	"0..1"

// DYNAMIC: "HDRENABLED"		"0..1"
// DYNAMIC: "PIXELFOGTYPE"		"0..1"

// VARIANT: "HASALPHAMASK"
// VARIANT: "HASSTATICTEXTURE"
// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"

#define g_StaticAmount	c[0].xyz //x is static, y is 1.0 - static

#define g_FogParams					c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent		c[PSREG_EYEPOS_SPEC_EXPONENT]

#if( HASSTATICTEXTURE )
	DX9_SAMPLER( 0 ) Sampler2D StaticTextureSampler;
#	if( HASALPHAMASK )
		DX9_SAMPLER( 1 ) Sampler2D AlphaMaskSampler;
#	endif
#else
#	if( HASALPHAMASK )
		DX9_SAMPLER( 0 ) Sampler2D AlphaMaskSampler;
#	endif
#endif

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	
	//vStaticTexCoord and vAlphaMaskTexCoord are the same numbers, but we need to map TEXCOORD0 to sampler 0, and TEXCOORD1 to sampler1. ps11 compatibility issue
#if( HASSTATICTEXTURE )
	float4 vStaticTexCoord			: TEXCOORD0;
#	if( HASALPHAMASK )
		float4 vAlphaMaskTexCoord	: TEXCOORD1;
#	endif
#else
#	if( HASALPHAMASK )
		float4 vAlphaMaskTexCoord	: TEXCOORD0;
#	else
		float4 vUnusedTexCoord1		: TEXCOORD0;
#	endif
	float4 vUnusedTexCoord2			: TEXCOORD1;
#endif

	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};




float4 main( PS_INPUT i ) : SV_Target
{
	HALF4 result;
	
#	if( HASSTATICTEXTURE )
		result.rgb = tex2D( StaticTextureSampler, i.vStaticTexCoord.xy ).rgb;
#	else
		result.rgb = 0.25; //without a static texture, just be gray
#	endif



#	if( HASALPHAMASK )
		result.a = min( g_StaticAmount.x, tex2D( AlphaMaskSampler, i.vAlphaMaskTexCoord.xy ).a ); //when static reaches 0, fades away completely, also never exceeds the mask's alpha
#	else
		result.a = g_StaticAmount.x; //when static reaches 0, fades away completely
#	endif


	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( result, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
