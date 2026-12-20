// STATIC: "CONVERT_TO_SRGB"		"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"		"0..0"	[= 0] [XBOX]
// STATIC: "CUBEMAP"				"0..1"
// STATIC: "FLOWMAP"				"0..1"
// STATIC: "CORECOLORTEXTURE"		"0..1"
// STATIC: "REFRACT"				"0..1"
// DYNAMIC: "PIXELFOGTYPE"			"0..1"

// SKIP: ( $REFRACT || $CORECOLORTEXTURE ) && $CUBEMAP

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

DX9_SAMPLER( 2 ) Sampler2D RefractSampler;
DX9_SAMPLER( 3 ) Sampler2D NormalSampler;
DX9_SAMPLER( 4 ) SamplerCube EnvmapSampler;
DX9_SAMPLER( 6 ) Sampler2D FlowmapSampler;
DX9_SAMPLER( 7 ) Sampler2D CoreColorSampler;

#define g_EnvmapTint			c[0].xyz
#define g_RefractTint			c[1].xyz
#define g_EnvmapContrast		c[2].xyz
#define g_EnvmapSaturation		c[3].xyz
#define g_RefractScale			c[5].xy
#define g_Time					c[6].x
#define g_FlowScrollRate		c[7].xy
//const float3 g_SphereCenter		: register( c9 );
//const float3 g_SphereRadius		: register( c10 );
#define g_CoreColorTexCoordOffset	c[9].x

#define g_EyePos				c[8].xyz
#define g_FogParams				c[11]
#define g_SphereCenterDiameter	c[12]

float LengthThroughSphere( float3 vecRayOrigin, float3 vecRayDelta, 
						  float3 vecSphereCenter, float flRadius, out float alpha )
{
	// Solve using the ray equation + the sphere equation
	// P = o + dt
	// (x - xc)^2 + (y - yc)^2 + (z - zc)^2 = r^2
	// (ox + dx * t - xc)^2 + (oy + dy * t - yc)^2 + (oz + dz * t - zc)^2 = r^2
	// (ox - xc)^2 + 2 * (ox-xc) * dx * t + dx^2 * t^2 +
	//		(oy - yc)^2 + 2 * (oy-yc) * dy * t + dy^2 * t^2 +
	//		(oz - zc)^2 + 2 * (oz-zc) * dz * t + dz^2 * t^2 = r^2
	// (dx^2 + dy^2 + dz^2) * t^2 + 2 * ((ox-xc)dx + (oy-yc)dy + (oz-zc)dz) t +
	//		(ox-xc)^2 + (oy-yc)^2 + (oz-zc)^2 - r^2 = 0
	// or, t = (-b +/- sqrt( b^2 - 4ac)) / 2a
	// a = DotProduct( vecRayDelta, vecRayDelta );
	// b = 2 * DotProduct( vecRayOrigin - vecCenter, vecRayDelta )
	// c = DotProduct(vecRayOrigin - vecCenter, vecRayOrigin - vecCenter) - flRadius * flRadius;

	float3 vecSphereToRay;
	vecSphereToRay = vecRayOrigin - vecSphereCenter;

	float a = dot( vecRayDelta, vecRayDelta );

	// This would occur in the case of a zero-length ray
	//	if ( a == 0.0f )
	//	{
	//		*pT1 = *pT2 = 0.0f;
	//		return vecSphereToRay.LengthSqr() <= flRadius * flRadius;
	//	}

	float b = 2 * dot( vecSphereToRay, vecRayDelta );
	float cc = dot( vecSphereToRay, vecSphereToRay ) - flRadius * flRadius;
	float flDiscrim = b * b - 4 * a * cc;
	//	if ( flDiscrim < 0.0f )
	//		return 0.0f;

	float hack = flDiscrim;
	flDiscrim = sqrt( flDiscrim );
	float oo2a = 0.5f / a;
	

	//if( hack < 0.0f )
	//{
	//	alpha = 0.0f;
	//	return 0.0f;
	//}
	//else
	//{
	//	alpha = 1.0f;
	//	return abs( flDiscrim ) * 2 * oo2a;
	//}
	
	//replacing the if's above because if's in hlsl are bad.....
	float fHackGreaterThanZero = step( 0.0f, hack );
	alpha = fHackGreaterThanZero;
	return (fHackGreaterThanZero * (abs( flDiscrim ) * 2 * oo2a));


	//	*pT1 = ( - b - flDiscrim ) * oo2a;
	//	*pT2 = ( - b + flDiscrim ) * oo2a;
	//	return true;
}


struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 vBumpTexCoord			: TEXCOORD0; // dudvMapAndNormalMapTexCoord
	float4 vWorldVertToEyeVector	: TEXCOORD1;
	float4 tangentSpaceTranspose0	: TEXCOORD2;
	float4 tangentSpaceTranspose1	: TEXCOORD3;
	float4 tangentSpaceTranspose2	: TEXCOORD4;
	float4 vRefractXYW				: TEXCOORD5; 
	float4 projNormal				: TEXCOORD6;
	float4 worldPos_projPosZ		: TEXCOORD7;
};

