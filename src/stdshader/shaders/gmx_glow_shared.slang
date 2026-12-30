// What the shaders and C++ (gmx/world/glow.cpp) have to work out the same: both build this

// 0 to 1, a window's own
float GmxGlowNumber( int repeatX, int repeatY, uint window, uint wall )
{
	uint h = uint( repeatX ) * 0x1F123BB5u ^ uint( repeatY ) * 0x5F356495u ^ ( window | wall << 8 ) * 0x9E3779B9u;
	h = ( h ^ ( h >> 15 ) ) * 0x2C1B3C6Du;
	h = ( h ^ ( h >> 12 ) ) * 0x297A2D39u;
	h ^= h >> 15;
	return float( h >> 8 ) * ( 1.0f / 16777216.0f );
}

static const float GmxGlowFarMost = 256.0f;

// How much of a far box's wall glows like a material, from its texel: that's which one, a quarter, and half the root of the share
float GmxGlowFarShare( float texel )
{
	float root = max( texel - floor( texel ) - 0.25f, 0.0f ) * 2.0f;
	return root * root * GmxGlowFarMost;
}
