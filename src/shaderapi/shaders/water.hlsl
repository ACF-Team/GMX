// Water's surface over what's under it (vkwater.cpp). In HLSL and not GLSL: glslang takes it too, and it's what shaders for the
// game are written in

struct SunAt
{
	float4 direction;		// xyz towards the sun, w 1 while its cascades are bound
	float4 color;
	float4 cascades[12];
	float4 texel;
	float4 mode;
	float4 engineSun;
	float4 quality;
	float4 sky;
	float4 ground;
};

[[vk::binding( 0 )]] cbuffer View
{
	float4 view_across;		// the view's own ways in the world, w its half size one unit ahead
	float4 view_up;
	float4 view_ahead;
	float4 view_middle;		// xy where ahead is in it, zw 1 / the size of the picture of what's behind
	float4 view_port;		// its corner and size, in pixels
	float4 view_depths;		// how far ahead a depth is: x / ( depth - y ), endless from z on. w how many samples it has
	float4 view_light;		// x what colours are multiplied by, y 1 for linear ones, z how far they're dithered, w the time in seconds
	float4 view_ground[3];	// two ways along flat water and up from it
	float4 view_depthRow;
	float4 view_air, view_airPixel, view_airRay, view_airVolume;	// vkdxso.h's DxsoState_t's
	float4 view_airShell[2], view_airLand[2], view_airSky[3], view_airWorld[3];
	float4 view_bend[5];
	SunAt sun;
};

[[vk::binding( 1 )]] cbuffer Material
{
	float4 water_color;		// GmxWaterLook's
	float4 water_clear;
	float4 water_ripples;
	float4 water_tint;
	float4 water_foamColor;
	float4 water_foam;
	float4 water_spare[2];
	float4 water_ripple[4];	// a size of ripples: from units to its texture turned, and where the view's origin is in it
	float4 water_foamAt;
	int4 water_has;			// what of its textures there is
};

#ifdef VERTEX

struct Out
{
	float4 at : SV_Position;
	float3 place : TEXCOORD0;
};

static const int PIECES = 8;

// dx9.slang's dx9_bent, of a place's way across, up and ahead in the view
float3 Bent( float3 v )
{
	if ( view_bend[0].w <= 0.0 )
		return v;
	float3 d = float3( dot( view_bend[1].xyz, v ), dot( view_bend[2].xyz, v ), dot( view_bend[0].xyz, v ) );
	const float share = view_bend[0].w * smoothstep( 0.1, 0.5, length( d ) / view_bend[2].w );
	if ( share <= 0.0 )
		return v;
	const float r = view_bend[1].w + view_bend[2].w + d.z;
	const float2 around = d.xy / view_bend[1].w;
	float2 half_ = sin( around * 0.5 );
	half_ *= 2.0 * half_;
	const float over = view_bend[3].y * cos( around.y ) - view_bend[3].x * sin( around.y );
	d = lerp( d, float3( r * over * sin( around.x ), r * ( sin( around.y ) + over * view_bend[3].x * half_.x ), d.z - r * ( half_.y + over * view_bend[3].y * half_.x ) ), share );
	return view_bend[1].xyz * d.x + view_bend[2].xyz * d.y + view_bend[0].xyz * d.z;
}

Out main( uint vertex : SV_VertexID, [[vk::location( 0 )]] float4 square : TEXCOORD0, [[vk::location( 1 )]] float height : TEXCOORD1 )
{
	const int corner = int( vertex % 6 ), piece = int( vertex / 6 );
	const float2 from = float2( piece % PIECES, piece / PIECES );
	const float2 share = ( from + float2( corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0 ) ) / float( PIECES );
	Out o;
	// not lerp: its other end isn't exact, and the next square starts there
	o.place = float3( share.x == 1.0 ? square.z : square.x + ( square.z - square.x ) * share.x, share.y == 1.0 ? square.w : square.y + ( square.w - square.y ) * share.y, height );
	const float3 v = Bent( float3( dot( view_across.xyz, o.place ), dot( view_up.xyz, o.place ), dot( view_ahead.xyz, o.place ) ) );
	o.at = float4( v.xy / float2( view_across.w, view_up.w ) - view_middle.xy * v.z, view_depthRow.x * v.z + view_depthRow.y, v.z );
	return o;
}

#else

float4 main( float4 at : SV_Position, float3 place : TEXCOORD0 ) : SV_Target
{
	return float4( water_color.rgb * view_light.x, 1.0 );
}

#endif
