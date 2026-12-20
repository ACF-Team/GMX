// GMod's own, no source. Written from its compiled shader, the combo names are guesses.
// STATIC: "TEXTUREALPHA"	"0..1"
// STATIC: "VERTEXALPHA"	"0..1"
// STATIC: "BLUR"			"0..1"

#include "common_ps_fxc.slang"

#define Alpha		c[0].x
static const Dx9ConstArray BlurCoord = { 1 };	// c1-c8, .xy

DX9_SAMPLER( 0 ) Sampler2D Texture1;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
	float4 color					: COLOR0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float2 t0 = i.texCoord.xy;
	float4 col;
	if ( BLUR )
	{
		col = tex2D( Texture1, t0 + BlurCoord[0].xy ) + tex2D( Texture1, t0 );
		for ( int k = 1; k < 8; k++ )
			col = tex2D( Texture1, t0 + BlurCoord[k].xy ) + col;
		col.xyz *= 0.111111112;
	}
	else
	{
		col = tex2D( Texture1, t0 );
	}

	float a = TEXTUREALPHA ? col.w : 1;
	if ( VERTEXALPHA )
		a = TEXTUREALPHA ? a * i.color.w : i.color.w;
	a = TEXTUREALPHA || VERTEXALPHA ? a * Alpha : Alpha;
	if ( BLUR && TEXTUREALPHA )
		a *= 0.111111112;
	col.w = a;
	return dx9_output( col, i.fragCoord, i.fog );
}
