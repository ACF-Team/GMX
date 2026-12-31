// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b] [= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]
// STATIC: "BASETEXTURE"				"0..1"
// STATIC: "MULTITEXTURE"				"0..1"
// STATIC: "REFLECT"					"0..1"
// STATIC: "REFRACT"					"0..1"
// STATIC: "ABOVEWATER"					"0..1"
// STATIC: "FLOWMAP"					"0..1"	[ps20b]
// STATIC: "FLOW_DEBUG"					"0..2"
// STATIC: "FLASHLIGHT"					"0..1"	[ps20b]
// STATIC: "LIGHTMAPWATERFOG"			"0..1"	[ps20b]
// STATIC: "BLURRY_REFRACT"				"0..1"	[ps20b]

// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]

// SKIP: $MULTITEXTURE && $BASETEXTURE
// SKIP: $FLOW_DEBUG	[ps20]
// SKIP: $FLOWMAP && $MULTITEXTURE	[ps20b]
// SKIP: $LIGHTMAPWATERFOG && ( ( $BASETEXTURE && !$FLOWMAP ) || $MULTITEXTURE )	[ps20b]
// SKIP: $FLOW_DEBUG && !$FLOWMAP	[ps20b]
// SKIP: $FLOW_DEBUG && ( $BASETEXTURE || $REFLECT || $REFRACT || $ABOVEWATER || $LIGHTMAPWATERFOG || $BLURRY_REFRACT )	[ps20b]
// SKIP: $BLURRY_REFRACT && $FLOWMAP	[ps20b]

// GMod's vcs has no flashlight combo at all
// SKIP: $FLASHLIGHT	[ps20b]

// missing from GMod's vcs too, probably combos that failed to compile for them
// SKIP: $BASETEXTURE && $ABOVEWATER && !$REFRACT
// SKIP: $BASETEXTURE && $REFRACT && !$ABOVEWATER	[ps20]
// SKIP: $BASETEXTURE && $REFRACT && !$ABOVEWATER && !$FLOWMAP && !( $REFLECT && $BLURRY_REFRACT )	[ps20b]
// SKIP: $BASETEXTURE && $REFRACT && $BLURRY_REFRACT && !$REFLECT	[ps20b]
// SKIP: $LIGHTMAPWATERFOG && $REFRACT && !$ABOVEWATER && !( $BASETEXTURE && $REFLECT && $FLOWMAP )	[ps20b]

// s2 is a cubemap without REFLECT
// VARIANT: "REFLECT"
// TARGETS: ps20 ps20b

// No source matches GMod's water. This is 2013's water_ps2x.fxc + water_ps2x_helper.h with what their
// compiled shader does on top: Alien Swarm's vs layout, flowmap and lightmapped fog, an envmap when
// there's no REFLECT, and $reflecttint's alpha as the output alpha.

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D RefractSampler;
DX9_SAMPLER( 1 ) Sampler2D BaseTextureSampler;
#if REFLECT
DX9_SAMPLER( 2 ) Sampler2D ReflectSampler;
#else
DX9_SAMPLER( 2 ) SamplerCube EnvSampler;
#endif
DX9_SAMPLER( 3 ) Sampler2D LightmapSampler;
DX9_SAMPLER( 4 ) Sampler2D NormalSampler;
DX9_SAMPLER( 5 ) Sampler2D FlowmapSampler;
DX9_SAMPLER( 6 ) Sampler2D FlowNoiseSampler;

#define vRefractTint			c[1]
#define vReflectTint			c[4]
#define g_ReflectRefractScale	c[5] // xy - reflect scale, zw - refract scale
#define g_WaterFogColor			c[6]
#define g_WaterFogParams		c[7]
#define g_PixelFogParams		c[8]
#define g_EyePos				c[9]
#define g_flTime				g_EyePos.w

#define g_WaterFogStart			g_WaterFogParams.x
#define g_WaterFogEndMinusStart	g_WaterFogParams.y
#define g_Reflect_OverBright	g_WaterFogParams.z

