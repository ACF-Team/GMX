// DX9 shader bytecode (vs/ps 2.0 to 3.0) to GLSL. One GLSL statement per DX9 instruction,
// registers keep their DX9 names, so the output reads like the disassembly.

#pragma once

#include <stdint.h>
#include <string>
#include <vector>

// D3DDECLUSAGE values, the vertex inputs match the vertex declaration by these
struct DxsoSemantic_t
{
	int usage;
	int index;
	int reg;
};

enum DxsoSamplerType_t
{
	DXSO_SAMPLER_NONE,
	DXSO_SAMPLER_2D,
	DXSO_SAMPLER_CUBE,
	DXSO_SAMPLER_VOLUME,
};

struct DxsoShaderInfo_t
{
	bool bPixel = false;
	int major = 0, minor = 0;
	std::vector<DxsoSemantic_t> inputs;		// vs: vertex attributes
	DxsoSamplerType_t samplers[16] = {};
	bool bWritesDepth = false;
	int nColorOutputs = 0;
	uint32_t vsOutputs = 0;				// vs: varying locations it writes
};

// What the draw needs the shader to know, changes the generated code
struct DxsoVariant_t
{
	uint32_t depthSamplers = 0;			// bound textures that are depth formats, d3d9 does pcf on those
	uint32_t vsOutputs = 0;				// ps: what the vertex shader writes, the rest reads as zero
	uint32_t psReads = 0;				// vs: what a native ps reads that the vs doesn't write, written as zero
	uint32_t air = 0;					// GMX_AIR_BY_PIXEL (ps) or GMX_AIR_BY_VERTEX (both) with an atmosphere's haze
	uint32_t plants = 0;				// ps: the target's samples for plants, which blend from one level of detail into the next
	uint32_t glow = 0;					// native ps: GMX_GLOW_MASK or GMX_GLOW_FAR for one that glows
	uint32_t lamps = 0;					// native: 1 for one the lamps light, 2 for a street. Others: 1 + the sampler a lookup by a place in
										// the frame gets their light there from
	uint32_t whole = 0;					// ps: 1 while the alpha test is off. What's behind something isn't shaded then
};

// Bindings and locations the translator and the pipeline code agree on
enum
{
	DXSO_BINDING_VS_CONSTS = 0,
	DXSO_BINDING_PS_CONSTS = 1,
	DXSO_BINDING_STATE = 2,
	DXSO_BINDING_PS_SAMPLERS = 3,		// 16 of them
	DXSO_BINDING_VS_SAMPLERS = 19,		// 4 of them
	DXSO_BINDING_GMX_SUN = 23,			// GmxSun_t
	DXSO_BINDING_GMX_SUN_CASCADES = 24,	// GMX_SUN_CASCADES of them, depth compared
	DXSO_BINDING_GMX_GROUND = 28,		// GmxGroundConstants, or GmxGlowConstants for what glows
	DXSO_BINDING_GMX_AIR = 29,			// the light of the air in front of a place in the view, and what it leaves of what's behind
	DXSO_BINDING_GMX_SKY = 31,			// the sky around the eye
	DXSO_BINDING_COUNT = 32,
};

#define GMX_SUN_CASCADES 4

// Specialization constant of a native ps that's 1 with an atmosphere's haze
#define DXSO_CONSTANT_AIR 100

// Specialization constant of a native ps for how it glows
#define DXSO_CONSTANT_GLOW 101

// Specialization constant of a native shader that's 1 where lamps light it, 2 for a street
#define DXSO_CONSTANT_LAMPS 102

// Specialization constant of any ps that's 1 while d3d9's alpha test is off
#define DXSO_CONSTANT_WHOLE 103

enum
{
	GMX_GLOW_MASK = 1,			// by the texture at GMX_GLOW_SAMPLER
	GMX_GLOW_FAR,				// as gmx/lod_flat, by the materials in its texels
};

// Where the glow's mask is bound. LightmappedGeneric has nothing of its own there
#define GMX_GLOW_SAMPLER 10

// Where haze is looked up
enum
{
	GMX_AIR_BY_PIXEL = 1,
	GMX_AIR_BY_VERTEX,
};

// How haze goes on what a draw writes, by how it's blended
enum
{
	GMX_AIR_ITS_OWN,			// not at all, it does that itself
	GMX_AIR_WHOLE,
	GMX_AIR_ADDED,				// to what's hazed already
	GMX_AIR_BY_ALPHA,			// its colour has its alpha in it
	GMX_AIR_MULTIPLIES,			// what's there
	GMX_AIR_MULTIPLIES_TWICE,
	GMX_AIR_TAKES,				// its colour away
};

