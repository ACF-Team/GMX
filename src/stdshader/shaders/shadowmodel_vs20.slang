//	DYNAMIC: "DOWATERFOG"			"0..1"
//	DYNAMIC: "SKINNING"				"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const bool g_bSkinning		= SKINNING ? true : false;
static const int  g_FogType			= DOWATERFOG;

static const Dx9ConstArray cShadowTextureMatrix = { SHADER_SPECIFIC_CONST_0 };
#define cTexOrigin						c[SHADER_SPECIFIC_CONST_3]
#define cTexScale						c[SHADER_SPECIFIC_CONST_4]

// { Shadow falloff offset, 1/Shadow distance, Shadow scale, 0 }
#define cShadowConstants				c[SHADER_SPECIFIC_CONST_5].xyz
#define flShadowFalloffOffset	cShadowConstants.x
#define flOneOverShadowDist		cShadowConstants.y
#define flShadowScale			cShadowConstants.z


struct VS_INPUT
{
	float4 vPos				: POSITION;
	float3 vNormal			: NORMAL;
	float4 vBoneWeights		: BLENDWEIGHT;
	float4 vBoneIndices		: BLENDINDICES;
};

struct VS_OUTPUT
{
	float4 projPos			: SV_Position;			// Projection-space position
	float clip[8]			: SV_ClipDistance;
	float4 fog				: FOG;

	float4 T0				: TEXCOORD0;		// PS wants this to be 4D but VS doesn't? (see original asm sources)
	float4 T1				: TEXCOORD1;
	float4 T2				: TEXCOORD2;
	float4 T3				: TEXCOORD3;
	float4 vColor			: COLOR0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	// Valve leaves this uninitialized, T0.w is 0 like the translated shader
	VS_OUTPUT o = ( VS_OUTPUT )0;

	// Perform skinning
	float3 worldNormal, worldPos;
	SkinPositionAndNormal( g_bSkinning, v.vPos, v.vNormal, v.vBoneWeights, v.vBoneIndices, worldPos, worldNormal );

	// Transform into projection space
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );

	// Compute fog
	o.fog = CalcFog( worldPos, vProjPos.xyz, g_FogType );

	// Transform position into texture space (from 0 to 1)
	float3 vTexturePos;
	vTexturePos.x = dot( worldPos.xyz, cShadowTextureMatrix[0].xyz );
	vTexturePos.y = dot( worldPos.xyz, cShadowTextureMatrix[1].xyz );
	vTexturePos.z = dot( worldPos.xyz, cShadowTextureMatrix[2].xyz );

	// Figure out the shadow fade amount
	float flShadowFade = ( vTexturePos.z - flShadowFalloffOffset ) * flOneOverShadowDist;

	// Offset it into the texture
	o.T0.xyz = vTexturePos * cTexScale.xyz + cTexOrigin.xyz;

	// We're doing clipping by using texkill
	o.T1.xyz = vTexturePos.xyz;		// Also clips when shadow z < 0 !
	o.T2.xyz = float3( 1.0f, 1.0f, 1.0f ) - vTexturePos.xyz;
	o.T2.z = 1.0f - flShadowFade;	// Clips when shadow z > shadow distance

	// We're doing backface culling by using texkill also (wow yucky)
	// --------------------------------------------------------------
	// Transform z component of normal in texture space
	// If it's negative, then don't draw the pixel
	o.T3.x = dot( worldNormal, -cShadowTextureMatrix[2].xyz );

	// Shadow color, falloff
	o.vColor.xyz = cModulationColor.xyz;
	o.vColor.w = flShadowFade * flShadowScale;

	o.vColor = dx9_color( o.vColor );
	return o;
}