#define g_vFlowParams1			c[13]
#define g_flWorldUvScale  ( g_vFlowParams1.x )
#define g_flNormalUvScale ( g_vFlowParams1.y )
#define g_flBumpStrength  ( g_vFlowParams1.z )
#define g_flParallax      ( g_vFlowParams1.w ) // was the time scale in swarm

#define g_vFlowParams2			c[14]
#define g_flFlowTimeIntervalInSeconds ( g_vFlowParams2.x )
#define g_flFlowUvScrollDistance      ( g_vFlowParams2.y )
#define g_flNoiseScale                ( g_vFlowParams2.z )

#define g_vColorFlowParams1		c[26]
#define g_flColorFlowUvScale				( g_vColorFlowParams1.x )
#define g_flColorFlowTimeIntervalInSeconds	( g_vColorFlowParams1.y )
#define g_flColorFlowUvScrollDistance		( g_vColorFlowParams1.z )
#define g_flColorFlowLerpExp				( g_vColorFlowParams1.w )

#include "gmx_sun.slang"

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 vBumpTexCoord			: TEXCOORD0;
	float4 vPositionToCameraRayWs	: TEXCOORD1;
	float4 vReflectXY_vRefractYX	: TEXCOORD2;
	float4 vProjPos					: TEXCOORD3;
	float4 worldPos					: TEXCOORD4;
	// vExtraBumpTexCoord with MULTITEXTURE, lightmapTexCoord1And2 with BASETEXTURE
	float4 vExtraBumpTexCoord		: TEXCOORD5;
	float4 lightmapTexCoord3		: TEXCOORD6;
// CENTROID: TEXCOORD7
	centroid float4 lightmapTexCoord	: TEXCOORD7;
};

#define lightmapTexCoord1And2 vExtraBumpTexCoord

