// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]
// STATIC: "BASETEXTURE"				"0..1"
// STATIC: "REFLECT"					"0..1"
// STATIC: "REFRACT"					"0..1"
// STATIC: "ENVMAPMASK"					"0..1"

// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]

// TARGETS: ps20 ps20b

// ps20 has no WRITE_DEPTH_TO_DESTALPHA combo, the generator defines it as 0 there

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D RefractSampler;
DX9_SAMPLER( 1 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 2 ) Sampler2D ReflectSampler;
DX9_SAMPLER( 3 ) Sampler2D LightmapSampler;
DX9_SAMPLER( 6 ) Sampler2D EnvMapMaskSampler;
DX9_SAMPLER( 4 ) Sampler2D NormalSampler;

#define vRefractTint			c[1]
#define g_FresnelConstants		c[3]
#define vReflectTint			c[4]
#define g_ReflectRefractScale	c[5] // xy - reflect scale, zw - refract scale

#define g_PixelFogParams		c[8]


static const bool g_bReflect = REFLECT ? true : false;
static const bool g_bRefract = REFRACT ? true : false;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 vBumpTexCoordXY_vTexCoordXY : TEXCOORD0;
	float4 vTangentEyeVect			: TEXCOORD1;
	float4 vReflectXY_vRefractYX	: TEXCOORD2;
	float4 W						: TEXCOORD3;
	float4 vProjPos					: TEXCOORD4;
	float4 screenCoord				: TEXCOORD5;
	// BASETEXTURE
// CENTROID: TEXCOORD6
	centroid float4 lightmapTexCoord1And2	: TEXCOORD6;
// CENTROID: TEXCOORD7
	centroid float4 lightmapTexCoord3		: TEXCOORD7;

	float4 fogFactorW				: COLOR1;
};

