// STATIC: "MASKEDBLENDING"				"0..1"
// STATIC: "BASETEXTURE2"				"0..1"
// STATIC: "DETAILTEXTURE"				"0..1"
// STATIC: "BUMPMAP"					"0..2"
// STATIC: "BUMPMAP2"					"0..1"
// STATIC: "CUBEMAP"					"0..1"	[ps20] [ps20b]
// STATIC: "CUBEMAP"					"0..2"	[ps30]
// STATIC: "ENVMAPMASK"					"0..1"
// STATIC: "BASEALPHAENVMAPMASK"		"0..1"
// STATIC: "SELFILLUM"					"0..1"
// STATIC: "NORMALMAPALPHAENVMAPMASK"	"0..1"
// STATIC: "DIFFUSEBUMPMAP"				"0..1"
// STATIC: "BASETEXTURENOENVMAP"		"0..1"
// STATIC: "BASETEXTURE2NOENVMAP"		"0..1"
// STATIC: "WARPLIGHTING"				"0..1"
// STATIC: "FANCY_BLENDING"				"0..1"
// STATIC: "RELIEF_MAPPING"				"0..0"	[ps20b] [ps30]
// STATIC: "SEAMLESS"					"0..1"
// STATIC: "OUTLINE"                    "0..1"
// STATIC: "SOFTEDGES"                  "0..1"
// STATIC: "BUMPMASK"                   "0..1"
// STATIC: "NORMAL_DECODE_MODE"			"0..0"	[XBOX]
// STATIC: "NORMAL_DECODE_MODE"			"0..0"	[PC]
// STATIC: "NORMALMASK_DECODE_MODE"		"0..0"	[XBOX]
// STATIC: "NORMALMASK_DECODE_MODE"		"0..0"	[PC]
// STATIC: "DETAIL_BLEND_MODE"			"0..11"
// STATIC: "PHONG"						"0..0"	[ps20] [ps20b]
// STATIC: "PHONG"						"0..1"	[ps30]
// STATIC: "FLASHLIGHT"					"0..1"	[ps20b] [XBOX]

// DYNAMIC: "FASTPATHENVMAPCONTRAST"	"0..1"
// DYNAMIC: "FASTPATH"					"0..1"
// DYNAMIC: "WRITEWATERFOGTODESTALPHA"	"0..1"
// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "LIGHTING_PREVIEW"			"0..2"	[PC]
// DYNAMIC: "LIGHTING_PREVIEW"			"0..0"	[XBOX]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [ps30] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]

// VARIANT: "LIGHTING_PREVIEW"
// TARGETS: ps20 ps20b ps30

//  SKIP: $SEAMLESS && $RELIEF_MAPPING			[ps20b]

//	SKIP: (! $DETAILTEXTURE) && ( $DETAIL_BLEND_MODE != 0 )

//  SKIP: $SEAMLESS && ( $OUTLINE || $SOFTEDGES)
//  SKIP: $BASETEXTURE2 && ( $OUTLINE || $SOFTEDGES)
//  SKIP: $BUMPMAP2 && ( $OUTLINE || $SOFTEDGES)
//  SKIP: $SELFILLUM && ( $OUTLINE || $SOFTEDGES)
//  SKIP: $MASKEDBLENDING && ( $OUTLINE || $SOFTEDGES)
//  SKIP: $FANCY_BLENDING && ( $OUTLINE || $SOFTEDGES)
//  SKIP: $LIGHTING_PREVIEW && ( $OUTLINE || $SOFTEDGES)
//  SKIP: ($FASTPATH == 0) && ( $OUTLINE || $SOFTEDGES)
//  SKIP: ($DETAILTEXTURE && $BUMPMAP) && ( $OUTLINE || $SOFTEDGES)
//  SKIP: ($WARPLIGHTING) && ( $OUTLINE || $SOFTEDGES)
//  SKIP: ($BUMPMAP) && ( $OUTLINE || $SOFTEDGES)
//  SKIP: ($DETAIL_BLEND_MODE == 2 ) || ($DETAIL_BLEND_MODE == 3 ) || ($DETAIL_BLEND_MODE == 4 )
//  SKIP: ($DETAIL_BLEND_MODE == 5 ) || ($DETAIL_BLEND_MODE == 6 ) || ($DETAIL_BLEND_MODE == 7 )
//  SKIP: ($DETAIL_BLEND_MODE == 8 ) || ($DETAIL_BLEND_MODE == 9 )
//  SKIP ($DETAIL_BLEND_MODE == 10 ) && ($BUMPMAP == 0 )
//  SKIP ($DETAIL_BLEND_MODE == 11 ) && ($BUMPMAP != 0 )

