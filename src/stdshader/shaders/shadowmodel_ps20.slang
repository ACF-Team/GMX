
// TARGETS: ps20

#include "dx9.slang"

struct PS_INPUT
{
	float4 fragCoord		: SV_Position;
	float4 fog				: FOG;

	float4 T0				: TEXCOORD0;
	float4 T1				: TEXCOORD1;
	float4 T2				: TEXCOORD2;
	float4 T3				: TEXCOORD3;
	float4 vColor			: COLOR0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	// Kill pixel against various fields computed in vertex shader
	clip ( i.T1.xyz );
	clip ( i.T2.xyz );
	clip ( i.T3.x ); // Backface cull

	// i.T0.a is uninitialized by the vs, but this is how the original asm shader was written????
	return dx9_output( float4( lerp( float3(1,1,1), i.vColor.xyz, i.T0.a ), 1 ), i.fragCoord, i.fog );
}
