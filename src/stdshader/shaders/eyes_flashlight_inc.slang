#ifndef EYES_FLASHLIGHT_INC_SLANG
#define EYES_FLASHLIGHT_INC_SLANG

#include "common_flashlight_fxc.slang"
#include "shader_constant_register_map.slang"


#define g_vShadowTweaks		c[PSREG_ENVMAP_TINT__SHADOW_TWEAKS]

DX9_SAMPLER( 0 ) Sampler2D SpotSampler;
DX9_SAMPLER( 1 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 3 ) Sampler2D IrisSampler;

// FlashlightDepthSampler on s4 is declared by eyes_flashlight_ps2x.slang
DX9_SAMPLER( 5 ) Sampler2D RandomRotationSampler;

#define g_FogParams				c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent	c[PSREG_EYEPOS_SPEC_EXPONENT]

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;

	float4 spotTexCoord			: TEXCOORD0;
	float4 baseTexCoord			: TEXCOORD1;
	float4 irisTexCoord			: TEXCOORD3;
	float4 vertAtten			: TEXCOORD4;
	float4 worldPos				: TEXCOORD5;
	float4 projPos				: TEXCOORD7;
};

float4 main( PS_INPUT i ) : SV_Target
{
#if defined(SHADER_MODEL_PS_2_0)
	float3 spotColor = tex2Dproj( SpotSampler, i.spotTexCoord.xyzw ).xyz * cFlashlightColor.xyz;
#elif ( defined(SHADER_MODEL_PS_2_B) || defined(SHADER_MODEL_PS_3_0) )
	float3 vProjCoords = i.spotTexCoord.xyz / i.spotTexCoord.w;
	float3 spotColor = tex2D( SpotSampler, vProjCoords.xy ).xyz * cFlashlightColor.xyz;
#endif

	float4 baseSample = tex2D( BaseTextureSampler, i.baseTexCoord.xy );
	float4 irisSample = tex2D( IrisSampler, i.irisTexCoord.xy );

	float3 outcolor = float3(1,1,1);

	if( i.spotTexCoord.w <= 0.0f )
	{
		outcolor = float3(0,0,0);
	}

	// Composite the iris and sclera together
	float3 albedo = lerp( baseSample.xyz, irisSample.xyz * 0.5f, irisSample.a );	// dim down the iris in HDR

	// Do shadow depth mapping...
#if ( defined(SHADER_MODEL_PS_2_B) || defined(SHADER_MODEL_PS_3_0) )
	if ( FLASHLIGHTSHADOWS )
	{
		float flShadow = DoFlashlightShadow( FlashlightDepthSampler, RandomRotationSampler, vProjCoords, i.projPos.xy / i.projPos.z, FLASHLIGHTDEPTHFILTERMODE, g_vShadowTweaks, true );
		float flAttenuated = lerp( flShadow, 1.0f, g_vShadowTweaks.y );								// Blend between fully attenuated and not attenuated
		flShadow = lerp( flAttenuated, flShadow, dot(i.vertAtten.xyz, float3(0.30f, 0.59f, 0.11f) ) );	// Blend between shadow and above, according to light attenuation
		outcolor *= flShadow * spotColor * albedo;
	}
	else
#endif
	{
		outcolor *= spotColor * albedo;
	}

	// NOTE!!  This has to be last to avoid loss of range.
	outcolor *= i.vertAtten.xyz;
	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos.z, i.projPos.z );
	return dx9_output( FinalOutput( float4( outcolor, 1.0f ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}

#endif
