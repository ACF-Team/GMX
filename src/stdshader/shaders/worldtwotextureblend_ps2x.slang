// STATIC: "CONVERT_TO_SRGB"				"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"				"0..0"	[= 0] [XBOX]
// STATIC: "DETAILTEXTURE"					"0..1"
// STATIC: "BUMPMAP"						"0..1"
// STATIC: "VERTEXCOLOR"					"0..1"
// STATIC: "SELFILLUM"						"0..1"
// STATIC: "DIFFUSEBUMPMAP"					"0..1"
// STATIC: "DETAIL_ALPHA_MASK_BASE_TEXTURE"	"0..1"
// STATIC: "FLASHLIGHT"						"0..1"
// STATIC: "SEAMLESS"						"0..1"
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"		"0..2"	[ps20b] [PC]
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"		"0..0"	[ps20b] [XBOX]

// DYNAMIC: "WRITEWATERFOGTODESTALPHA"		"0..1"
// DYNAMIC: "PIXELFOGTYPE"					"0..1"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"		"0..1" [ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"		"0..0" [ps20b] [XBOX]
// DYNAMIC: "FLASHLIGHTSHADOWS"				"0..1" [ps20b]

//	SKIP: $DETAILTEXTURE && ( $BUMPMAP && !$DETAIL_ALPHA_MASK_BASE_TEXTURE )
//  SKIP: !$BUMPMAP && $DIFFUSEBUMPMAP
//	SKIP: $VERTEXCOLOR && $BUMPMAP
//  SKIP: FLASHLIGHT && $SELFILLUM
//  SKIP: FLASHLIGHT && $DETAIL_ALPHA_MASK_BASE_TEXTURE
//  SKIP: FLASHLIGHT && ($BUMPMAP || $DIFFUSEBUMPMAP)

// We don't care about flashlight depth unless the flashlight is on
// SKIP: ( $FLASHLIGHT == 0 ) && ( $FLASHLIGHTSHADOWS == 1 )	[ps20b]

// TARGETS: ps20 ps20b

// ps20 has no WRITE_DEPTH_TO_DESTALPHA, FLASHLIGHTSHADOWS or FLASHLIGHTDEPTHFILTERMODE combo,
// the generator defines them as 0 there

#define HDRTYPE HDR_TYPE_NONE
#include "common_flashlight_fxc.slang"
#include "common_ps_fxc.slang"
#include "gmx_sun.slang"
#include "gmx_lamps.slang"

#define g_SelfIllumTint						c[7]
static const HALF g_OverbrightFactor = 2.0f;

#define g_EyePos							c[10].xyz
#define g_FogParams							c[11]

#define g_FlashlightPos						c[15].xyz
// flashlightfixme: Move this math into the vertex shader.
#define g_FlashlightWorldToTexture			Dx9Matrix4x4( 16 )

#define g_FlashlightAttenuationFactors		c[20]

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D LightmapSampler;
DX9_SAMPLER( 2 ) Sampler2D FlashlightSampler;		// the flashlight's shadow depth sampler too
DX9_SAMPLER( 3 ) Sampler2D DetailSampler;
DX9_SAMPLER( 4 ) Sampler2D BumpmapSampler;
DX9_SAMPLER( 6 ) Sampler2D NormalizeSampler;		// only goes to DoFlashlight's random rotation sampler

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;
	float4 detailOrBumpTexCoord		: TEXCOORD1;	
	centroid float4 lightmapTexCoord1And2	: TEXCOORD2;	// CENTROID: TEXCOORD2	
	centroid float4 lightmapTexCoord3		: TEXCOORD3;	// CENTROID: TEXCOORD3
	float4 worldPos_projPosZ		: TEXCOORD4;
	// the HALF3x3, a row each
	float4 tangentSpaceTranspose0	: TEXCOORD5;
	float4 tangentSpaceTranspose1	: TEXCOORD6;
	float4 tangentSpaceTranspose2	: TEXCOORD7;
	float4 vertexColor				: COLOR;
};


