// STATIC: "DETAILTEXTURE"				"0..1"
// STATIC: "CUBEMAP"					"0..1"
// STATIC: "DIFFUSELIGHTING"			"0..1"
// STATIC: "ENVMAPMASK"					"0..1"
// STATIC: "BASEALPHAENVMAPMASK"		"0..1"
// STATIC: "SELFILLUM"					"0..1"
// STATIC: "VERTEXCOLOR"				"0..1"
// STATIC: "FLASHLIGHT"					"0..1"
// STATIC: "SELFILLUM_ENVMAPMASK_ALPHA" "0..1"
// STATIC: "DETAIL_BLEND_MODE"          "0..9"
// STATIC: "SEAMLESS_BASE"              "0..1"
// STATIC: "SEAMLESS_DETAIL"            "0..1"
// STATIC: "DISTANCEALPHA"              "0..1"
// STATIC: "DISTANCEALPHAFROMDETAIL"    "0..1"
// STATIC: "SOFT_MASK"                  "0..1"
// STATIC: "OUTLINE"                    "0..1"
// STATIC: "OUTER_GLOW"                 "0..1"
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"	"0..2"	[ps20b] [PC]
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"	"0..2"	[ps30]  [PC]
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"	"0..0"	[ps20b] [XBOX]
// STATIC: "DEPTHBLEND"					"0..1"	[ps20b] [ps30]
// STATIC: "BLENDTINTBYBASEALPHA"       "0..1"
// STATIC: "SRGB_INPUT_ADAPTER"			"0..1"	[ps20b]
// STATIC: "CUBEMAP_SPHERE_LEGACY"		"0..1"

// DYNAMIC: "PIXELFOGTYPE"				"0..1"  [ps20]
// DYNAMIC: "LIGHTING_PREVIEW"          "0..2"	[PC]
// DYNAMIC: "LIGHTING_PREVIEW"          "0..0"	[XBOX]
// DYNAMIC: "STATIC_LIGHT_LIGHTMAP"	    "0..1"  [ps20b] [ps30]
// DYNAMIC: "STATIC_LIGHT_LIGHTMAP"	    "0..0"  [ps20]
// DYNAMIC: "FLASHLIGHTSHADOWS"			"0..1"	[ps20b]
// DYNAMIC: "FLASHLIGHTSHADOWS"			"0..1"	[ps30]

// LIGHTING_PREVIEW 2 writes four targets, the sphere map is a 2d texture where the cubemap is
// VARIANT: "LIGHTING_PREVIEW"
// VARIANT: "CUBEMAP_SPHERE_LEGACY"

// detail blend mode 6 = ps20b only
// SKIP: $DETAIL_BLEND_MODE == 6				[ps20]

// SKIP: ($DETAILTEXTURE == 0 ) && ( $DETAIL_BLEND_MODE != 0 )
// SKIP: ($DETAILTEXTURE == 0 ) && ( $SEAMLESS_DETAIL )
// SKIP: ($ENVMAPMASK || $SELFILLUM_ENVMAPMASK_ALPHA) && ($SEAMLESS_BASE || $SEAMLESS_DETAIL)
// SKIP: $BASEALPHAENVMAPMASK && $ENVMAPMASK
// SKIP: $BASEALPHAENVMAPMASK && $SELFILLUM
// SKIP: $SELFILLUM && $SELFILLUM_ENVMAPMASK_ALPHA
// SKIP: $SELFILLUM_ENVMAPMASK_ALPHA && (! $ENVMAPMASK)
// SKIP: $ENVMAPMASK && ($FLASHLIGHT || $FLASHLIGHTSHADOWS) [PC]
// SKIP: $BASEALPHAENVMAPMASK && ($SEAMLESS_BASE || $SEAMLESS_DETAIL)
// SKIP: ($DISTANCEALPHA == 0) && ($DISTANCEALPHAFROMDETAIL || $SOFT_MASK || $OUTLINE || $OUTER_GLOW)
// SKIP: ($DETAILTEXTURE == 0) && ($DISTANCEALPHAFROMDETAIL)

// We don't care about flashlight depth unless the flashlight is on
// SKIP: ( $FLASHLIGHT == 0 ) && ( $FLASHLIGHTSHADOWS == 1 )	[ps20b]
// SKIP: ( $FLASHLIGHT == 0 ) && ( $FLASHLIGHTSHADOWS == 1 )	[ps30]

