// What gmx.dll asks gmx_shaderapi.dll for, besides the interfaces the material system takes from it.
// Got with the DLL's CreateInterface, and shared by both sides, so plain types only

#pragma once

#include <stddef.h>

#define GMX_SHADERAPI_INTERFACE_VERSION "GmxShaderApi001"

// The sun every draw gets
struct GmxSunConstants
{
	float direction[4];			// xyz towards the sun
	float colour[4];			// linear
	float cascades[4][3][4];	// rows taking a position in the frame to each cascade's u, v and depth
	float texel[4];				// each cascade's texel, in units
	float mode[4];				// x: 0 lit, 1 the sun's visibility only, 2 that tinted by cascade; y: 1 while the shaders draw the sun;
								// w: over 0 to have plants' leaves take light away smoothly, not in the cascades
	float engineSun[4];			// xyz the way the engine's own sun light goes, which the shaders draw in its place
	float quality[4];			// x 1 / the cascades' resolution, y the taps each lookup takes, z the cascades drawn, w how much of one's side goes over into the next
	float sky[4];				// rgb the sky's light on a surface facing up, w 1 where it's in place of the lightmaps
	float ground[4];			// rgb the light on one facing down
};

// What a heightmap's ground materials add to Lightmapped_4WayBlend, a layer each: gmx_ground.slang's
struct GmxGroundConstants
{
	float axisX[4];				// xyz the heightmap's x, w 1 for a draw that's ground
	float axisY[4];				// xyz its y, w how many layers
	float texture[4][4];
	float breakup[4][4];
	float patches[4][4];
	float tints[4][4];
	float tint1[4][4];
	float tint2[4][4];
	float growth[4][4];			// rgb what grows on it, from far off, w how much of it that covers
	float growthFade[4];		// from the first of these distances from the eye to the second. z is the shader API's: 1 when it has the tints' noise in a texture
};

#define GMX_FAR_GLOWS 64

// What a glowing material adds to LightmappedGeneric: gmx_glow.slang's
struct GmxGlowConstants
{
	float colour[4];			// rgb what its mask is multiplied by, w how many of the mask's windows are lit, 0 to 1
	float windows[4];			// xy how many windows the mask has across and down, z 1 where the vertices' alpha is their wall's number,
								// w how much of their light the wall itself gets
	float squares[4];			// xy how many equal squares of the mask alphas has across and down, 0 where they're only in the mask
	union
	{
		float farGlow[GMX_FAR_GLOWS][4];	// for boxes far off, rgb what the materials they can be of glow like in all, w as in windows, the first none
		unsigned char alphas[GMX_FAR_GLOWS * 16];	// the mask's in each square, row by row
	};
};

