// GMod's own shader, written from its compiled lightmapped_4wayblend_ps20b/ps30
// STATIC: "BUMPMAP"					"0..2"
// STATIC: "BUMPMAP2"					"0..1"
// STATIC: "CUBEMAP"					"0..2"
// STATIC: "ENVMAPMASK"					"0..1"
// STATIC: "BASEALPHAENVMAPMASK"		"0..1"
// STATIC: "SELFILLUM"					"0..1"
// STATIC: "SEAMLESS"					"0..1"
// STATIC: "ENVMAPANISOTROPY"			"0..1"
// STATIC: "TEXTURE3_BLENDMODE"			"0..1"
// STATIC: "TEXTURE4_BLENDMODE"			"0..1"
// STATIC: "DETAIL_BLEND_MODE"			"0..12"
// STATIC: "LIGHTING_PREVIEW"			"0..2"
// STATIC: "SHADER_SRGB_READ"			"0..1"	[XBOX]

// DYNAMIC: "FASTPATHENVMAPCONTRAST"	"0..1"
// DYNAMIC: "FASTPATH"					"0..1"
// DYNAMIC: "WRITEWATERFOGTODESTALPHA"	"0..1"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"
// DYNAMIC: "PIXELFOGTYPE"				"0..1"

// VARIANT: "LIGHTING_PREVIEW"
// TARGETS: ps20b ps30

//  SKIP: !$FASTPATH && $FASTPATHENVMAPCONTRAST
//  SKIP: ( $PIXELFOGTYPE == 0 ) && $WRITEWATERFOGTODESTALPHA
//  SKIP: $LIGHTING_PREVIEW && $FASTPATH
//  SKIP: !$BUMPMAP && $BUMPMAP2
//  SKIP: $ENVMAPMASK && $BUMPMAP
//  SKIP: $ENVMAPMASK && $BASEALPHAENVMAPMASK
//  SKIP: $ENVMAPMASK && $ENVMAPANISOTROPY
//  SKIP: $BASEALPHAENVMAPMASK && $SELFILLUM
//  SKIP: $ENVMAPANISOTROPY && ( $BUMPMAP != 1 )
//  SKIP: $SEAMLESS && ( $DETAIL_BLEND_MODE != 12 )
//  SKIP: ( $DETAIL_BLEND_MODE >= 1 ) && ( $DETAIL_BLEND_MODE <= 6 )
//  SKIP: ( $DETAIL_BLEND_MODE == 8 ) || ( $DETAIL_BLEND_MODE == 9 )

#include "common_ps_fxc.slang"
#include "common_lightmappedgeneric_fxc.slang"
#include "gmx_sun.slang"
#include "gmx_ground.slang"
#include "gmx_lamps.slang"

#define USE_FAST_PATH ( SEAMLESS || FASTPATH )

// 12 is no detail texture
#define HAS_DETAIL ( DETAIL_BLEND_MODE != 12 )

#define g_EnvmapTint						c[0]
#define g_BumpBlendFactors					c[1].xyz	// layers 2 3 4, layer 1 is 1

#define g_EnvmapContrast					( USE_FAST_PATH ? ( FASTPATHENVMAPCONTRAST ? 1.0 : 0.0 ) : c[2].x )
#define g_EnvmapSaturation					( USE_FAST_PATH ? 1.0 : c[3].x )
#define g_FresnelReflection					( USE_FAST_PATH ? 1.0 : c[4].w )
#define g_OneMinusFresnelReflection			( USE_FAST_PATH ? 0.0 : c[4].z )
#define g_SelfIllumTint						( USE_FAST_PATH ? float4( 1, 1, 1, 1 ) : c[7] )

#define g_LumStartEnd12						c[5]
#define g_DetailTint						c[8].xyz
#define g_DetailBlendFactors				c[9]
#define g_EyePos							c[10].xyz
#define g_FogParams							c[11]
#define g_TintValuesTimesLightmapScale		c[12]
#define g_BlendStartEnd23					c[15]
#define g_uvScales23						c[16]
#define g_BlendStartEnd4_uvScales4			c[17]
#define g_LumBlends							c[18].xyz
#define g_envMapParams						c[20]	// x anisotropy scale, y lightmap scale amount, z lightmap min, w lightmap scale
#define g_LumStartEnd34						c[28]

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D LightmapSampler;
DX9_SAMPLER( 2 ) SamplerCube EnvmapSampler;
DX9_SAMPLER( 4 ) Sampler2D BumpmapSampler;