// lightmappedgeneric_ps2_3_x.h from here

//  SKIP: $BUMPMAP2 && $WARPLIGHTING
//  SKIP: $WARPLIGHTING && $DETAILTEXTURE
//	SKIP: $ENVMAPMASK && $BUMPMAP
//	SKIP: $NORMALMAPALPHAENVMAPMASK && $BASEALPHAENVMAPMASK
//	SKIP: $NORMALMAPALPHAENVMAPMASK && $ENVMAPMASK
//	SKIP: $BASEALPHAENVMAPMASK && $ENVMAPMASK
//	SKIP: $BASEALPHAENVMAPMASK && $SELFILLUM
//  SKIP: !$FASTPATH && $FASTPATHENVMAPCONTRAST
//  SKIP: !$FASTPATH && $FASTPATHENVMAPTINT
//  SKIP: !$BUMPMAP && $DIFFUSEBUMPMAP
//	SKIP: !$BUMPMAP && $BUMPMAP2
//	SKIP: $ENVMAPMASK && $BUMPMAP2
//	SKIP: $BASETEXTURENOENVMAP && ( !$BASETEXTURE2 || !$CUBEMAP )
//	SKIP: $BASETEXTURE2NOENVMAP && ( !$BASETEXTURE2 || !$CUBEMAP )
//	SKIP: $BASEALPHAENVMAPMASK && $BUMPMAP
//  SKIP: $PARALLAXMAP && $DETAILTEXTURE
//  SKIP: $SEAMLESS && $RELIEF_MAPPING
//  SKIP: $SEAMLESS && $DETAILTEXTURE
//  SKIP: $SEAMLESS && $MASKEDBLENDING
//  SKIP: $BUMPMASK && ( $SEAMLESS || $DETAILTEXTURE || $SELFILLUM || $BASETEXTURENOENVMAP || $BASETEXTURE2 )
//	SKIP: !$BUMPMAP && ($NORMAL_DECODE_MODE == 1)
//	SKIP: !$BUMPMAP && ($NORMAL_DECODE_MODE == 2)
//	SKIP: !$BUMPMAP && ($NORMALMASK_DECODE_MODE == 1)
//	SKIP: !$BUMPMAP && ($NORMALMASK_DECODE_MODE == 2)

#include "common_ps_fxc.slang"
#include "common_flashlight_fxc.slang"
#include "common_lightmappedgeneric_fxc.slang"
#include "gmx_sun.slang"
#include "gmx_glow.slang"
#include "gmx_lamps.slang"

#define USE_FAST_PATH ( SEAMLESS || FASTPATH )

#define g_EnvmapTint						c[0]

// the fast path has these as constants and c2-c4 for the outline and soft edges
#define g_EnvmapContrast					( USE_FAST_PATH ? ( FASTPATHENVMAPCONTRAST ? float3( 1, 1, 1 ) : float3( 0, 0, 0 ) ) : c[2].xyz )
#define g_EnvmapSaturation					( USE_FAST_PATH ? float3( 1, 1, 1 ) : c[3].xyz )
#define g_FresnelReflection					( USE_FAST_PATH ? 1.0 : c[4].a )
#define g_OneMinusFresnelReflection			( USE_FAST_PATH ? 0.0 : c[4].b )
#define g_SelfIllumTint						( USE_FAST_PATH ? float4( 1, 1, 1, 1 ) : c[7] )

#define OUTLINE_MIN_VALUE0 c[2].x
#define OUTLINE_MIN_VALUE1 c[2].y
#define OUTLINE_MAX_VALUE0 c[2].z
#define OUTLINE_MAX_VALUE1 c[2].w
#define OUTLINE_COLOR c[3]
#define SOFT_MASK_MIN c[4].x
#define SOFT_MASK_MAX c[4].y