// Lamps of a kind, for the light they give what's under them: light / (constant + linear d + quadratic d^2) on what faces them d away
struct GmxLampKind
{
	float light[3];				// linear
	float constant, linear, quadratic;
	float cap;					// d at most, for that
	float fadeFrom, fadeTo;		// how far off it begins to fade and is gone
	float inner, outer;			// the cosines of a spot's angles, outer under -1 for one that shines all round
	float exponent;				// how it falls in between
	float ahead, down;			// which way a spot points: to the lamp's front, and down
	float behind;				// how much goes behind it, of what goes to its front
	float flux, wallFlux;		// for light of 1, all of it on flat ground, and what walls facing it get there
	float most;					// how bright it gets on the ground
};
struct GmxLamp
{
	float x, y, foot;			// the ground under it, in the world
	unsigned int what;			// the kind, and from the 16th bit its number, which are lit up to a share of
	unsigned int more;			// how high it is over the ground in quarter units, and from the 16th bit which way its front is, in 65536ths of a turn
};
// What's lit of a kind, 0 to 1, and how bright those are, 1 for as bright as it says
struct GmxLampAmount
{
	float lit, bright;
};
// Lamps one after the other that are in this square. All squares are as big
struct GmxLampCell
{
	double low[2], high[2];
	unsigned int first, count;
	float reach;				// how far past the square their light goes
};
// A wall that glows, for the light it gives what's in front of it
struct GmxGlowWall
{
	float from[2];				// from its GmxGlowWalls' corner
	unsigned short to[2];		// half floats as the rest, from there. Its outer side is on the right, going from one to the other
	unsigned short low, high;
	unsigned short foot;		// the ground's height
	unsigned short texel[4];	// u at from and at to, v at high and at low, once across its texture
	unsigned short unused;
	unsigned int what;			// its GmxGlowLight, from the 8th bit its wall's number
	// Four walls far off as one box have the last bit of what, and from the 16th a second GmxGlowLight. from is their middle, to half their
	// sides, and texel how much of them glows like each of the two, then which way the first side goes, in radians
};
struct GmxGlowLight
{
	float tint[3];				// what the mask's colours are multiplied by
	float amount;				// how many of its windows are lit, 0 to 1
	float mean[3];				// the mask's, linear
	float reach;				// in units, 0 for none
	float across, down;			// its windows, 0 where they aren't told apart
	float unused[2];
	unsigned int windows[256];	// row by row: the roots of their mean colours a byte each, then their alpha
};
#define GMX_GLOW_SQUARES 16
struct GmxGlowWalls
{
	double corner[3];
	double low[2], high[2];		// what their light is in
	unsigned long long walls;	// GmxGlowWalls on the GPU, by the square their middle's in, those by y and x
	int count;
	float square;				// how big one is, GMX_GLOW_SQUARES by as many from the corner. What's past them is in the outermost
	float around;				// how far a wall's light goes from its middle at most
	const unsigned int *first;	// where each square's start, and their end
};
// The finest squares of the map of light, and how far those go from the eye
#define GMX_LIGHT_FINE_SQUARES 3
#define GMX_LIGHT_FINE_REACH 65536.0
// Where the light changed, in the finest so many squares of the map of it, but for the first few
struct GmxLightChange
{
	double low[2], high[2];
	int squares;
	int first;
};
// A lamp near the view with a shadow map, which looks straight down from its light. The map's x goes against the world's y
// and its y against the world's x
struct GmxLampShadow
{
	GmxLampKind kind;
	double place[3];			// its light's
	float high;					// from the ground to there
	float bright;				// GmxLampAmount's
	float front[2];				// which way that is
	float shows;				// how much of its shadows there are, 0 for one that has no map yet
	float spread;				// the tangent of how far to the sides its map goes
	float farthest;				// how far down
	float wide;					// how big its light is
};
#define GMX_LAMP_SHADOWS_MOST 8

struct GmxLampView
{
	double eye[3];
	double frame[3];			// where the draws' origin is
	float unit;					// how high a unit is one ahead, over the view's height
	float amount;				// how much of them is lit, 0 for none of any kind
	bool streets;				// most of them stand along streets (SetStreet)
	float glow;					// how strong the walls' light is
	bool moves;					// the eye's place is the one to keep their light around
};

// Stretches of a frame gmx.dll times on the GPU, its own numbering
#define GMX_GPU_PARTS 11
// The atmospheres' and water's, which the shader API times itself
#define GMX_GPU_AIR 8
#define GMX_GPU_CLOUDS 9
#define GMX_GPU_WATER 10

// A frame the GPU finished, from timestamps
struct GmxGpuFrame
{
	float frame;					// milliseconds from the frame's first command to its present
	float parts[GMX_GPU_PARTS];		// milliseconds inside each part's GpuTimer pairs, added up
	int draws;
	int scopes;						// rendering scopes begun
	int transitions;				// image layout changes, each a barrier
	int submits;
};

// A stretch of a frame the GPU finished: a rendering scope or what's between them
struct GmxGpuPass
{
	char name[64];
	float ms;
	int draws;
};

// One of the device's memory heaps, as the allocator sees it
struct GmxMemoryHeap
{
	long long used;				// bytes the driver counts against the process
	long long budget;			// bytes the driver allows it
	long long allocated;		// bytes in allocations
	int allocations;
	int blocks;					// the allocator's own memory blocks
	long long blockBytes;		// bytes in them
	bool deviceLocal;
};

