// GMX's sun, which gmx_shaderapi gives every draw (vkdxso.h's GmxSun_t): its direction and colour, and the shadow
// cascades it renders before each view. Positions are in the frame the engine draws in

#ifndef GMX_SUN_SLANG
#define GMX_SUN_SLANG

[[vk::binding( 23, 0 )]] cbuffer GmxSun
{
	float4 gmx_sunDirection;		// xyz towards the sun, w 1 while the cascades are bound
	float4 gmx_sunColour;			// rgb the sun's light in the lightmaps' units, w 1 / the lightmaps' scale
	float4 gmx_sunCascades[12];		// three rows a cascade: u, v and depth
	float4 gmx_sunTexel;			// each cascade's texel, in units
	float4 gmx_sunMode;				// x: 0 lit, 1 visibility only, 2 visibility tinted by cascade, 3 N.L; y: 1 when the lightmaps leave the sun out; w: how many of the first cascades have plants' leaves on gmx_leaves
	float4 gmx_sunEngineSun;		// the engine's own sun, for the shader API
	float4 gmx_sunQuality;			// x 1 / the cascades' resolution, y the taps each lookup takes, z the cascades drawn, w how much of one's side goes over into the next
	float4 gmx_sky;					// rgb the sky's light on a surface facing up, in the lightmaps' units, w 1 where it's in place of the lightmaps
	float4 gmx_ground;				// rgb the light on one facing down
};

[[vk::binding( 24, 0 )]] Sampler2DShadow gmx_sunCascade0;
[[vk::binding( 25, 0 )]] Sampler2DShadow gmx_sunCascade1;
[[vk::binding( 26, 0 )]] Sampler2DShadow gmx_sunCascade2;
[[vk::binding( 27, 0 )]] Sampler2DShadow gmx_sunCascade3;

#define GMX_SUN_CASCADES 4

// How much light plants' leaves take, in the first cascades' squares: x all of it, yz times where along the light it's taken, on a circle
// GMX_LEAVES_ROUND units long, w times that place over 65536. Smooth as it is, where a leaf in a cascade is either there or not
[[vk::binding( 6, 1 )]] Sampler2DArray gmx_leaves;
#define GMX_LEAVES_ROUND 8192.0
// From a cascade's near end to its middle: gmx's SunCasterReach and zNear
#define GMX_LEAVES_MIDDLE 65535.0

// a disc of taps, a texel and a half across, turned per quarter texel of the cascade so its steps become noise that
// stays put on the ground as the view moves
// The first four are the furthest apart: when they agree the rest does
static const float2 gmx_sunTaps[12] = {
	float2( 0.962, -0.195 ), float2( 0.185, -0.893 ), float2( -0.840, -0.074 ), float2( 0.519, 0.767 ),
	float2( -0.696, 0.457 ), float2( -0.792, -0.598 ), float2( 0.473, -0.480 ), float2( -0.326, -0.406 ),
	float2( 0.507, 0.064 ), float2( 0.896, 0.412 ), float2( -0.322, -0.933 ), float2( -0.203, 0.621 ) };
// the low quality's four
static const float2 gmx_sunTapsLow[4] = { float2( -0.6, -0.2 ), float2( 0.2, -0.6 ), float2( 0.6, 0.2 ), float2( -0.2, 0.6 ) };

float GmxSunCompare( int cascade, float2 uv, float depth )
{
	if ( cascade == 0 )
		return gmx_sunCascade0.SampleCmpLevelZero( uv, depth );
	if ( cascade == 1 )
		return gmx_sunCascade1.SampleCmpLevelZero( uv, depth );
	if ( cascade == 2 )
		return gmx_sunCascade2.SampleCmpLevelZero( uv, depth );
	return gmx_sunCascade3.SampleCmpLevelZero( uv, depth );
}

// The face's own normal, from how the position changes across the pixel, turned to the eye
float3 GmxFaceNormal( float3 position, float3 eye )
{
	float3 n = normalize( cross( ddx( position ), ddy( position ) ) );
	return dot( n, eye - position ) < 0.0 ? -n : n;
}

