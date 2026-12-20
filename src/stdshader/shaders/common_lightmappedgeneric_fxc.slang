// common_lightmappedgeneric_fxc.h, the PC half

#ifndef COMMON_LIGHTMAPPEDGENERIC_FXC_SLANG
#define COMMON_LIGHTMAPPEDGENERIC_FXC_SLANG

void GetBaseTextureAndNormal( Sampler2D base, Sampler2D base2, Sampler2D bump, bool bBase2, bool bBump, float3 coords, float3 vWeights,
							 out float4 vResultBase, out float4 vResultBase2, out float4 vResultBump )
{
	vResultBase = 0;
	vResultBase2 = 0;
	vResultBump = 0;

	if ( !bBump )
	{
		vResultBump = float4(0, 0, 1, 1);
	}

	if ( SEAMLESS )
	{
		vResultBase  += vWeights.x * tex2D( base, coords.zy );
		if ( bBase2 )
		{
			vResultBase2 += vWeights.x * tex2D( base2, coords.zy );
		}
		if ( bBump )
		{
			vResultBump  += vWeights.x * tex2D( bump, coords.zy );
		}

		vResultBase  += vWeights.y * tex2D( base, coords.xz );
		if ( bBase2 )
		{
			vResultBase2 += vWeights.y * tex2D( base2, coords.xz );
		}
		if ( bBump )
		{
			vResultBump  += vWeights.y * tex2D( bump, coords.xz );
		}

		vResultBase  += vWeights.z * tex2D( base, coords.xy );
		if ( bBase2 )
		{
			vResultBase2 += vWeights.z * tex2D( base2, coords.xy );
		}
		if ( bBump )
		{
			vResultBump  += vWeights.z * tex2D( bump, coords.xy );
		}
	}
	else
	{
		vResultBase  = tex2D( base, coords.xy );
		if ( bBase2 )
		{
			vResultBase2 = tex2D( base2, coords.xy );
		}
		if ( bBump )
		{
			vResultBump  = tex2D( bump, coords.xy );
		}
	}
}

float3 LightMapSample( Sampler2D LightmapSampler, float2 vTexCoord )
{
	return tex2D( LightmapSampler, vTexCoord ).xyz;
}

#endif
