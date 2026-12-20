// GMod's own (pp/texturize), no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

#define scalex		c[0].x
#define scaley		c[1].x

DX9_SAMPLER( 0 ) Sampler2D FullScreen;
DX9_SAMPLER( 1 ) Sampler2D SourceTexture;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

// HLSL's fmod( x, 1 ), the sign follows x
float dx_fmod1( float sign, float x )
{
	float f = frac( abs( x ) );
	return sign >= 0 ? f : -f;
}

float4 main( PS_INPUT i ) : SV_Target
{
	float4 tex = tex2D( FullScreen, i.texCoord.xy );
	float sum = tex.b + ( tex.g + tex.r );
	float band = min( ( sum * 2.66666675 - frac( sum * 2.66666675 ) ) * 0.125, 0.875 );

	float y = i.texCoord.y * scaley;
	float x = i.texCoord.x * scalex;
	float2 uv;
	uv.y = dx_fmod1( y, y * 8 ) * 0.125 + band;
	uv.x = dx_fmod1( x, x );

	float4 col = tex2D( SourceTexture, uv );
	col.w = 1;
	return dx9_output( col, i.fragCoord, i.fog );
}