// A vertex of a world mesh
struct GmxWorldVertex
{
	float position[3];
	signed char normal[4];		// -127 to 127
	float uv[2];				// of the material's texture, once across it
	unsigned int color;			// 0xAARRGGBB
};

// One for a bump mapped material
struct GmxWorldBumpVertex
{
	GmxWorldVertex vertex;
	signed char tangentS[4];
	signed char tangentT[4];
};

// Triangles of a world mesh that are left out together when they're hidden: a run of its indices, in the box they fill
struct GmxWorldPiece
{
	float middle[3];			// from the mesh's origin
	unsigned int firstIndex;	// from the first of the GmxWorldDraw it's in
	float extent[3];			// half the box
	unsigned int indexCount;
};

// Where a world mesh is
struct GmxWorldMesh
{
	int block;
	unsigned long long place;	// 0 for none
	int vertexOffset;
	unsigned int firstIndex;
	bool wide;					// 32 bit indices
	bool bump;					// of GmxWorldBumpVertex
	unsigned long long pieces;	// its GmxWorldPieces on the GPU, 0 without any
};

// A run of a world mesh's triangles, and where the mesh is from the model matrix's origin
struct GmxWorldDraw
{
	int block;
	int vertexOffset;
	unsigned int firstIndex;
	unsigned int indexCount;
	bool wide;
	bool bump;
	float offset[3];
	// for CullWorld: its first piece on the GPU and how many it has, and which SetWorldDraws it's drawn with
	unsigned long long pieces;
	unsigned int pieceCount;
	int batch;
};

// A kind of plant, at its natural size
struct GmxPlantModel
{
	float middle, radius;		// the sphere it's in, on the line up from its origin
	float height;
	int levels;					// of detail, 4 at most
};

// A run of triangles of a plant's at a level of detail, in a world mesh
struct GmxPlantPart
{
	int model, level;
	int batch;					// which SetPlantDraws it's drawn with
	int block;					// a GmxWorldMesh's
	bool wide;
	int vertexOffset;
	unsigned int firstIndex;
	unsigned int indexCount;
};

// A square of plants, gmxmap::Foliage in a world mesh's pieces
struct GmxPlantCell
{
	float corner[3];			// from the eye, up to its lowest one's height
	float step;					// gmxmap::FoliageCell's
	unsigned long long plants;
	unsigned int count;
};

struct GmxPlantView
{
	float toClip[12];			// as CullWorld's
	float levelPixels[4];		// a level is for plants at least this high, in pixels. Under the last they thin out
	float pixels;				// how high a unit is, one away, over the view's height
	int leastLevel;				// none is drawn in more detail
	bool hides;					// leave out what's hidden in the view CullWorldAgain was last for
	float eye[3];				// where the cells' corners are from, in the frame
};

// Surfaces drawn plain, for a view that shows shapes only
struct GmxPlainLook
{
	bool lines;					// their edges in color, else as if they were clay of it, lit from beside the eye
	float color[4];				// as shown on screen
	float halfSize[2];			// half the view's width and height, one unit away or in an orthographic view
	float range;				// how far an orthographic view's depth reaches, 0 for perspective
};

// A corner of what an editor marks: three for a triangle, two for a line, one for a dot
struct GmxMark
{
	float position[3];
	unsigned int color;			// 0xAARRGGBB, as shown on screen
};

enum GmxMarkKind
{
	GMX_MARK_FACES,
	GMX_MARK_LINES,
	GMX_MARK_DOTS,
	GMX_MARK_KINDS
};

// Marks in video memory
struct GmxMarks
{
	int block;
	unsigned long long place;	// 0 for none
	unsigned int first;
	int count;
};

struct GmxMarkDraw
{
	int block;
	unsigned int first;
	int count;
	GmxMarkKind kind;
	float toClip[16];			// rows, taking a place to clip space with depth 1 near and 0 far
	float size;					// a line's or dot's, in pixels
	float nearer;				// a share of the depth it comes nearer by
	float push;					// and this much of an orthographic view's
	float fade;					// what its alpha is multiplied by
	bool over;					// nothing is in front of it
};