#define g_DetailTint_and_BlendFactor		c[8]
#define g_DetailTint (g_DetailTint_and_BlendFactor.rgb)
#define g_DetailBlendFactor (g_DetailTint_and_BlendFactor.w)

#define g_EyePos							c[10].xyz
#define g_FogParams							c[11]
#define g_TintValuesAndLightmapScale		c[12]
#define g_envMapParams						c[20]	// x unused, y lightmap scale amount, z lightmap min, w lightmap scale

#define g_flAlpha2 g_TintValuesAndLightmapScale.w

#define g_Phong_Exp_and_BaseTint			c[22]	// xy $basetexture, zw $basetexture2
#define g_PhongMask_Contrast_and_Brightness	c[23]	// xy $basetexture, zw $basetexture2
#define g_PhongAmount						c[24]	// .w scales diffuse
#define g_PhongAmount2						c[25]
#define g_LightDir							c[26]

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D LightmapSampler;
DX9_SAMPLER( 2 ) SamplerCube EnvmapSampler;
DX9_SAMPLER( 3 ) Sampler2D BlendModulationSampler;
DX9_SAMPLER( 12 ) Sampler2D DetailSampler;
DX9_SAMPLER( 4 ) Sampler2D BumpmapSampler;
#define AlphaMapSampler		BumpmapSampler

// s5 is the second bumpmap with BUMPMAP2, the envmap mask without
DX9_SAMPLER( 5 ) Sampler2D BumpmapSampler2;
#define AlphaMapSampler2	BumpmapSampler2
#define EnvmapMaskSampler	BumpmapSampler2

DX9_SAMPLER( 6 ) Sampler2D WarpLightingSampler;
DX9_SAMPLER( 7 ) Sampler2D BaseTextureSampler2;
DX9_SAMPLER( 8 ) Sampler2D BumpMaskSampler;
#define AlphaMaskSampler	BumpMaskSampler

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
	float4 vertexColor				: COLOR0;
	float4 vertexBlendX_fogFactorW	: COLOR1;
};

// exponent and base tint in expTint, mask contrast and brightness in maskCB
float3 PhongTerm( float3 base, float nDotH, float2 expTint, float2 maskCB, float3 amount )
{
	float mask = saturate( ( dot( base, float3( 0.299f, 0.587f, 0.114f ) ) - 0.5f ) * maskCB.x + maskCB.y + 0.5f );
	return pow( nDotH, expTint.x ) * mask * amount * lerp( 1.0f, base, expTint.y );
}

// mul( vNormal, i.tangentSpaceTranspose )
float3 TangentToWorld( PS_INPUT i, float3 v )
{
	return i.tangentSpaceTranspose0.xyz * v.x + i.tangentSpaceTranspose1.xyz * v.y + i.tangentSpaceTranspose2.xyz * v.z;
}

