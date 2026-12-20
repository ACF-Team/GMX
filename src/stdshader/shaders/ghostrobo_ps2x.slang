// GMod's own (GhostRobo), no source. Written from its compiled shader, it's skin_ps20b plus the effects at the end.
// STATIC: "CONVERT_TO_SRGB"			"0..0"
// STATIC: "CUBEMAP"					"0..1"
// STATIC: "SELFILLUM"					"0..1"
// STATIC: "SELFILLUMFRESNEL"			"0..1"
// STATIC: "FLASHLIGHT"					"0..1"
// STATIC: "LIGHTWARPTEXTURE"			"0..1"
// STATIC: "PHONGWARPTEXTURE"			"0..1"
// STATIC: "WRINKLEMAP"					"0..1"
// STATIC: "NOISETEXTURE"				"0..1"
// STATIC: "RIMLIGHT"					"0..1"
// STATIC: "FASTPATH_NOBUMP"			"0..1"
// STATIC: "BLENDTINTBYBASEALPHA"		"0..1"
// STATIC: "FEETFADE"					"0..1"
// STATIC: "RASTERBARS"					"0..1"
// STATIC: "NOISE"						"0..1"
// STATIC: "GLITCH"						"0..1"

// DYNAMIC: "WRITEWATERFOGTODESTALPHA"	"0..1"
// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "NUM_LIGHTS"				"0..4"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]

// SKIP: ($PIXELFOGTYPE == 0) && ($WRITEWATERFOGTODESTALPHA != 0)
// GMod's vcs only has these
// SKIP: $FLASHLIGHT
// SKIP: $FASTPATH_NOBUMP
// SKIP: ( $SELFILLUM == 0 ) && ( $SELFILLUMFRESNEL == 1 )
// SKIP: ( $BLENDTINTBYBASEALPHA ) && ( $SELFILLUM )
// SKIP: $NOISETEXTURE && !$NOISE
// SKIP: $NOISE && ( $PHONGWARPTEXTURE || $WRINKLEMAP )
// SKIP: !$NOISE && $GLITCH && !$RASTERBARS
// SKIP: !$NOISE && $RASTERBARS && ( $BLENDTINTBYBASEALPHA != ( $FEETFADE != $GLITCH ) )
// SKIP: !$NOISE && ( $PHONGWARPTEXTURE || $WRINKLEMAP ) && ( $GLITCH || ( $RASTERBARS != $FEETFADE ) || ( $RASTERBARS != $BLENDTINTBYBASEALPHA ) )
// SKIP: ( $CUBEMAP || $SELFILLUM || $LIGHTWARPTEXTURE || $PHONGWARPTEXTURE || $WRINKLEMAP || $NOISETEXTURE || $RIMLIGHT || $BLENDTINTBYBASEALPHA || $FEETFADE || $RASTERBARS || $NOISE || $GLITCH ) [ps20]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"
#include "common_vertexlitgeneric_dx9.slang"