#define GMX_AIRS 4
#define GMX_AIR_STARS 4
#define GMX_AIR_HEIGHTS 256

// The air at one height, shares of light for each unit it goes
struct GmxAirHeight
{
	float gas[3];				// scattered by gas, and by haze
	float haze[3];
	float hazeForward;
	float hazeBlue;				// how much further forward for blue than for red
	float lost[3];				// all that's scattered or swallowed
};

enum GmxAirShape
{
	GMX_AIR_FLAT,
	GMX_AIR_BOX,
	GMX_AIR_ISLAND,
	GMX_AIR_PLANET,
};

struct GmxAtmosphere
{
	double place[3][4];			// rows, from the frame to its own space
	GmxAirShape shape;
	double seaLevel;			// from its middle to the sea
	double radius;				// the ground curves by, under the eye when it isn't a planet
	double top;					// where it ends, over the sea
	double extents[3];			// half a box's size, or an island's radius in the first
	double sideFade;
	unsigned long long made;	// another number for other heights, radius or top
	GmxAirHeight heights[GMX_AIR_HEIGHTS];	// the one at i is at top * ( i / ( GMX_AIR_HEIGHTS - 1 ) )^2
};

struct GmxAirStar
{
	double place[3];			// in the frame, or the way to it
	bool distant;				// it's that way from everywhere
	float light[3];				// linear, outside of any air
	float size;					// half of what it takes up, in radians
};

// How far flat land is bent to a planet's shape for an eye that high, as a share of the air's height: 0 not at all, 1 all the way
inline double GmxLandBend( double height )
{
	const double t = height <= 0.15 ? 0.0 : height >= 0.6 ? 1.0 : ( height - 0.15 ) / 0.45;
	return t * t * ( 3.0 - 2.0 * t );
}

struct GmxAir
{
	int atmosphereCount;
	int starCount;
	GmxAtmosphere atmospheres[GMX_AIRS];
	GmxAirStar stars[GMX_AIR_STARS];
	float night[3];				// light there's from everywhere, always
	float starlight;			// how bright the starry sky is
	float space[3];				// what's behind that
	float spaceTurn[3][3];		// rows, from the frame to the starry sky
	float ground[3];			// what share of light the ground gives back where nothing's drawn
	double landMin[2], landMax[2];	// the map's land in the frame. What's drawn there fades into what's past its edges
	bool landBends;				// it's a planet's, seen as one from high up: GmxLandBend. The first atmosphere's
	float planetSun, planetSky;	// what share of the sun's and the sky's light is a planet's in the day, which its night is taken off
	float landFade;				// how far from them, as a share of half its size. 0 for not at all
	float waterFar;				// 1 when nobody draws what water mirrors, and it's to be the sky, down to 0
};

#define GMX_CLOUDS 4

// A layer of clouds around an atmosphere's ground
struct GmxCloud
{
	int atmosphere;				// in GmxAir::atmospheres
	double base;				// its underside, over the sea
	double thickness;
	double size;				// how wide a cloud is
	double drift[3];			// how far the wind has taken them, in the atmosphere's own space
	float cover;				// how much of the sky has them, 0 to 1
	float kind;					// from flat to heaped, 0 to 1
	float taken;				// how much light a unit of it takes, where it's thickest
	float dark;					// what share of that it swallows
	float torn;					// how torn their edges are
	float color[3];
	int seed;
};

struct GmxClouds
{
	int count;
	GmxCloud clouds[GMX_CLOUDS];
};

enum GmxWaterTexture
{
	GMX_WATER_NORMALS,
	GMX_WATER_MORE_NORMALS,
	GMX_WATER_FOAM,
	GMX_WATER_MIRROR,			// what the engine draws of what it mirrors, for one that's to have that and not the screen's
	GMX_WATER_BASE,				// an artist's look's
	GMX_WATER_TEXTURE1,
	GMX_WATER_TEXTURE2,
	GMX_WATER_TEXTURE3,
	GMX_WATER_TEXTURES
};

// How many float4s water.hlsl has of a material's numbers
#define GMX_WATER_NUMBERS 8