// Flashlight shadow filter mode is irrelevant if there is no flashlight
// SKIP: ( $FLASHLIGHT == 0 ) && ( $FLASHLIGHTDEPTHFILTERMODE != 0 ) [ps20b]
// SKIP: ( $FLASHLIGHT == 0 ) && ( $FLASHLIGHTDEPTHFILTERMODE != 0 ) [ps30]

// DISTANCEALPHA-related skips
// SKIP: ($DISTANCEALPHA) && ($ENVMAPMASK || $BASEALPHAENVMAPMASK || $SELFILLUM || $SELFILLUM_ENVMAPMASK_ALPHA )
// SKIP: ($DISTANCEALPHA) && ($SEAMLESS_BASE || $SEAMLESS_DETAIL || $CUBEMAP || $LIGHTING_PREVIEW )
// SKIP: ($DISTANCEALPHA) && ($WRITEWATERFOGTODESTALPHA || $PIXELFOGTYPE || $FLASHLIGHT || $FLASHLIGHTSHADOWS || $SRGB_INPUT_ADAPTER )

// SKIP: $SEAMLESS_BASE && $SRGB_INPUT_ADAPTER
// SKIP: $SEAMLESS_BASE && ($BLENDTINTBYBASEALPHA )

// BlendTintByBaseAlpha is incompatible with other interpretations of alpha
// SKIP: ($BLENDTINTBYBASEALPHA) && ($SELFILLUM || (($DISTANCEALPHA) && ($DISTANCEALPHAFROMDETAIL == 0)) || $BASEALPHAENVMAPMASK)

// Only _XBOX allows flashlight and cubemap in the current implementation
// SKIP: $FLASHLIGHT && $CUBEMAP [PC]

// SKIP: $CUBEMAP_SPHERE_LEGACY && ($CUBEMAP == 0)

#include "common_flashlight_fxc.slang"
#include "common_vertexlitgeneric_dx9.slang"
#include "gmx_sun.slang"
#include "gmx_lamps.slang"

#define g_EnvmapTint_TintReplaceFactor		c[0]
#define g_DiffuseModulation					c[1]
#define g_EnvmapContrast_ShadowTweaks		c[2]
#define g_EnvmapSaturation_SelfIllumMask	c[3]
#define g_SelfIllumTint_and_BlendFactor		c[4]

#define g_ShaderControls					c[12]
#define g_DepthFeatheringConstants			c[13]

#define g_EyePos							c[20]
#define g_FogParams							c[21]

#define g_SelfIllumTint				g_SelfIllumTint_and_BlendFactor.xyz
#define g_DetailBlendFactor			g_SelfIllumTint_and_BlendFactor.w
#define g_EnvmapSaturation			g_EnvmapSaturation_SelfIllumMask.xyz
#define g_SelfIllumMaskControl		g_EnvmapSaturation_SelfIllumMask.w

#define g_FlashlightAttenuationFactors	c[22]
#define g_FlashlightPos					c[23].xyz
#define g_FlashlightWorldToTexture		Dx9Matrix4x4( 24 ) // through c27


DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
#if CUBEMAP_SPHERE_LEGACY
DX9_SAMPLER( 1 ) Sampler2D EnvmapSampler;
#else
DX9_SAMPLER( 1 ) SamplerCube EnvmapSampler;
#endif
DX9_SAMPLER( 2 ) Sampler2D DetailSampler;
DX9_SAMPLER( 4 ) Sampler2D EnvmapMaskSampler;
DX9_SAMPLER( 6 ) Sampler2D RandRotSampler;		// RandomRotation sampler
DX9_SAMPLER( 7 ) Sampler2D FlashlightSampler;
DX9_DEPTH_SAMPLER( 8, ShadowDepthSampler )		// Flashlight shadow depth map sampler
DX9_SAMPLER( 10 ) Sampler2D DepthSampler;		//depth buffer sampler for depth blending
DX9_SAMPLER( 11 ) Sampler2D SelfIllumMaskSampler;	// selfillummask
DX9_SAMPLER( 12 ) Sampler2D LightMapSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;	// Base texture coordinate, x/y/z with SEAMLESS_BASE
	float4 detailTexCoord			: TEXCOORD1;	// Detail texture coordinate, x/y/z with SEAMLESS_DETAIL
	float4 color					: TEXCOORD2;	// Vertex color (from lighting or unlit)
	float4 worldVertToEyeVector		: TEXCOORD3;	// Necessary for reflection
	float4 worldSpaceNormal			: TEXCOORD4;	// Necessary for cubemaps and flashlight
	float4 gmxSunTerm				: TEXCOORD5;	// x: GMX's sun's cosine term, y: N.L, z: 1 for what's lit

	float4 projPos					: TEXCOORD6;
	float4 worldPos_projPosZ		: TEXCOORD7;
	float4 fogFactorW				: COLOR1;
	float4 SeamlessWeights          : COLOR0;		// x y z projection weights
};