#define g_SelfIllumTint_and_DetailBlendFactor	c[PSREG_SELFILLUMTINT]
#define g_SelfIllumScaleBiasExpBrightness		c[PSREG_SELFILLUM_SCALE_BIAS_EXP]
#define g_DiffuseModulation						c[PSREG_DIFFUSE_MODULATION]
#define g_EnvmapTint_ShadowTweaks				c[PSREG_ENVMAP_TINT__SHADOW_TWEAKS]		// w controls spec mask
#define g_EnvMapFresnel							c[PSREG_ENVMAP_FRESNEL__SELFILLUMMASK]	// x is envmap fresnel ... w is selfillummask control
#define g_EyePos_SpecExponent					c[PSREG_EYEPOS_SPEC_EXPONENT]
#define g_FlashlightAttenuationFactors_RimMask	c[PSREG_FLASHLIGHT_ATTENUATION]			// x rim mask control, y time, z damage, w glitch
#define g_FlashlightPos_RimBoost				c[PSREG_FLASHLIGHT_POSITION_RIM_BOOST]	// xyz noise color, w rim boost
#define g_FresnelSpecParams						c[PSREG_FRESNEL_SPEC_PARAMS]			// xyz are fresnel, w is specular boost
#define g_SpecularRimParams						c[PSREG_SPEC_RIM_PARAMS]				// xyz are specular tint color, w is rim power
#define g_ShaderControls						c[27]
#define	g_fRimBoost						g_FlashlightPos_RimBoost.w
#define g_NoiseColor					g_FlashlightPos_RimBoost.xyz
#define g_FresnelRanges					g_FresnelSpecParams.xyz
#define g_SpecularBoost					g_FresnelSpecParams.w
#define g_SpecularTint					g_SpecularRimParams.xyz
#define g_RimExponent					g_SpecularRimParams.w
#define g_RimMaskControl				g_FlashlightAttenuationFactors_RimMask.x
#define g_Time							g_FlashlightAttenuationFactors_RimMask.y
#define g_Damage						g_FlashlightAttenuationFactors_RimMask.z
#define g_Glitch						g_FlashlightAttenuationFactors_RimMask.w
#define g_SelfIllumMaskControl			g_EnvMapFresnel.w
#define g_fBaseMapAlphaPhongMask		g_ShaderControls.x
#define g_fTintReplacementControl		g_ShaderControls.z
#define g_fInvertPhongMask				g_ShaderControls.w

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;		// Base map, selfillum in alpha
DX9_SAMPLER( 1 ) Sampler2D SpecularWarpSampler;		// Specular warp sampler (for iridescence etc)
DX9_SAMPLER( 2 ) Sampler2D DiffuseWarpSampler;		// Lighting warp sampler (1D texture for diffuse lighting modification)
DX9_SAMPLER( 3 ) Sampler2D NormalMapSampler;		// Normal map, specular mask in alpha
DX9_SAMPLER( 7 ) Sampler2D SpecExponentSampler;		// Specular exponent map
DX9_SAMPLER( 8 ) SamplerCube EnvmapSampler;			// Cubic environment map

DX9_SAMPLER( 9 ) Sampler2D WrinkleSampler;			// Compression base
DX9_SAMPLER( 10 ) Sampler2D StretchSampler;			// Expansion base
DX9_SAMPLER( 11 ) Sampler2D NormalWrinkleSampler;	// Compression base
DX9_SAMPLER( 12 ) Sampler2D NormalStretchSampler;	// Expansion base

DX9_SAMPLER( 13 ) Sampler2D NoiseSampler;

DX9_SAMPLER( 14 ) Sampler2D SelfIllumMaskSampler;	// selfillummask

struct PS_INPUT
{
	float4 fragCoord						: SV_Position;
	float4 fog								: FOG;

	float4 baseTexCoordDetailTexCoord		: TEXCOORD0; // xy=base zw=detail
	float4 lightAtten						: TEXCOORD1; // Scalar light attenuation factors for FOUR lights
	float4 worldVertToEyeVector				: TEXCOORD2; // w is the model space height
	float4 worldTangentS					: TEXCOORD3;
	float4 worldTangentT					: TEXCOORD4;
	float4 worldNormal						: TEXCOORD5;
	float4 worldPos_atten3					: TEXCOORD6;
	float4 projPos_fWrinkleWeight			: TEXCOORD7;
};

