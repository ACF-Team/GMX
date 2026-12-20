//  STATIC: "CONSTANTBASEDMORPH"	"0..1"
// TARGETS: vs30

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float4 vSrcCoord		: TEXCOORD0;
	float vMorphWeightId	: TEXCOORD1;
};

struct VS_OUTPUT
{
	float4 vDestCoord			: SV_Position;
	float clip[8]				: SV_ClipDistance;
	float4 fog					: FOG;
	float4 vSrcCoord			: TEXCOORD0;
	float4 vSideSpeedCoord		: TEXCOORD1;

	// vMorphWeights with CONSTANTBASEDMORPH, vMorphWeightCoord without
	float4 vMorphWeights		: TEXCOORD2;
};

#define vMorphWeightSubrect		c[SHADER_SPECIFIC_CONST_0]
#define vMorphWeightDimensions	c[SHADER_SPECIFIC_CONST_1]

// cFlexWeights[512] is at c1024, past the 256 registers d3d9 and vk13 have.
// stdshader only picks CONSTANTBASEDMORPH with 1536+ vs constants, it never does here
float4 FlexWeight( int n )
{
	return 0;
}

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	// FIXME: Want these to be in pixel centers!
	float2 projSpace = v.vSrcCoord.zw;
	projSpace *= 2.0f;
	projSpace -= 1.0f;
	projSpace.y *= -1.0f;

	o.vDestCoord = dx9_position( float4( projSpace.x, projSpace.y, 0.0f, 1.0f ), o.clip );
	o.vSrcCoord.xy = v.vSrcCoord.xy;
	o.vSideSpeedCoord.xy = v.vSrcCoord.xy;

	if ( CONSTANTBASEDMORPH )
	{
		o.vMorphWeights = FlexWeight( int( v.vMorphWeightId ) );
	}
	else
	{
		float flColumn = floor( v.vMorphWeightId / vMorphWeightSubrect.w );
		o.vMorphWeights.x = vMorphWeightSubrect.x + flColumn + 0.5f;
		o.vMorphWeights.y = vMorphWeightSubrect.y + v.vMorphWeightId - flColumn * vMorphWeightSubrect.w + 0.5f;
		o.vMorphWeights.xy /= vMorphWeightDimensions.xy;
	}
	return o;
}