#define g_GlowParameters c[5]
#define g_GlowColor c[6]
#define GLOW_UV_OFFSET g_GlowParameters.xy
#define OUTER_GLOW_MIN_DVALUE g_GlowParameters.z
#define OUTER_GLOW_MAX_DVALUE g_GlowParameters.w
#define OUTER_GLOW_COLOR g_GlowColor

#define g_fPixelFogType					g_ShaderControls.x
#define g_fWriteDepthToAlpha			g_ShaderControls.y
#define g_fWriteWaterFogToDestAlpha		g_ShaderControls.z
#define g_fVertexAlpha					g_ShaderControls.w


#define g_DistanceAlphaParams c[7]
#define SOFT_MASK_MAX g_DistanceAlphaParams.x
#define SOFT_MASK_MIN g_DistanceAlphaParams.y

#define g_OutlineColor c[8]
#define OUTLINE_COLOR g_OutlineColor

#define g_OutlineParams c[9]
// these are ordered this way for optimal ps20 swizzling
#define OUTLINE_MIN_VALUE0 g_OutlineParams.x
#define OUTLINE_MAX_VALUE1 g_OutlineParams.y
#define OUTLINE_MAX_VALUE0 g_OutlineParams.z
#define OUTLINE_MIN_VALUE1 g_OutlineParams.w

#define g_DetailTint c[10].xyz


// Calculate unified fog
float CalcPixelFogFactorConst( float fPixelFogType, const float4 fogParams, const float flEyePosZ, const float flWorldPosZ, const float flProjPosZ )
{
	float flDepthBelowWater = fPixelFogType*fogParams.y - flWorldPosZ;  // above water = negative, below water = positive
	float flDepthBelowEye = fPixelFogType*flEyePosZ - flWorldPosZ;		// above eye = negative, below eye = positive
	// if fPixelFogType == 0, then flDepthBelowWater == flDepthBelowEye and frac will be 1
	float frac = (flDepthBelowEye == 0) ? 1 : saturate(flDepthBelowWater/flDepthBelowEye);
	return saturate( min(fogParams.z, flProjPosZ * fogParams.w * frac - fogParams.x) );
}

// Blend both types of Fog and lerp to get result
float3 BlendPixelFogConst( const float3 vShaderColor, float pixelFogFactor, const float3 vFogColor, float fPixelFogType )
{
	pixelFogFactor = lerp( pixelFogFactor*pixelFogFactor, pixelFogFactor, fPixelFogType );
	return lerp( vShaderColor.rgb, vFogColor.rgb, pixelFogFactor );
}


float4 FinalOutputConst( const float4 vShaderColor, float pixelFogFactor, float fPixelFogType, const int iTONEMAP_SCALE_TYPE, float fWriteDepthToDestAlpha, const float flProjZ )
{
	float4 result = vShaderColor;
	if( iTONEMAP_SCALE_TYPE == TONEMAP_SCALE_LINEAR )
	{
		result.rgb *= LINEAR_LIGHT_SCALE;
	}
	else if( iTONEMAP_SCALE_TYPE == TONEMAP_SCALE_GAMMA )
	{
		result.rgb *= GAMMA_LIGHT_SCALE;
	}

	result.a = lerp( result.a, DepthToDestAlpha( flProjZ ), fWriteDepthToDestAlpha );

	result.rgb = BlendPixelFogConst( result.rgb, pixelFogFactor, g_LinearFogColor.rgb, fPixelFogType );
	result.rgb = SRGBOutput( result.rgb ); //SRGB in pixel shader conversion

	return result;
}