float4 main( PS_INPUT i ) : SV_Target
{
	bool bDetailTexture = DETAILTEXTURE ? true : false;
	bool bBumpmap = BUMPMAP ? true : false;
	bool bDiffuseBumpmap = DIFFUSEBUMPMAP ? true : false;
	bool bVertexColor = VERTEXCOLOR ? true : false;
	bool bSelfIllum = SELFILLUM ? true : false;
	bool bDetailAlphaMaskBaseTexture = DETAIL_ALPHA_MASK_BASE_TEXTURE ? true : false;
	bool bFlashlight = FLASHLIGHT ? true : false;

	HALF3 lightmapColor1 = HALF3( 1.0f, 1.0f, 1.0f );
	HALF3 lightmapColor2 = HALF3( 1.0f, 1.0f, 1.0f );
	HALF3 lightmapColor3 = HALF3( 1.0f, 1.0f, 1.0f );
	if( bBumpmap && bDiffuseBumpmap )
	{
		HALF2 bumpCoord1;
		HALF2 bumpCoord2;
		HALF2 bumpCoord3;
		ComputeBumpedLightmapCoordinates( i.lightmapTexCoord1And2, i.lightmapTexCoord3.xy,
			bumpCoord1, bumpCoord2, bumpCoord3 );
		
		HALF4 lightmapSample1 = tex2D( LightmapSampler, bumpCoord1 );
		lightmapColor1 = lightmapSample1.rgb;
		lightmapColor2 = tex2D( LightmapSampler, bumpCoord2 ).xyz;
		lightmapColor3 = tex2D( LightmapSampler, bumpCoord3 ).xyz;
	}
	else
	{
		if( !bFlashlight )
		{
			HALF2 bumpCoord1 = ComputeLightmapCoordinates( i.lightmapTexCoord1And2, i.lightmapTexCoord3.xy );
			HALF4 lightmapSample1 = tex2D( LightmapSampler, bumpCoord1 );
			lightmapColor1 = lightmapSample1.rgb;
		}
	}

	HALF4 detailColor = HALF4( 1.0f, 1.0f, 1.0f, 1.0f );
	if( bDetailTexture )
	{
		detailColor = tex2D( DetailSampler, i.detailOrBumpTexCoord.xy );
	}

	HALF4 baseColor = HALF4( 1.0f, 1.0f, 1.0f, 1.0f );
	baseColor = tex2D( BaseTextureSampler, i.baseTexCoord.xy );
	if ( bDetailAlphaMaskBaseTexture )
	{
		// This is what WorldTwoTextureBlend_DX6 does.
		baseColor.rgb = saturate( saturate( baseColor * 2 ) * detailColor.a + (1 - detailColor.a) ).rgb;
		baseColor.rgb *= detailColor.rgb;
	}
	else
	{
		baseColor.rgb = lerp( baseColor, detailColor, detailColor.a ).rgb;
	}
	
	HALF3 normal = HALF3( 0.0f, 0.0f, 1.0f );
	if( bBumpmap )
	{
		HALF3 normalTexel;
		normalTexel = tex2D( BumpmapSampler, i.detailOrBumpTexCoord.xy ).xyz;
		normal = 2.0 * normalTexel - 1.0;
	}

	HALF3 albedo = HALF3( 1.0f, 1.0f, 1.0f );
	HALF alpha = 1.0f;
	albedo *= baseColor.xyz;
	if( !bSelfIllum )
	{
		alpha *= baseColor.a;
	}

	// The vertex color contains the modulation color + vertex color combined
	albedo *= i.vertexColor.xyz;
	alpha *= i.vertexColor.a; // not sure about this one

	HALF3 diffuseLighting;
	if( bFlashlight )
	{
		float3 worldSpaceNormal;
		// Make the unbumped version not so fucking stupid and not need tangentSpaceTranspose you knob.
		// mul( normal, i.tangentSpaceTranspose )
		worldSpaceNormal = i.tangentSpaceTranspose0.xyz * normal.x + i.tangentSpaceTranspose1.xyz * normal.y + i.tangentSpaceTranspose2.xyz * normal.z;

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

		diffuseLighting = DoFlashlight( g_FlashlightPos, i.worldPos_projPosZ.xyz, flashlightSpacePosition,
			worldSpaceNormal, g_FlashlightAttenuationFactors.xyz, 
			g_FlashlightAttenuationFactors.w, FlashlightSampler, FlashlightSampler, NormalizeSampler,
			nShadowSampleLevel,	bDoShadows, false, float2(0, 0), false );
	}
	else
	{
		if( bBumpmap && bDiffuseBumpmap )
		{
			float dot1 = saturate( dot( normal, bumpBasis[0] ) );
			float dot2 = saturate( dot( normal, bumpBasis[1] ) );
			float dot3 = saturate( dot( normal, bumpBasis[2] ) );

			float sum = dot1 + dot2 + dot3;
			diffuseLighting = dot1 * lightmapColor1 +
							  dot2 * lightmapColor2 +
							  dot3 * lightmapColor3;
			// a normal facing away from all three makes this 0 / 0, d3d9's multiply makes it 0
			diffuseLighting *= sum != 0 ? 1.0f / sum : 0.0f;
		}
		else
		{
			diffuseLighting = lightmapColor1;
		}

		float3 worldSpaceNormal = i.tangentSpaceTranspose0.xyz * normal.x + i.tangentSpaceTranspose1.xyz * normal.y + i.tangentSpaceTranspose2.xyz * normal.z;
		if ( gmx_sky.w > 0.5 )
			diffuseLighting = GmxSkyLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, g_EyePos ) * gmx_sunColour.w;
		diffuseLighting += GmxSunLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, g_EyePos ) * gmx_sunColour.w;
		if ( GMX_LAMPS != 0 )
			diffuseLighting += GmxLampLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, i.worldPos_projPosZ.w, i.fragCoord.xy ) * gmx_sunColour.w;

		// Only scale here since the flashlight will already be scaled properly
		diffuseLighting *= g_OverbrightFactor;
	}

	HALF3 diffuseComponent = albedo * diffuseLighting;

	if( bSelfIllum )
	{
		HALF3 selfIllumComponent = g_SelfIllumTint.xyz * albedo;
		diffuseComponent = lerp( diffuseComponent, selfIllumComponent, baseColor.a );
	}

	HALF3 specularLighting = HALF3( 0.0f, 0.0f, 0.0f );
	HALF3 result = diffuseComponent + specularLighting;

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );

	if ( WRITEWATERFOGTODESTALPHA && (PIXELFOGTYPE == PIXEL_FOG_TYPE_HEIGHT) )
		alpha = fogFactor;

	return dx9_output( FinalOutput( float4( result, alpha ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR, (WRITE_DEPTH_TO_DESTALPHA != 0), i.worldPos_projPosZ.w ), i.fragCoord, i.fog );
}