#if LIGHTING_PREVIEW == 2
LPREVIEW_PS_OUT main( PS_INPUT i )
#else
float4 main( PS_INPUT i ) : SV_Target
#endif
{
	bool bBaseTexture2 = BASETEXTURE2 ? true : false;
	bool bDetailTexture = DETAILTEXTURE ? true : false;
	bool bBumpmap = BUMPMAP ? true : false;
	bool bDiffuseBumpmap = DIFFUSEBUMPMAP ? true : false;
	bool bCubemap = CUBEMAP ? true : false;
	bool bEnvmapMask = ENVMAPMASK ? true : false;
	bool bBaseAlphaEnvmapMask = BASEALPHAENVMAPMASK ? true : false;
	bool bSelfIllum = SELFILLUM ? true : false;
	bool bNormalMapAlphaEnvmapMask = NORMALMAPALPHAENVMAPMASK ? true : false;
	bool bBaseTextureNoEnvmap = BASETEXTURENOENVMAP ? true : false;
	bool bBaseTexture2NoEnvmap = BASETEXTURE2NOENVMAP ? true : false;

	float4 baseColor = 0.0f;
	float4 baseColor2 = 0.0f;
	float4 vNormal = float4(0, 0, 1, 1);
	float3 baseTexCoords = float3(0,0,0);

	if ( SEAMLESS )
		baseTexCoords = i.baseTexCoord.xyz;
	else
		baseTexCoords.xy = i.baseTexCoord.xy;

	GetBaseTextureAndNormal( BaseTextureSampler, BaseTextureSampler2, BumpmapSampler, bBaseTexture2, bBumpmap || bNormalMapAlphaEnvmapMask,
		baseTexCoords, i.vertexColor.rgb, baseColor, baseColor2, vNormal );

	if ( BUMPMAP == 1 )	// not ssbump
		vNormal.xyz = vNormal.xyz * 2.0f - 1.0f;					// make signed if we're not ssbump

	HALF3 lightmapColor1 = HALF3( 1.0f, 1.0f, 1.0f );
	HALF3 lightmapColor2 = HALF3( 1.0f, 1.0f, 1.0f );
	HALF3 lightmapColor3 = HALF3( 1.0f, 1.0f, 1.0f );
#if LIGHTING_PREVIEW == 0
	if( bBumpmap && bDiffuseBumpmap )
	{
		HALF2 bumpCoord1;
		HALF2 bumpCoord2;
		HALF2 bumpCoord3;
		ComputeBumpedLightmapCoordinates( i.lightmapTexCoord1And2, i.lightmapTexCoord3.xy,
			bumpCoord1, bumpCoord2, bumpCoord3 );

		lightmapColor1 = LightMapSample( LightmapSampler, bumpCoord1 );
		lightmapColor2 = LightMapSample( LightmapSampler, bumpCoord2 );
		lightmapColor3 = LightMapSample( LightmapSampler, bumpCoord3 );
	}
	else
	{
		HALF2 bumpCoord1 = ComputeLightmapCoordinates( i.lightmapTexCoord1And2, i.lightmapTexCoord3.xy );
		lightmapColor1 = LightMapSample( LightmapSampler, bumpCoord1 );
	}
#endif

	// RELIEF_MAPPING is always 0
	HALF2 detailTexCoord = 0.0f;
	HALF2 bumpmapTexCoord = i.detailOrBumpAndEnvmapMaskTexCoord.xy;
	HALF2 bumpmap2TexCoord = i.detailOrBumpAndEnvmapMaskTexCoord.wz;
	if ( DETAILTEXTURE == 1 )
	{
		detailTexCoord = i.detailOrBumpAndEnvmapMaskTexCoord.xy;
		bumpmapTexCoord = i.baseTexCoord.xy;
	}

	HALF2 envmapMaskTexCoord = i.detailOrBumpAndEnvmapMaskTexCoord.wz;

	HALF4 detailColor = HALF4( 1.0f, 1.0f, 1.0f, 1.0f );
	if ( DETAILTEXTURE )
	{
#ifdef SHADER_MODEL_PS_2_0
		detailColor = tex2D( DetailSampler, detailTexCoord );
#else
		detailColor = float4( g_DetailTint, 1.0f ) * tex2D( DetailSampler, detailTexCoord );
#endif
	}

	if ( OUTLINE || SOFTEDGES )
	{
		float distAlphaMask = baseColor.a;

		if ( OUTLINE )
		{
			if ( ( distAlphaMask >= OUTLINE_MIN_VALUE0 ) &&
				 ( distAlphaMask <= OUTLINE_MAX_VALUE1 ) )
			{
				float oFactor=1.0;
				if ( distAlphaMask <= OUTLINE_MIN_VALUE1 )
				{
					oFactor=smoothstep( OUTLINE_MIN_VALUE0, OUTLINE_MIN_VALUE1, distAlphaMask );
				}
				else
				{
					oFactor=smoothstep( OUTLINE_MAX_VALUE1, OUTLINE_MAX_VALUE0, distAlphaMask );
				}
				baseColor = lerp( baseColor, OUTLINE_COLOR, oFactor );
			}
		}
		if ( SOFTEDGES )
			baseColor.a *= smoothstep( SOFT_MASK_MAX, SOFT_MASK_MIN, distAlphaMask );
		else
			baseColor.a *= distAlphaMask >= 0.5 ? 1.0 : 0.0;
	}

#if LIGHTING_PREVIEW == 2
	baseColor.xyz=GammaToLinear(baseColor.xyz);
#endif

	float blendedAlpha = baseColor.a;
	float3 phongBase = baseColor.rgb;

	float blendfactor = MASKEDBLENDING ? 0.5 : i.vertexBlendX_fogFactorW.r;

	if( bBaseTexture2 )
	{
		if ( (SELFILLUM == 0) && (PIXELFOGTYPE != PIXEL_FOG_TYPE_HEIGHT) && (FANCY_BLENDING) )
		{
			float4 modt=tex2D(BlendModulationSampler,i.lightmapTexCoord3.zw);
			if ( MASKEDBLENDING )
			{
				blendfactor=modt.g;
			}
			else
			{
				float minb=saturate(modt.g-modt.r);
				float maxb=saturate(modt.g+modt.r);
				blendfactor=smoothstep(minb,maxb,blendfactor);
			}
		}
		baseColor.rgb = lerp( baseColor.rgb, baseColor2.rgb, blendfactor );
		blendedAlpha = lerp( baseColor.a, baseColor2.a, blendfactor );
	}

	HALF3 specularFactor = 1.0f;
	float4 vNormalMask = float4(0, 0, 1, 1);
	if( bBumpmap )
	{
		if( bBaseTextureNoEnvmap )
		{
			vNormal.a = 0.0f;
		}

		if ( BUMPMAP2 == 1 )
		{
			HALF2 b2TexCoord = BUMPMASK == 1 ? bumpmap2TexCoord : bumpmapTexCoord;

			HALF4 vNormal2;
			if ( BUMPMAP == 2 )
				vNormal2 = tex2D( BumpmapSampler2, b2TexCoord );
			else
				vNormal2 = DecompressNormal( BumpmapSampler2, b2TexCoord, NORMAL_DECODE_MODE, AlphaMapSampler2 );		// Bump 2 coords

			if( bBaseTexture2NoEnvmap )
			{
				vNormal2.a = 0.0f;
			}

			if ( BUMPMASK == 1 )
			{
				float3 vNormal1 = DecompressNormal( BumpmapSampler, i.detailOrBumpAndEnvmapMaskTexCoord.xy, NORMALMASK_DECODE_MODE, AlphaMapSampler ).xyz;

				vNormal.xyz = normalize( vNormal1.xyz + vNormal2.xyz );

				// Third normal map...same coords as base
				vNormalMask = DecompressNormal( BumpMaskSampler, i.baseTexCoord.xy, NORMALMASK_DECODE_MODE, AlphaMaskSampler );

				vNormal.xyz = lerp( vNormalMask.xyz, vNormal.xyz, vNormalMask.a );		// Mask out normals from vNormal
				specularFactor = vNormalMask.aaa;
			}
			else
			{
				if ( FANCY_BLENDING && bNormalMapAlphaEnvmapMask )
				{
					vNormal = lerp( vNormal, vNormal2, blendfactor);
				}
				else
				{
					vNormal.xyz = lerp( vNormal.xyz, vNormal2.xyz, blendfactor);
				}
			}
		}

		if( bNormalMapAlphaEnvmapMask )
		{
			specularFactor *= vNormal.a;
		}
	}
	else if ( bNormalMapAlphaEnvmapMask )
	{
		specularFactor *= vNormal.a;
	}

	if ( BUMPMAP2 == 0 && bEnvmapMask )
	{
		specularFactor *= tex2D( EnvmapMaskSampler, envmapMaskTexCoord ).xyz;
	}

	if( bBaseAlphaEnvmapMask )
	{
		specularFactor *= 1.0 - blendedAlpha; // Reversing alpha blows!
	}
	float4 albedo = float4( 1.0f, 1.0f, 1.0f, 1.0f );
	float alpha = 1.0f;
	albedo *= baseColor;
	if( !bBaseAlphaEnvmapMask && !bSelfIllum )
	{
		alpha *= baseColor.a;
	}

	if( bDetailTexture )
	{
		albedo = TextureCombine( albedo, detailColor, DETAIL_BLEND_MODE, g_DetailBlendFactor );
	}

	// The vertex color contains the modulation color + vertex color combined
	if ( SEAMLESS == 0 )
		albedo.xyz *= i.vertexColor.xyz;
	alpha *= ( GmxGlowOwnsAlpha() ? 1.0 : i.vertexColor.a ) * g_flAlpha2; // not sure about this one

	HALF3 diffuseLighting;
	if( bBumpmap && bDiffuseBumpmap )
	{
		// ssbump
		if ( BUMPMAP == 2 )
		{
			diffuseLighting = vNormal.x * lightmapColor1 +
							  vNormal.y * lightmapColor2 +
							  vNormal.z * lightmapColor3;
			diffuseLighting *= g_TintValuesAndLightmapScale.rgb;

			// now, calculate vNormal for reflection purposes. if vNormal isn't needed, hopefully
			// the compiler will eliminate these calculations
			vNormal.xyz = normalize( bumpBasis[0]*vNormal.x + bumpBasis[1]*vNormal.y + bumpBasis[2]*vNormal.z);
		}
		else
		{
			float3 dp;
			dp.x = saturate( dot( vNormal.xyz, bumpBasis[0] ) );
			dp.y = saturate( dot( vNormal.xyz, bumpBasis[1] ) );
			dp.z = saturate( dot( vNormal.xyz, bumpBasis[2] ) );
			dp *= dp;

			if ( DETAIL_BLEND_MODE == TCOMBINE_SSBUMP_BUMP )
				dp *= 2*detailColor.xyz;

			diffuseLighting = dp.x * lightmapColor1 +
							  dp.y * lightmapColor2 +
							  dp.z * lightmapColor3;
			float sum = dot( dp, float3( 1.0f, 1.0f, 1.0f ) );
			// a normal facing away from all three makes this 0 / 0, d3d9's multiply makes it 0
			diffuseLighting *= sum != 0 ? g_TintValuesAndLightmapScale.rgb / sum : float3( 0, 0, 0 );
		}
	}
	else
	{
		diffuseLighting = lightmapColor1 * g_TintValuesAndLightmapScale.rgb;
	}

	if ( WARPLIGHTING && ( SEAMLESS == 0 ) )
	{
		float len=0.5*length(diffuseLighting);
		// FIXME: 8-bit lookup textures like this need a "nice filtering" VTF option, which converts
		//        them to 16-bit on load or does filtering in the shader (since most hardware - 360
		//        included - interpolates 8-bit textures at 8-bit precision, which causes banding)
		diffuseLighting *= 2.0*tex2D(WarpLightingSampler,float2(len,0)).xyz;
	}

	float3 worldSpaceNormal = TangentToWorld( i, vNormal.xyz );

	if ( gmx_sky.w > 0.5 )
		diffuseLighting = GmxSkyLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, g_EyePos ) * g_TintValuesAndLightmapScale.rgb * gmx_sunColour.w;
	float3 ownLight = GmxSunLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, g_EyePos );
	if ( GMX_LAMPS != 0 )
		ownLight += GmxLampLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, i.worldPos_projPosZ.w );
	if ( GMX_GLOW != 0 && SEAMLESS == 0 )
		ownLight += GmxGlowAround( i.baseTexCoord.xy, i.vertexColor.a, g_EyePos - i.worldPos_projPosZ.xyz );
	diffuseLighting += ownLight * g_TintValuesAndLightmapScale.rgb * gmx_sunColour.w;

	float3 diffuseComponent = albedo.xyz * diffuseLighting;

	if( bSelfIllum )
	{
		float3 selfIllumComponent = g_SelfIllumTint.xyz * albedo.xyz;
		diffuseComponent = lerp( diffuseComponent, selfIllumComponent, baseColor.a );
	}

	if ( PHONG )
	{
		float3 phongNormal = normalize( worldSpaceNormal );
		float3 lightDir = normalize( g_LightDir ).xyz;
		float3 halfVector = normalize( normalize( g_EyePos - i.worldPos_projPosZ.xyz ) + lightDir );
		float nDotH = saturate( abs( dot( phongNormal, halfVector ) ) );
		float nDotL = saturate( dot( phongNormal, lightDir ) );

		float3 phong = PhongTerm( phongBase, nDotH, g_Phong_Exp_and_BaseTint.xy, g_PhongMask_Contrast_and_Brightness.xy, g_PhongAmount.rgb );
		float diffuseScale = g_PhongAmount.w;
		if( bBaseTexture2 )
		{
			float3 phong2 = PhongTerm( baseColor2.rgb, nDotH, g_Phong_Exp_and_BaseTint.zw, g_PhongMask_Contrast_and_Brightness.zw, g_PhongAmount2.rgb );
			phong = lerp( phong, phong2, blendfactor );
			diffuseScale = lerp( g_PhongAmount.w, g_PhongAmount2.w, blendfactor );
		}
		phong *= specularFactor * sqrt( nDotL ) * diffuseLighting * saturate( ( diffuseLighting - g_envMapParams.z ) * g_envMapParams.w );
		diffuseComponent = diffuseComponent * diffuseScale + phong;
	}

	HALF3 specularLighting = HALF3( 0.0f, 0.0f, 0.0f );
	if( CUBEMAP && bCubemap )
	{
		float3 worldVertToEyeVector = g_EyePos - i.worldPos_projPosZ.xyz;
		float3 reflectVect = CalcReflectionVectorUnnormalized( worldSpaceNormal, worldVertToEyeVector );

		// Calc Fresnel factor
		float3 eyeVect = normalize(worldVertToEyeVector);
		HALF fresnel = 1.0 - dot( worldSpaceNormal, eyeVect );
		fresnel = dx_pow5( fresnel );
		fresnel = fresnel * g_OneMinusFresnelReflection + g_FresnelReflection;

		specularLighting = ENV_MAP_SCALE * texCUBE( EnvmapSampler, reflectVect ).xyz;
		specularLighting *= specularFactor;
		if ( CUBEMAP == 2 )
		{
			float3 envmapLightScale = saturate( ( diffuseLighting - g_envMapParams.z ) * g_envMapParams.w );
			specularLighting = lerp( specularLighting, specularLighting * envmapLightScale, g_envMapParams.y );
		}

		specularLighting *= g_EnvmapTint.xyz;
		if ( FANCY_BLENDING == 0 )
		{
			HALF3 specularLightingSquared = specularLighting * specularLighting;
			specularLighting = lerp( specularLighting, specularLightingSquared, g_EnvmapContrast );
			HALF3 greyScale = dot( specularLighting, HALF3( 0.299f, 0.587f, 0.114f ) );
			specularLighting = lerp( greyScale, specularLighting, g_EnvmapSaturation );
		}
		specularLighting *= fresnel;
	}

	HALF3 result = diffuseComponent + specularLighting;
	if ( GMX_GLOW != 0 && SEAMLESS == 0 )
		result += GmxGlowAt( i.baseTexCoord.xy, i.vertexColor.a, g_EyePos - i.worldPos_projPosZ.xyz );