// How much of the light there's where the sun is that high, x the sun's and y the sky's. A planet's own by day is what's taken off at
// night: the rest is worked out for the hour already
float2 GmxDay( float rise )
{
	return lerp( float2( 1.0, 1.0 ), float2( smoothstep( -0.02, 0.25, rise ), smoothstep( -0.15, 0.4, rise ) ), dx9_bend[3].zw );
}

// The sun as a place on land that's bent to a planet has it, by its own up, east and north. x how much of the sun's light gets there, y of
// the sky's. For land that isn't bent it's the same everywhere
float3 GmxSunAt( float3 position, float3 eye, out float2 day )
{
	day = float2( 1.0, 1.0 );
	float3 sun = gmx_sunDirection.xyz;
	if ( dx9_bend[0].w <= 0.0 )
		return sun;
	float2 around = ( position.xy - eye.xy ) / dx9_bend[1].w;
	float sinE = sin( around.x ), cosE = cos( around.x ), sin0 = dx9_bend[3].x, cos0 = dx9_bend[3].y;
	float sinN = sin0 * cos( around.y ) + cos0 * sin( around.y ), cosN = cos0 * cos( around.y ) - sin0 * sin( around.y );
	float3 up = float3( cosN * sinE, sinN * cos0 - cosN * sin0 * cosE, sinN * sin0 + cosN * cos0 * cosE );
	float3 east = float3( cosE, sin0 * sinE, -cos0 * sinE ), north = cross( up, east );
	float rise = dot( sun, up );
	day = GmxDay( rise );
	return normalize( lerp( sun, float3( dot( sun, east ), dot( sun, north ), rise ), dx9_bend[0].w ) );
}

// How much of it gets through the leaves over a place that far along the light
float GmxThroughLeaves( float4 taken, float along )
{
	if ( taken.x < 0.004 )
		return 1.0;
	float4 mean = taken / taken.x;
	// where they are, the nearest to where they are on the whole, and how spread out
	float turn = atan2( mean.z, mean.y ) * ( GMX_LEAVES_ROUND / 6.2831853 ), whole = mean.w * 65536.0;
	float middle = turn + round( ( whole - turn ) / GMX_LEAVES_ROUND ) * GMX_LEAVES_ROUND;
	float spread = sqrt( max( -log( min( dot( mean.yz, mean.yz ), 1.0 ) ), 0.0 ) ) * ( GMX_LEAVES_ROUND / 6.2831853 );
	return exp( -taken.x * saturate( ( along - middle ) / ( 3.4 * spread + 24.0 ) + 0.5 ) );
}

float GmxSunThroughLeaves( float3 position )
{
	float lit = 1.0, left = 1.0;
	for ( int c = 0; c < int( gmx_sunMode.w ); c++ )
	{
		float4 row0 = gmx_sunCascades[c * 3 + 0], row1 = gmx_sunCascades[c * 3 + 1], row2 = gmx_sunCascades[c * 3 + 2];
		float2 uv = float2( dot( row0.xyz, position ) + row0.w, dot( row1.xyz, position ) + row1.w );
		float2 inward = min( uv, 1.0 - uv );
		float edge = min( inward.x, inward.y ) - 2.0 * gmx_sunQuality.x;
		if ( edge < 0.0 )
			continue;
		float along = ( dot( row2.xyz, position ) + row2.w ) * rsqrt( dot( row2.xyz, row2.xyz ) ) - GMX_LEAVES_MIDDLE - 0.5 * gmx_sunTexel[c] / gmx_sunQuality.x;
		float share = smoothstep( 0.0, gmx_sunQuality.w, edge );
		lit -= left * share * ( 1.0 - GmxThroughLeaves( gmx_leaves.SampleLevel( float3( uv, float( c ) ), 0.0 ), along ) );
		left *= 1.0 - share;
		if ( left <= 0.0 )
			break;
	}
	return lit;
}