float4 main( PS_INPUT i ) : SV_Target
{
	// Load normal and expand range
	HALF4 vNormalSample = tex2D( NormalSampler, i.vBumpTexCoordXY_vTexCoordXY.xy );
	// fxc normalizes all four and then truncates
	HALF3 vNormal = normalize( vNormalSample * 2.0 - 1.0 ).xyz;

	// Perform division by W only once
	float ooW = 1.0f / i.W.x;

	float2 unwarpedRefractTexCoord = i.vReflectXY_vRefractYX.wz * ooW;

	float4 reflectRefractScale = g_ReflectRefractScale;

	// Compute coordinates for sampling Reflection
	float2 vReflectTexCoord;
	float2 vRefractTexCoord;

	// vectorize the dependent UV calculations (reflect = .xy, refract = .wz)
	float4 vN;
	vN.xy = vNormal.xy;
	vN.w = vNormal.x;
	vN.z = vNormal.y;
	float4 vDependentTexCoords = vN * vNormalSample.a * reflectRefractScale;

	vDependentTexCoords += ( i.vReflectXY_vRefractYX * ooW );
	vReflectTexCoord = vDependentTexCoords.xy;
	vRefractTexCoord = vDependentTexCoords.wz;

	// Sample reflection and refraction
	HALF4 vReflectColor = tex2D( ReflectSampler, vReflectTexCoord );
	HALF4 vRefractColor = tex2D( RefractSampler, vRefractTexCoord );
	vReflectColor *= vReflectTint;
	vRefractColor *= vRefractTint;
	
	float3 vEyeVect;
	vEyeVect = normalize( i.vTangentEyeVect.xyz );

	// Fresnel term
	HALF fNdotV = saturate( dot( vEyeVect, vNormal ) );
	HALF fFresnelScalar = g_FresnelConstants.x * pow( 1.0 - fNdotV, g_FresnelConstants.y ) + g_FresnelConstants.z;
	HALF4 fFresnel = HALF4( fFresnelScalar, fFresnelScalar, fFresnelScalar, fFresnelScalar ); 

	float4 baseSample = 0;
	HALF3 diffuseComponent = 0;
	if ( BASETEXTURE )
	{
		baseSample = tex2D( BaseTextureSampler, i.vBumpTexCoordXY_vTexCoordXY.zw );
		HALF2 bumpCoord1;
		HALF2 bumpCoord2;
		HALF2 bumpCoord3;
		ComputeBumpedLightmapCoordinates( i.lightmapTexCoord1And2, i.lightmapTexCoord3.xy,
			bumpCoord1, bumpCoord2, bumpCoord3 );
		
		HALF4 lightmapSample1 = tex2D( LightmapSampler, bumpCoord1 );
		HALF3 lightmapColor1 = lightmapSample1.rgb;
		HALF3 lightmapColor2 = tex2D( LightmapSampler, bumpCoord2 ).xyz;
		HALF3 lightmapColor3 = tex2D( LightmapSampler, bumpCoord3 ).xyz;

		float3 dp;
		dp.x = saturate( dot( vNormal, bumpBasis[0] ) );
		dp.y = saturate( dot( vNormal, bumpBasis[1] ) );
		dp.z = saturate( dot( vNormal, bumpBasis[2] ) );
		dp *= dp;
		
		float3 diffuseLighting = dp.x * lightmapColor1 +
							dp.y * lightmapColor2 +
							dp.z * lightmapColor3;
		float sum = dot( dp, float3( 1.0f, 1.0f, 1.0f ) );
		// a normal facing away from all three makes this 0 / 0, d3d9's multiply makes it 0
		diffuseLighting *= sum != 0 ? LIGHT_MAP_SCALE / sum : 0.0f;
		diffuseComponent = baseSample.rgb * diffuseLighting;
	}

	float4 flMask;
	if ( ENVMAPMASK )
		flMask = tex2D( EnvMapMaskSampler, i.vBumpTexCoordXY_vTexCoordXY.zw );
	else
		flMask = float4( 1.0f, 1.0f, 1.0f, 1.0f );
	
	// NOTE: the BASETEXTURE path hasn't been tested (or really written for that matter, just copied from water)
	// What I think should happen is that the alpha of base texture should be its 'translucency'
	// which should indicate how much refraction to use.
	// We should add an envmapmask to deal with how much reflection to use
	// along with all the focus, etc. features
	float4 result;
	float flAlpha = 1.0f;
	if( g_bReflect && g_bRefract )
	{
		result = lerp( vRefractColor, vReflectColor, fFresnel ) * flMask;
		if ( BASETEXTURE )
		{
			result += float4( diffuseComponent, 1.0f );
			flAlpha = baseSample.a;
		}
	}
	else if( g_bReflect )
	{
		if ( BASETEXTURE )
		{
			result = float4( diffuseComponent, 1.0f ) + vReflectColor * flMask;
			flAlpha = baseSample.a;
		}
		else
		{
			result = vReflectColor;
		}
	}
	else if( g_bRefract )
	{
		if ( BASETEXTURE )
		{
			result = float4( diffuseComponent, 1.0f ) + vRefractColor * flMask;
			flAlpha = baseSample.a;
		}
		else
		{
			result = vRefractColor;
		}
	}
	else
	{
		if ( BASETEXTURE )
		{
			result = float4( diffuseComponent, 1.0f );
			flAlpha = baseSample.a;
		}
		else
		{
			result = float4( 0.0f, 0.0f, 0.0f, 0.0f );
		}
	}
	
		
	float fogFactor;
	if ( PIXELFOGTYPE == PIXEL_FOG_TYPE_RANGE )
		fogFactor = CalcRangeFog( i.vProjPos.z, g_PixelFogParams.x, g_PixelFogParams.z, g_PixelFogParams.w );
	else
		fogFactor = 0;
	
	return dx9_output( FinalOutput( float4( result.rgb, flAlpha ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_NONE, (WRITE_DEPTH_TO_DESTALPHA != 0), i.vProjPos.z ), i.fragCoord, i.fog );
}
