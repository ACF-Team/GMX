// GMod's own (pp/colour), no source. Written from its compiled shader, same operations in the same order.

#include "common_ps_fxc.slang"

#define LevelR		c[0].x
#define LevelG		c[1].x
#define LevelB		c[2].x
#define Brightness	c[3].x
#define Contrast	c[4].x
#define Colour		c[5].x
#define LevelRmp	c[6].x
#define LevelGmp	c[7].x
#define LevelBmp	c[8].x
#define InvertCol	c[9].x

DX9_SAMPLER( 0 ) Sampler2D FullScreen;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 tex = tex2D( FullScreen, i.texCoord.xy );
	float r = tex.r + LevelR;
	float g = tex.g + LevelG;
	float b = tex.b + LevelB;

	// how far each channel is above the other two
	float overR = g - r >= 0 ? 0 : r - g;
	float overG = r - g >= 0 ? 0 : g - r;
	overR = b - r >= 0 ? overR : overR + ( r - b );
	float overB = r - b >= 0 ? 0 : b - r;
	overG = b - g >= 0 ? overG : overG + ( g - b );
	overB = g - b >= 0 ? overB : overB + ( b - g );

	float3 mp = float3( overR * overR * LevelRmp, overG * overG * LevelGmp, overB * overB * LevelBmp );

	float grey = ( b + ( r + g ) ) * 0.333333343 * ( 1 - Colour );
	float4 col = float4( r * Colour + grey, g * Colour + grey, b * Colour + grey, tex.a );
	col.xyz += mp;
	col.xyz = ( col.xyz + Brightness ) * Contrast;

	float4 inverted = InvertCol * ( col * -2 + 1 ) + col;
	col = -InvertCol >= 0 ? col : inverted;

	return dx9_output( col, i.fragCoord, i.fog );
}