// How much of the sun reaches position, 1 lit to 0 in shadow. cascade gets the first one read, -1 for none
float GmxSunVisibility( float3 position, float3 normal, out int cascade )
{
	cascade = -1;
	if ( gmx_sunDirection.w == 0.0 )
		return 1.0;
	float facing = saturate( dot( normal, gmx_sunDirection.xyz ) );
	float pitch = gmx_sunQuality.x;
	float dark = 0.0, left = 1.0;
	for ( int c = 0; c < GMX_SUN_CASCADES; c++ )
	{
		if ( c >= int( gmx_sunQuality.z ) )
			break;
		float texel = gmx_sunTexel[c];
		// off the surface by a texel or two, more as it turns from the sun
		float3 p = position + normal * texel * ( 1.0 + 1.5 * ( 1.0 - facing ) );
		float4 row0 = gmx_sunCascades[c * 3 + 0], row1 = gmx_sunCascades[c * 3 + 1], row2 = gmx_sunCascades[c * 3 + 2];
		float3 uvd = float3( dot( row0.xyz, p ) + row0.w, dot( row1.xyz, p ) + row1.w, dot( row2.xyz, p ) + row2.w );
		float2 inward = min( uvd.xy, 1.0 - uvd.xy );
		float edge = min( inward.x, inward.y ) - 2.0 * pitch;
		if ( edge < 0.0 || uvd.z > 1.0 )
			continue;
		cascade = cascade < 0 ? c : cascade;
		// a texel's worth of depth, for what the offset doesn't cover
		float depth = uvd.z - texel * length( row2.xyz );
		float2 cell = floor( uvd.xy * ( 4.0 / pitch ) );
		float angle = 6.2831853 * frac( 52.9829189 * frac( dot( cell, float2( 0.06711056, 0.00583715 ) ) ) );
		float2 turn = float2( cos( angle ), sin( angle ) );
		float lit = 0.0;
		int taps = gmx_sunQuality.y < 6.0 ? 4 : 12;
		for ( int t = 0; t < taps; t++ )
		{
			float2 tap = taps == 4 ? gmx_sunTapsLow[t] : gmx_sunTaps[t];
			float2 offset = float2( tap.x * turn.x - tap.y * turn.y, tap.x * turn.y + tap.y * turn.x ) * ( 1.5 * pitch );
			lit += GmxSunCompare( c, uvd.xy + offset, depth );
			if ( t == 3 && ( lit <= 0.0 || lit >= 4.0 ) )
				taps = 4;
		}
		// towards its edge the next one takes over
		float share = smoothstep( 0.0, gmx_sunQuality.w, edge );
		dark += left * share * ( 1.0 - lit / float( taps ) );
		left *= 1.0 - share;
		if ( left <= 0.0 )
			break;
	}
	return dark >= 1.0 ? 0.0 : ( 1.0 - dark ) * GmxSunThroughLeaves( position );
}

// The sky's light and the ground's on a surface with that normal, in the lightmaps' units
float3 GmxSkyLight( float3 normal )
{
	float length2 = dot( normal, normal );
	float up = length2 > 1e-6 ? normal.z * rsqrt( length2 ) : 1.0;
	return lerp( gmx_ground.rgb, gmx_sky.rgb, up * 0.5 + 0.5 );
}

float3 GmxSkyLight( float3 position, float3 normal, float3 eye )
{
	float2 day;
	GmxSunAt( position, eye, day );
	return GmxSkyLight( normal ) * day.y;
}

// The sun's direct light on a surface with that normal, in the lightmaps' units, 0 when the lightmaps have it already.
// A normal of zero takes the face's own
float3 GmxSunLight( float3 position, float3 normal, float3 eye )
{
	if ( gmx_sunMode.y < 0.5 )
		return float3( 0, 0, 0 );
	float3 face = GmxFaceNormal( position, eye );
	float length2 = dot( normal, normal );
	float3 n = length2 > 1e-6 ? normal * rsqrt( length2 ) : face;
	float2 day;
	float lambert = saturate( dot( n, GmxSunAt( position, eye, day ) ) ) * day.x;
	if ( lambert <= 0.0 )
		return float3( 0, 0, 0 );
	int cascade;
	return gmx_sunColour.rgb * ( lambert * GmxSunVisibility( position, face, cascade ) );
}