float4 main( PS_INPUT i ) : SV_Target
{
	// GMod's vcs aliases these combos to the same static without the feature
	bool bBaseTexture = BASETEXTURE && !( REFRACT && !FLOWMAP && ( ( !ABOVEWATER && !( REFLECT && BLURRY_REFRACT ) ) || ( BLURRY_REFRACT && !REFLECT ) ) );
	bool bAboveWater = ABOVEWATER && !( BASETEXTURE && !REFRACT );
	bool bLightmapWaterFog = LIGHTMAPWATERFOG && !( REFRACT && !ABOVEWATER && !( BASETEXTURE && REFLECT && FLOWMAP ) );

	bool bReflect = REFLECT ? true : false;
	bool bRefract = REFRACT ? true : false;

	float4 vNormal;
	float4 vFlowColor = float4( 0.0f, 0.0f, 0.0f, 0.0f );
	float3 vEyeVect = normalize( i.vPositionToCameraRayWs.xyz );

	if ( FLOWMAP )
	{
		float2 vWorldPos = float2( i.worldPos.x, -i.worldPos.y );

		// Input uv
		float2 vWorldUv = i.vBumpTexCoord.xy * g_flWorldUvScale;
		float2 vUv1 = vWorldPos * g_flNormalUvScale;
		float2 vUv2 = vUv1.xy;

		// Noise texture is used to offset the time interval different spatially so we don't see pulsing
		float flNoise = tex2D( FlowNoiseSampler, vWorldPos * g_flNoiseScale ).g;

		// Flow texel has a 2D flow vector in the rg channels of the texture
		float4 vFlowTexel = tex2D( FlowmapSampler, vWorldUv.xy );
		if ( FLOW_DEBUG == 1 ) // Flow vectors
		{
			return dx9_output( FinalOutput( float4( pow( vFlowTexel.rgb, 2.2f ), 1.0f ), 0, PIXELFOGTYPE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
		}
		else if ( FLOW_DEBUG == 2 ) // Noise
		{
			return dx9_output( FinalOutput( float4( pow( flNoise, 2.2f ).xxx, 1.0f ), 0, PIXELFOGTYPE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
		}

		// Unpack world flow vector from texture
		float2 vFlowVectorTs = ( vFlowTexel.rg * 2.0f ) - 1.0f;

		float flTimeInIntervals = ( g_flTime / ( g_flFlowTimeIntervalInSeconds * 2.0f ) ) + flNoise;
		float flScrollTime1 = frac( flTimeInIntervals );
		float flScrollTime2 = frac( flTimeInIntervals + 0.5f ); // Half an interval off from texture 1

		// Every interval has a unique offset so we don't see the same bump texels repeating continuously
		float flOffset1 = floor( flTimeInIntervals ) * 0.311f;
		float flOffset2 = floor( flTimeInIntervals + 0.5f ) * 0.311f + 0.5f; // The +0.5 is to match the phase offset

		// Final flow uv is originalUv + interval offset + ( flowvector * scroll
		float2 vFlowUv1 = vUv1.xy + flOffset1 + ( flScrollTime1 * ( g_flFlowUvScrollDistance * vFlowVectorTs.xy ) );
		float2 vFlowUv2 = vUv2.xy + flOffset2 + ( flScrollTime2 * ( g_flFlowUvScrollDistance * vFlowVectorTs.xy ) );

		// Lerp values to blend between the two layers of bump
		float flWeight2 = abs( ( 2.0f * frac( flTimeInIntervals ) ) - 1.0f );

		float4 vNormalTexel1 = tex2D( NormalSampler, vFlowUv1.xy );
		float4 vNormalTexel2 = tex2D( NormalSampler, vFlowUv2.xy );

		// Combine both layers
		float4 vNormalTexel = lerp( vNormalTexel1, vNormalTexel2, flWeight2 );
		vNormal.xy = ( vNormalTexel.xy * 2.0 ) - 1.0;

		// Change bump strength based on the length of the flow vector
		vNormal.xy *= ( ( vFlowVectorTs.x * vFlowVectorTs.x + vFlowVectorTs.y * vFlowVectorTs.y ) + 0.1f ) * g_flBumpStrength;

		// Generate normal from 2D scaled normal
		vNormal.z = sqrt( saturate( 1.0 - dot( vNormal.xy, vNormal.xy ) ) );
		vNormal.a = 1.0f;

		// Specifying a base texture with flow gives us a sludge layer
		if ( bBaseTexture )
		{
			// parallax by the normal map's alpha
			float2 vColorUv = vWorldPos * g_flColorFlowUvScale + ( vEyeVect.xy - vNormal.xy ) * ( vNormalTexel.a * g_flParallax );

			float flColorTimeInIntervals = ( g_flTime / ( g_flColorFlowTimeIntervalInSeconds * 2.0f ) ) + flNoise;
			float flColorScrollTime1 = frac( flColorTimeInIntervals ) - 0.5;
			float flColorScrollTime2 = frac( flColorTimeInIntervals + 0.5f ) - 0.5; // Half an interval off from texture 1

			float flColorOffset1 = floor( flColorTimeInIntervals ) * 0.311f;
			float flColorOffset2 = floor( flColorTimeInIntervals + 0.5f ) * 0.311f + 0.5f; // The +0.5 is to match the phase offset

			float2 vColorFlowUv1 = vColorUv.xy + flColorOffset1 + ( flColorScrollTime1 * ( g_flColorFlowUvScrollDistance * vFlowVectorTs.xy ) );
			float2 vColorFlowUv2 = vColorUv.xy + flColorOffset2 + ( flColorScrollTime2 * ( g_flColorFlowUvScrollDistance * vFlowVectorTs.xy ) );

			float flColorWeight1 = pow( abs( ( 2.0f * frac( flColorTimeInIntervals + 0.5f ) ) - 1.0f ), g_flColorFlowLerpExp );
			float flColorWeight2 = pow( abs( ( 2.0f * frac( flColorTimeInIntervals ) ) - 1.0f ), g_flColorFlowLerpExp );

			float4 vColorTexel1 = tex2D( BaseTextureSampler, vColorFlowUv1.xy );
			float4 vColorTexel2 = tex2D( BaseTextureSampler, vColorFlowUv2.xy );
			vFlowColor.rgba = vColorTexel1.rgba * flColorWeight1;
			vFlowColor.rgba += vColorTexel2.rgba * flColorWeight2;
			vFlowColor.rgba *= vFlowTexel.a;
		}
	}
	else if ( MULTITEXTURE )
	{
		vNormal  = tex2D( NormalSampler, i.vBumpTexCoord.xy );
		float4 vNormal1 = tex2D( NormalSampler, i.vExtraBumpTexCoord.xy );
		float4 vNormal2 = tex2D( NormalSampler, i.vExtraBumpTexCoord.zw );
		vNormal = 0.33 * ( vNormal + vNormal1 + vNormal2 );
		vNormal.xyz = 2.0 * vNormal.xyz - 1.0;
	}
	else
	{
		vNormal = DecompressNormal( NormalSampler, i.vBumpTexCoord.xy, NORM_DECODE_NONE );
	}

	// Perform division by W only once
	float ooW = 1.0f / i.vProjPos.w;

	float2 unwarpedRefractTexCoord = i.vReflectXY_vRefractYX.wz * ooW;

	float waterFogDepthValue;
	if ( bAboveWater )
	{
		waterFogDepthValue = tex2D( RefractSampler, unwarpedRefractTexCoord ).a;
	}
	else
	{
		// We don't actually have valid depth values in alpha when we are underwater looking out, so
		// just set to farthest value.
		waterFogDepthValue = 1.0f;
	}
	float4 reflectRefractScale = g_ReflectRefractScale;
	if ( !bBaseTexture && BLURRY_REFRACT == 0 )
		reflectRefractScale *= waterFogDepthValue;

	// Compute coordinates for sampling Reflection
	float2 vReflectTexCoord;
	float2 vRefractTexCoord;

	// vectorize the dependent UV calculations (reflect = .xy, refract = .wz)
	float4 vN;
	vN.xy = vNormal.xy;
	vN.w = vNormal.x;
	vN.z = vNormal.y;
	float4 vDependentTexCoords = vN * vNormal.a * reflectRefractScale;

	vDependentTexCoords += ( i.vReflectXY_vRefractYX * ooW );
	vReflectTexCoord = vDependentTexCoords.xy;
	vRefractTexCoord = vDependentTexCoords.wz;

#if REFLECT
	HALF4 vReflectColor = tex2D( ReflectSampler, vReflectTexCoord );
#else
	HALF4 vReflectColor = ENV_MAP_SCALE * texCUBE( EnvSampler, CalcReflectionVectorUnnormalized( vNormal.xyz, vEyeVect ) );
#endif

	HALF4 vRefractColor;
	if ( BLURRY_REFRACT )
	{
		// Sample reflection and refraction
		float2 ddx1=float2(0.005,0);
		float2 ddy1=float2(0,0.005);
		vRefractColor=float4(0,0,0,0);

		// NOTE: Generated by genwaterloop.pl in the stdshaders directory.
		// Need to unroll for 360 to avoid shader compilation problems.
		// Modified genwaterloop.pl and regenerate if you need different params
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -2 * ddx1 + -2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -2 * ddx1 + -1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -2 * ddx1 + 0 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -2 * ddx1 + 1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -2 * ddx1 + 2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -1 * ddx1 + -2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -1 * ddx1 + -1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -1 * ddx1 + 0 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -1 * ddx1 + 1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + -1 * ddx1 + 2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 0 * ddx1 + -2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 0 * ddx1 + -1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 0 * ddx1 + 0 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 0 * ddx1 + 1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 0 * ddx1 + 2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 1 * ddx1 + -2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 1 * ddx1 + -1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 1 * ddx1 + 0 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 1 * ddx1 + 1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 1 * ddx1 + 2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 2 * ddx1 + -2 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 2 * ddx1 + -1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 2 * ddx1 + 0 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 2 * ddx1 + 1 * ddy1 );
		vRefractColor += tex2D( RefractSampler, vRefractTexCoord + 2 * ddx1 + 2 * ddy1 );
		float sumweights = 25;
		// NOTE: end of generated code.

		vRefractColor *= (1.0/sumweights);
		vReflectColor *= g_Reflect_OverBright;
		vReflectColor *= vReflectTint;
		vRefractColor *= vRefractTint;
		if ( bAboveWater )
		{
			// Don't mess with this in the underwater case since we don't really have
			// depth values there.
			// get the blurred depth value to be used for fog.
			waterFogDepthValue = vRefractColor.a;
		}
	}
	else
	{
		vReflectColor *= vReflectTint;
		vRefractColor = tex2D( RefractSampler, vRefractTexCoord );
		// get the depth value from the refracted sample to be used for fog.
		if ( bAboveWater )
		{
			// Don't mess with this in the underwater case since we don't really have
			// depth values there.
			waterFogDepthValue = tex2D( RefractSampler, vRefractTexCoord ).a;
		}
	}

	// from far off it mirrors the sky, nobody draws its reflection and refraction then
	float flFar = DX9_AIR != 0 && bAboveWater && ( bReflect || bRefract ) && dx9_airWorld[0].w != 0.0 ? GmxWaterFar( i.fragCoord ) : 0.0;
	if ( flFar > 0.0 )
	{
		waterFogDepthValue = lerp( waterFogDepthValue, 1.0, flFar );
		float3 mirrored = GmxAirMirrored( reflect( -GmxAirToEye( i.fragCoord ), normalize( vNormal.xyz ) ) );
		// integer HDR draws reflections at a quarter and has 4 times that in the tint
		mirrored *= LINEAR_LIGHT_SCALE * ( cLightScale.z > 1.0 ? 0.25 : 1.0 );
		vReflectColor.rgb = lerp( vReflectColor.rgb, GmxAirOver( mirrored * vReflectTint.rgb, i.fragCoord ), flFar );
	}

	// Fresnel term
	HALF fNdotV = saturate( dot( vEyeVect, vNormal.xyz ) );
	HALF fFresnel = dx_pow5( 1.0 - fNdotV );

	if ( !bBaseTexture )
	{
		// fFresnel == 1.0f means full reflection
		fFresnel *= saturate( ( waterFogDepthValue - 0.05f ) * 20.0f );
	}

	float4 vLightmappedWaterFogColor = g_WaterFogColor;
	if ( DX9_AIR != 0 )
		vLightmappedWaterFogColor.rgb *= GmxWaterLight();
	float3 vLightmapColor = float3( 1.0f, 1.0f, 1.0f );
	if ( bLightmapWaterFog )
	{
		float3 lightmapSample = tex2D( LightmapSampler, i.lightmapTexCoord.xy ).rgb;
		vLightmapColor = lightmapSample * LIGHT_MAP_SCALE * LINEAR_LIGHT_SCALE;
		vLightmappedWaterFogColor.xyz *= vLightmapColor.rgb;
	}

	// blend between refraction and fog color.
	if ( bAboveWater )
	{
		float4 vFogLight = vLightmappedWaterFogColor * LINEAR_LIGHT_SCALE;
		// what it reflects and refracts is hazed already
		if ( DX9_AIR != 0 && ( bReflect || bRefract ) )
			vFogLight.rgb = GmxAirOver( vFogLight.rgb, i.fragCoord );
		vRefractColor = lerp( vRefractColor, vFogLight, max( saturate( waterFogDepthValue - 0.05f ), flFar ) );
	}
	else
	{
		// at the end of the sea a pixel's middle can be over the horizon, where this is behind the eye
		float waterFogFactor = i.vProjPos.z > 0.0 ? saturate( ( i.vProjPos.z - g_WaterFogStart ) / g_WaterFogEndMinusStart ) : 1.0;
		vRefractColor = lerp( vRefractColor, vLightmappedWaterFogColor * LINEAR_LIGHT_SCALE, waterFogFactor );
	}

	float4 baseSample = 0;
	HALF3 diffuseComponent = 0;
	if ( bBaseTexture && !FLOWMAP )
	{
		baseSample = tex2D( BaseTextureSampler, i.vBumpTexCoord.xy );
		HALF2 bumpCoord1;
		HALF2 bumpCoord2;
		HALF2 bumpCoord3;
		ComputeBumpedLightmapCoordinates( i.lightmapTexCoord1And2, i.lightmapTexCoord3.xy,
			bumpCoord1, bumpCoord2, bumpCoord3 );

		HALF4 lightmapSample1 = tex2D( LightmapSampler, bumpCoord1 );
		HALF3 lightmapColor1 = lightmapSample1.rgb;
		HALF3 lightmapColor2 = tex2D( LightmapSampler, bumpCoord2 ).rgb;
		HALF3 lightmapColor3 = tex2D( LightmapSampler, bumpCoord3 ).rgb;

		float3 dp;
		dp.x = saturate( dot( vNormal.xyz, bumpBasis[0] ) );
		dp.y = saturate( dot( vNormal.xyz, bumpBasis[1] ) );
		dp.z = saturate( dot( vNormal.xyz, bumpBasis[2] ) );
		dp *= dp;

		float3 diffuseLighting = dp.x * lightmapColor1 +
			dp.y * lightmapColor2 +
			dp.z * lightmapColor3;
		float sum = dot( dp, float3( 1.0f, 1.0f, 1.0f ) );
		// a normal facing away from all three makes this 0 / 0, d3d9's multiply makes it 0
		diffuseLighting *= sum != 0 ? LIGHT_MAP_SCALE / sum : 0.0f;
		diffuseComponent = baseSample.rgb * diffuseLighting;
	}

	// The alpha of flow color represents translucency from 0.0-0.5. The range 0.5-1.0 allows pixels to float above the water
	bool bSludge = bBaseTexture && FLOWMAP;
	float3 vSludge = vFlowColor.rgb * vLightmapColor.rgb;
	float flSludgeAboveWater = smoothstep( 0.5f, 0.7f, vFlowColor.a );

	float4 result;
	if ( bReflect && bRefract )
	{
		if ( bSludge )
		{
			float3 vUnderWater = lerp( vRefractColor.rgb, vSludge.rgb, saturate( vFlowColor.a * 2.0f ) );
			result.rgb = lerp( vUnderWater.rgb, vReflectColor.rgb, saturate( fFresnel * ( 1.0f - flSludgeAboveWater ) ) );
		}
		else
		{
			result = lerp( vRefractColor, vReflectColor, fFresnel );
			// its normal is as good as the world's, on water that lies flat
			if ( DX9_AIR != 0 && bAboveWater && dx9_airWorld[0].w != 0.0 )
				result.rgb += fFresnel * GmxSunOnWater( GmxAirToEye( i.fragCoord ), vNormal.xyz ) * LINEAR_LIGHT_SCALE * ( 1.0 - result.rgb );
		}
	}
	else if ( bRefract )
	{
		// the envmap only goes on refract-only water with a flowmap
		if ( FLOWMAP )
			result = lerp( vRefractColor, vReflectColor, fFresnel );
		else
			result = vRefractColor;
	}
	else
	{
		// no REFLECT here means the envmap
		if ( bSludge )
		{
			float3 vUnderWater = lerp( vLightmappedWaterFogColor.rgb, vSludge.rgb, saturate( vFlowColor.a * 2.0f ) );
			result.rgb = lerp( vUnderWater.rgb, vReflectColor.rgb, saturate( fFresnel * ( 1.0f - flSludgeAboveWater ) ) );
		}
		else if ( bBaseTexture )
		{
			result = float4( diffuseComponent, 1.0f ) + vReflectColor * fFresnel * baseSample.a;
		}
		else
		{
			result = lerp( vLightmappedWaterFogColor, vReflectColor, fFresnel );
		}
	}

	float fogFactor;
	if ( PIXELFOGTYPE == PIXEL_FOG_TYPE_RANGE )
		fogFactor = CalcRangeFog( i.vProjPos.z, g_PixelFogParams.x, g_PixelFogParams.z, g_PixelFogParams.w );
	else
		fogFactor = 0;

	return dx9_output( FinalOutput( float4( result.rgb, vReflectTint.a ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_NONE, (WRITE_DEPTH_TO_DESTALPHA != 0), i.vProjPos.z ), i.fragCoord, i.fog );
}