float4 main( PS_INPUT i ) : SV_Target
{
	HALF3 result = 0.0f;

	HALF blend = 1.0f;

	float normalizedLengthThroughSphere = 0.0f;
	float sphereAlpha = 0.0f;
	float2 hackOffset = 0.0f;

	if ( FLOWMAP )
	{
		// GMod's takes the sphere from c12 instead of the ep2 hack
		float3 g_SphereCenter = g_SphereCenterDiameter.xyz;
		float g_SphereDiameter = g_SphereCenterDiameter.w;

		float3 tmp = i.worldPos_projPosZ.xyz - g_SphereCenter;
		float hackRadius = 1.05f * sqrt( dot( tmp, tmp ) );

		float lengthThroughSphere = LengthThroughSphere( g_EyePos, normalize( i.worldPos_projPosZ.xyz - g_EyePos ),
			g_SphereCenter, /*g_SphereRadius*/ hackRadius, sphereAlpha );

		normalizedLengthThroughSphere = lengthThroughSphere / g_SphereDiameter;


		float3 hackWorldSpaceNormal = normalize( i.worldPos_projPosZ.xyz - g_SphereCenter );
		float3 realFuckingNormal = abs( hackWorldSpaceNormal );
		hackWorldSpaceNormal = 0.5f * ( hackWorldSpaceNormal + 1.0f );

		//	hackWorldSpaceNormal = abs( hackWorldSpaceNormal );

		//	return float4( hackWorldSpaceNormal.x, 0.0f, 0.0f, 1.0f );

		i.vBumpTexCoord.xy = 0.0f;
		i.vBumpTexCoord.xy = realFuckingNormal.z * tex2D( FlowmapSampler, hackWorldSpaceNormal.xy ).xy;
		i.vBumpTexCoord.xy += realFuckingNormal.y * tex2D( FlowmapSampler, hackWorldSpaceNormal.xz ).xy;
		i.vBumpTexCoord.xy += realFuckingNormal.x * tex2D( FlowmapSampler, hackWorldSpaceNormal.yz ).xy;
		i.vBumpTexCoord.xy += g_Time * g_FlowScrollRate;
		//	return float4( i.vBumpTexCoord.xy, 0.0f, 0.0f );
	}

	// Load normal and expand range
	HALF4 vNormalSample = tex2D( NormalSampler, i.vBumpTexCoord.xy );
	//	return vNormalSample;
	HALF3 tangentSpaceNormal = vNormalSample.xyz * 2.0 - 1.0;

	HALF3 refractTintColor = g_RefractTint;

	// Perform division by W only once
	float ooW = 1.0f / i.vRefractXYW.z;

	// Compute coordinates for sampling refraction
	float2 vRefractTexCoordNoWarp = i.vRefractXYW.xy * ooW;
	float2 vRefractTexCoord = tangentSpaceNormal.xy;
	HALF scale = vNormalSample.a * g_RefractScale.x;
	if ( FLOWMAP )
		scale *= normalizedLengthThroughSphere;
	vRefractTexCoord *= scale;
	if ( FLOWMAP )
		hackOffset = vRefractTexCoord;
	vRefractTexCoord += vRefractTexCoordNoWarp;

	float3 colorWarp = tex2D( RefractSampler, vRefractTexCoord.xy ).xyz;
	float3 colorNoWarp = tex2D( RefractSampler, vRefractTexCoordNoWarp.xy ).xyz;

	colorWarp *= refractTintColor;
	if ( REFRACT )
	{
		result = lerp( colorNoWarp, colorWarp, blend );
		//	return float4( 1.0f, 0.0f, 0.0f, 1.0f );
	}

	if ( CUBEMAP )
	{
		HALF specularFactor = vNormalSample.a;

		HALF3x3 tangentSpaceTranspose = HALF3x3( i.tangentSpaceTranspose0.xyz, i.tangentSpaceTranspose1.xyz, i.tangentSpaceTranspose2.xyz );
		HALF3 worldSpaceNormal = mul( tangentSpaceTranspose, tangentSpaceNormal );

		HALF3 reflectVect = CalcReflectionVectorUnnormalized( worldSpaceNormal, i.vWorldVertToEyeVector.xyz );
		HALF3 specularLighting = texCUBE( EnvmapSampler, reflectVect ).xyz;
		specularLighting *= specularFactor;
		specularLighting *= g_EnvmapTint;
		HALF3 specularLightingSquared = specularLighting * specularLighting;
		specularLighting = lerp( specularLighting, specularLightingSquared, g_EnvmapContrast );
		HALF3 greyScale = dot( specularLighting, HALF3( 0.299f, 0.587f, 0.114f ) );
		specularLighting = lerp( greyScale, specularLighting, g_EnvmapSaturation );
		result += specularLighting;
	}

	HALF4 rgba;
	if ( CORECOLORTEXTURE && FLOWMAP )
	{
		float4 coreColorTexel = tex2D( CoreColorSampler, hackOffset + float2( normalizedLengthThroughSphere, g_CoreColorTexCoordOffset ) );
		rgba = HALF4( lerp( result, coreColorTexel.xyz, coreColorTexel.a /*normalizedLengthThroughSphere*/ ), sphereAlpha );
	}
	else
	{
		rgba = HALF4( result, vNormalSample.a );
	}


	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( rgba, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