// How much of the sun reaches a model's point. Past the terminator, where half lambert and light warps still light it,
// the model's own faces hide it from the sun: there it goes by whether the engine found the sun reaching the model
float GmxSunModelVisibility( float visibility, float NdotL )
{
	return lerp( gmx_sunMode.z, visibility, saturate( NdotL * 8.0 ) );
}

// The sun's light reaching a model's point, before the angle it meets the surface at. 0 when the engine lights models
// with the sun itself
float3 GmxSunModelLight( float3 position, float3 eye, float NdotL )
{
	if ( gmx_sunMode.y < 0.5 )
		return float3( 0, 0, 0 );
	int cascade;
	float visibility = GmxSunVisibility( position, GmxFaceNormal( position, eye ), cascade );
	return gmx_sunColour.rgb * ( GmxSunModelVisibility( visibility, NdotL ) * GmxDay( gmx_sunDirection.z ).x );
}

// The sun on a model's vertex with that normal, as CosineTermInternal, for the shaders that light models per vertex
float3 GmxSunVertexLight( float3 position, float3 normal, bool halfLambert )
{
	if ( gmx_sunMode.y < 0.5 )
		return float3( 0, 0, 0 );
	float NdotL = dot( normal, gmx_sunDirection.xyz );
	float term = NdotL;
	if ( halfLambert )
	{
		term = term * 0.5 + 0.5;
		term = term * term;
	}
	int cascade;
	float visibility = GmxSunVisibility( position, normal, cascade );
	return gmx_sunColour.rgb * ( max( 0.0, term ) * GmxSunModelVisibility( visibility, NdotL ) * GmxDay( gmx_sunDirection.z ).x );
}

#ifndef DX9_VERTEX_SHADER
// What a water material's own colour is lit by, which is as bright at any hour without an atmosphere
float3 GmxWaterLight()
{
	return gmx_sky.w == 0.0 ? float3( 1.0, 1.0, 1.0 ) : saturate( gmx_sky.rgb * GmxDay( gmx_sunDirection.z ).y + gmx_sunColour.rgb * ( saturate( gmx_sunDirection.z ) * GmxDay( gmx_sunDirection.z ).x ) );
}

// The sun on waves that are too small to see. eye is the way to the eye
float3 GmxSunOnWater( float3 eye, float3 normal )
{
	if ( gmx_sky.w == 0.0 )
		return float3( 0.0, 0.0, 0.0 );
	// how steep they are, C. Cox and W. Munk, in a light wind
	const float steep = 0.02;
	float up = max( dot( normalize( eye + gmx_sunDirection.xyz ), normalize( normal ) ), 0.05 );
	float share = exp( ( 1.0 - 1.0 / ( up * up ) ) / steep ) / ( 4.0 * 3.14159265 * steep * max( eye.z, 0.12 ) );
	float3 light = 0.6 * gmx_sunColour.rgb * ( share * GmxDay( gmx_sunDirection.z ).x );
	return light / ( 1.0 + light );
}
#endif

// What the debug modes draw in place of the surface's colour
float3 GmxSunDebugColour( float visibility, int cascade )
{
	if ( gmx_sunMode.x < 1.5 )
		return float3( visibility, visibility, visibility );
	float3 tint = cascade == 0 ? float3( 1.0, 0.35, 0.35 ) : cascade == 1 ? float3( 0.35, 1.0, 0.35 ) : cascade == 2 ? float3( 0.35, 0.35, 1.0 ) : cascade == 3 ? float3( 1.0, 1.0, 0.35 ) : float3( 1.0, 1.0, 1.0 );
	return tint * ( 0.25 + 0.75 * visibility );
}

#endif