// What water looks like, from its material
struct GmxWaterLook
{
	float color[4];				// rgb what share of the light deep water gives back, linear, w how strong its reflection is
	float clear[4];				// rgb how far each colour of light goes in it, in units, w how deep it is where its edge ends
	float ripples[4];			// how steep they are, how many units wide their texture is, how fast they go, how much they bend what's under them
	float tint[4];				// rgb what its reflection is multiplied by, w how bright the sun is on it
	float foam[4];				// rgb its colour, linear, w how much there is
	float foamMore[4];			// how deep it is where that ends, how many units wide its texture is
	float spare[2][4];
	long long textures[GMX_WATER_TEXTURES];	// the material system's handles, 0 for none
	float constants[4][4];		// an artist's look's, $c0_x to $c3_w
	unsigned int asTheyAre;		// a bit for each texture that isn't of colours
	int shader;					// MakeWaterShader's, 0 for the usual look
};
static_assert( offsetof( GmxWaterLook, textures ) == GMX_WATER_NUMBERS * 16, "water.hlsl's Material" );

// Pieces of a level surface with four corners each, anticlockwise from above. A triangle has its last one twice
struct GmxWaterLevel
{
	const float ( *corners )[4][2];
	int count;
	double from[3];				// where the corners are from and how high they all are, from the origin of the view's matrix
	int look;
};

// A corner of a surface that isn't level, or flows
struct GmxWaterCorner
{
	float place[3];
	float depth;				// how far down there's water
	float flow[2];				// units a second. Where it falls: units across, and for how many seconds it has
	float share;				// how much of another water it is there, drawn before it. -1 where it falls
	float slope[2];				// how it rises along x and y
	float otherOver;			// how far that other one's surface is over it, under 0 as a rule
	float shown;				// how much of it is drawn over that one
};

// A run of the triangles of one (MakeWaterMesh), anticlockwise from above, and where it is from the origin of the view's matrix
struct GmxWaterDraw
{
	int block;
	int vertexOffset;
	unsigned int firstIndex;
	unsigned int indexCount;
	bool wide;
	bool bothSides;				// seen from behind as well
	float offset[3];
	float otherRise;			// further up by that where it's all of another water, by share else
	float flow;					// times the corners'
	int look;
	float middle[3], extent[3];	// the box it's in, from where offset is, and half its size
};

struct GmxWater
{
	const GmxWaterLook *looks;
	int lookCount;
	const GmxWaterLevel *levels;	// what's nearer to the eye after what's behind it
	int levelCount;
	const GmxWaterDraw *draws;	// over those
	int drawCount;
	double origin[3];			// the view's matrix has it there in the world
	double time;				// in seconds
	bool mirrorsScreen;			// or the sky alone
	bool shaders;				// artists' own, or the usual look for all
	// the sky where there's no atmosphere: one painted with env_skypaint, g_sky's constants, or a cubemap's handle, 0 for neither
	bool painted;
	float paint[5][4];			// top and fade bias, bottom and HDR scale, dusk and its scale, the way to the sun and the dusk's intensity, the sun and its size
	long long skyCubemap;
};

class IGmxShaderApi
{
public:
	// Whether a Vulkan 1.3 device drives a monitor. Before the material system loads the DLL. reason gets why not
	virtual bool VulkanUsable( char *reason, int reasonSize ) = 0;

	// The game's device as an IDirect3DDevice9, for drawing on the render thread in between the shader API's own calls.
	// Null until the device is made
	virtual void *D3D9Device() = 0;
	// How many times the device has been reset, as a new video mode does
	virtual int DeviceResets() = 0;
	// Called on the render thread before each frame is presented, with D3D9Device
	virtual void SetPresentCallback( void ( *callback )( void *device ) ) = 0;
	// The textures the device makes on this thread go to seen, as IDirect3DTexture9s, until it's called with null
	virtual void WatchTexturesMade( void ( *seen )( void *context, void *texture ), void *context ) = 0;
	// Video memory in use and what the driver allows, in bytes
	virtual bool VideoMemory( long long *used, long long *budget ) = 0;
	// Render thread, in order with the drawing: the sun the draws after it get, with its four cascades' depth textures
	// (IDirect3DTexture9s), or null while they aren't to be read
	virtual void SetSun( const GmxSunConstants &sun, void *const *cascades ) = 0;

