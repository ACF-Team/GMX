// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]
// STATIC: "HASALPHAMASK"		"0..1"
// STATIC: "HASSTATICTEXTURE"	"0..1"

// DYNAMIC: "ADDSTATIC"			"0..1"
// DYNAMIC: "HDRENABLED"		"0..1"
// DYNAMIC: "PIXELFOGTYPE"		"0..1"

// TARGETS: ps20 ps20b

#define USESTATICTEXTURE (((ADDSTATIC == 1) && (HASSTATICTEXTURE == 1))?(1):(0))

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"



#define g_StaticAmount				c[0] //x is static, y is 1.0 - static
#define g_FogParams					c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent		c[PSREG_EYEPOS_SPEC_EXPONENT]

DX9_SAMPLER( 0 ) Sampler2D PortalSampler;

DX9_SAMPLER( 1 ) Sampler2D SecondarySampler;
DX9_SAMPLER( 2 ) Sampler2D TertiarySampler;


struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 vPortalTexCoord			: TEXCOORD0;	

	float4 vSecondaryTexCoord		: TEXCOORD1;
	float4 vTertiaryTexCoord		: TEXCOORD2;

	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};




float4 main( PS_INPUT i ) : SV_Target
{
	HALF4 result;	
	result.rgb = tex2D(PortalSampler, i.vPortalTexCoord.xy / i.vPortalTexCoord.z ).rgb;
		
	//mix in static	
	if( ADDSTATIC == 1 )
	{
		result.rgb *= g_StaticAmount.y; //inverse static on original colors
		
		if( HASSTATICTEXTURE == 1 )
		{
			if( HASALPHAMASK == 1 )
				result.rgb += tex2D(TertiarySampler, i.vTertiaryTexCoord.xy ).rgb * g_StaticAmount.x; //static
			else
				result.rgb += tex2D(SecondarySampler, i.vSecondaryTexCoord.xy ).rgb * g_StaticAmount.x; //static	
		}
		else
		{
			result.rgb += g_StaticAmount.x * 0.25; //mix in gray	
		}
	}	
	
	if( HASALPHAMASK == 1 )
	{
		//alpha mask
		result.a = tex2D(SecondarySampler, i.vSecondaryTexCoord.xy ).a;
	}
	else
	{
		result.a = 1;
	}


	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( result, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
