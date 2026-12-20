// STATIC: "SRGB_ADAPTER"		"0..1"  [ps20b] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b] [= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]
// STATIC: "CSTRIKE"			"0..1"

// VARIANT: "CSTRIKE"
// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TexSampler;
#define params c[0]

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 coordTap0				: TEXCOORD0;
	float4 coordTap1				: TEXCOORD1;
	float4 coordTap2				: TEXCOORD2;
	float4 coordTap3				: TEXCOORD3;
};

#if ( CSTRIKE == 0 )
	//---------------------------------------//
	// Everything but Counter-Strike: Source //
	//---------------------------------------//
	float4 Shape( float2 uv )
	{
		float4 pixel = tex2D( TexSampler, uv );

		if ( SRGB_ADAPTER == 1 )
		{
			pixel.rgb = LinearToGamma( pixel.rgb );
		}

		float lum = dot( pixel.xyz, params.xyz );
		pixel.xyz = pow( pixel.xyz, params.w ) * lum;

		if ( SRGB_ADAPTER == 1 )
		{
			pixel.rgb = GammaToLinear( pixel.rgb );
		}

		return pixel;
	}

	float4 main( PS_INPUT i ) : SV_Target
	{
		float4 s0, s1, s2, s3;

		// Sample 4 taps
		s0 = Shape( i.coordTap0.xy );
		s1 = Shape( i.coordTap1.xy );
		s2 = Shape( i.coordTap2.xy );
		s3 = Shape( i.coordTap3.xy );

		float4 avgColor = ( s0 + s1 + s2 + s3 ) * 0.25f;
		return dx9_output( FinalOutput( avgColor, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
	}
#else
	//------------------------//
	// Counter-Strike: Source //
	//------------------------//
	float3 Shape( float3 s )
	{
		float lum = ( 0.3f * s.x ) + ( 0.59f * s.y ) + ( 0.11f * s.z );
		return lum * s;
	}

	float4 main( PS_INPUT i ) : SV_Target
	{
		float3 s0, s1, s2, s3;

		// Sample 4 taps
		s0 = Shape( GammaToLinear( tex2D( TexSampler, i.coordTap0.xy ) ).xyz );
		s1 = Shape( GammaToLinear( tex2D( TexSampler, i.coordTap1.xy ) ).xyz );
		s2 = Shape( GammaToLinear( tex2D( TexSampler, i.coordTap2.xy ) ).xyz );
		s3 = Shape( GammaToLinear( tex2D( TexSampler, i.coordTap3.xy ) ).xyz );

		float3 avgColor = ( s0 + s1 + s2 + s3 ) * 0.25f;
		return dx9_output( float4( avgColor, 1.0f ), i.fragCoord, i.fog );
	}
#endif