float4 main( PS_INPUT i ) : SV_Target
{
#ifdef SHADER_MODEL_PS_2_0
	return dx9_output( float4( 0, 0, 0, 0 ), i.fragCoord, i.fog );
#else
	bool bDoDiffuseWarp = LIGHTWARPTEXTURE ? true : false;
	bool bDoSpecularWarp = PHONGWARPTEXTURE ? true : false;
	bool bSelfIllum = SELFILLUM ? true : false;
	bool bDoRimLighting = RIMLIGHT ? true : false;
	bool bCubemap = CUBEMAP ? true : false;
	bool bBlendTintByBaseAlpha = BLENDTINTBYBASEALPHA ? true : false;
	int nNumLights = NUM_LIGHTS;
	// no ghost effects with these
	bool bGhost = !( WRITEWATERFOGTODESTALPHA && ( PIXELFOGTYPE == PIXEL_FOG_TYPE_HEIGHT ) ) && !PHONGWARPTEXTURE && !WRINKLEMAP;

	float3 cAmbientCube[6];
	Dx9AmbientCube( PSREG_AMBIENT_CUBE, cAmbientCube );
	PixelShaderLightInfo cLightInfo[3];
	Dx9PixelShaderLightInfo( PSREG_LIGHT_INFO_ARRAY, cLightInfo );

	float fWrinkleWeight = i.projPos_fWrinkleWeight.w;
	float3 vWorldPos = i.worldPos_atten3.xyz;
	float  atten3 = i.worldPos_atten3.w;
	float flHeight = i.worldVertToEyeVector.w;

	float4 vLightAtten = float4( i.lightAtten.xyz, atten3 );

	float flWrinkleAmount = 0, flStretchAmount = 0, flTextureAmount = 0;
	if ( WRINKLEMAP )
	{
		flWrinkleAmount = saturate( -fWrinkleWeight );					// One of these two is zero
		flStretchAmount = saturate(  fWrinkleWeight );					// while the other is in the 0..1 range

		flTextureAmount = 1.0f - flWrinkleAmount - flStretchAmount;		// These should sum to one
	}

	float4 baseColor = tex2D( BaseTextureSampler, i.baseTexCoordDetailTexCoord.xy );
	if ( WRINKLEMAP )
	{
		float4 wrinkleColor = tex2D( WrinkleSampler, i.baseTexCoordDetailTexCoord.xy );
		float4 stretchColor = tex2D( StretchSampler, i.baseTexCoordDetailTexCoord.xy );

		// Apply wrinkle blend to only RGB.  Alpha comes from the base texture
		baseColor.rgb = flTextureAmount * baseColor.rgb + flWrinkleAmount * wrinkleColor.rgb +  flStretchAmount * stretchColor.rgb;
	}

	float3 vEyeDir = normalize( i.worldVertToEyeVector.xyz );
	float3 vRimAmbientCubeColor = PixelShaderAmbientLight( vEyeDir, cAmbientCube );

	float3 worldSpaceNormal, tangentSpaceNormal;
	float fSpecMask = 1.0f;
	float4 normalTexel = tex2D( NormalMapSampler, i.baseTexCoordDetailTexCoord.xy );

	if ( WRINKLEMAP )
	{
		float4 wrinkleNormal = tex2D( NormalWrinkleSampler,	i.baseTexCoordDetailTexCoord.xy );
		float4 stretchNormal = tex2D( NormalStretchSampler,	i.baseTexCoordDetailTexCoord.xy );
		normalTexel = flTextureAmount * normalTexel + flWrinkleAmount * wrinkleNormal + flStretchAmount * stretchNormal;
	}

	if ( FASTPATH_NOBUMP == 0 )
	{
		tangentSpaceNormal = lerp( 2.0f * normalTexel.xyz - 1.0f, float3(0, 0, 1), g_fBaseMapAlphaPhongMask );
		fSpecMask = lerp( normalTexel.a, baseColor.a, g_fBaseMapAlphaPhongMask );
	}
	else
	{
		tangentSpaceNormal = float3(0, 0, 1);
		fSpecMask = baseColor.a;
	}

	// mul( tangentSpaceTranspose, tangentSpaceNormal ) on the columns, in fxc's order
	float3 vTangentNormal = i.worldTangentS.xyz * tangentSpaceNormal.x + i.worldTangentT.xyz * tangentSpaceNormal.y;
	worldSpaceNormal = normalize( i.worldNormal.xyz * tangentSpaceNormal.z + vTangentNormal );

	float fFresnelRanges = Fresnel( worldSpaceNormal, vEyeDir, g_FresnelRanges );
	float fRimFresnel = Fresnel4( worldSpaceNormal, vEyeDir );

	// Break down reflect so that we can share dot(worldSpaceNormal,vEyeDir) with fresnel terms
	float3 vReflect = 2 * worldSpaceNormal * dot(worldSpaceNormal, vEyeDir) - vEyeDir;

	// Summation of diffuse illumination from all local lights
	// the normalize cubemap is only read on ps20, EnvmapSampler stands in for it
	float3 diffuseLighting = PixelShaderDoLighting( vWorldPos, worldSpaceNormal,
		float3( 0.0f, 0.0f, 0.0f ), false, true, vLightAtten,
		cAmbientCube, EnvmapSampler, nNumLights, cLightInfo, true,

		// These parameters aren't passed by generic shaders:
		false, 1.0f,
		bDoDiffuseWarp, DiffuseWarpSampler );

	float3 envMapColor = float3( 0.0f, 0.0f, 0.0f );
	if( bCubemap )
	{
		// Mask is either normal map alpha or base map alpha
		float fEnvMapMask;
		if ( SELFILLUMFRESNEL == 1 ) // This is to match the 2.0 version of vertexlitgeneric
			fEnvMapMask = lerp( baseColor.a, g_fInvertPhongMask, g_EnvmapTint_ShadowTweaks.w );
		else
			fEnvMapMask = lerp( baseColor.a, fSpecMask, g_EnvmapTint_ShadowTweaks.w );

		envMapColor = (ENV_MAP_SCALE *
						lerp(1, fFresnelRanges, g_EnvMapFresnel.x) *
						lerp(fEnvMapMask, 1-fEnvMapMask, g_fInvertPhongMask)) *
						texCUBE( EnvmapSampler, vReflect ).xyz *
						g_EnvmapTint_ShadowTweaks.xyz;
	}

	float3 specularLighting = float3( 0.0f, 0.0f, 0.0f );
	float3 rimLighting = float3( 0.0f, 0.0f, 0.0f );

	float3 vSpecularTint = 1;
	float fRimMask = 0;
	float fSpecExp = 1;

	if ( FASTPATH_NOBUMP == 0 )
	{
		float4 vSpecExpMap = tex2D( SpecExponentSampler, i.baseTexCoordDetailTexCoord.xy );

		fRimMask = lerp( 1.0f, vSpecExpMap.a, g_RimMaskControl );						// Select rim mask

		// If the exponent passed in as a constant is zero, use the value from the map as the exponent
		fSpecExp = (g_EyePos_SpecExponent.w >= 0.0) ? g_EyePos_SpecExponent.w : (1.0f + 149.0f * vSpecExpMap.r);

		// If constant tint is negative, tint with albedo, based upon scalar tint map
		vSpecularTint = lerp( float3(1.0f, 1.0f, 1.0f), baseColor.rgb, vSpecExpMap.g );
		vSpecularTint = (g_SpecularTint.r >= 0.0) ? g_SpecularTint.rgb : vSpecularTint;
	}
	else
	{
		fSpecExp = max(g_EyePos_SpecExponent.w, 0);
	}

	float3 albedo = baseColor.rgb;

	// Summation of specular from all local lights besides the flashlight
	PixelShaderDoSpecularLighting( vWorldPos, worldSpaceNormal,
		fSpecExp, vEyeDir, vLightAtten,
		nNumLights, cLightInfo, false, 1.0f, bDoSpecularWarp,
		SpecularWarpSampler, fFresnelRanges, bDoRimLighting, g_RimExponent,

		// Outputs
		specularLighting, rimLighting );

	// If we didn't already apply Fresnel to specular warp, modulate the specular
	if ( !bDoSpecularWarp )
		fSpecMask *= fFresnelRanges;

	// Modulate with spec mask, boost and tint
	specularLighting *= fSpecMask * g_SpecularBoost;

	if (bBlendTintByBaseAlpha)
	{
		float3 tintedColor = albedo * g_DiffuseModulation.rgb;
		tintedColor = lerp(tintedColor, g_DiffuseModulation.rgb, g_fTintReplacementControl);
		albedo = lerp(albedo, tintedColor, baseColor.a);
	}
	else
	{
		albedo = albedo * g_DiffuseModulation.rgb;
	}

	float3 diffuseComponent = albedo * diffuseLighting;
	if ( bSelfIllum )
	{
		if ( SELFILLUMFRESNEL == 1 ) // To free up the constant register...see top of file
		{
			// This will apply a Fresnel term based on the vertex normal (not the per-pixel normal!) to help fake and internal glow look
			float3 vVertexNormal = normalize( i.worldNormal.xyz );
			float flSelfIllumFresnel = ( pow( saturate( dot( vVertexNormal.xyz, vEyeDir.xyz ) ), g_SelfIllumScaleBiasExpBrightness.z ) * g_SelfIllumScaleBiasExpBrightness.x ) + g_SelfIllumScaleBiasExpBrightness.y;
			diffuseComponent = lerp( diffuseComponent, g_SelfIllumTint_and_DetailBlendFactor.rgb * albedo * g_SelfIllumScaleBiasExpBrightness.w, baseColor.a * saturate( flSelfIllumFresnel ) );
		}
		else
		{
			float3 vSelfIllumMask = tex2D( SelfIllumMaskSampler, i.baseTexCoordDetailTexCoord.xy ).xyz;
			vSelfIllumMask = lerp( baseColor.aaa, vSelfIllumMask, g_SelfIllumMaskControl );
			diffuseComponent = lerp( diffuseComponent, g_SelfIllumTint_and_DetailBlendFactor.rgb * albedo, vSelfIllumMask );
		}

		diffuseComponent = max( 0.0f, diffuseComponent );
	}

	if ( bDoRimLighting )
	{
		float fRimMultiply = fRimMask * fRimFresnel; // both unit range: [0, 1]

		// Add in rim light modulated with tint, mask and traditional Fresnel (not using Fresnel ranges)
		rimLighting *= fRimMultiply;

		// Fold rim lighting into specular term by using the max so that we don't really add light twice...
		specularLighting = max( specularLighting, rimLighting );

		// Add in view-ray lookup from ambient cube
		specularLighting += (vRimAmbientCubeColor * g_fRimBoost) * saturate(fRimMultiply * worldSpaceNormal.z);
	}

	// Ghost brightness on the diffuse, specular brightens the raster bars
	float flAlpha = 1;
	if ( bGhost )
	{
		if ( RASTERBARS )
		{
			float flBarPos = frac( flHeight );
			float flBar = saturate( flBarPos * ( 1 - flBarPos ) * 4 + dot( specularLighting * vSpecularTint, float3( 0.298999995, 0.587000012, 0.114 ) ) );
			diffuseComponent *= saturate( flBar * 0.5 + 0.200000003 );
			flAlpha = saturate( flBar * 0.200000003 + 0.5 );
		}
		else if ( !NOISE )
		{
			diffuseComponent *= 0.5;
			specularLighting *= 0.5;
			flAlpha = 0.5;
		}
	}

	float3 result = specularLighting*vSpecularTint + envMapColor + diffuseComponent;
	float4 final = float4( result, flAlpha );

	if ( bGhost )
	{
		if ( NOISE )
		{
			float flPulse = frac( g_Time * 0.5 );
			flPulse = flPulse * ( 1 - flPulse );
			float flBand = frac( ( flHeight * 0.00999999978 - g_Time * 0.100000001 ) * 3 );
			float flStart = g_Damage * 0.5 + 0.100000001;
			float flG = flBand * ( 1.0 / flStart );
			float q = flPulse * ( ( flG * ( flBand * -( 1.0 / flStart ) + 1 ) ) * 4 );
			float flAmount = q + q;
			if ( GLITCH )
				flAmount = q * 2 + ( q * g_Glitch ) * 2;
			// d3d9's cmp, NaN takes the noise
			flAmount = ( flBand - flStart >= 0 ) ? 0 : flAmount;
			if ( NOISETEXTURE )
			{
				float3 vNoise = tex2D( NoiseSampler, float2( i.baseTexCoordDetailTexCoord.z, g_Time ) ).rgb;
				flAmount -= dot( vNoise, float3( 0.298999995, 0.587000012, 0.114 ) );
			}
			flAmount = saturate( flAmount );

			float flNoise = frac( ( i.baseTexCoordDetailTexCoord.x - frac( g_Time ) ) * 1044304.31 ) + frac( i.baseTexCoordDetailTexCoord.y * 644453.688 );
			flNoise = saturate( flNoise - 1 );
			float3 vNoisy = ( flNoise * g_NoiseColor - final.rgb ) * flAmount + final.rgb;
			final.rgb = ( -flAmount >= 0 ) ? final.rgb : vNoisy;
		}

		if ( FEETFADE )
		{
			float flFade = saturate( flHeight * 0.0333333351 );
			flFade = flFade * flFade;
			final = ( flHeight - 30 >= 0 ) ? final : final * flFade;
		}
	}

	return dx9_output( final, i.fragCoord, i.fog );
#endif
}
