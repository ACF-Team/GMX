//  STATIC: "COLOR_DEPTH"					"0..1"

//	DYNAMIC: "ALPHACLIP"					"0..1"

// TARGETS: ps20 ps20b ps30

#include "dx9.slang"

#define g_AlphaThreshold c[0].x

#define g_vNearFarPlanes c[1].xy
	#define g_flNearPlane			g_vNearFarPlanes.x
	#define g_flFarPlane			g_vNearFarPlanes.y

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;

	float4 texCoord0			: TEXCOORD0;
	float4 vWorldPos_projPosZ	: TEXCOORD1;
};

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;

float4 main( PS_INPUT i ) : SV_Target
{
	float4 color = float4( 1, 0, 0, 1 );	// opaque alpha....the color doesn't matter for this shader

	if ( ALPHACLIP )
	{
		color = tex2D( BaseTextureSampler, i.texCoord0.xy );

		clip( color.a - g_AlphaThreshold );
	}

	if ( COLOR_DEPTH == 1 )
	{
		return dx9_output( float4( i.vWorldPos_projPosZ.w / g_flFarPlane, 0.0, 0.0, 1.0 ), i.fragCoord, i.fog );
	}
	else
	{
		return dx9_output( color, i.fragCoord, i.fog );
	}
}
