//  STATIC: "CONSTANTBASEDMORPH"	"0..1"
// TARGETS: ps30

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;
	float4 vSrcCoord			: TEXCOORD0;
	float4 vSideSpeedCoord		: TEXCOORD1;

	// vMorphWeights with CONSTANTBASEDMORPH, vMorphWeightCoord without
	float4 vMorphWeights		: TEXCOORD2;
};

DX9_SAMPLER( 0 ) Sampler2D MorphTarget;
DX9_SAMPLER( 1 ) Sampler2D SideSpeedMap;
DX9_SAMPLER( 2 ) Sampler2D MorphWeights;

#define vMorphScale c[0]

float4 main( PS_INPUT i ) : SV_Target
{
	float4 vMorphWeights;
	if ( CONSTANTBASEDMORPH )
		vMorphWeights = i.vMorphWeights;
	else
		vMorphWeights = tex2D( MorphWeights, i.vMorphWeights.xy );

	float4 delta = tex2D( MorphTarget, i.vSrcCoord.xy );
	float4 sideSpeed = tex2D( SideSpeedMap, i.vSideSpeedCoord.xy );

	// NOTE: This is necessary to fixup slight errors in the delta.
	// On the cpu, only the range 0-65534 is used so we can encode -1, 0, and 1 exactly.
	delta *= 65535.0f / 65534.0f;

	// Compute total weight, taking into account side + speed
	float flWeight = lerp( vMorphWeights.y, vMorphWeights.x, sideSpeed.y );
	float flStereoWeight = lerp( vMorphWeights.w, vMorphWeights.z, sideSpeed.y );
	float w = lerp( flWeight, flStereoWeight, sideSpeed.x );

	// Convert 0-1 -> -1 to 1
	delta *= 2.0f;
	delta -= float4( 1.0f, 1.0f, 1.0f, 1.0f );

	// Apply the morph scale
	delta *= vMorphScale;

	// Apply weight
	delta *= w;

	return dx9_output( delta, i.fragCoord, i.fog );
}
