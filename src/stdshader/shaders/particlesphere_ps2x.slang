// DYNAMIC: "PIXELFOGTYPE"		"0..1"

// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]
// STATIC: "DEPTHBLEND"			"0..1"	[ps20b]

// TARGETS: ps20 ps20b

#include "common_vertexlitgeneric_dx9.slang"
#include "shader_constant_register_map.slang"

#define g_FogParams					c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent		c[PSREG_EYEPOS_SPEC_EXPONENT]


#define g_DepthFeatheringConstants	c[0]

DX9_SAMPLER( 0 ) Sampler2D BumpmapSampler;
DX9_SAMPLER( 1 ) Sampler2D DepthSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 vBumpTexCoord			: TEXCOORD0;
	float4 vTangentSpaceLightDir	: TEXCOORD1;
	float4 vAmbientColor			: TEXCOORD2;
	float4 vScreenPos				: TEXCOORD3;
	
	float4 vDirLightScale	: COLOR0;
	
	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 baseColor = tex2D( BumpmapSampler, i.vBumpTexCoord.xy );
	
	// Dot the bump normal and the light vector.
	float4 vBumpMapNormal = (baseColor - 0.5);				// The format of the sphere map is 0 to 1, 
															// so this is now -0.5 to 0.5.

	float3 vTangentSpaceLightDir = (i.vTangentSpaceLightDir.xyz - 0.5) * 2;	// This is  -1  to 1
	float4 vOutput = dot( vBumpMapNormal.xyz, vTangentSpaceLightDir ) + 0.5;
	
	// Scale by the light color outputted by the vertex shader (ie: based on distance).
	vOutput *= i.vDirLightScale;

	// Add ambient.
	vOutput += float4( i.vAmbientColor.x, i.vAmbientColor.y, i.vAmbientColor.z, 0 );

	// Alpha = normal map alpha * vertex alpha
	vOutput.a = baseColor.a * i.vDirLightScale.a;	
	
	//Soft Particles FTW
	if (DEPTHBLEND == 1)
	{
		vOutput.a *= DepthFeathering( DepthSampler, i.vScreenPos.xy / i.vScreenPos.w, i.vScreenPos.z, i.vScreenPos.w, g_DepthFeatheringConstants );
	}
	
	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( vOutput, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
