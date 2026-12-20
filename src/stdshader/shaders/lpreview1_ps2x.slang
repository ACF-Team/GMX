// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]
// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#define HDRENABLED 0
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D AlbedoSampler;
DX9_SAMPLER( 1 ) Sampler2D NormalSampler;
DX9_SAMPLER( 2 ) Sampler2D PositionSampler;
DX9_SAMPLER( 3 ) Sampler2D AccBuf_In;

#define EyePosition c[10]

#define Light_origin c[0]
#define INNER_COS (Light_origin.w)
#define OUTER_COS (Light_dir.w)

#define Light_dir c[1]

#define Light_attn c[2]
#define QUADRATIC_ATTN (Light_attn.x)
#define LINEAR_ATTN (Light_attn.y)
#define CONSTANT_ATTN (Light_attn.z)
#define SCALE_FACTOR (Light_attn.w)

#define Light_color c[3].xyz

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;
	float4 texCoord				: TEXCOORD0;
};


float Lerp5(float f1, float f2, float i1, float i2, float x)
{
  return f1+(f2-f1)*(x-i1)/(i2-i1);
}

float4 main( PS_INPUT i ) : SV_Target
{
	float4 normal=tex2D( NormalSampler, i.texCoord.xy );
	float4 albedo=tex2D( AlbedoSampler, i.texCoord.xy );
	float4 pos=tex2D( PositionSampler, i.texCoord.xy );
	float3 old_acc=tex2D( AccBuf_In, i.texCoord.xy ).xyz;
//	pos.xyz+=EyePosition.xyz;

	float3 ldir=Light_origin.xyz-pos.xyz;
	float dist=sqrt(dot(ldir,ldir));
	ldir=normalize(ldir);
	float spot_dot=dot(ldir,-Light_dir.xyz);
	float3 ret=Light_color*0.09*albedo.xyz;         // ambient
	float dist_falloff=(SCALE_FACTOR/(QUADRATIC_ATTN*dist*dist+LINEAR_ATTN*dist+CONSTANT_ATTN));
 	if (spot_dot>OUTER_COS)
 	{
		float falloff=1;
		if (spot_dot<INNER_COS)
		{
			falloff=Lerp5(1,0,INNER_COS,OUTER_COS,spot_dot);
		}
		float dotprod=max(0,dot(ldir.xyz,normal.xyz));
		ret+=dotprod*falloff*(Light_color*albedo.xyz);
	}
	else
		dist_falloff=min(1,dist_falloff);
	ret*=dist_falloff;
//	ret=float3(1,0,0);
	return dx9_output( FinalOutput( float4(ret+old_acc,1), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
