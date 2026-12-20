// STATIC: "NORMALMAP"					"0..2"
// STATIC: "NORMALMAP2"					"0..1"
// STATIC: "WORLDVERTEXTRANSITION"		"0..1"
// STATIC: "SEAMLESS"               	"0..1"
// STATIC: "DETAILTEXTURE"             	"0..1"
// STATIC: "DETAIL_BLEND_MODE"			"0..1"
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"	"0..2"	[ps20b] [PC]
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"	"0..0"	[ps20b] [XBOX]

// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "FLASHLIGHTSHADOWS"			"0..1"	[ps20b]

// SKIP: !$WORLDVERTEXTRANSITION && $NORMALMAP2
// SKIP: !$NORMALMAP && $NORMALMAP2
// SKIP: !$DETAILTEXTURE && ( $DETAIL_BLEND_MODE != 0 )

// TARGETS: ps20 ps20b

// ps20 has no FLASHLIGHTSHADOWS or FLASHLIGHTDEPTHFILTERMODE combo, the generator defines them as 0 there

#include "shader_constant_register_map.slang"
#include "common_flashlight_fxc.slang"
#include "common_lightmappedgeneric_fxc.slang"

#define g_vShadowTweaks				c[PSREG_ENVMAP_TINT__SHADOW_TWEAKS]
#define g_FogParams					c[PSREG_FOG_PARAMS]
#define g_EyePos					c[PSREG_EYEPOS_SPEC_EXPONENT]
#define g_FlashlightAttenuation		c[PSREG_FLASHLIGHT_ATTENUATION]
#define g_DetailConstants			c[0]

DX9_SAMPLER( 0 ) Sampler2D SpotSampler;
DX9_SAMPLER( 1 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 2 ) SamplerCube NormalizingCubemapSampler;

// use a normalizing cube map here if we aren't normal mapping
DX9_SAMPLER( 3 ) Sampler2D BumpMapSampler;
DX9_SAMPLER( 4 ) Sampler2D BaseTextureSampler2;

DX9_SAMPLER( 6 ) Sampler2D NormalMap2Sampler;

DX9_SAMPLER( 8 ) Sampler2D DetailSampler;

// FLASHLIGHTSHADOWS on ps20b
DX9_SAMPLER( 5 ) Sampler2D RandomRotationSampler;	//  Random rotation sampler
DX9_DEPTH_SAMPLER( 7, FlashlightDepthSampler )

struct PS_INPUT
{
	float4 fragCoord						: SV_Position;
	float4 fog								: FOG;
	float4 spotTexCoord						: TEXCOORD0;
	// SeamlessTexCoord with SEAMLESS, baseTexCoord without
	float4 baseTexCoord						: TEXCOORD1;
	// tangentPosToLightVector and normalMapTexCoord with NORMALMAP, worldPosToLightVector and normal without
	float4 posToLightVector					: TEXCOORD2;
	float4 normalMapTexCoordOrNormal		: TEXCOORD3;

	float4 detailCoords						: TEXCOORD4;
	float4 worldPos_worldTransition			: TEXCOORD5;	
	float4 projPos							: TEXCOORD6;
	float4 fogFactorW						: TEXCOORD7;
};



float4 SampleNormal( Sampler2D s, PS_INPUT i )
{
	if ( SEAMLESS )
	{
		float4 szy=tex2D( s, i.baseTexCoord.zy );
		float4 sxz=tex2D( s, i.baseTexCoord.xz );
		float4 syx=tex2D( s, i.baseTexCoord.xy );
		return i.fogFactorW.r*szy + i.fogFactorW.g*sxz + i.fogFactorW.b*syx;
	}
	else
	{
		if ( NORMALMAP )
			return tex2D( s, i.normalMapTexCoordOrNormal.xy);
		else
			return float4(0,0,1,1);
	}
}