	// gmx_sun_quality, the player's choice for the sun's shadows: 0 none, 1 low, 2 medium, 3 high
	virtual int SunQuality() = 0;

	// Starts or stops timing frames on the GPU
	virtual void GpuTiming( bool on, bool shaders ) = 0;
	// Render thread, in order with the drawing: starts or ends a stretch of the frame counted to part
	virtual void GpuTimer( int part, bool end ) = 0;
	// The newest frame the GPU finished while timing, false when none came since the last call
	virtual bool GpuFrameDone( GmxGpuFrame &frame ) = 0;
	// That frame's passes in order, how many went into passes
	virtual int GpuPasses( GmxGpuPass *passes, int max ) = 0;
	// Up to max of the device's heaps into heaps, how many there are
	virtual int MemoryHeaps( GmxMemoryHeap *heaps, int max ) = 0;

	// Render thread, in order with the drawing: the sun the draws get now, for a shader of gmx.dll's own, with its
	// cascades at the pixel samplers from firstSampler on, read as depth for the shader to compare. False while the
	// cascades aren't to be read
	virtual bool SunForShaders( GmxSunConstants &sun, int firstSampler ) = 0;

	// Any thread: a mesh of the world's in video memory. False without a device or room
	// bump: vertices are GmxWorldBumpVertex
	virtual bool MakeWorldMesh( const void *vertices, int vertexCount, bool bump, const unsigned int *indices, int indexCount, const GmxWorldPiece *pieces, int pieceCount, GmxWorldMesh &mesh ) = 0;
	// Render thread, in order with the drawing, once nothing draws it any more
	virtual void FreeWorldMesh( const GmxWorldMesh &mesh ) = 0;
	// Render thread, in order with the drawing: until it's called with null, a mesh drawn is these instead, with the
	// state and shaders it was to be drawn with. Its vertex shader has to take GMX_WORLD_OFFSET. All
	// bump or none, unless only their positions are used. draws stays the caller's
	virtual void SetWorldDraws( const GmxWorldDraw *draws, int count ) = 0;

	// Render thread, in order with the drawing: the draws after it have the depth of this share of their distance nearer
	virtual void SetDepthNearer( float share ) = 0;

	// Whether CullWorld leaves out what's hidden (gmx_occlusion, and a GPU that can)
	virtual bool CullsWorld() = 0;
	// Render thread, in order with the drawing: all the draws a view's SetWorldDraws calls will be runs of, a batch each,
	// and the rows taking a place from the draws' origin to clip space x, y and w. They draw what was seen the last time,
	// and after CullWorldAgain what else isn't hidden behind all that's drawn by then. bent: the view has its land bent, where
	// nothing's known to be hidden. Null once they're done. draws stays the caller's
	virtual void CullWorld( const GmxWorldDraw *draws, int count, const float *toClip, bool bent ) = 0;
	virtual void CullWorldAgain() = 0;

	// Whether plants can be drawn. The rest are for the render thread, in order with the drawing
	virtual bool PlantsReady() = 0;
	// What the map's plants are, parts of a batch together
	virtual void SetPlantModels( const GmxPlantModel *models, int modelCount, const GmxPlantPart *parts, int partCount ) = 0;
	// Picks a view's plants for the SetPlantDraws after it
	virtual void CullPlants( const GmxPlantCell *cells, int count, const GmxPlantView &view ) = 0;
	// Until it's called with -1, a mesh drawn is a batch's plants instead, as with SetWorldDraws
	virtual void SetPlantDraws( int batch ) = 0;

	// Render thread: what's behind the stars, half floats with four to a texel, six sides of a cube as sky.frag's Stars goes
	// over them. Alpha is how many more stars there are, under 0 for none. Null for the usual
	virtual void SetSpace( const unsigned short *sides, int size ) = 0;

	// Render thread, in order with the drawing: what's drawn between the two is counted
	virtual void CountSeen( bool end ) = 0;
	// Any thread: how many samples of that were seen some frames ago, -1 while nobody knows
	virtual long long Seen() = 0;