// GMX's sun, which every draw gets, std140. Native shaders read it through gmx_sun.slang
struct GmxSun_t
{
	float direction[4];			// xyz towards the sun, w 1 while its cascades are bound
	float colour[4];			// linear
	float cascades[GMX_SUN_CASCADES][3][4];	// rows taking a position in the frame to a cascade's u, v and depth
	float texel[4];				// each cascade's texel, in units
	float mode[4];				// x: 0 lit, 1 the sun's visibility only, 2 that tinted by cascade; y: 1 while the shaders draw the sun; z: 1 when the engine has the sun reaching the model drawn; w: how many of the first cascades have plants' leaves apart
	float engineSun[4];			// xyz the way the engine's own sun light goes, which the shaders draw in its place
	float quality[4];			// x 1 / the cascades' resolution, y the taps each lookup takes, z the cascades drawn, w how much of one's side goes over into the next
	float sky[4];				// rgb the sky's light on a surface facing up, w 1 where it's in place of the lightmaps
	float ground[4];			// rgb the light on one facing down
};

// The first GMX_LAMP_NEAR of them know which way their light comes from
#define GMX_LAMP_SQUARES 9
#define GMX_LAMP_NEAR 3
// Lamps with a shadow map, and how wide one is
#define GMX_LAMP_SHADOWS 8
#define GMX_LAMP_SHADOW_TEXELS 1024

// Where the map of the lamps' light is, std140. gmx_lamps.slang's, in the second descriptor set
struct GmxLamps_t
{
	float squares[GMX_LAMP_SQUARES][4];	// xy where the frame's middle is on the square, z 1 / how wide it is, w how wide the first is over that
	float middle[4];			// xy what they're round, z the frame's height over the map's middle, w how wide a pixel is one unit ahead, in
								// the first one's texels
	int first[4];				// x the finest square that's up to date, y 1 while lamps along streets are lit, z how many of the lamps there are
	float round[4];				// xy the middle of what those light, z how far from it, squared
	float lamps[GMX_LAMP_SHADOWS][6][4];	// the ones with shadows, by GmxLampKind's names.
								// xyz where its light is, w how bright it is.
								// constant, linear, quadratic, cap.
								// fadeFrom, fadeTo, inner, outer.
								// exponent, ahead, down, behind.
								// xy which way its front is, z how high it is over the ground, w how much its shadows show.
								// x the tangent its map goes to, y how far down it goes, z how wide its light is
};

// Where a VS output / PS input with this semantic lives, so vs 2.0 and 3.0 link the same way
int DxsoVaryingLocation( int usage, int index );

bool DxsoParse( const uint32_t *pCode, DxsoShaderInfo_t &info, std::string &error );
bool DxsoToGLSL( const uint32_t *pCode, const DxsoVariant_t &variant, std::string &glsl, DxsoShaderInfo_t &info, std::string &error );

// Layout of the per draw state block both shader stages read, std140
struct DxsoState_t
{
	float halfPixel[4];		// xy added to the position, times w, zw the viewport's corner
	float fogColor[4];
	float fogParams[4];		// start, end, density, 1 / ( end - start )
	int fogMode[4];			// x: 0 off, 1 vertex fog, 2 table fog; y: table D3DFOGMODE; z: table uses w
	int alphaTest[4];		// x: D3DCMPFUNC or 0 when off
	float alphaRef[4];		// x
	int clipMask[4];		// x: enabled user clip planes, y: 1 when they take x, y, 1 and w in place of a position
	float clipPlanes[8][4];
	float depth[4];			// x: 1 where depth is reversed, y: 1 with depthRow, z: share nearer, w: depth nearer
	float depthRow[4];		// the projection's z from w: a, b, and reversed: 1 - a, -b
	float air[4];			// how haze goes on it, what its light is multiplied by, 1 for a linear target, how far it's dithered
	float airPixel[4];		// from a pixel to the way there, one unit ahead: scale, then what's added
	float airRay[4];		// from that to where it is across the volume
	float airVolume[4];		// where the volume starts, 1 / how far it goes, its steps, how far land fades out at its edges
	float airShell[2][4];	// up in the way there times how far it is to the planet's middle, w how far the volume goes at most. Then the squares of
							// how far the air's and the ground's edges are off, how far it goes at least, 1 for a round one, else airVolume's
	float airLand[2][4];	// from the way there times how far ahead it is to a place on the map's land, -1 to 1
	float airSky[3][4];		// from the way there to around and up in the sky, w 1 / how far ahead the view ends or under 0 when gmx_view_distance ends it, the horizon's dip, 1 for air like Earth's
	float airWorld[3][4];	// the same from a way in the world, w 1 for an eye that's in the air, how bright the day is, how much of what
							// water mirrors is only the sky
	float bend[5][4];		// up, east and north in the view, w how far flat land is bent, the planet's radius and how high the eye is. The sine and
							// cosine of how far north it is, and what share of the sun's and the sky's light is a planet's by day. The projection's scale and middle
};
