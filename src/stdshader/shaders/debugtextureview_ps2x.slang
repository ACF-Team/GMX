// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]
// STATIC: "SHOWALPHA"			"0..1"
// DYNAMIC: "ISCUBEMAP"			"0..1"
// VARIANT: "ISCUBEMAP"
// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

// one register, a 2d texture or a cubemap
#if ISCUBEMAP
DX9_SAMPLER( 0 ) SamplerCube g_tSampler;
#else
DX9_SAMPLER( 0 ) Sampler2D g_tSampler;
#endif

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;
	float4 texCoord				: TEXCOORD0;
};

#define g_vConst0 c[0].xyz
#define g_flIsHdrCube g_vConst0.x
#define g_flIsHdr2D g_vConst0.y

float4 main( PS_INPUT i ) : SV_Target
{
	float4 result = { 0.0f, 0.0f, 0.0f, 1.0f };

	// the cubemap path overwrites all of this
	#if !ISCUBEMAP
		float4 vSample = tex2D( g_tSampler, i.texCoord.xy );

		result.rgb = vSample.rgb;
		if ( SHOWALPHA )
			result.rgb = vSample.a;

		if ( g_flIsHdr2D != 0 )
			result.rgb *= MAX_HDR_OVERBRIGHT;
	#endif

	#if ISCUBEMAP
		bool bNoDataForThisPixel = false;
		float3 vec = float3( 0, 0, 0 );
		float x = i.texCoord.x;
		float y = i.texCoord.y;
		float x2 = frac( ( i.texCoord.x ) * 3.0f ) * 2.0f - 1.0f;
		float y2 = frac( ( i.texCoord.y ) * 4.0f ) * 2.0f - 1.0f;
		if ( ( x >= 0.3333f ) && ( x <= 0.6666f ) ) //Center row
		{
			if ( y >= 0.75f )
				vec = float3( x2, 1.0, y2 );
			else if ( y >= 0.5f )
				vec = float3( x2, y2, -1.0 );
			else if ( y >= 0.25f )
				vec = float3( x2, -1.0, -y2 );
			else if ( y >= 0.0f )
				vec = float3( x2, -y2, 1.0 );
		}
		else if ( ( y >= 0.25f ) && ( y <= 0.5f ) )
		{
			if ( x <= 0.3333f )
				vec = float3( -1.0f, -x2, -y2 );
			else if (x >= 0.6666f)
				vec = float3( 1.0f, x2, -y2 );
			else
				bNoDataForThisPixel = true;
		}
		else
		{
			bNoDataForThisPixel = true;
		}

		float4 cBase = texCUBE( g_tSampler, vec );
		if ( SHOWALPHA )
			cBase.rgb = cBase.a;

		if ( g_flIsHdrCube != 0 )
			cBase.rgb *= ENV_MAP_SCALE;

		if ( bNoDataForThisPixel == true )
			cBase.rgb = float3( 0.9f, 0.4f, 0.15f );

		result.rgb = cBase.rgb;
		result.a = 1.0f; // - bNoDataForThisPixel;
	#endif

	return dx9_output( FinalOutput( result, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