#if LIGHTING_PREVIEW
	worldSpaceNormal = TangentToWorld( i, vNormal.xyz );
#	if LIGHTING_PREVIEW == 1
	float dotprod = 0.7+0.25 * dot( worldSpaceNormal, normalize( float3( 1, 2, -.5 ) ) );
	return dx9_output( FinalOutput( HALF4( dotprod*albedo.xyz, alpha ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
#	else
	LPREVIEW_PS_OUT ret;
	ret.color = float4( albedo.xyz,alpha );
	ret.normal = float4( worldSpaceNormal,alpha );
	ret.position = float4( i.worldPos_projPosZ.xyz, alpha );
	ret.flags = float4( 1, 1, 1, alpha );

	return dx9_output( FinalOutput( ret, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
#	endif
#else // == end LIGHTING_PREVIEW ==

	bool bWriteDepthToAlpha = false;

	// ps_2_b and beyond
#ifndef SHADER_MODEL_PS_2_0
	bWriteDepthToAlpha = ( WRITE_DEPTH_TO_DESTALPHA != 0 ) && ( WRITEWATERFOGTODESTALPHA == 0 );
#endif

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );

	if ( WRITEWATERFOGTODESTALPHA && (PIXELFOGTYPE == PIXEL_FOG_TYPE_HEIGHT) )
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