	// Render thread, in order with the drawing: the draws after it are ground with these, or not with null
	virtual void SetGround( const GmxGroundConstants *ground ) = 0;

	// gmx_detail_distance
	virtual float DetailDistance() = 0;

	// Render thread, in order with the drawing: the draws after it are plain, or not with null. What's blended isn't drawn
	virtual void SetPlainLook( const GmxPlainLook *look ) = 0;

	// Any thread: false without a device or room
	virtual bool MakeMarks( const GmxMark *marks, int count, GmxMarks &made ) = 0;
	// Render thread, in order with the drawing, once nothing draws them any more
	virtual void FreeMarks( const GmxMarks &marks ) = 0;
	// Render thread, in order with the drawing, into the target and viewport there are
	virtual void DrawMarks( const GmxMarkDraw *draws, int count ) = 0;

	// gmx_sky_quality, the player's choice: 0 no atmospheres, 1 low, 2 medium, 3 high
	virtual int SkyQuality() = 0;
	// Render thread, in order with the drawing: the draws after it in perspective views have this air in front of them, or
	// none with null
	virtual void SetAir( const GmxAir *air ) = 0;
	// Render thread, in order with the drawing: the sky of the last SetAir behind all that's in the view. The view's
	// matrices are rows for column vectors, scale is what its colours are multiplied by
	virtual void DrawAirSky( const float *view, const float *projection, float scale ) = 0;
	// Render thread, in order with the drawing, once all that isn't see-through is drawn: clouds in the last SetAir's
	// atmospheres. The rest as for DrawAirSky
	virtual void DrawClouds( const GmxClouds &clouds, const float *view, const float *projection, float scale ) = 0;
	// Render thread, in order with the drawing: the draws after it have their haze looked up at their corners, for what's
	// small and there's much of
	virtual void SetHazeByVertex( bool byVertex ) = 0;

	// Asked whether the map is HDR where the engine says it isn't, for one without baked light. Main thread, null for never
	virtual void SetHdrMap( bool ( *isHdr )() ) = 0;

	// Whether the material system let go of one of the textures WatchTexturesMade gave, which reloading materials does. Any
	// thread
	virtual bool TextureLetGo( void *texture ) = 0;

	// Major and minor version of the installed Vulkan and of the card's. False without a device
	virtual bool VulkanVersions( int installed[2], int card[2] ) = 0;

	// Whether water reflections only have to have what the map's water shows of them (gmx_narrow_reflections): not while
	// anything else is drawn with one. Main thread
	virtual bool NarrowsReflections() = 0;

	// Render thread, in order with the drawing: LightmappedGeneric's draws after it glow by mask, an IDirect3DTexture9, or as
	// boxes far off where that's null. Not at all with null
	virtual void SetGlow( const GmxGlowConstants *glow, void *mask ) = 0;
	// The IDirect3DTexture9 the material system has for a texture, with a reference. Null when it isn't loaded. Any thread
	virtual void *TextureNamed( const char *name ) = 0;
	// gmx_glow_amount
	virtual float GlowAmount() = 0;

	// Render thread, in order with the drawing: the map's lamps, a square's together and the squares by y and x. None with no count
	virtual void SetLampList( const GmxLampKind *kinds, int kindCount, const GmxLamp *lamps, int lampCount, const GmxLampCell *cells, int cellCount ) = 0;
	// Render thread, in order with the drawing: the world's draws after it are lit by them, or not with null
	virtual void SetLamps( const GmxLampView *view ) = 0;
	// gmx_lamp_amount, of those that are on
	virtual float LampAmount() = 0;
	// Render thread, in order with the drawing: a shader of gmx.dll's own gets their light from this sampler until it's called with
	// -1, looked up by a place in the frame, and w what it faces: each of the normal's from 0 to 255, x times 65536, y 256. Nothing
	// should be bound there: without lamps that's black
	virtual void LampsForShaders( int sampler ) = 0;