float4 main( PS_INPUT i ) : SV_Target
{
	bool bBase2 = WORLDVERTEXTRANSITION ? true : false;
	bool bBump  = (NORMALMAP != 0) ? true : false;

	// Do spot stuff early since we can bail out
	float3 spotColor = float3(0,0,0);
	float3 vProjCoords = i.spotTexCoord.xyz / i.spotTexCoord.w;

	// GMod's texkills behind the flashlight
	clip( i.spotTexCoord.w );

	spotColor = tex2D( SpotSampler, vProjCoords.xy ).xyz;

	float4 baseColor = 0.0f;
	float4 baseColor2 = 0.0f;
	float4 vNormal = float4(0, 0, 1, 1);
	float3 baseTexCoords = float3(0,0,0);

	if ( SEAMLESS )
		baseTexCoords = i.baseTexCoord.xyz;
	else
		baseTexCoords.xy = i.baseTexCoord.xy;

	GetBaseTextureAndNormal( BaseTextureSampler, BaseTextureSampler2, BumpMapSampler, bBase2, bBump, baseTexCoords, i.fogFactorW.xyz, baseColor, baseColor2, vNormal );

	float lerpAlpha = 0;
	if ( WORLDVERTEXTRANSITION )
		lerpAlpha = 1-i.worldPos_worldTransition.a;

	if ( NORMALMAP == 0 )
		vNormal.xyz = normalize( i.normalMapTexCoordOrNormal.xyz );

	if ( NORMALMAP == 1 )
	{
		vNormal.xyz = vNormal.xyz * 2.0f - 1.0f;		// signed

		if ( NORMALMAP2 )
		{
			float3 normal2 = SampleNormal( NormalMap2Sampler, i ).xyz * 2.0f - 1.0f;
			vNormal.xyz = lerp( normal2, vNormal.xyz, lerpAlpha );
		}
	}

	// ssbump
	if ( NORMALMAP == 2 )
	{
		if ( NORMALMAP2 )
		{
			float3 normal2 = SampleNormal( NormalMap2Sampler, i ).xyz;
			vNormal.xyz = lerp( normal2, vNormal.xyz, lerpAlpha );
		}
	}
	else
	{
		// Normalize normal after all of the lerps above (including the tri/bilinear texel fetches)
		vNormal.xyz = normalize( vNormal.xyz );
	}

	spotColor.rgb *= cFlashlightColor.rgb;

	// Compute per-pixel distance attenuation
	float3 delta = g_EyePos.xyz - i.worldPos_worldTransition.xyz;
	float distSquared = dot( delta, delta );
	float dist = sqrt( distSquared );
	float farZ = g_FlashlightAttenuation.w;
	float endFalloffFactor = RemapValClamped( dist, farZ, 0.6f * farZ, 0.0f, 1.0f );
	float flAtten = saturate(endFalloffFactor * dot( g_FlashlightAttenuation.xyz, float3( 1.0f, 1.0f/dist, 1.0f/distSquared ) ) );

#if ( defined( SHADER_MODEL_PS_2_B ) || defined( SHADER_MODEL_PS_3_0 ) )
	if ( FLASHLIGHTSHADOWS )
	{
		float flShadow = DoFlashlightShadow( FlashlightDepthSampler, RandomRotationSampler, vProjCoords, i.projPos.xy / i.projPos.z, FLASHLIGHTDEPTHFILTERMODE, g_vShadowTweaks, false );
		float flAttenuated = lerp( flShadow, 1.0f, g_vShadowTweaks.y );	// Blend between fully attenuated and not attenuated
		flShadow = saturate(lerp( flAttenuated, flShadow, flAtten ));	// Blend between shadow and above, according to light attenuation
		spotColor *= flShadow;
	}
#endif

	if ( WORLDVERTEXTRANSITION )
		baseColor.xyz = lerp( baseColor2.xyz, baseColor.xyz, lerpAlpha );

	if ( DETAILTEXTURE )
	{
		float4 detailColor = float4( g_DetailConstants.xyz, 1.0f ) * tex2D( DetailSampler, i.detailCoords.xy );
		float4 vBase = TextureCombine( float4(baseColor.xyz, 1.0f), detailColor, DETAIL_BLEND_MODE, g_DetailConstants.w );
		baseColor.xyz = vBase.xyz;
	}

	float nDotL = 0;
	if ( NORMALMAP == 0 )
	{
		float3 worldPosToLightVector = texCUBE( NormalizingCubemapSampler, i.posToLightVector.xyz ).xyz * 2.0f - 1.0f;
		nDotL = dot( worldPosToLightVector, vNormal.xyz );
	}

	if ( NORMALMAP == 1 )
	{
		// flashlightfixme: wrap this!
		float3 tangentPosToLightVector = texCUBE( NormalizingCubemapSampler, i.posToLightVector.xyz ).xyz * 2.0f - 1.0f;
		nDotL = dot( tangentPosToLightVector, vNormal.xyz );
	}

	if ( NORMALMAP == 2 )
	{
		float3 tangentPosToLightVector = normalize( i.posToLightVector.xyz );

		nDotL = 
			vNormal.x*dot( tangentPosToLightVector, bumpBasis[0]) +
			vNormal.y*dot( tangentPosToLightVector, bumpBasis[1]) +
			vNormal.z*dot( tangentPosToLightVector, bumpBasis[2]);
	}

	float3 outColor;
	outColor = spotColor * baseColor.xyz * saturate( nDotL );
	outColor *= flAtten;

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos.z, i.worldPos_worldTransition.z, i.projPos.z );
	return dx9_output( FinalOutput( float4(outColor, baseColor.a) , fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
