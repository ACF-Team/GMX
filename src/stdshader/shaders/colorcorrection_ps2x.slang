// DYNAMIC: "NUM_LOOKUPS" "0..4"

// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler3D ColorCorrectionVolumeTexture0;
DX9_SAMPLER( 2 ) Sampler3D ColorCorrectionVolumeTexture1;
DX9_SAMPLER( 3 ) Sampler3D ColorCorrectionVolumeTexture2;
DX9_SAMPLER( 4 ) Sampler3D ColorCorrectionVolumeTexture3;

#define ColorCorrectionDefaultWeight c[0].x
#define ColorCorrectionVolumeWeight0 c[1].x
#define ColorCorrectionVolumeWeight1 c[2].x
#define ColorCorrectionVolumeWeight2 c[3].x
#define ColorCorrectionVolumeWeight3 c[4].x

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord : TEXCOORD0;
};
	   
float4 main( PS_INPUT i ) : SV_Target
{
	float4 baseColor = tex2D( BaseTextureSampler, i.baseTexCoord.xy );
	
	// NOTE: This code requires the color correction texture to be 32 units to be correct.
	// This code will cause (0,0,0) to be read from 0.5f/32
	// and (1,1,1) to be read from 31.5f/32
	float4 offsetBaseColor = baseColor*( 31.0f / 32.0f ) + ( 0.5f / 32.0f );

	float4 outColor = float4( 0.0f, 0.0f, 0.0f, baseColor.a ); 
	outColor.rgb = baseColor.rgb * ColorCorrectionDefaultWeight;
	if (NUM_LOOKUPS > 0)
	{
		outColor.rgb += tex3D( ColorCorrectionVolumeTexture0, offsetBaseColor.rgb ).rgb * ColorCorrectionVolumeWeight0;
		if (NUM_LOOKUPS > 1)
		{
			outColor.rgb += tex3D( ColorCorrectionVolumeTexture1, offsetBaseColor.rgb ).rgb * ColorCorrectionVolumeWeight1;
			if (NUM_LOOKUPS > 2)
			{
				outColor.rgb += tex3D( ColorCorrectionVolumeTexture2, offsetBaseColor.rgb ).rgb * ColorCorrectionVolumeWeight2;
				if (NUM_LOOKUPS > 3)
				{
					outColor.rgb += tex3D( ColorCorrectionVolumeTexture3, offsetBaseColor.rgb ).rgb * ColorCorrectionVolumeWeight3;
				}
			}
		}
	}

	return dx9_output( FinalOutput( outColor, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
