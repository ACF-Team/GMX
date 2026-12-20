// TARGETS: ps20b

#include "common_ps_fxc.slang"

struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;
	float4 projPosZ		: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	return dx9_output( FinalOutput( float4( 0, 0, 0, 1.0f ), 0.0f, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE, true, i.projPosZ.x ), i.fragCoord, i.fog );
}
