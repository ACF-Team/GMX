// STATIC: "TRANSLUCENT"				"0..1"
// STATIC: "CUSTOM_MODE"				"0..2"	[ps20b]
// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]

// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "LIGHTING_PREVIEW"			"0..2"	[PC]
// DYNAMIC: "LIGHTING_PREVIEW"			"0..0"	[XBOX]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]

// SKIP: $TRANSLUCENT && $CUSTOM_MODE	[ps20b]

// LIGHTING_PREVIEW 2 writes four targets
// VARIANT: "LIGHTING_PREVIEW"
// TARGETS: ps20 ps20b

// GMod's own combos: TRANSLUCENT and CUSTOM_MODE (2 = $beachfoam). Taken from their compiled shader

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"

#define g_DiffuseModulation			c[1]
#define g_fvConstRegister4			c[4]

#define g_FogParams					c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent		c[PSREG_EYEPOS_SPEC_EXPONENT]

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D BaseTextureSampler2;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;		// Base texture coordinate
	float4 baseTexCoord2			: TEXCOORD1;		// Base texture coordinate
	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for water fog dest alpha
	float4 fogFactorW				: COLOR1;
};

// HLSL's fmod( x, 1 ), the sign follows x
float dx_fmod1( float sign, float x )
{
	float f = frac( abs( x ) );
	return sign >= 0 ? f : -f;
}

// One layer of foam
float BeachFoamLayer( float2 uv2, float flScale, float t, float yoffs )
{
	float f = dx_fmod1( t, t * 0.0625f );
	float a = 1.0f - 0.05f * sin( t );
	float2 vCoord;
	vCoord.x = uv2.x * flScale * a + 6.38377428f * pow( f, 0.95f ) * ( ( 1.0f - f ) * ( 1.0f - f ) ) - 1.0f;
	vCoord.y = uv2.y * a - ( 0.1f * sin( t * 0.5f ) + yoffs );
	float flFade = smoothstep( 0.0f, 0.2f, f ) * smoothstep( 0.9f, 0.5f, f );
	return saturate( tex2D( BaseTextureSampler, vCoord ).x - ( 1.0f - flFade ) );
}

#if LIGHTING_PREVIEW == 2
LPREVIEW_PS_OUT main( PS_INPUT i )
#else
float4 main( PS_INPUT i ) : SV_Target
#endif
{

#if LIGHTING_PREVIEW
# if LIGHTING_PREVIEW == 1
	if ( CUSTOM_MODE == 2 )
		return dx9_output( float4( tex2D( BaseTextureSampler, i.baseTexCoord.xy ).xxx + 0.1f, 1.0f ), i.fragCoord, i.fog );
	return dx9_output( FinalOutput( float4( 0.0f, 0.0f, 0.0f, 1.0f ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
# else
	LPREVIEW_PS_OUT ret;
	float alpha = 1.0f;
	ret.flags=float4(1,1,1,1);
	ret.color=float4( 0.0f, 0.0f, 0.0f, alpha );
	ret.normal=float4( 0.0f, 0.0f, 1.0f, 1.0f );
	ret.position=float4( i.worldPos_projPosZ.xyz, alpha );
	return dx9_output( FinalOutput( ret, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
# endif
#else
	HALF4 result;
	float alpha;
	if ( CUSTOM_MODE == 1 )
	{
		float4 baseColor = tex2D( BaseTextureSampler, i.baseTexCoord.xy );
		float flLum = dot( tex2D( BaseTextureSampler2, float2( 0.5f, 0.5f ) ).rgb, float3( 0.299f, 0.587f, 0.114f ) );
		result.rgb = lerp( baseColor.rgb + g_fvConstRegister4.rgb, baseColor.rgb * g_fvConstRegister4.rgb, flLum * g_fvConstRegister4.w );
		result.a = baseColor.a;
		result *= g_DiffuseModulation;
		// no fog or tonemap scale here
		return dx9_output( FinalOutput( result, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
	}
	else if ( CUSTOM_MODE == 2 )
	{
		float2 uv = i.baseTexCoord.xy;
		float4 tex = tex2D( BaseTextureSampler, uv );
		float2 uv2 = uv + tex.y * 0.06f;
		float flScale = ( tex.z - 0.5f ) * 0.6f + 1.0f;
		float flTime = g_fvConstRegister4.x;
		float flFoam = BeachFoamLayer( uv2, flScale, flTime + 8.0f, 0.5f ) + BeachFoamLayer( uv2, flScale, flTime, 0.0f );
		flFoam *= 1.0f - uv.x;
		flFoam *= 0.8f - ( uv2.y - 0.9f ) * ( uv2.y - 0.9f );
		result = flFoam * g_DiffuseModulation;
		alpha = result.a;
	}
	else
	{
		HALF4 baseColor = tex2D( BaseTextureSampler, i.baseTexCoord.xy );
		HALF4 baseColor2 = tex2D( BaseTextureSampler2, i.baseTexCoord2.xy );
		result = baseColor * baseColor2 * g_DiffuseModulation;
		alpha = TRANSLUCENT ? result.a : 1.0f;
	}

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( float4( result.rgb, alpha ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR, (WRITE_DEPTH_TO_DESTALPHA != 0), i.worldPos_projPosZ.w ), i.fragCoord, i.fog );
#endif
}
