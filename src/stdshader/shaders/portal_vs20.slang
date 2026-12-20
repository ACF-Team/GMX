// STATIC: "HASALPHAMASK"		"0..1"
// STATIC: "HASSTATICTEXTURE"	"0..1"
// STATIC: "USEALTERNATEVIEW"	"0..1"

// DYNAMIC: "SKINNING"			"0..1"
// DYNAMIC: "ADDSTATIC"			"0..1" 

// TARGETS: vs20

#define USESTATICTEXTURE (((ADDSTATIC == 1) && (HASSTATICTEXTURE == 1))?(1):(0))

#include "common_vs_fxc.slang"

static const bool g_bSkinning = SKINNING ? true : false;

#define g_CustomViewProj Dx9Matrix4x4( SHADER_SPECIFIC_CONST_0 )

struct VS_INPUT
{
	float4 vPos							: POSITION;

	float4 vBoneWeights					: BLENDWEIGHT;
	float4 vBoneIndices					: BLENDINDICES;
	float2 vMappingTexCoord				: TEXCOORD0;
};


struct VS_OUTPUT
{
	float4 vProjPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 vPortalTexCoord			: TEXCOORD0;

	float4 vSecondaryTexCoord		: TEXCOORD1;
	float4 vTertiaryTexCoord		: TEXCOORD2;

	float4 vFog						: FOG;

	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	
	float3 worldPos;
	
	SkinPosition( 
			g_bSkinning, 
			v.vPos,
			v.vBoneWeights, v.vBoneIndices,
			worldPos );
			
	float4 vTextureProjectedPos;
			
	// o.vProjPos gets the half pixel offset, the rest reads this
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.vProjPos = dx9_position( vProjPos, o.clip );
	
	if ( USEALTERNATEVIEW == 1 )
		vTextureProjectedPos = mul( float4( worldPos, 1 ), g_CustomViewProj );	
	else
		vTextureProjectedPos = vProjPos;
	
	o.vFog = CalcFog( worldPos, vProjPos.xyz, FOGTYPE_RANGE );
	o.worldPos_projPosZ = float4( worldPos.xyz, vProjPos.z );
	
	//Screen coordinates mapped back to texture coordinates for the portal texture
	o.vPortalTexCoord.x = vTextureProjectedPos.x;
	o.vPortalTexCoord.y = -vTextureProjectedPos.y; // invert Y
	o.vPortalTexCoord.xy = (o.vPortalTexCoord.xy + vTextureProjectedPos.w) * 0.5f;
	o.vPortalTexCoord.z = vTextureProjectedPos.w;
	
	if ( USEALTERNATEVIEW == 1 )
		o.vPortalTexCoord.xy = saturate( o.vPortalTexCoord.xy / vTextureProjectedPos.w ) * vTextureProjectedPos.w; //stretch instead of clipping.
	
	if( (HASALPHAMASK == 1) || (USESTATICTEXTURE == 1) )
	{
		o.vSecondaryTexCoord.xy = v.vMappingTexCoord.xy;
		if( (HASALPHAMASK == 1) && (USESTATICTEXTURE == 1) )
			o.vTertiaryTexCoord.xy = v.vMappingTexCoord.xy;
	}

	return o;
}