// s5 is the second bumpmap with BUMPMAP2, the envmap mask with ENVMAPMASK
DX9_SAMPLER( 5 ) Sampler2D BumpmapSampler2;
#define EnvmapMaskSampler	BumpmapSampler2

DX9_SAMPLER( 7 ) Sampler2D BaseTextureSampler2;
DX9_SAMPLER( 8 ) Sampler2D BaseTextureSampler3;
DX9_SAMPLER( 11 ) Sampler2D BaseTextureSampler4;
DX9_SAMPLER( 12 ) Sampler2D DetailSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;	// x y z with SEAMLESS
	float4 detailOrBumpAndEnvmapMaskTexCoord	: TEXCOORD1;
	centroid float4 lightmapTexCoord1And2		: TEXCOORD2;
	centroid float4 lightmapTexCoord3			: TEXCOORD3;
	float4 worldPos_projPosZ		: TEXCOORD4;
	float4 tangentSpaceTranspose0	: TEXCOORD5;
	float4 tangentSpaceTranspose1	: TEXCOORD6;
	float4 tangentSpaceTranspose2	: TEXCOORD7;
	float4 vertexColor				: COLOR0;		// in seamless, r g b = blend weights
	float4 vertexBlend				: COLOR1;		// y z w blend in layers 2 3 4
};

// seamless takes three planar samples weighted by vertexColor
float4 SampleLayer( Sampler2D s, PS_INPUT i, float2 scale )
{
	if ( SEAMLESS )
	{
		float4 color = tex2D( s, i.baseTexCoord.xz * scale ) * i.vertexColor.y;
		color = i.vertexColor.x * tex2D( s, i.baseTexCoord.zy * scale ) + color;
		color = i.vertexColor.z * tex2D( s, i.baseTexCoord.xy * scale ) + color;
		return color;
	}
	return tex2D( s, i.baseTexCoord.xy * scale );
}

float4 SampleBase( Sampler2D s, PS_INPUT i )
{
	if ( SEAMLESS )
	{
		float4 color = tex2D( s, i.baseTexCoord.xz ) * i.vertexColor.y;
		color = i.vertexColor.x * tex2D( s, i.baseTexCoord.zy ) + color;
		color = i.vertexColor.z * tex2D( s, i.baseTexCoord.xy ) + color;
		return color;
	}
	return tex2D( s, i.baseTexCoord.xy );
}

// mul( i.tangentSpaceTranspose, v )
float3 TangentToWorld( PS_INPUT i, float3 v )
{
	return float3( dot( v, i.tangentSpaceTranspose0.xyz ), dot( v, i.tangentSpaceTranspose1.xyz ), dot( v, i.tangentSpaceTranspose2.xyz ) );
}