	// Render thread, in order with the drawing: the walls whose light is on the same map as the lamps', and what they glow like, the
	// first none. They have to be on the GPU until they aren't among them. The map takes the changes in over the frames after it
	virtual void SetGlowWalls( const GmxGlowLight *lights, int lightCount, const GmxGlowWalls *walls, int wallCount, const GmxLightChange *changes, int changeCount ) = 0;
	// Render thread, in order with the drawing: the draws after it are of streets, which most of the lamps' light is on where the map
	// of it is too coarse to tell them from what's beside them
	virtual void SetStreet( bool street ) = 0;
	// gmx_glow_light and gmx_lamp_heads
	virtual float GlowLight() = 0;
	virtual bool LampHeads() = 0;

	// Render thread, in order with the drawing: what's drawn into this depth texture between the two, an IDirect3DTexture9
	// LampShadowSide wide and high, is what throws shadows from a lamp. It's kept as the map of that number: what stands still, or
	// what moves together with what stood still the last time. Not at all with a number under 0
	virtual void BeginLampShadow( void *depth ) = 0;
	virtual void EndLampShadow( int map, float nearest, float farthest, bool moves ) = 0;
	virtual int LampShadowSide() = 0;
	// Render thread, in order with the drawing: the lamps with shadows in the views after it, by the numbers of their maps
	virtual void SetLampShadows( const GmxLampShadow *lamps, int count ) = 0;
	// gmx_lamp_shadows
	virtual int LampShadows() = 0;
	// Render thread, in order with the drawing: what's lit of each of SetLampList's kinds, and where the ones that changed are. All of
	// them are before it's called
	virtual void SetLampAmounts( const GmxLampAmount *amounts, int count, const GmxLightChange *changes, int changeCount ) = 0;

	// gmx_water_quality, the player's choice: 0 the game's own, 1 it mirrors the sky alone, 2 and what's on the screen
	virtual int WaterQuality() = 0;
	// gmx_water_shaders
	virtual bool WaterShaders() = 0;
	// Main thread: an artist's own look for water from its text, name is what errors call it. The same number for the same text.
	// It's compiled aside, and until that's done, or when it can't be, water has the usual look. What's wrong with it goes to
	// the console
	virtual int MakeWaterShader( const char *name, const char *text ) = 0;
	// Any thread: a surface in video memory, FreeWorldMesh's to free. False without a device or room
	virtual bool MakeWaterMesh( const GmxWaterCorner *corners, int cornerCount, const unsigned int *indices, int indexCount, GmxWorldMesh &mesh ) = 0;
	// Render thread, in order with the drawing, once all that isn't see-through is drawn and before the clouds: water's
	// surface, seen from over it. The rest as for DrawAirSky
	virtual void DrawWater( const GmxWater &water, const float *view, const float *projection, float scale ) = 0;
	// Main thread: an IMaterial of the IMaterialSystem's from a .vmt's text, with a reference that's the caller's. Null when
	// it can't be read
	virtual void *MakeMaterial( void *materials, const char *name, const char *text ) = 0;

	// Main thread, once the game has read its config: the quality settings are this PC's from here on while
	// gmx_automatic_quality is on
	virtual void StartQuality() = 0;
	// What gmx_automatic_quality picks for a setting. False for one it leaves alone
	virtual bool QualityPicked( const char *setting, float *value ) = 0;
	// The card's name, and its own memory in bytes or 0 for a processor's
	virtual bool Card( char *name, int nameSize, long long *memory ) = 0;
	// How much of what isn't in view to keep in video memory, 1 for a card with a lot
	virtual float KeptShare() = 0;
	// gmx_view_distance in units: how far a map is drawn, 0 for all of it
	virtual float ViewDistance() = 0;
	// gmx_mesh_detail
	virtual float MeshDetail() = 0;

	// Render thread, in order with the drawing: what's drawn is in water. No air's haze goes on it, and there's no sky or clouds behind
	// it, until the fog's mode is set again
	virtual void SetUnderWater() = 0;
	// Render thread, in order with the drawing: whether what's drawn is water's surface from in it. The view is cut at the water's
	// height, its surface isn't
	virtual void SetWaterFromUnder( bool on ) = 0;
};
