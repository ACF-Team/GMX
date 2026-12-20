// STATIC: "DEPTH_IN_ALPHA"				"0..1"
// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

#define g_Parameters c[0]

DX9_SAMPLER( 0 ) Sampler2D DepthTextureSampler;	// Scalar shadow depth map

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float2 baseTexCoord = i.baseTexCoord.xy;
	float fDepth = 0;

	if (DEPTH_IN_ALPHA == 1)
	{
		fDepth = tex2D( DepthTextureSampler, baseTexCoord ).a;
	
	}
	else
	{
#		if !(defined(SHADER_MODEL_PS_1_1) || defined(SHADER_MODEL_PS_1_4) || defined(SHADER_MODEL_PS_2_0)) //Minimum requirement of ps2b
		{
			fDepth = tex2D( DepthTextureSampler, baseTexCoord ).r;
		}
#		endif
	}

	fDepth = pow( fDepth, g_Parameters.x );

	return dx9_output( FinalOutput( float4( fDepth, fDepth, fDepth, 1.0f ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