#if LIGHTING_PREVIEW == 2
LPREVIEW_PS_OUT main( PS_INPUT i )
#else
float4 main( PS_INPUT i ) : SV_Target
#endif
{
	float3 lumWeights = float3( 0.2125f, 0.7154f, 0.0721f );

	// GMX's ground samples its layers itself (GmxGround)
	const bool bGround = gmx_groundAxisX.w > 0.5;
	float4 baseColor = 1.0f, baseColor2 = 1.0f, baseColor3 = 1.0f, baseColor4 = 1.0f;
	if ( !bGround )
	{
		baseColor = SampleBase( BaseTextureSampler, i );
		baseColor2 = SampleLayer( BaseTextureSampler2, i, g_uvScales23.xy );
		baseColor3 = SampleLayer( BaseTextureSampler3, i, g_uvScales23.zw );
		baseColor4 = SampleLayer( BaseTextureSampler4, i, g_BlendStartEnd4_uvScales4.zw );
	}

	float lum1 = smoothstep( g_LumStartEnd12.x, g_LumStartEnd12.y, dot( baseColor.rgb, lumWeights ) );
	float lum2 = smoothstep( g_LumStartEnd12.z, g_LumStartEnd12.w, dot( baseColor2.rgb, lumWeights ) );
	float lum3 = smoothstep( g_LumStartEnd34.x, g_LumStartEnd34.y, dot( baseColor3.rgb, lumWeights ) );
	float lum4 = smoothstep( g_LumStartEnd34.z, g_LumStartEnd34.w, dot( baseColor4.rgb, lumWeights ) );

	float blend2 = smoothstep( g_BlendStartEnd23.x, g_BlendStartEnd23.y, i.vertexBlend.y * lerp( 1 - lum1, lum2, g_LumBlends.x ) + i.vertexBlend.y );
	float lum = lerp( lum1, lum2, blend2 );
	float blend3 = smoothstep( g_BlendStartEnd23.z, g_BlendStartEnd23.w, i.vertexBlend.z * lerp( 1 - lum, lum3, g_LumBlends.y ) + i.vertexBlend.z );
	lum = lerp( lum, lum3, blend3 );
	float blend4 = smoothstep( g_BlendStartEnd4_uvScales4.x, g_BlendStartEnd4_uvScales4.y, i.vertexBlend.w * lerp( 1 - lum, lum4, g_LumBlends.z ) + i.vertexBlend.w );

	float4 albedo = lerp( baseColor, baseColor2, blend2 );
	if ( TEXTURE3_BLENDMODE )
		albedo *= lerp( float4( 1, 1, 1, 1 ), 2 * baseColor3, blend3 );
	else
		albedo = lerp( albedo, baseColor3, blend3 );
	if ( TEXTURE4_BLENDMODE )
		albedo *= lerp( float4( 1, 1, 1, 1 ), 2 * baseColor4, blend4 );
	else
		albedo = lerp( albedo, baseColor4, blend4 );

	float detailBlendFactor = lerp( g_DetailBlendFactors.x, g_DetailBlendFactors.y, blend2 );
	detailBlendFactor = lerp( detailBlendFactor, g_DetailBlendFactors.z, blend3 );
	detailBlendFactor = lerp( detailBlendFactor, g_DetailBlendFactors.w, blend4 );

	float4 detailColor = float4( 1.0f, 1.0f, 1.0f, 1.0f );
	if ( HAS_DETAIL )
		detailColor = float4( g_DetailTint, 1.0f ) * tex2D( DetailSampler, i.detailOrBumpAndEnvmapMaskTexCoord.xy );

	float alpha = i.vertexColor.a;
	if ( !BASEALPHAENVMAPMASK && !SELFILLUM )
		alpha *= albedo.a;

	float3 specularFactor = 1.0f;
	if ( BASEALPHAENVMAPMASK )
		specularFactor *= 1.0 - albedo.a;

	// g and b are a second pair of patterns that mask the envmap
	if ( DETAIL_BLEND_MODE == TCOMBINE_MOD2X_SELECT_TWO_PATTERNS )
		specularFactor *= 2.0f * lerp( detailColor.g, detailColor.b, albedo.a );

	if ( HAS_DETAIL )
		albedo = TextureCombine( albedo, detailColor, DETAIL_BLEND_MODE, detailBlendFactor );

	if ( SEAMLESS == 0 )
		albedo.xyz *= i.vertexColor.xyz;

	// with a detail texture the bumpmap coords move to lightmapTexCoord3.wz
	float2 bumpCoord = i.detailOrBumpAndEnvmapMaskTexCoord.xy;
	if ( HAS_DETAIL )
		bumpCoord = SELFILLUM ? i.baseTexCoord.xy : i.lightmapTexCoord3.wz;

	float4 vNormal = float4( 0, 0, 1, 1 );
	float anisotropyAmount = 0.0f;
	if ( BUMPMAP )
	{
		vNormal = SEAMLESS ? SampleBase( BumpmapSampler, i ) : tex2D( BumpmapSampler, bumpCoord );
		anisotropyAmount = vNormal.a * g_envMapParams.x;
		if ( BUMPMAP == 1 )	// not ssbump
			vNormal.xyz = vNormal.xyz * 2.0f - 1.0f;

		float bumpFactor = 1.0f;
		if ( BUMPMAP2 )
		{
			// seamless still reads this one from detailOrBump
			float4 vNormal2 = tex2D( BumpmapSampler2, bumpCoord * g_uvScales23.xy );
			if ( BUMPMAP == 1 )
			{
				vNormal2.xyz = vNormal2.xyz * 2.0f - 1.0f;
				vNormal.xyz = normalize( lerp( vNormal.xyz, vNormal2.xyz, blend2 ) );
			}
			else
			{
				vNormal.xyz = lerp( vNormal.xyz, vNormal2.xyz, blend2 );
			}
		}
		else
		{
			bumpFactor = lerp( 1.0f, g_BumpBlendFactors.x, blend2 );
		}
		bumpFactor = lerp( bumpFactor, g_BumpBlendFactors.y, blend3 );
		bumpFactor = lerp( bumpFactor, g_BumpBlendFactors.z, blend4 );

		if ( BUMPMAP == 1 )
			vNormal.xyz = normalize( lerp( float3( 0, 0, 1 ), vNormal.xyz, bumpFactor ) );
		else
			vNormal.xyz *= bumpFactor;

		// ssbump takes the detail by alpha and writes 1 to alpha
		if ( BUMPMAP == 2 && DETAIL_BLEND_MODE == TCOMBINE_SSBUMP_BUMP )
		{
			vNormal.xyz *= lerp( float3( 1, 1, 1 ), 2 * detailColor.xyz, alpha );
			alpha = 1.0f;
		}
	}

#if LIGHTING_PREVIEW
	if ( BUMPMAP == 2 )
		vNormal.xyz = normalize( bumpBasis[0] * vNormal.x + bumpBasis[1] * vNormal.y + bumpBasis[2] * vNormal.z );
	float3 worldSpaceNormal = TangentToWorld( i, vNormal.xyz );
#	if LIGHTING_PREVIEW == 1
	float dotprod = 0.2f + abs( dot( normalize( worldSpaceNormal ), normalize( g_EyePos - i.worldPos_projPosZ.xyz ) ) );
	return dx9_output( FinalOutput( float4( dotprod * albedo.xyz, alpha ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
#	else
	LPREVIEW_PS_OUT ret;
	ret.color = float4( albedo.xyz, alpha );
	ret.normal = float4( worldSpaceNormal, i.worldPos_projPosZ.w );
	ret.position = float4( i.worldPos_projPosZ.xyz, alpha );
	ret.flags = float4( 1, 1, 1, alpha );
	return dx9_output( FinalOutput( ret, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
#	endif
#else // == end LIGHTING_PREVIEW ==

	float3 diffuseLighting;
	if ( BUMPMAP )
	{
		HALF2 bumpCoord1;
		HALF2 bumpCoord2;
		HALF2 bumpCoord3;
		ComputeBumpedLightmapCoordinates( i.lightmapTexCoord1And2, i.lightmapTexCoord3.xy,
			bumpCoord1, bumpCoord2, bumpCoord3 );

		float3 lightmapColor1 = LightMapSample( LightmapSampler, bumpCoord1 );
		float3 lightmapColor2 = LightMapSample( LightmapSampler, bumpCoord2 );
		float3 lightmapColor3 = LightMapSample( LightmapSampler, bumpCoord3 );

		if ( BUMPMAP == 2 )
		{
			diffuseLighting = vNormal.x * lightmapColor1 + vNormal.y * lightmapColor2 + vNormal.z * lightmapColor3;
			diffuseLighting *= g_TintValuesTimesLightmapScale.rgb;
			diffuseLighting = diffuseLighting * 0.57735025f + cFlashlightScreenScale.xyz;

			// the normal for the envmap
			vNormal.xyz = normalize( bumpBasis[0] * vNormal.x + bumpBasis[1] * vNormal.y + bumpBasis[2] * vNormal.z );
		}
		else
		{
			float3 dp;
			dp.x = saturate( dot( vNormal.xyz, bumpBasis[0] ) );
			dp.y = saturate( dot( vNormal.xyz, bumpBasis[1] ) );
			dp.z = saturate( dot( vNormal.xyz, bumpBasis[2] ) );
			dp *= dp;

			if ( DETAIL_BLEND_MODE == TCOMBINE_SSBUMP_BUMP )
				dp *= 2 * detailColor.xyz;

			diffuseLighting = dp.x * lightmapColor1 + dp.y * lightmapColor2 + dp.z * lightmapColor3;
			float sum = dot( dp, float3( 1.0f, 1.0f, 1.0f ) );
			// a normal facing away from all three makes this 0 / 0, d3d9's multiply makes it 0
			diffuseLighting = diffuseLighting * ( sum != 0 ? g_TintValuesTimesLightmapScale.rgb / sum : float3( 0, 0, 0 ) ) + cFlashlightScreenScale.xyz;
		}
	}
	else
	{
		float3 lightmapColor1 = LightMapSample( LightmapSampler, i.lightmapTexCoord1And2.xy );
		diffuseLighting = lightmapColor1 * g_TintValuesTimesLightmapScale.rgb + cFlashlightScreenScale.xyz;
	}

	float3 worldSpaceNormal = TangentToWorld( i, vNormal.xyz );

	if ( bGround )
	{
		worldSpaceNormal = normalize( worldSpaceNormal );
		albedo.xyz = GmxGround( BaseTextureSampler, BaseTextureSampler2, BaseTextureSampler3, BaseTextureSampler4, i.vertexBlend, i.worldPos_projPosZ.xyz, g_EyePos, worldSpaceNormal );
	}

	if ( gmx_sky.w > 0.5 )
		diffuseLighting = GmxSkyLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, g_EyePos ) * g_TintValuesTimesLightmapScale.rgb * gmx_sunColour.w + cFlashlightScreenScale.xyz;
	float3 ownLight = GmxSunLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, g_EyePos );
	if ( GMX_LAMPS != 0 )
		ownLight += GmxLampLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, i.worldPos_projPosZ.w, i.fragCoord.xy );
	diffuseLighting += ownLight * g_TintValuesTimesLightmapScale.rgb * gmx_sunColour.w;

	float3 diffuseComponent = albedo.xyz * diffuseLighting;
	if ( SELFILLUM )
		diffuseComponent = lerp( diffuseComponent, g_SelfIllumTint.xyz * albedo.xyz, albedo.a );

	float3 specularLighting = float3( 0.0f, 0.0f, 0.0f );
	if ( CUBEMAP )
	{
		float3 worldVertToEyeVector = g_EyePos - i.worldPos_projPosZ.xyz;
		float3 reflectVect = CalcReflectionVectorUnnormalized( worldSpaceNormal, worldVertToEyeVector );
		float3 eyeVect = normalize( worldVertToEyeVector );

		if ( ENVMAPANISOTROPY )
		{
			// bend the reflection along the surface, by the bumpmap's alpha
			float3 vTangent = cross( worldSpaceNormal, eyeVect );
			float3 vBinormal = cross( vTangent, worldSpaceNormal );
			float3 vReflect = normalize( reflectVect );
			float3 vAniso = normalize( cross( cross( vBinormal, vReflect ), worldSpaceNormal ) );
			float flAniso = anisotropyAmount * dot( vAniso, -eyeVect );
			flAniso *= flAniso;
			reflectVect = normalize( lerp( vReflect, vAniso, flAniso ) );
		}

		// Calc Fresnel factor
		float fresnel = 1.0 - dot( worldSpaceNormal, eyeVect );
		fresnel = dx_pow4( max( fresnel, 0.0f ) );
		fresnel = fresnel * g_OneMinusFresnelReflection + g_FresnelReflection;

		specularLighting = ENV_MAP_SCALE * texCUBE( EnvmapSampler, reflectVect ).xyz;
		if ( ENVMAPMASK )
			specularFactor *= tex2D( EnvmapMaskSampler, i.detailOrBumpAndEnvmapMaskTexCoord.wz ).xyz;
		specularLighting *= specularFactor;
		if ( CUBEMAP == 2 )
		{
			float3 envmapLightScale = saturate( ( diffuseLighting - g_envMapParams.z ) * g_envMapParams.w );
			specularLighting = lerp( specularLighting, specularLighting * envmapLightScale, g_envMapParams.y );
		}

		specularLighting *= g_EnvmapTint.xyz;
		HALF3 specularLightingSquared = specularLighting * specularLighting;
		specularLighting = lerp( specularLighting, specularLightingSquared, g_EnvmapContrast );
		HALF3 greyScale = dot( specularLighting, HALF3( 0.299f, 0.587f, 0.114f ) );
		specularLighting = lerp( greyScale, specularLighting, g_EnvmapSaturation );
		specularLighting *= fresnel;
	}

	HALF3 result = diffuseComponent + specularLighting;

	bool bWriteDepthToAlpha = ( WRITE_DEPTH_TO_DESTALPHA != 0 ) && ( WRITEWATERFOGTODESTALPHA == 0 );

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );

	if ( WRITEWATERFOGTODESTALPHA && ( PIXELFOGTYPE == PIXEL_FOG_TYPE_HEIGHT ) )
		alpha = fogFactor;

	if ( gmx_sunMode.x > 2.5 )
	{
		// the normal the sun lights by, as N.L
		float lambert = saturate( dot( normalize( worldSpaceNormal ), gmx_sunDirection.xyz ) );
		return dx9_output( FinalOutput( float4( lambert, lambert, lambert, alpha ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
	}
	if ( gmx_sunMode.x > 0.5 )
	{
		int cascade;
		float visibility = GmxSunVisibility( i.worldPos_projPosZ.xyz, GmxFaceNormal( i.worldPos_projPosZ.xyz, g_EyePos ), cascade );
		return dx9_output( FinalOutput( float4( GmxSunDebugColour( visibility, cascade ), alpha ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
	}

	return dx9_output( FinalOutput( float4( result.rgb, alpha ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR, bWriteDepthToAlpha, i.worldPos_projPosZ.w ), i.fragCoord, i.fog );

#endif
}