#if LIGHTING_PREVIEW == 2
LPREVIEW_PS_OUT main( PS_INPUT i )
#else
float4 main( PS_INPUT i ) : SV_Target
#endif
{
	bool bDetailTexture = DETAILTEXTURE ? true : false;
	bool bCubemap = CUBEMAP ? true : false;
	bool bDiffuseLighting = DIFFUSELIGHTING ? true : false;
	bool bHasNormal = bCubemap || bDiffuseLighting;
	bool bEnvmapMask = ENVMAPMASK ? true : false;
	bool bBaseAlphaEnvmapMask = BASEALPHAENVMAPMASK ? true : false;
	bool bSelfIllum = SELFILLUM ? true : false;
	bool bVertexColor = VERTEXCOLOR ? true : false;
	bool bFlashlight = FLASHLIGHT ? true : false;
	bool bBlendTintByBaseAlpha = BLENDTINTBYBASEALPHA ? true : false;

	HALF4 baseColor = HALF4( 1.0f, 1.0f, 1.0f, 1.0f );
	if ( SEAMLESS_BASE )
	{
		baseColor =
			i.SeamlessWeights.x * tex2D( BaseTextureSampler, i.baseTexCoord.yz )+
			i.SeamlessWeights.y * tex2D( BaseTextureSampler, i.baseTexCoord.zx )+
			i.SeamlessWeights.z * tex2D( BaseTextureSampler, i.baseTexCoord.xy );
	}
	else
	{
		baseColor = tex2D( BaseTextureSampler, i.baseTexCoord.xy );

		if ( SRGB_INPUT_ADAPTER )
			baseColor.rgb = GammaToLinear( baseColor.rgb );
	}

	float distAlphaMask = 0;
	if ( DISTANCEALPHA && (DISTANCEALPHAFROMDETAIL == 0) )
		distAlphaMask = baseColor.a;

	float4 detailColor = 0;
	if ( DETAILTEXTURE )
	{
		if ( SEAMLESS_DETAIL )
		{
			detailColor =
					i.SeamlessWeights.x * tex2D( DetailSampler, i.detailTexCoord.yz )+
					i.SeamlessWeights.y * tex2D( DetailSampler, i.detailTexCoord.zx )+
					i.SeamlessWeights.z * tex2D( DetailSampler, i.detailTexCoord.xy );
		}
		else
		{
			detailColor = tex2D( DetailSampler, i.detailTexCoord.xy );
		}
		detailColor.rgb *= g_DetailTint;

		if ( DISTANCEALPHA && (DISTANCEALPHAFROMDETAIL == 1) )
		{
			distAlphaMask = detailColor.a;
			detailColor.a = 1.0;									// make tcombine treat as 1.0
		}
		baseColor =
			TextureCombine( baseColor, detailColor, DETAIL_BLEND_MODE, g_DetailBlendFactor );
	}

	if ( DISTANCEALPHA )
	{
		// now, do all distance alpha effects
		if ( OUTLINE )
		{
			float4 oFactors = smoothstep(g_OutlineParams.xyzw, g_OutlineParams.wzyx, distAlphaMask );
			baseColor = lerp( baseColor, g_OutlineColor, oFactors.x * oFactors.y );
		}

		float mskUsed;
		if ( SOFT_MASK )
		{
			mskUsed = smoothstep( SOFT_MASK_MIN, SOFT_MASK_MAX, distAlphaMask );
			baseColor.a *= mskUsed;
		}
		else
		{
			mskUsed = distAlphaMask >= 0.5;
			if (DETAILTEXTURE )
				baseColor.a *= mskUsed;
			else
				baseColor.a = mskUsed;
		}


		if ( OUTER_GLOW )
		{
			float4 glowTexel;
			if ( DISTANCEALPHAFROMDETAIL )
				glowTexel = 	tex2D( DetailSampler, i.detailTexCoord.xy+GLOW_UV_OFFSET );
			else
				glowTexel = 	tex2D( BaseTextureSampler, i.baseTexCoord.xy+GLOW_UV_OFFSET );
			float4 glowc = OUTER_GLOW_COLOR*smoothstep( OUTER_GLOW_MIN_DVALUE, OUTER_GLOW_MAX_DVALUE, glowTexel.a );
			baseColor = lerp( glowc, baseColor, mskUsed );
		}
	}

	float3 specularFactor = 1.0f;
	float4 envmapMaskTexel = 0;
	if( bEnvmapMask )
	{
		envmapMaskTexel = tex2D( EnvmapMaskSampler, i.baseTexCoord.xy );
		specularFactor *= envmapMaskTexel.xyz;
	}

	if( bBaseAlphaEnvmapMask )
	{
		specularFactor *= 1.0 - baseColor.a; // this blows!
	}

	float3 diffuseLighting = float3( 1.0f, 1.0f, 1.0f );
	if( bDiffuseLighting || bVertexColor && !( bVertexColor && bDiffuseLighting ) )
	{
		diffuseLighting = i.color.rgb;
		diffuseLighting += i.gmxSunTerm.x * GmxSunModelLight( i.worldPos_projPosZ.xyz, g_EyePos.xyz, i.gmxSunTerm.y );
		if ( GMX_LAMPS != 0 && i.gmxSunTerm.z > 0.0 )
			diffuseLighting += GmxLampModelLight( i.worldPos_projPosZ.xyz, normalize( i.worldSpaceNormal.xyz ), i.worldPos_projPosZ.w );
	}

	if ( STATIC_LIGHT_LIGHTMAP )
	{
		// matches vertex lighting: times cOverbright, gamma to linear
		diffuseLighting = GammaToLinear( 2.0f * tex2D( LightMapSampler, i.baseTexCoord.xy ).rgb );
	}

	float3 albedo = baseColor.rgb;
	if (bBlendTintByBaseAlpha)
	{
		float3 tintedColor = albedo * g_DiffuseModulation.rgb;
		tintedColor = lerp(tintedColor, g_DiffuseModulation.rgb, g_EnvmapTint_TintReplaceFactor.w);
		albedo = lerp(albedo, tintedColor, baseColor.a);
	}
	else
	{
		albedo = albedo * g_DiffuseModulation.rgb;
	}

	float alpha = g_DiffuseModulation.a;
	if ( !bBaseAlphaEnvmapMask && !bSelfIllum && !bBlendTintByBaseAlpha )
	{
		alpha *= baseColor.a;
	}


	if( bFlashlight )
	{
		int nShadowSampleLevel = 0;
		bool bDoShadows = false;
// On ps_2_b, we can do shadow mapping
#if ( defined(SHADER_MODEL_PS_2_B) || defined(SHADER_MODEL_PS_3_0) )
		if ( FLASHLIGHTSHADOWS )
		{
			nShadowSampleLevel = FLASHLIGHTDEPTHFILTERMODE;
			bDoShadows = true;
		}
#endif

		float4 flashlightSpacePosition = mul( float4( i.worldPos_projPosZ.xyz, 1.0f ), g_FlashlightWorldToTexture );

	// We want the N.L to happen on the flashlight pass, but can't afford it on ps20
	bool bUseWorldNormal = true;
#if defined( SHADER_MODEL_PS_2_0 )
	if ( DETAILTEXTURE )
		bUseWorldNormal = false;
#endif
		float3 flashlightColor = DoFlashlight( g_FlashlightPos, i.worldPos_projPosZ.xyz, flashlightSpacePosition,
			i.worldSpaceNormal.xyz, g_FlashlightAttenuationFactors.xyz,
			g_FlashlightAttenuationFactors.w, FlashlightSampler, ShadowDepthSampler,
			RandRotSampler, nShadowSampleLevel, bDoShadows, false, i.projPos.xy / i.projPos.w, false, g_EnvmapContrast_ShadowTweaks, bUseWorldNormal );

		diffuseLighting = flashlightColor;
	}

	if( bVertexColor && bDiffuseLighting )
	{
		albedo *= i.color.rgb;
	}

	alpha = lerp( alpha, alpha * i.color.a, g_fVertexAlpha );

	float3 diffuseComponent = albedo * diffuseLighting;

	if ( DETAILTEXTURE )
	{
		diffuseComponent =
			TextureCombinePostLighting( diffuseComponent, detailColor, DETAIL_BLEND_MODE, g_DetailBlendFactor );
	}

	HALF3 specularLighting = HALF3( 0.0f, 0.0f, 0.0f );

	if ( !FLASHLIGHT )
	{
		if ( SELFILLUM_ENVMAPMASK_ALPHA )
		{
			// range of alpha:
			// 0 - 0.125 = lerp(diffuse,selfillum,alpha*8)
			// 0.125-1.0 = selfillum*(1+alpha-0.125)*8 (over bright glows)
			HALF3 selfIllumComponent = g_SelfIllumTint * albedo;
			float Adj_Alpha=8*envmapMaskTexel.a;
			diffuseComponent=( max( 0, 1-Adj_Alpha ) * diffuseComponent) + Adj_Alpha * selfIllumComponent;
		}
		else
		{
			if ( bSelfIllum )
			{
				float3 vSelfIllumMask = tex2D( SelfIllumMaskSampler, i.baseTexCoord.xy ).xyz;
				vSelfIllumMask = lerp( baseColor.aaa, vSelfIllumMask, g_SelfIllumMaskControl );
				diffuseComponent = lerp( diffuseComponent, g_SelfIllumTint * albedo, vSelfIllumMask );
			}
		}

		if( bCubemap )
		{
#if CUBEMAP_SPHERE_LEGACY
			HALF3 reflectVect = normalize(CalcReflectionVectorUnnormalized( i.worldSpaceNormal.xyz, i.worldVertToEyeVector.xyz ));

			specularLighting = 0.5 * tex2D( EnvmapSampler, float2(reflectVect.x, reflectVect.y) ).xyz * g_DiffuseModulation.rgb * diffuseLighting;
#else
			HALF3 reflectVect = CalcReflectionVectorUnnormalized( i.worldSpaceNormal.xyz, i.worldVertToEyeVector.xyz );

			specularLighting = ENV_MAP_SCALE * texCUBE( EnvmapSampler, reflectVect ).xyz;
			specularLighting *= specularFactor;
			specularLighting *= g_EnvmapTint_TintReplaceFactor.rgb;
			HALF3 specularLightingSquared = specularLighting * specularLighting;
			specularLighting = lerp( specularLighting, specularLightingSquared, g_EnvmapContrast_ShadowTweaks.xyz );
			HALF3 greyScale = dot( specularLighting, HALF3( 0.299f, 0.587f, 0.114f ) );
			specularLighting = lerp( greyScale, specularLighting, g_EnvmapSaturation );
#endif
		}
	}

	HALF3 result = diffuseComponent + specularLighting;

#if LIGHTING_PREVIEW == 1
	float dotprod=0.7+0.25*dot(i.worldSpaceNormal.xyz,normalize(float3(1,2,-.5)));
	return dx9_output( FinalOutput( float4( dotprod*albedo.xyz, alpha ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
#elif LIGHTING_PREVIEW == 2
	LPREVIEW_PS_OUT ret;
	ret.flags=float4(1,1,1,1);
	ret.color=float4( albedo.xyz, alpha );
	ret.normal=float4(i.worldSpaceNormal.xyz,alpha);
	ret.position=float4(i.worldPos_projPosZ.xyz, alpha);
	return dx9_output( FinalOutput( ret, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
#else

	if (DEPTHBLEND == 1)
	{
		float2 vScreenPos;
		vScreenPos.x = i.projPos.x;
		vScreenPos.y = -i.projPos.y;
		vScreenPos = (vScreenPos + i.projPos.w) * 0.5f;
		alpha *= DepthFeathering( DepthSampler, vScreenPos / i.projPos.w, i.projPos.w - i.projPos.z, i.projPos.w, g_DepthFeatheringConstants );
	}

#if defined( SHADER_MODEL_PS_2_0 )
	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos.z, i.worldPos_projPosZ.z, i.projPos.z );
	if (PIXELFOGTYPE == PIXEL_FOG_TYPE_HEIGHT)
		alpha = lerp( alpha, fogFactor, g_fWriteWaterFogToDestAlpha );
	return dx9_output( FinalOutput( float4( result.rgb, alpha ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR, false, i.projPos.z ), i.fragCoord, i.fog );
#else // 2b or higher
	float fogFactor = CalcPixelFogFactorConst( g_fPixelFogType, g_FogParams, g_EyePos.z, i.worldPos_projPosZ.z, i.projPos.z );
	alpha = lerp( alpha, fogFactor, g_fWriteWaterFogToDestAlpha ); // Use the fog factor if it's height fog
	return dx9_output( FinalOutputConst( float4( result.rgb, alpha ), fogFactor, g_fPixelFogType, TONEMAP_SCALE_LINEAR, g_fWriteDepthToAlpha, i.projPos.z ), i.fragCoord, i.fog );
#endif

#endif
}
