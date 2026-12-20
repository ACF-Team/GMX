// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TexSampler;
DX9_SAMPLER( 1 ) Sampler2D TexRed;
DX9_SAMPLER( 2 ) Sampler2D TexGreen;
DX9_SAMPLER( 3 ) Sampler2D TexBlue;

#define g_vPixelSize c[4].xy

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord : TEXCOORD0; // Base texture coordinate
};

float4 main( PS_INPUT i ) : SV_Target
{
	// Make outline 2 pixels wide $C0_X in a vmt doesn't seem to work in staging so I can't parameterize this right now
	float2 vOffset = 2.0f * g_vPixelSize.xy;

	// Take the max of 4 offset texture samples
	float4 result;
	result.rgba = tex2D( TexSampler, i.baseTexCoord.xy + float2( vOffset.x, vOffset.y ) );
	result.rgba = max( result.rgba, tex2D( TexSampler, i.baseTexCoord.xy + float2( vOffset.x, -vOffset.y ) ) );
	result.rgba = max( result.rgba, tex2D( TexSampler, i.baseTexCoord.xy + float2( -vOffset.x, vOffset.y ) ) );
	result.rgba = max( result.rgba, tex2D( TexSampler, i.baseTexCoord.xy + float2( -vOffset.x, -vOffset.y ) ) );

	// Store max color component in alpha for alpha blend of one/invSrcAlpha
	float flLuminance = max( result.r, max( result.g, result.b ) );
	result.a = flLuminance;

	return dx9_output( result.rgba, i.fragCoord, i.fog );
}
