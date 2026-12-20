// TARGETS: vs20

#include "common_vs_fxc.slang"

#define g_vTextureSizeInfo c[SHADER_SPECIFIC_CONST_0]
static const Dx9ConstArray g_mBaseTexCoordTransform = { SHADER_SPECIFIC_CONST_1 };
												   //SHADER_SPECIFIC_CONST_2

#define TEXEL_XINCR (g_vTextureSizeInfo.x)
#define TEXEL_YINCR (g_vTextureSizeInfo.y)
#define U_TO_PIXEL_COORD_SCALE (g_vTextureSizeInfo.z)
#define V_TO_PIXEL_COORD_SCALE (g_vTextureSizeInfo.w)

struct VS_INPUT
{
	float4 vPos			: POSITION;
	float2 vTexCoord0	: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 baseTexCoord00 : TEXCOORD0;
	float4 baseTexCoord01 : TEXCOORD1;
	float4 baseTexCoord10 : TEXCOORD2;
	float4 baseTexCoord11 : TEXCOORD3;
	float4 baseTexCoord_In_Pixels: TEXCOORD4;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;

	o.projPos = dx9_position( mul( v.vPos, cModelViewProj ), o.clip );

	float4 vTexCoordInput = float4( v.vTexCoord0.x, v.vTexCoord0.y, 0.0f, 1.0f );
	float2 vTexCoord;
	vTexCoord.x = dot( vTexCoordInput.xyzw, g_mBaseTexCoordTransform[0] );
	vTexCoord.y = dot( vTexCoordInput.xyzw, g_mBaseTexCoordTransform[1] );

	// Compute quantities needed for pixel shader texture lerping
	o.baseTexCoord00.x = vTexCoord.x - TEXEL_XINCR;
	o.baseTexCoord00.y = vTexCoord.y - TEXEL_YINCR;
	o.baseTexCoord10.x = vTexCoord.x + TEXEL_XINCR;
	o.baseTexCoord10.y = vTexCoord.y - TEXEL_YINCR;

	o.baseTexCoord01.x = vTexCoord.x - TEXEL_XINCR;
	o.baseTexCoord01.y = vTexCoord.y + TEXEL_YINCR;
	o.baseTexCoord11.x = vTexCoord.x + TEXEL_XINCR;
	o.baseTexCoord11.y = vTexCoord.y + TEXEL_YINCR;

	o.baseTexCoord_In_Pixels.xy = o.baseTexCoord00.xy;
	o.baseTexCoord_In_Pixels.x *= U_TO_PIXEL_COORD_SCALE;
	o.baseTexCoord_In_Pixels.y *= V_TO_PIXEL_COORD_SCALE;

	return o;
}
