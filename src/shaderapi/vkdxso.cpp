#include "vkdxso.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <set>

// d3d9types.h values, kept local so this file doesn't need windows headers
enum
{
	REG_TEMP = 0, REG_INPUT = 1, REG_CONST = 2, REG_ADDR = 3, REG_TEXTURE = 3, REG_RASTOUT = 4, REG_ATTROUT = 5,
	REG_OUTPUT = 6, REG_CONSTINT = 7, REG_COLOROUT = 8, REG_DEPTHOUT = 9, REG_SAMPLER = 10, REG_CONST2 = 11,
	REG_CONST3 = 12, REG_CONST4 = 13, REG_CONSTBOOL = 14, REG_LOOP = 15, REG_TEMPFLOAT16 = 16, REG_MISCTYPE = 17,
	REG_LABEL = 18, REG_PREDICATE = 19,
};

enum
{
	OP_NOP = 0, OP_MOV, OP_ADD, OP_SUB, OP_MAD, OP_MUL, OP_RCP, OP_RSQ, OP_DP3, OP_DP4, OP_MIN, OP_MAX, OP_SLT, OP_SGE,
	OP_EXP, OP_LOG, OP_LIT, OP_DST, OP_LRP, OP_FRC, OP_M4x4, OP_M4x3, OP_M3x4, OP_M3x3, OP_M3x2, OP_CALL, OP_CALLNZ,
	OP_LOOP, OP_RET, OP_ENDLOOP, OP_LABEL, OP_DCL, OP_POW, OP_CRS, OP_SGN, OP_ABS, OP_NRM, OP_SINCOS, OP_REP, OP_ENDREP,
	OP_IF, OP_IFC, OP_ELSE, OP_ENDIF, OP_BREAK, OP_BREAKC, OP_MOVA, OP_DEFB, OP_DEFI,
	OP_TEXCOORD = 64, OP_TEXKILL, OP_TEX, OP_TEXBEM, OP_TEXBEML, OP_TEXREG2AR, OP_TEXREG2GB, OP_TEXM3x2PAD, OP_TEXM3x2TEX,
	OP_TEXM3x3PAD, OP_TEXM3x3TEX, OP_RESERVED0, OP_TEXM3x3SPEC, OP_TEXM3x3VSPEC, OP_EXPP, OP_LOGP, OP_CND, OP_DEF,
	OP_TEXREG2RGB, OP_TEXDP3TEX, OP_TEXM3x2DEPTH, OP_TEXDP3, OP_TEXM3x3, OP_TEXDEPTH, OP_CMP, OP_BEM, OP_DP2ADD, OP_DSX,
	OP_DSY, OP_TEXLDD, OP_SETP, OP_TEXLDL, OP_BREAKP,
	OP_PHASE = 0xFFFD, OP_COMMENT = 0xFFFE, OP_END = 0xFFFF,
};

enum
{
	USAGE_POSITION = 0, USAGE_BLENDWEIGHT, USAGE_BLENDINDICES, USAGE_NORMAL, USAGE_PSIZE, USAGE_TEXCOORD, USAGE_TANGENT,
	USAGE_BINORMAL, USAGE_TESSFACTOR, USAGE_POSITIONT, USAGE_COLOR, USAGE_FOG, USAGE_DEPTH, USAGE_SAMPLE,
};

// Two of the positions only a vs 3.0 could have more of
static const int AIR_LIGHT_LOCATION = 24;

int DxsoVaryingLocation( int usage, int index )
{
	switch ( usage )
	{
	case USAGE_COLOR: return index & 1;
	case USAGE_TEXCOORD: return 2 + ( index & 15 );
	case USAGE_FOG: return 18;
	case USAGE_NORMAL: return 19;
	case USAGE_TANGENT: return 20;
	case USAGE_BINORMAL: return 21;
	case USAGE_POSITION: return 22 + ( index & 3 );
	case USAGE_BLENDWEIGHT: return 26;
	case USAGE_BLENDINDICES: return 27;
	case USAGE_DEPTH: return 28;
	case USAGE_PSIZE: return 29;
	default: return 30;
	}
}

static std::string Fmt( const char *fmt, ... )
{
	char buf[1024];
	va_list args;
	va_start( args, fmt );
	vsnprintf( buf, sizeof( buf ), fmt, args );
	va_end( args );
	return buf;
}

static std::string Float( float f )
{
	// enough digits to round trip, and always a float literal
	if ( f != f )
		return "uintBitsToFloat(0x7fc00000u)";
	if ( f > 3.402823466e+38f )
		return "uintBitsToFloat(0x7f800000u)";
	if ( f < -3.402823466e+38f )
		return "uintBitsToFloat(0xff800000u)";
	char buf[64];
	snprintf( buf, sizeof( buf ), "%.9g", f );
	std::string s = buf;
	if ( s.find_first_of( ".e" ) == std::string::npos )
		s += ".0";
	return s;
}


static_assert( GMX_LAMP_SQUARES == 9 && GMX_LAMP_NEAR == 3 && GMX_LAMP_SHADOWS == 8 && GMX_LAMP_SHADOW_TEXELS == 1024,
	"DXSO_LAMPS and gmx_lamps.slang have them written out" );
static const char *DXSO_LAMPS = R"(
layout(std140, set = 1, binding = 0) uniform Lamps
{
	vec4 lampSquares[9];
	vec4 lampMiddle;
	ivec4 lampFirst;
	vec4 lampRound;
	vec4 lampNear[8][6];
};
layout(set = 1, binding = 1) uniform sampler2DArray lampLight;
layout(set = 1, binding = 2) uniform sampler2DArray lampFrom;
layout(set = 1, binding = 3) uniform sampler2DArray lampHigh;
layout(set = 1, binding = 4) uniform sampler2DArray lampShadow;
layout(set = 1, binding = 6) uniform sampler2DArray leaves;
layout(std140, set = 0, binding = 23) uniform Sun
{
	vec4 sunDirection, sunColour, sunCascades[12], sunTexel, sunMode, sunEngine, sunQuality;
};

// gmx_sun.slang's GmxSunThroughLeaves
float through_leaves(vec4 taken, float along)
{
	if (taken.x < 0.004)
		return 1.0;
	vec4 mean = taken / taken.x;
	float turn = atan(mean.z, mean.y) * (8192.0 / 6.2831853), whole = mean.w * 65536.0;
	float middle = turn + round((whole - turn) / 8192.0) * 8192.0;
	float spread = sqrt(max(-log(min(dot(mean.yz, mean.yz), 1.0)), 0.0)) * (8192.0 / 6.2831853);
	return exp(-taken.x * clamp((along - middle) / (3.4 * spread + 24.0) + 0.5, 0.0, 1.0));
}

float sun_through_leaves(vec3 position)
{
	float lit = 1.0, left = 1.0;
	for (int c = 0; c < int(sunMode.w) && left > 0.0; c++)
	{
		vec4 place = vec4(position, 1.0), row2 = sunCascades[c * 3 + 2];
		vec2 uv = vec2(dot(sunCascades[c * 3], place), dot(sunCascades[c * 3 + 1], place)), inward = min(uv, 1.0 - uv);
		float edge = min(inward.x, inward.y) - 2.0 * sunQuality.x;
		if (edge < 0.0)
			continue;
		float along = dot(row2, place) * inversesqrt(dot(row2.xyz, row2.xyz)) - 65535.0 - 0.5 * sunTexel[c] / sunQuality.x;
		float share = smoothstep(0.0, sunQuality.w, edge);
		lit -= left * share * (1.0 - through_leaves(textureLod(leaves, vec3(uv, float(c)), 0.0), along));
		left *= 1.0 - share;
	}
	return lit;
}

// gmx_lamps.slang's GmxLampShadows, with fewer looks
float lamp_open(int lamp, vec2 at, float nearer)
{
	vec2 place = at * 1024.0 - 0.5, corner = floor(place), share = place - corner;
	vec4 found = step(vec4(nearer), textureGather(lampShadow, vec3((corner + 1.0) / 1024.0, float(lamp))));
	return mix(mix(found.w, found.z, share.x), mix(found.x, found.y, share.x), share.y);
}

float lamp_shine(int lamp, vec2 away)
{
	vec4 place = lampNear[lamp][0], falls = lampNear[lamp][1], ends = lampNear[lamp][2], spot = lampNear[lamp][3], front = lampNear[lamp][4];
	float d = sqrt(dot(away, away) + front.z * front.z), fall = min(d, falls.w), ahead = dot(away, front.xy) / d;
	float left = clamp((ends.y - d) / (ends.y - ends.x), 0.0, 1.0);
	float light = place.w * front.z / (d * max(falls.x + fall * (falls.y + fall * falls.z), 1e-6));
	light *= left * left * left * (left * (left * 6.0 - 15.0) + 10.0) * mix(spot.w, 1.0, smoothstep(-0.6, 0.1, ahead));
	if (ends.w > -1.5)
	{
		float cone = max(ahead * spot.y + front.z / d * spot.z, 0.0);
		light *= cone * pow(clamp((cone - ends.w) / max(ends.z - ends.w, 1e-4), 0.0, 1.0), spot.x);
	}
	return light;
}

float lamp_shadows(vec3 position, vec3 normal, float ground)
{
	vec2 middle = position.xy - lampRound.xy;
	if (lampFirst.z == 0 || dot(middle, middle) > lampRound.z || ground <= 1e-4)
		return 1.0;
	float hidden = 0.0, all = 0.0;
	for (int i = 0; i < lampFirst.z; i++)
	{
		vec3 away = position - lampNear[i][0].xyz;
		float down = -away.z;
		if (down <= 1.0 || dot(away.xy, away.xy) >= lampNear[i][2].y * lampNear[i][2].y)
			continue;
		float light = lamp_shine(i, away.xy);
		all += light;
		float wide = down * lampNear[i][5].x, shows = light * lampNear[i][4].w;
		vec2 at = 0.5 + 0.5 / 1024.0 - away.yx * (0.5 / wide);
		shows *= clamp(9.0 - 18.0 * max(abs(at.x - 0.5), abs(at.y - 0.5)), 0.0, 1.0);
		if (shows < 0.01 * ground)
			continue;
		float texel = wide / 512.0, farthest = lampNear[i][5].y;
		vec2 slope = normal.yx * (2.0 * lampNear[i][5].x * farthest / max(-dot(normal, away), 0.05 * down));
		float nearer = max(down - 1.0 - 0.3 * texel, 1.0) / farthest;
		nearer /= 1.0 + nearer * dot(abs(slope), vec2(1.0 / 1024.0));
		vec4 found = textureGather(lampShadow, vec3(at, float(i))), blocks = step(found, vec4(nearer));
		float between = dot(blocks, vec4(1.0));
		if (between == 0.0)
			continue;
		between = dot(found, blocks) / between;
		float soft = clamp(lampNear[i][5].z * 0.5 * (nearer - between) / between / texel, 0.8, 7.0) * 0.7 / 1024.0;
		float open = lamp_open(i, at + vec2(soft, soft), nearer) + lamp_open(i, at + vec2(-soft, soft), nearer) + lamp_open(i, at + vec2(soft, -soft), nearer) + lamp_open(i, at - soft, nearer);
		hidden += shows * (1.0 - open * 0.25);
	}
	return 1.0 - clamp(hidden / max(all, ground), 0.0, 1.0);
}

// gmx_lamps.slang's GmxLampLight, for what's too small to be in two squares. at has a place in the frame, and w what it faces a
// byte each
vec4 lamps_at(vec4 at)
{
	// sun_light_hlsl.h's SunLight asks for it
	if (at.w < 0.0)
		return vec4(sun_through_leaves(at.xyz));
	if (lampSquares[0].z == 0.0)
		return vec4(0.0);
	vec2 away = abs(at.xy - lampMiddle.xy);
	float far = max(away.x, away.y) * (1.09 / 13120.0);
	int square = clamp((floatBitsToInt(far) >> 23) - 126, lampFirst.x, 9);
	if (square > 8)
		return vec4(0.0);
	vec3 normal = vec3(floor(at.w / 65536.0), floor(mod(at.w, 65536.0) / 256.0), mod(at.w, 256.0)) / 127.5 - 1.0;
	vec3 uv = vec3(at.xy * lampSquares[square].z + lampSquares[square].xy, float(square));
	float high = at.z + lampMiddle.z;
	vec4 light = textureLod(lampLight, uv, 0.0);
	light.rgb *= 1.0 - 0.68 * clamp(float(square) * 0.2, 0.0, 1.0) * float(lampFirst.y);
	if (square >= 3)
		return vec4(light.rgb * (clamp((light.w - high) * (1.0 / 200.0), 0.0, 1.0) * (0.46 + 0.54 * clamp(normal.z, 0.0, 1.0))), 1.0);
	vec2 lamp = textureLod(lampHigh, uv, 0.0).xy;
	float level = 1.0 / (1.0 + light.w);
	light.rgb *= lamp_shadows(at.xyz, normal, dot(light.rgb, vec3(0.2126, 0.7152, 0.0722)) * min(level, 8.0 * level * level));
	float under = 1.0 - (high - lamp.x) * lamp.y, near = max(under, 0.65), falls = 1.0 / (near * near + light.w);
	light.rgb *= min(falls, 8.0 * near * near * falls * falls) * clamp(min(under * 2.5, 4.0 - 2.5 * under), 0.0, 1.0);
	float wall = dot(textureLod(lampFrom, uv, 0.0), max(vec4(normal.x, -normal.x, normal.y, -normal.y), 0.0)) / near;
	return vec4(light.rgb * (max(normal.z, 0.1 * clamp((high - lamp.x) * (1.0 / 32.0) + 1.0, 0.0, 1.0)) + wall / (1.0 + 0.4 * wall * light.g)), 1.0);
}
)";

// d3d9's math, where it differs from glsl's
// dx9.slang's GmxAir
static const char *DXSO_AIR = R"(
vec3 air_film(vec3 light)
{
	float earthly = airSky[2].w;
	light = max(light, vec3(0.0));
	light = 0.33 * pow(mix(light, vec3(dot(light, vec3(1.0 / 3.0))), 0.1) / 0.27, vec3(1.45));
	light = 0.78 * (1.0 - exp(-light / 0.78));
	light = (light - 0.08 * dot(light, vec3(1.0 / 3.0))) / 0.92;
	light = max(mix(vec3(dot(light, vec3(0.2126, 0.7152, 0.0722))), light, 1.22), vec3(0.0));
	float over = light.g - 0.46 * light.r - 0.54 * light.b, wide = 0.08 * max(light.r, max(light.g, light.b));
	light.g = max(light.g - earthly * 0.5 * (over + sqrt(over * over + wide * wide)), 0.0);
	return light;
}

vec3 air_behind(vec3 way)
{
	float up = asin(clamp(dot(airSky[2].xyz, way), -1.0, 1.0)) + airSky[1].w, rows = float(textureSize(airAround, 0).y / 2);
	if (airSky[0].w < 0.0)
		up = max(up, 0.0);
	float s = sqrt(up >= 0.0 ? up / (1.57079633 + airSky[1].w) : -up / (1.57079633 - airSky[1].w)) * (rows - 1.0);
	return air_film(textureLod(airAround, vec2(atan(dot(airSky[1].xyz, way), dot(airSky[0].xyz, way)) / 6.28318531, (up >= 0.0 ? rows - 0.5 - s : rows + 0.5 + s) / (rows * 2.0)), 0.0).rgb);
}

// At a pixel and how far ahead. gone is how much of what's there is the sky behind it instead
void air_at(vec2 pixel, float ahead, out vec3 light, out vec3 left, out float gone, out vec3 behind)
{
	vec2 ray = pixel * airPixel.xy + airPixel.zw;
	float away = length(vec3(ray, 1.0)) * ahead;
	float from = airVolume.x, over = airVolume.y;
	if (airShell[1].w > 0.0)
	{
		float b = dot(airShell[0].xyz, vec3(ray, 1.0)) / length(vec3(ray, 1.0)), down = max(-b, 0.0), outer = airShell[1].x, inner = airShell[1].y;
		from = 0.0;
		over = airShell[1].z;
		if (outer <= 0.0 || (b < 0.0 && b * b > outer))
		{
			from = outer > 0.0 ? outer / (down + sqrt(b * b - outer)) : 0.0;
			over = max((b < 0.0 && b * b >= inner ? inner / (down + sqrt(b * b - inner)) : outer > 0.0 ? down : b < 0.0 ? sqrt(max(inner, 0.0)) : airShell[0].w) - from, over);
		}
		over = 1.0 / over;
	}
	float steps = airVolume.z, x = clamp((away - from) * over, 0.0, 1.0);
	float i = min(floor(sqrt(x) * steps), steps - 1.0);
	float f = clamp((x * steps * steps - i * i) / (2.0 * i + 1.0), 0.0, 1.0);
	vec3 size = vec3(textureSize(airLights, 0));
	vec3 at = (vec3(clamp(ray * airRay.xy + airRay.zw, 0.0, 1.0) * (size.xy - 1.0), i + f) + 0.5) / size;
	light = textureLod(airLights, at, 0.0).rgb * air.y;
	left = textureLod(airLefts, at, 0.0).rgb;
	vec3 way = vec3(ray, 1.0) * ahead;
	behind = vec3(0.0);
	gone = smoothstep(0.7, 1.0, way.z * abs(airSky[0].w));
	if (airVolume.w > 0.0)
	{
		vec2 land = abs(vec2(dot(airLand[0].xyz, way) + airLand[0].w, dot(airLand[1].xyz, way) + airLand[1].w));
		gone = max(gone, smoothstep(1.0 - airVolume.w, 1.0, max(land.x, land.y)));
	}
	if (gone > 0.0)
		behind = air_behind(normalize(way)) * air.y;
}
)";

// dx9.slang's dx9_bent
static const char *DXSO_BEND = R"(
vec4 bent(vec4 pos)
{
	if (bend[0].w <= 0.0 || depth.y == 0.0 || abs(pos.z - (depthRow.x * pos.w + depthRow.y)) > 4e-6 * (abs(pos.x) + abs(pos.y) + abs(pos.w)) + 0.02)
		return pos;
	vec3 v = vec3((pos.xy + bend[4].zw * pos.w) / bend[4].xy, pos.w);
	vec3 d = vec3(dot(bend[1].xyz, v), dot(bend[2].xyz, v), dot(bend[0].xyz, v));
	float share = bend[0].w * smoothstep(0.1, 0.5, length(d) / bend[2].w);
	if (share <= 0.0)
		return pos;
	float r = bend[1].w + bend[2].w + d.z;
	vec2 around = d.xy / bend[1].w, half_ = sin(around * 0.5);
	half_ *= 2.0 * half_;
	float over = bend[3].y * cos(around.y) - bend[3].x * sin(around.y);
	d = mix(d, vec3(r * over * sin(around.x), r * (sin(around.y) + over * bend[3].x * half_.x), d.z - r * (half_.y + over * bend[3].y * half_.x)), share);
	v = bend[1].xyz * d.x + bend[2].xyz * d.y + bend[0].xyz * d.z;
	return vec4(v.xy * bend[4].xy - bend[4].zw * v.z, depthRow.x * v.z + depthRow.y, v.z);
}
)";

static const char *DXSO_AIR_PIXEL = R"(
vec3 air_shown(vec3 c, float left)
{
	c = air.z != 0.0 ? c : pow(max(c, vec3(0.0)), vec3(1.0 / 2.2));
	if (air.w != 0.0)
	{
		vec3 slope = air.z != 0.0 ? max(2.2 * pow(max(c, vec3(0.0)), vec3(0.545)), vec3(0.0774)) : vec3(1.0);
		c += (fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5) * air.w * (1.0 - left) * slope;
	}
	return c;
}

vec3 gmx_air(vec4 color)
{
	vec3 light, left, behind;
	float gone;
	air_at(gl_FragCoord.xy, 1.0 / gl_FragCoord.w, light, left, gone, behind);
	vec3 c = air.z != 0.0 ? color.rgb : pow(max(color.rgb, vec3(0.0)), vec3(2.2));
	int mode = int(air.x);
	if (mode == 1)
		c = mix(c * left + light, behind, gone);
	else if (mode == 2)
		c *= left * (1.0 - gone);
	else if (mode == 3)
		c = mix(c * left + light * color.a, behind * color.a, gone);
	else
	{
		left.g *= 1.0 - gone;
		float none = mode == 4 ? 1.0 : mode == 5 ? 0.5 : 0.0;
		float seen = left.g * 0.25 / max(left.g * 0.25 + light.g, 1e-6);
		return mix(vec3(none), color.rgb, seen);
	}
	return air_shown(c, left.g);
}
)";

static const char *DXSO_HELPERS = R"(
vec4 dx_mul(vec4 a, vec4 b)
{
	return mix(a * b, vec4(0.0), bvec4(uvec4(equal(a, vec4(0.0))) | uvec4(equal(b, vec4(0.0)))));
}

float dx_mul(float a, float b)
{
	return a == 0.0 || b == 0.0 ? 0.0 : a * b;
}

float dx_dot2(vec4 a, vec4 b)
{
	vec4 m = dx_mul(a, b);
	return m.x + m.y;
}

float dx_dot3(vec4 a, vec4 b)
{
	vec4 m = dx_mul(a, b);
	return m.x + m.y + m.z;
}

float dx_dot4(vec4 a, vec4 b)
{
	vec4 m = dx_mul(a, b);
	return m.x + m.y + m.z + m.w;
}

float dx_pow(float x, float y)
{
	return exp2(dx_mul(y, log2(abs(x))));
}

vec4 dx_lit(vec4 s)
{
	float d = max(s.x, 0.0);
	float sp = s.x > 0.0 && s.y > 0.0 ? dx_pow(s.y, clamp(s.w, -127.9961, 127.9961)) : 0.0;
	return vec4(1.0, d, sp, 1.0);
}

)";

class CDxsoTranslator
{
public:
	CDxsoTranslator( const uint32_t *pCode, const DxsoVariant_t &variant ) : m_pCode( pCode ), m_Variant( variant ) {}

	bool Run( std::string &glsl, DxsoShaderInfo_t &info, std::string &error, bool bEmit );

private:
	struct Param_t
	{
		uint32_t token;
		uint32_t rel;		// relative address token, 0 if none
		int Type() const { return ( ( token >> 28 ) & 7 ) | ( ( token >> 8 ) & 0x18 ); }
		int Num() const { return token & 0x7FF; }
		int Mask() const { return ( token >> 16 ) & 0xF; }
		int Swizzle() const { return ( token >> 16 ) & 0xFF; }
		int SrcMod() const { return ( token >> 24 ) & 0xF; }
		int DstMod() const { return ( token >> 20 ) & 0xF; }
		int Shift() const { return ( token >> 24 ) & 0xF; }
		bool Relative() const { return ( token & 0x2000 ) != 0; }
	};

	struct Instr_t
	{
		int op;
		uint32_t controls;
		bool bPredicated;
		Param_t dst;
		Param_t pred;
		Param_t src[4];
		int nSrc;
		const uint32_t *pRaw;
		int nRaw;
	};

	bool Decode( const uint32_t *&p, Instr_t &ins );
	void Scan( const Instr_t &ins );
	void Emit( const Instr_t &ins );

	std::string RegName( const Param_t &p, bool bDst );
	std::string Src( const Param_t &p );
	std::string SrcScalar( const Param_t &p );
	std::string SrcBool( const Param_t &p );
	std::string MaskStr( int mask );
	void Assign( const Instr_t &ins, const std::string &value );
	void Line( const std::string &s );
	std::string CmpOp( uint32_t controls );
	std::string Sample( const Instr_t &ins, int samplerNum, const std::string &coord, int mode, const std::string &extra );

	bool IsPixel() const { return m_Info.bPixel; }
	bool IsVS3() const { return !m_Info.bPixel && m_Info.major >= 3; }

	const uint32_t *m_pCode;
	DxsoVariant_t m_Variant;
	DxsoShaderInfo_t m_Info;
	std::string m_Error;

	// gathered by the scan pass
	int m_nTemps = 0;
	int m_nAddr = 0;
	bool m_bUsesLoop = false, m_bUsesPredicate = false, m_bUsesVPos = false, m_bUsesVFace = false;
	std::map<int, std::string> m_DefF, m_DefI, m_DefB;
	std::map<int, DxsoSemantic_t> m_InputDcl;	// reg -> semantic
	std::map<int, bool> m_InputCentroid;
	std::map<int, DxsoSemantic_t> m_OutputDcl;	// vs3 output reg -> semantic
	std::set<int> m_TexInputs, m_ColorInputs;	// ps2 t# and v#
	std::set<int> m_OutTex, m_OutColor;			// vs2 oT#, oD#
	bool m_bWritesFog = false, m_bWritesPts = false;
	std::set<int> m_Labels, m_ColorOuts;

	// emit pass
	std::string m_Body;
	int m_nIndent = 1;
	bool m_bInFunction = false;
	int m_nLoopDepth = 0;
};

bool CDxsoTranslator::Decode( const uint32_t *&p, Instr_t &ins )
{
	memset( &ins, 0, sizeof( ins ) );
	ins.pRaw = p;
	uint32_t tok = *p++;
	ins.op = tok & 0xFFFF;
	ins.controls = ( tok >> 16 ) & 0xFF;
	ins.bPredicated = ( tok & 0x10000000 ) != 0;

	if ( ins.op == OP_COMMENT )
	{
		p += ( tok >> 16 ) & 0x7FFF;
		return true;
	}
	if ( ins.op == OP_END )
		return true;

	int len = ( tok >> 24 ) & 0xF;
	const uint32_t *pEnd = p + len;
	ins.nRaw = len;

	auto param = [&]( Param_t &out )
	{
		out.token = *p++;
		out.rel = 0;
		// vs 2.0+ and ps 3.0 carry the address register in a second token
		if ( out.Relative() && ( m_Info.major >= 2 ) )
			out.rel = *p++;
	};

	switch ( ins.op )
	{
	case OP_DCL:
		ins.src[0].token = *p++;		// usage token
		param( ins.dst );
		break;
	case OP_DEF:
	case OP_DEFI:
	case OP_DEFB:
		param( ins.dst );
		ins.pRaw = p;					// the literal values
		break;
	default:
	{
		bool bHasDst = !( ins.op == OP_NOP || ins.op == OP_CALL || ins.op == OP_CALLNZ || ins.op == OP_LOOP || ins.op == OP_RET ||
			ins.op == OP_ENDLOOP || ins.op == OP_LABEL || ins.op == OP_REP || ins.op == OP_ENDREP || ins.op == OP_IF ||
			ins.op == OP_IFC || ins.op == OP_ELSE || ins.op == OP_ENDIF || ins.op == OP_BREAK || ins.op == OP_BREAKC ||
			ins.op == OP_BREAKP || ( ins.op == OP_TEXKILL && false ) );
		if ( ins.op == OP_TEXKILL )
			bHasDst = true;	// the register being tested sits in the dst slot
		if ( bHasDst )
			param( ins.dst );
		if ( ins.bPredicated )
			param( ins.pred );
		while ( p < pEnd && ins.nSrc < 4 )
			param( ins.src[ins.nSrc++] );
		break;
	}
	}
	p = pEnd;
	return true;
}

void CDxsoTranslator::Scan( const Instr_t &ins )
{
	auto noteDst = [&]( const Param_t &d )
	{
		switch ( d.Type() )
		{
		case REG_TEMP: m_nTemps = std::max( m_nTemps, d.Num() + 1 ); break;
		case REG_ADDR: if ( !IsPixel() ) m_nAddr = 1; break;
		case REG_RASTOUT:
			if ( d.Num() == 1 ) m_bWritesFog = true;
			if ( d.Num() == 2 ) m_bWritesPts = true;
			break;
		case REG_ATTROUT: m_OutColor.insert( d.Num() ); break;
		case REG_OUTPUT: if ( !IsVS3() ) m_OutTex.insert( d.Num() ); break;
		case REG_COLOROUT: m_ColorOuts.insert( d.Num() ); break;
		case REG_DEPTHOUT: m_Info.bWritesDepth = true; break;
		case REG_PREDICATE: m_bUsesPredicate = true; break;
		}
	};
	auto noteSrc = [&]( const Param_t &s )
	{
		switch ( s.Type() )
		{
		case REG_TEMP: m_nTemps = std::max( m_nTemps, s.Num() + 1 ); break;
		case REG_LOOP: m_bUsesLoop = true; break;
		case REG_PREDICATE: m_bUsesPredicate = true; break;
		case REG_MISCTYPE:
			if ( s.Num() == 0 ) m_bUsesVPos = true;
			else m_bUsesVFace = true;
			break;
		case REG_INPUT: if ( IsPixel() && m_Info.major < 3 ) m_ColorInputs.insert( s.Num() ); break;
		case REG_TEXTURE: if ( IsPixel() && m_Info.major < 3 ) m_TexInputs.insert( s.Num() ); break;
		}
		if ( s.rel && ( ( ( s.rel >> 28 ) & 7 ) | ( ( s.rel >> 8 ) & 0x18 ) ) == REG_LOOP )
			m_bUsesLoop = true;
	};

	switch ( ins.op )
	{
	case OP_DCL:
	{
		uint32_t usage = ins.src[0].token;
		const Param_t &d = ins.dst;
		if ( d.Type() == REG_SAMPLER )
		{
			int type = ( usage >> 27 ) & 0xF;
			m_Info.samplers[d.Num() & 15] = type == 3 ? DXSO_SAMPLER_CUBE : type == 4 ? DXSO_SAMPLER_VOLUME : DXSO_SAMPLER_2D;
		}
		else if ( d.Type() == REG_INPUT )
		{
			DxsoSemantic_t sem = { (int)( usage & 0x1F ), (int)( ( usage >> 16 ) & 0xF ), d.Num() };
			m_InputDcl[d.Num()] = sem;
			m_InputCentroid[d.Num()] = ( d.DstMod() & 4 ) != 0;
			if ( IsPixel() && m_Info.major < 3 )
				m_ColorInputs.insert( d.Num() );
		}
		else if ( d.Type() == REG_TEXTURE && IsPixel() )
		{
			m_TexInputs.insert( d.Num() );
			m_InputCentroid[100 + d.Num()] = ( d.DstMod() & 4 ) != 0;
		}
		else if ( d.Type() == REG_OUTPUT && IsVS3() )
		{
			DxsoSemantic_t sem = { (int)( usage & 0x1F ), (int)( ( usage >> 16 ) & 0xF ), d.Num() };
			m_OutputDcl[d.Num()] = sem;
		}
		else if ( d.Type() == REG_MISCTYPE )
		{
			if ( d.Num() == 0 ) m_bUsesVPos = true;
			else m_bUsesVFace = true;
		}
		break;
	}
	case OP_DEF:
	{
		const float *f = (const float *)ins.pRaw;
		m_DefF[ins.dst.Num()] = "vec4(" + Float( f[0] ) + ", " + Float( f[1] ) + ", " + Float( f[2] ) + ", " + Float( f[3] ) + ")";
		break;
	}
	case OP_DEFI:
	{
		const int *v = (const int *)ins.pRaw;
		m_DefI[ins.dst.Num()] = Fmt( "ivec4(%d, %d, %d, %d)", v[0], v[1], v[2], v[3] );
		break;
	}
	case OP_DEFB:
		m_DefB[ins.dst.Num()] = ins.pRaw[0] ? "true" : "false";
		break;
	case OP_LABEL:
		m_Labels.insert( ins.src[0].Num() );
		break;
	case OP_LOOP:
		m_bUsesLoop = true;
		break;
	default:
		if ( ins.dst.token )
			noteDst( ins.dst );
		for ( int i = 0; i < ins.nSrc; i++ )
			noteSrc( ins.src[i] );
		if ( ins.bPredicated )
			m_bUsesPredicate = true;
		break;
	}
}

std::string CDxsoTranslator::MaskStr( int mask )
{
	std::string s;
	for ( int i = 0; i < 4; i++ )
		if ( mask & ( 1 << i ) )
			s += "xyzw"[i];
	return s;
}

std::string CDxsoTranslator::RegName( const Param_t &p, bool bDst )
{
	int n = p.Num();
	switch ( p.Type() )
	{
	case REG_TEMP: return Fmt( "r%d", n );
	case REG_INPUT: return Fmt( "v%d", n );
	case REG_CONST:
	{
		if ( !p.rel && m_DefF.count( n ) )
			return Fmt( "c%d", n );
		if ( p.rel )
		{
			Param_t r = { p.rel, 0 };
			int comp = ( r.Swizzle() ) & 3;
			std::string idx = r.Type() == REG_LOOP ? "aL" : Fmt( "a0.%c", "xyzw"[comp] );
			int maxC = IsPixel() ? 223 : 255;
			return Fmt( "c[clamp(%s + %d, 0, %d)]", idx.c_str(), n, maxC );
		}
		return Fmt( "c[%d]", n );
	}
	case REG_ADDR: return IsPixel() ? Fmt( "t%d", n ) : "a0";
	case REG_RASTOUT: return n == 0 ? "oPos" : n == 1 ? "oFog" : "oPts";
	case REG_ATTROUT: return Fmt( "oD%d", n );
	case REG_OUTPUT: return IsVS3() ? Fmt( "o%d", n ) : Fmt( "oT%d", n );
	case REG_CONSTINT: return m_DefI.count( n ) ? Fmt( "i%d", n ) : Fmt( "i[%d]", n );
	case REG_COLOROUT: return Fmt( "oC%d", n );
	case REG_DEPTHOUT: return "oDepth";
	case REG_SAMPLER: return Fmt( "s%d", n );
	case REG_CONSTBOOL: return m_DefB.count( n ) ? Fmt( "b%d", n ) : Fmt( "(b[%d][%d] != 0u)", n / 4, n % 4 );
	case REG_LOOP: return "aL";
	case REG_MISCTYPE: return n == 0 ? "vPos" : "vFace";
	case REG_PREDICATE: return "p0";
	case REG_LABEL: return Fmt( "L%d", n );
	}
	m_Error = Fmt( "register type %d", p.Type() );
	return "UNKNOWN";
}

std::string CDxsoTranslator::Src( const Param_t &p )
{
	std::string reg = RegName( p, false );
	int t = p.Type();
	if ( t == REG_ADDR && !IsPixel() )
		reg = "vec4(a0)";
	else if ( t == REG_CONSTINT )
		reg = "vec4(" + reg + ")";
	else if ( t == REG_LOOP )
		reg = "vec4(float(aL))";
	else if ( t == REG_MISCTYPE && p.Num() == 1 )
		reg = "vec4(vFace)";

	int sw = p.Swizzle();
	if ( sw != 0xE4 )
	{
		std::string s = ".";
		for ( int i = 0; i < 4; i++ )
			s += "xyzw"[( sw >> ( 2 * i ) ) & 3];
		reg += s;
	}

	switch ( p.SrcMod() )
	{
	case 0: return reg;
	case 1: return "(-" + reg + ")";
	case 2: return "(" + reg + " - 0.5)";
	case 3: return "(0.5 - " + reg + ")";
	case 4: return "(" + reg + " * 2.0 - 1.0)";
	case 5: return "(1.0 - " + reg + " * 2.0)";
	case 6: return "(1.0 - " + reg + ")";
	case 7: return "(" + reg + " * 2.0)";
	case 8: return "(" + reg + " * -2.0)";
	case 9: return "(" + reg + " / " + reg + ".zzzz)";
	case 10: return "(" + reg + " / " + reg + ".wwww)";
	case 11: return "abs(" + reg + ")";
	case 12: return "(-abs(" + reg + "))";
	}
	m_Error = Fmt( "source modifier %d", p.SrcMod() );
	return reg;
}

// first component after the swizzle, what scalar instructions read
std::string CDxsoTranslator::SrcScalar( const Param_t &p )
{
	return Src( p ) + ".x";
}

std::string CDxsoTranslator::SrcBool( const Param_t &p )
{
	std::string reg = RegName( p, false );
	if ( p.Type() == REG_PREDICATE )
	{
		int comp = p.Swizzle() & 3;
		reg += Fmt( ".%c", "xyzw"[comp] );
		if ( p.SrcMod() == 13 )
			reg = "!" + reg;
	}
	return reg;
}

void CDxsoTranslator::Line( const std::string &s )
{
	for ( int i = 0; i < m_nIndent; i++ )
		m_Body += '\t';
	m_Body += s;
	m_Body += '\n';
}

// dst.mask = value.mask, with the dst modifiers and predication
void CDxsoTranslator::Assign( const Instr_t &ins, const std::string &value )
{
	const Param_t &d = ins.dst;
	std::string v = value;
	if ( d.DstMod() & 1 )
		v = "clamp(" + v + ", 0.0, 1.0)";

	int mask = d.Mask();
	std::string m = MaskStr( mask );
	std::string reg = RegName( d, true );

	if ( d.Type() == REG_ADDR && !IsPixel() )
	{
		// a0 holds ints, mova rounds to nearest
		Line( Fmt( "a0.%s = ivec4(floor(%s + 0.5)).%s;", m.c_str(), v.c_str(), m.c_str() ) );
		return;
	}
	if ( d.Type() == REG_PREDICATE )
	{
		Line( Fmt( "p0.%s = bvec4(%s).%s;", m.c_str(), v.c_str(), m.c_str() ) );
		return;
	}

	std::string full = mask == 0xF ? v : "(" + v + ")." + m;
	if ( mask == 0xF && v[0] != '(' && v.find( ' ' ) != std::string::npos )
		full = v;

	if ( ins.bPredicated )
	{
		// predicated writes only touch the components whose predicate is set
		std::string pred = SrcBool( ins.pred );
		bool bNot = ins.pred.SrcMod() == 13;
		int sw = ins.pred.Swizzle();
		Line( Fmt( "{ vec4 pv = %s;", v.c_str() ) );
		for ( int i = 0; i < 4; i++ )
		{
			if ( !( mask & ( 1 << i ) ) )
				continue;
			char comp = "xyzw"[( sw >> ( 2 * i ) ) & 3];
			Line( Fmt( "  if (%sp0.%c) %s.%c = pv.%c;", bNot ? "!" : "", comp, reg.c_str(), "xyzw"[i], "xyzw"[i] ) );
		}
		Line( "}" );
		return;
	}

	if ( mask == 0xF )
		Line( Fmt( "%s = %s;", reg.c_str(), v.c_str() ) );
	else
		Line( Fmt( "%s.%s = (%s).%s;", reg.c_str(), m.c_str(), v.c_str(), m.c_str() ) );
}

std::string CDxsoTranslator::CmpOp( uint32_t controls )
{
	switch ( controls & 7 )
	{
	case 1: return ">";
	case 2: return "==";
	case 3: return ">=";
	case 4: return "<";
	case 5: return "!=";
	case 6: return "<=";
	}
	return "==";
}

// mode: 0 plain, 1 projected, 2 bias, 3 lod, 4 grad
std::string CDxsoTranslator::Sample( const Instr_t &ins, int s, const std::string &coord, int mode, const std::string &extra )
{
	DxsoSamplerType_t type = m_Info.samplers[s & 15];
	bool bShadow = IsPixel() && type == DXSO_SAMPLER_2D && ( m_Variant.depthSamplers & ( 1 << s ) );
	if ( m_Variant.lamps && s == (int)m_Variant.lamps - 1 )
		return Fmt( "lamps_at(%s)", coord.c_str() );
	std::string name = Fmt( "s%d", s );
	if ( !IsPixel() )
		name = Fmt( "vs%d", s );

	std::string c = coord;
	if ( bShadow )
	{
		// d3d9 compares against z and returns the filtered result in every channel
		switch ( mode )
		{
		case 1: return Fmt( "vec4(textureProj(%s, %s))", name.c_str(), c.c_str() );
		case 3: return Fmt( "vec4(textureLod(%s, %s.xyz, 0.0))", name.c_str(), c.c_str() );
		default: return Fmt( "vec4(texture(%s, %s.xyz))", name.c_str(), c.c_str() );
		}
	}

	const char *sw = type == DXSO_SAMPLER_2D ? ".xy" : ".xyz";
	switch ( mode )
	{
	case 1:
		if ( type == DXSO_SAMPLER_2D )
			return Fmt( "textureProj(%s, %s.xyw)", name.c_str(), c.c_str() );
		if ( type == DXSO_SAMPLER_VOLUME )
			return Fmt( "textureProj(%s, %s)", name.c_str(), c.c_str() );
		return Fmt( "texture(%s, %s.xyz / %s.w)", name.c_str(), c.c_str(), c.c_str() );
	case 2: return Fmt( "texture(%s, %s%s, %s.w)", name.c_str(), c.c_str(), sw, c.c_str() );
	case 3: return Fmt( "textureLod(%s, %s%s, %s.w)", name.c_str(), c.c_str(), sw, c.c_str() );
	case 4: return Fmt( "textureGrad(%s, %s%s, %s)", name.c_str(), c.c_str(), sw, extra.c_str() );
	}
	return Fmt( "texture(%s, %s%s)", name.c_str(), c.c_str(), sw );
}

void CDxsoTranslator::Emit( const Instr_t &ins )
{
	const Param_t *s = ins.src;
	auto S = [&]( int i ) { return Src( s[i] ); };
	auto SS = [&]( int i ) { return SrcScalar( s[i] ); };

	switch ( ins.op )
	{
	case OP_NOP:
	case OP_DCL:
	case OP_DEF:
	case OP_DEFI:
	case OP_DEFB:
	case OP_COMMENT:
	case OP_PHASE:
		return;

	case OP_MOV: Assign( ins, S( 0 ) ); return;
	case OP_MOVA: Assign( ins, S( 0 ) ); return;
	case OP_ADD: Assign( ins, S( 0 ) + " + " + S( 1 ) ); return;
	case OP_SUB: Assign( ins, S( 0 ) + " - " + S( 1 ) ); return;
	// d3d9 multiplies the legacy way, zero times anything is zero, even inf and nan
	case OP_MUL: Assign( ins, "dx_mul(" + S( 0 ) + ", " + S( 1 ) + ")" ); return;
	case OP_MAD: Assign( ins, "dx_mul(" + S( 0 ) + ", " + S( 1 ) + ") + " + S( 2 ) ); return;
	case OP_MIN: Assign( ins, "min(" + S( 0 ) + ", " + S( 1 ) + ")" ); return;
	case OP_MAX: Assign( ins, "max(" + S( 0 ) + ", " + S( 1 ) + ")" ); return;
	case OP_SLT: Assign( ins, "vec4(lessThan(" + S( 0 ) + ", " + S( 1 ) + "))" ); return;
	case OP_SGE: Assign( ins, "vec4(greaterThanEqual(" + S( 0 ) + ", " + S( 1 ) + "))" ); return;
	case OP_FRC: Assign( ins, "fract(" + S( 0 ) + ")" ); return;
	case OP_ABS: Assign( ins, "abs(" + S( 0 ) + ")" ); return;
	case OP_SGN: Assign( ins, "sign(" + S( 0 ) + ")" ); return;
	case OP_DP3: Assign( ins, "vec4(dx_dot3(" + S( 0 ) + ", " + S( 1 ) + "))" ); return;
	case OP_DP4: Assign( ins, "vec4(dx_dot4(" + S( 0 ) + ", " + S( 1 ) + "))" ); return;
	case OP_DP2ADD: Assign( ins, "vec4(dx_dot2(" + S( 0 ) + ", " + S( 1 ) + ") + " + SS( 2 ) + ")" ); return;
	case OP_LRP: Assign( ins, "mix(" + S( 2 ) + ", " + S( 1 ) + ", " + S( 0 ) + ")" ); return;
	case OP_CMP: Assign( ins, "mix(" + S( 2 ) + ", " + S( 1 ) + ", vec4(greaterThanEqual(" + S( 0 ) + ", vec4(0.0))))" ); return;
	case OP_CND: Assign( ins, "mix(" + S( 2 ) + ", " + S( 1 ) + ", vec4(greaterThan(" + S( 0 ) + ", vec4(0.5))))" ); return;
	case OP_CRS: Assign( ins, "vec4(cross(" + S( 0 ) + ".xyz, " + S( 1 ) + ".xyz), 0.0)" ); return;
	case OP_NRM: Assign( ins, "dx_mul(" + S( 0 ) + ", vec4(inversesqrt(dx_dot3(" + S( 0 ) + ", " + S( 0 ) + "))))" ); return;
	case OP_DSX: Assign( ins, "dFdx(" + S( 0 ) + ")" ); return;
	case OP_DSY: Assign( ins, "dFdy(" + S( 0 ) + ")" ); return;

	// d3d9's scalar ops take the absolute value where the math would break
	case OP_RCP: Assign( ins, "vec4(1.0 / " + SS( 0 ) + ")" ); return;
	case OP_RSQ: Assign( ins, "vec4(inversesqrt(abs(" + SS( 0 ) + ")))" ); return;
	case OP_EXP:
	case OP_EXPP: Assign( ins, "vec4(exp2(" + SS( 0 ) + "))" ); return;
	case OP_LOG:
	case OP_LOGP: Assign( ins, "vec4(log2(abs(" + SS( 0 ) + ")))" ); return;
	case OP_POW: Assign( ins, "vec4(dx_pow(" + SS( 0 ) + ", " + SS( 1 ) + "))" ); return;
	case OP_SINCOS:
	{
		std::string a = SS( 0 );
		Assign( ins, "vec4(cos(" + a + "), sin(" + a + "), 0.0, 0.0)" );
		return;
	}
	case OP_LIT:
	{
		std::string v = S( 0 );
		Assign( ins, "dx_lit(" + v + ")" );
		return;
	}
	case OP_DST: Assign( ins, "vec4(1.0, " + S( 0 ) + ".y * " + S( 1 ) + ".y, " + S( 0 ) + ".z, " + S( 1 ) + ".w)" ); return;

	case OP_M4x4:
	case OP_M4x3:
	case OP_M3x4:
	case OP_M3x3:
	case OP_M3x2:
	{
		int rows = ins.op == OP_M4x4 || ins.op == OP_M3x4 ? 4 : ins.op == OP_M3x2 ? 2 : 3;
		bool b4 = ins.op == OP_M4x4 || ins.op == OP_M4x3;
		std::string v = S( 0 ), parts;
		for ( int r = 0; r < 4; r++ )
		{
			if ( r )
				parts += ", ";
			if ( r >= rows )
			{
				parts += "0.0";
				continue;
			}
			Param_t row = s[1];
			row.token = ( row.token & ~0x7FFu ) | ( ( row.Num() + r ) & 0x7FF );
			std::string m = Src( row );
			parts += b4 ? "dx_dot4(" + v + ", " + m + ")" : "dx_dot3(" + v + ", " + m + ")";
		}
		Assign( ins, "vec4(" + parts + ")" );
		return;
	}

	case OP_SETP: Assign( ins, CmpOp( ins.controls ) == "==" ? "equal(" + S( 0 ) + ", " + S( 1 ) + ")" :
		Fmt( "%s(%s, %s)", ins.controls == 1 ? "greaterThan" : ins.controls == 3 ? "greaterThanEqual" : ins.controls == 4 ? "lessThan" :
			ins.controls == 5 ? "notEqual" : "lessThanEqual", S( 0 ).c_str(), S( 1 ).c_str() ) );
		return;

	// texturing
	case OP_TEX:
	{
		if ( !IsPixel() || m_Info.major < 2 )
		{
			m_Error = "ps 1.x texturing";
			return;
		}
		int mode = ( ins.controls & 1 ) ? 1 : ( ins.controls & 2 ) ? 2 : 0;
		Assign( ins, Sample( ins, s[1].Num(), S( 0 ), mode, "" ) );
		return;
	}
	case OP_TEXLDL: Assign( ins, Sample( ins, s[1].Num(), S( 0 ), 3, "" ) ); return;
	case OP_TEXLDD: Assign( ins, Sample( ins, s[1].Num(), S( 0 ), 4, S( 2 ) + Fmt( "%s, ", m_Info.samplers[s[1].Num() & 15] == DXSO_SAMPLER_2D ? ".xy" : ".xyz" ) + S( 3 ) + ( m_Info.samplers[s[1].Num() & 15] == DXSO_SAMPLER_2D ? ".xy" : ".xyz" ) ) ); return;
	case OP_TEXKILL:
	{
		// the dst slot holds the register, each written component is tested
		std::string reg = RegName( ins.dst, false );
		std::string m = MaskStr( ins.dst.Mask() ? ins.dst.Mask() : 0x7 );
		if ( m.size() == 1 )
			Line( Fmt( "if (%s.%s < 0.0) discard;", reg.c_str(), m.c_str() ) );
		else
			Line( Fmt( "if (any(lessThan(%s.%s, vec%d(0.0)))) discard;", reg.c_str(), m.c_str(), (int)m.size() ) );
		return;
	}

	// flow control
	case OP_IF: Line( "if (" + SrcBool( s[0] ) + ") {" ); m_nIndent++; return;
	case OP_IFC: Line( "if (" + SS( 0 ) + " " + CmpOp( ins.controls ) + " " + SS( 1 ) + ") {" ); m_nIndent++; return;
	case OP_ELSE: m_nIndent--; Line( "} else {" ); m_nIndent++; return;
	case OP_ENDIF: m_nIndent--; Line( "}" ); return;
	case OP_BREAK: Line( "break;" ); return;
	case OP_BREAKC: Line( "if (" + SS( 0 ) + " " + CmpOp( ins.controls ) + " " + SS( 1 ) + ") break;" ); return;
	case OP_BREAKP: Line( "if (" + SrcBool( s[0] ) + ") break;" ); return;
	case OP_REP:
	{
		std::string count = RegName( s[0], false ) + ".x";
		Line( Fmt( "for (int rep%d = 0; rep%d < %s; rep%d++) {", m_nLoopDepth, m_nLoopDepth, count.c_str(), m_nLoopDepth ) );
		m_nLoopDepth++;
		m_nIndent++;
		return;
	}
	case OP_ENDREP:
	case OP_ENDLOOP:
		m_nIndent--;
		m_nLoopDepth--;
		Line( "}" );
		if ( ins.op == OP_ENDLOOP )
			Line( "aL = aLSave[--aLDepth];" );
		return;
	case OP_LOOP:
	{
		// i#.x iterations, aL starts at i#.y and steps by i#.z
		std::string i = RegName( s[1], false );
		Line( "aLSave[aLDepth++] = aL;" );
		Line( Fmt( "aL = %s.y;", i.c_str() ) );
		Line( Fmt( "for (int loop%d = 0; loop%d < %s.x; loop%d++, aL += %s.z) {", m_nLoopDepth, m_nLoopDepth, i.c_str(), m_nLoopDepth, i.c_str() ) );
		m_nLoopDepth++;
		m_nIndent++;
		return;
	}
	case OP_CALL: Line( Fmt( "L%d();", s[0].Num() ) ); return;
	case OP_CALLNZ: Line( "if (" + SrcBool( s[1] ) + ") " + Fmt( "L%d();", s[0].Num() ) ); return;
	case OP_RET:
		if ( m_nIndent == 1 )
		{
			// the end of main or of a subroutine
			m_Body += "}\n\n";
			m_bInFunction = false;
		}
		else
		{
			Line( "return;" );
		}
		return;
	case OP_LABEL:
		m_Body += Fmt( "void L%d()\n{\n", s[0].Num() );
		m_bInFunction = true;
		return;
	}

	m_Error = Fmt( "unhandled opcode %d", ins.op );
}

bool CDxsoTranslator::Run( std::string &glsl, DxsoShaderInfo_t &info, std::string &error, bool bEmit )
{
	uint32_t version = m_pCode[0];
	m_Info.bPixel = ( version >> 16 ) == 0xFFFF;
	m_Info.major = ( version >> 8 ) & 0xFF;
	m_Info.minor = version & 0xFF;
	if ( m_Info.major < 2 )
	{
		error = Fmt( "%s_%d_%d isn't supported", m_Info.bPixel ? "ps" : "vs", m_Info.major, m_Info.minor );
		return false;
	}

	// pass 1, what gets declared
	std::vector<Instr_t> instrs;
	const uint32_t *p = m_pCode + 1;
	for ( ;; )
	{
		Instr_t ins;
		if ( !Decode( p, ins ) )
			break;
		if ( ins.op == OP_END )
			break;
		if ( ins.op == OP_COMMENT )
			continue;
		Scan( ins );
		instrs.push_back( ins );
	}

	for ( auto &kv : m_InputDcl )
		m_Info.inputs.push_back( kv.second );
	m_Info.nColorOutputs = m_ColorOuts.empty() ? 0 : *m_ColorOuts.rbegin() + 1;
	if ( !IsPixel() )
	{
		// what the pixel shader can read, the emit pass declares the same set
		uint32_t written = 0;
		if ( IsVS3() )
		{
			for ( auto &kv : m_OutputDcl )
			{
				const DxsoSemantic_t &sem = kv.second;
				if ( !( sem.usage == USAGE_POSITION && sem.index == 0 ) && sem.usage != USAGE_PSIZE )
					written |= 1u << DxsoVaryingLocation( sem.usage, sem.index );
			}
		}
		else
		{
			for ( int n : m_OutColor )
				written |= 1u << DxsoVaryingLocation( USAGE_COLOR, n );
			for ( int n : m_OutTex )
				written |= 1u << DxsoVaryingLocation( USAGE_TEXCOORD, n );
			if ( m_bWritesFog )
				written |= 1u << DxsoVaryingLocation( USAGE_FOG, 0 );
		}
		m_Info.vsOutputs = written;
	}
	info = m_Info;
	if ( !bEmit )
		return true;

	// pass 2, the body
	m_Body = "void dx_main()\n{\n";
	for ( const Instr_t &ins : instrs )
	{
		Emit( ins );
		if ( !m_Error.empty() )
		{
			error = m_Error;
			return false;
		}
	}
	if ( m_Body.size() < 2 || m_Body.compare( m_Body.size() - 3, 3, "}\n\n" ) != 0 )
		m_Body += "}\n";

	// declarations
	std::string g = "#version 450\n";
	g += Fmt( "// %s_%d_%d\n\n", IsPixel() ? "ps" : "vs", m_Info.major, m_Info.minor );

	g += Fmt( "layout(std140, set = 0, binding = %d) uniform Consts\n{\n\tvec4 c[%d];\n\tivec4 i[16];\n\tuvec4 b[4];\n};\n\n",
		IsPixel() ? DXSO_BINDING_PS_CONSTS : DXSO_BINDING_VS_CONSTS, IsPixel() ? 224 : 256 );
	g += Fmt( "layout(std140, set = 0, binding = %d) uniform State\n{\n\tvec4 halfPixel;\n\tvec4 fogColor;\n\tvec4 fogParams;\n\tivec4 fogMode;\n\tivec4 alphaTest;\n\tvec4 alphaRef;\n\tivec4 clipMask;\n\tvec4 clipPlanes[8];\n\tvec4 depth;\n\tvec4 depthRow;\n\tvec4 air;\n\tvec4 airPixel;\n\tvec4 airRay;\n\tvec4 airVolume;\n\tvec4 airShell[2];\n\tvec4 airLand[2];\n\tvec4 airSky[3];\n\tvec4 airWorld[3];\n\tvec4 bend[5];\n};\n\n", DXSO_BINDING_STATE );

	for ( int i = 0; i < 16; i++ )
	{
		DxsoSamplerType_t t = m_Info.samplers[i];
		if ( t == DXSO_SAMPLER_NONE )
			continue;
		bool bShadow = IsPixel() && t == DXSO_SAMPLER_2D && ( m_Variant.depthSamplers & ( 1 << i ) );
		const char *type = bShadow ? "sampler2DShadow" : t == DXSO_SAMPLER_CUBE ? "samplerCube" : t == DXSO_SAMPLER_VOLUME ? "sampler3D" : "sampler2D";
		int binding = IsPixel() ? DXSO_BINDING_PS_SAMPLERS + i : DXSO_BINDING_VS_SAMPLERS + ( i & 3 );
		g += Fmt( "layout(set = 0, binding = %d) uniform %s %s%d;\n", binding, type, IsPixel() ? "s" : "vs", i );
	}
	g += "\n";

	for ( auto &kv : m_DefF )
		g += Fmt( "const vec4 c%d = %s;\n", kv.first, kv.second.c_str() );
	for ( auto &kv : m_DefI )
		g += Fmt( "const ivec4 i%d = %s;\n", kv.first, kv.second.c_str() );
	for ( auto &kv : m_DefB )
		g += Fmt( "const bool b%d = %s;\n", kv.first, kv.second.c_str() );

	std::string init, epilog;
	if ( !IsPixel() )
	{
		for ( auto &kv : m_InputDcl )
			g += Fmt( "layout(location = %d) in vec4 v%d;\n", kv.first, kv.first );

		// outputs go through vec4 registers, copied out at the end
		std::vector<std::pair<int, std::string>> outs;	// location, register
		if ( IsVS3() )
		{
			epilog += "\tvec4 pos = vec4(0.0);\n";
			for ( auto &kv : m_OutputDcl )
			{
				const DxsoSemantic_t &sem = kv.second;
				g += Fmt( "vec4 o%d = vec4(0.0);\n", kv.first );
				if ( sem.usage == USAGE_POSITION && sem.index == 0 )
					epilog += Fmt( "\tpos = o%d;\n", kv.first );
				else if ( sem.usage == USAGE_PSIZE )
					epilog += Fmt( "\tgl_PointSize = o%d.x;\n", kv.first );
				else
					outs.push_back( { DxsoVaryingLocation( sem.usage, sem.index ), Fmt( "o%d", kv.first ) } );
			}
		}
		else
		{
			g += "vec4 oPos = vec4(0.0);\n";
			epilog += "\tvec4 pos = oPos;\n";
			for ( int n : m_OutColor )
			{
				g += Fmt( "vec4 oD%d = vec4(0.0);\n", n );
				// d3d9 saturates the colour outputs
				outs.push_back( { DxsoVaryingLocation( USAGE_COLOR, n ), Fmt( "clamp(oD%d, 0.0, 1.0)", n ) } );
			}
			for ( int n : m_OutTex )
			{
				g += Fmt( "vec4 oT%d = vec4(0.0);\n", n );
				outs.push_back( { DxsoVaryingLocation( USAGE_TEXCOORD, n ), Fmt( "oT%d", n ) } );
			}
			if ( m_bWritesFog )
			{
				g += "vec4 oFog = vec4(0.0);\n";
				outs.push_back( { DxsoVaryingLocation( USAGE_FOG, 0 ), "oFog" } );
			}
			if ( m_bWritesPts )
			{
				g += "vec4 oPts = vec4(0.0);\n";
				epilog += "\tgl_PointSize = oPts.x;\n";
			}
		}
		uint32_t written = 0;
		for ( auto &o : outs )
		{
			g += Fmt( "layout(location = %d) out vec4 out_%d;\n", o.first, o.first );
			epilog += Fmt( "\tout_%d = %s;\n", o.first, o.second.c_str() );
			written |= 1u << o.first;
		}
		m_Info.vsOutputs = written;
		for ( int loc = 0; loc < 32; loc++ )
		{
			if ( ( m_Variant.psReads & ~written ) & ( 1u << loc ) )
			{
				g += Fmt( "layout(location = %d) out vec4 out_%d;\n", loc, loc );
				// an unwritten fog is no fog, unwritten colours are white
				bool bOne = loc <= 1 || loc == DxsoVaryingLocation( USAGE_FOG, 0 );
				epilog += Fmt( "\tout_%d = vec4(%s);\n", loc, bOne ? "1.0" : "0.0" );
			}
		}

		epilog += "\tpos = bent(pos);\n";
		if ( m_Variant.air == GMX_AIR_BY_VERTEX )
		{
			g += Fmt( "layout(location = %d) out vec3 airLight;\nlayout(location = %d) out vec3 airLeft;\n", AIR_LIGHT_LOCATION, AIR_LIGHT_LOCATION + 1 );
			epilog +=
				"\t{\n\t\tfloat ahead = max(pos.w, 1.0), gone;\n\t\tvec3 light, left, behind;\n"
				"\t\tair_at(halfPixel.zw + (pos.xy / ahead * 0.5 + vec2(0.5, -0.5)) / halfPixel.xy, ahead, light, left, gone, behind);\n"
				"\t\tairLight = mix(light, behind, gone);\n\t\tairLeft = left * (1.0 - gone);\n\t}\n";
		}

		g += DXSO_BEND;
		// d3d9 clips against user planes in clip space
		// spelled out so there's no cull distance taking a slot
		g += "out gl_PerVertex\n{\n\tvec4 gl_Position;\n\tfloat gl_PointSize;\n\tfloat gl_ClipDistance[8];\n};\n";
		epilog += "\tfor (int k = 0; k < 8; k++)\n\t\tgl_ClipDistance[k] = ( clipMask.x & ( 1 << k ) ) != 0 ? dot( clipMask.y != 0 ? vec4( pos.xy, 1.0, pos.w ) : pos, clipPlanes[k] ) : 1.0;\n";
		// d3d9 samples pixels at their corner, Vulkan at the center
		epilog += "\tpos.xy += halfPixel.xy * pos.w;\n";
		// dx9.slang's dx9_reverse
		epilog +=
			"\tif (depth.x != 0.0) {\n"
			"\t\tfloat z = pos.w - pos.z;\n"
			"\t\tif (depth.y != 0.0 && pos.w > 4.0 * depthRow.w && abs(pos.z - (depthRow.x * pos.w + depthRow.y)) <= 4e-6 * pos.w + 0.02)\n"
			"\t\t\tz = depthRow.z * pos.w + depthRow.w;\n"
			"\t\tfloat most = abs(z) / 1024.0;\n"
			"\t\tpos.z = z + z * depth.z + clamp(depth.w * pos.w, -most, most);\n"
			"\t}\n";
		epilog += "\tgl_Position = pos;\n";
	}
	else
	{
		uint32_t avail = m_Variant.vsOutputs;
		auto input = [&]( const std::string &name, int loc, bool bCentroid )
		{
			if ( avail & ( 1u << loc ) )
				g += Fmt( "layout(location = %d) %sin vec4 %s;\n", loc, bCentroid ? "centroid " : "", name.c_str() );
			else // d3d9's unwritten colours are white
				g += Fmt( "const vec4 %s = vec4(%s);\n", name.c_str(), loc <= 1 ? "1.0" : "0.0" );
		};
		if ( m_Info.major >= 3 )
		{
			for ( auto &kv : m_InputDcl )
				input( Fmt( "v%d", kv.first ), DxsoVaryingLocation( kv.second.usage, kv.second.index ), m_InputCentroid[kv.first] );
		}
		else
		{
			for ( int n : m_ColorInputs )
				input( Fmt( "v%d", n ), DxsoVaryingLocation( USAGE_COLOR, n ), m_InputCentroid[n] );
			for ( int n : m_TexInputs )
				input( Fmt( "t%d", n ), DxsoVaryingLocation( USAGE_TEXCOORD, n ), m_InputCentroid[100 + n] );
			// fixed function fog after the shader, only ps 2.x gets it
			if ( avail & ( 1u << DxsoVaryingLocation( USAGE_FOG, 0 ) ) )
				g += Fmt( "layout(location = %d) in vec4 vFog;\n", DxsoVaryingLocation( USAGE_FOG, 0 ) );
			else
				g += "const vec4 vFog = vec4(1.0);\n";
		}
		for ( int n : m_ColorOuts )
		{
			g += Fmt( "vec4 oC%d = vec4(0.0);\n", n );
			g += Fmt( "layout(location = %d) out vec4 out_%d;\n", n, n );
			epilog += Fmt( "\tout_%d = oC%d;\n", n, n );
		}
		if ( m_Info.bWritesDepth )
		{
			g += "vec4 oDepth = vec4(0.0);\n";
			epilog += "\tgl_FragDepth = depth.x != 0.0 ? 1.0 - oDepth.x : oDepth.x;\n";
		}
		if ( m_bUsesVPos )
			init += "\tvPos = vec4(gl_FragCoord.xy - 0.5, 0.0, 0.0);\n";
		if ( m_bUsesVFace )
			init += "\tvFace = gl_FrontFacing ? 1.0 : -1.0;\n";
		if ( m_bUsesVPos )
			g += "vec4 vPos;\n";
		if ( m_bUsesVFace )
			g += "float vFace;\n";

		if ( m_ColorOuts.count( 0 ) )
		{
			// alpha test then fog, like d3d9 does after the pixel shader
			g += Fmt( "layout(constant_id = %d) const int whole = 0;\n", DXSO_CONSTANT_WHOLE );
			std::string at =
				"\tif (whole == 0 && alphaTest.x != 0) {\n"
				"\t\tfloat a = oC0.a, ref = alphaRef.x;\n"
				"\t\tbool pass = alphaTest.x == 1 ? false : alphaTest.x == 2 ? a < ref : alphaTest.x == 3 ? a == ref : alphaTest.x == 4 ? a <= ref :\n"
				"\t\t\talphaTest.x == 5 ? a > ref : alphaTest.x == 6 ? a != ref : alphaTest.x == 7 ? a >= ref : true;\n"
				"\t\tif (!pass) discard;\n"
				"\t}\n";
			std::string fog;
			if ( m_Info.major < 3 )
			{
				fog =
					"\tif (fogMode.x != 0) {\n"
					"\t\tfloat f;\n"
					"\t\tif (fogMode.x == 1) {\n"
					"\t\t\tf = vFog.x;\n"
					"\t\t} else {\n"
					"\t\t\tfloat d = fogMode.z != 0 ? 1.0 / gl_FragCoord.w : depth.x != 0.0 ? 1.0 - gl_FragCoord.z : gl_FragCoord.z;\n"
					"\t\t\tf = fogMode.y == 3 ? ( fogParams.y - d ) * fogParams.w : fogMode.y == 1 ? exp( -d * fogParams.z ) : exp( -( d * fogParams.z ) * ( d * fogParams.z ) );\n"
					"\t\t}\n"
					"\t\toC0.rgb = mix(fogColor.rgb, oC0.rgb, clamp(f, 0.0, 1.0));\n"
					"\t}\n";
			}
			std::string air;
			if ( m_Variant.air == GMX_AIR_BY_PIXEL )
				air = "\toC0.rgb = gmx_air(oC0);\n";
			else if ( m_Variant.air == GMX_AIR_BY_VERTEX )
			{
				g += Fmt( "layout(location = %d) in vec3 airLight;\nlayout(location = %d) in vec3 airLeft;\n", AIR_LIGHT_LOCATION, AIR_LIGHT_LOCATION + 1 );
				air = "\toC0.rgb = air_shown((air.z != 0.0 ? oC0.rgb : pow(max(oC0.rgb, vec3(0.0)), vec3(2.2))) * airLeft + airLight, airLeft.g);\n";
			}
			std::string blend;
			if ( m_Variant.plants && m_Info.major < 3 )
			{
				// the two share a plant's pixels between them
				blend = Fmt( "\tfloat share = vFog.y >= 15.5 ? vFog.y - 16.0 : vFog.y, dots = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
					"\tif (share > 0.5) {\n"
					"\t\tint its = (1 << int(share / 16.0 * %d.0 + dots)) - 1;\n"
					"\t\tif (vFog.y < 15.5) its = ~its;\n"
					"\t\tif ((its & %d) == 0) discard;\n"
					"\t\tgl_SampleMask[0] = its;\n"
					"\t} else\n"
					"\t\tgl_SampleMask[0] = -1;\n", m_Variant.plants, ( 1 << m_Variant.plants ) - 1 );
			}
			epilog = blend + at + fog + air + epilog;
		}
	}

	g += Fmt( "\n" );
	for ( int r = 0; r < m_nTemps; r++ )
		g += Fmt( "vec4 r%d = vec4(0.0);\n", r );
	if ( m_nAddr )
		g += "ivec4 a0 = ivec4(0);\n";
	if ( m_bUsesLoop )
		g += "int aL = 0;\nint aLSave[8];\nint aLDepth = 0;\n";
	if ( m_bUsesPredicate )
		g += "bvec4 p0 = bvec4(false);\n";
	g += DXSO_HELPERS;
	if ( m_Variant.air )
	{
		g += Fmt( "layout(set = 0, binding = %d) uniform sampler3D airLights;\nlayout(set = 0, binding = %d) uniform sampler3D airLefts;\n"
			"layout(set = 0, binding = %d) uniform sampler2D airAround;\n", DXSO_BINDING_GMX_AIR, DXSO_BINDING_GMX_AIR + 1, DXSO_BINDING_GMX_SKY );
		g += DXSO_AIR;
		if ( IsPixel() )
			g += DXSO_AIR_PIXEL;
	}

	if ( m_Variant.lamps )
		g += DXSO_LAMPS;

	for ( int l : m_Labels )
		g += Fmt( "void L%d();\n", l );
	g += "\n" + m_Body + "\n";
	g += "void main()\n{\n" + init + "\tdx_main();\n" + epilog + "}\n";

	glsl = g;
	info = m_Info;
	return true;
}

bool DxsoParse( const uint32_t *pCode, DxsoShaderInfo_t &info, std::string &error )
{
	std::string glsl;
	CDxsoTranslator t( pCode, DxsoVariant_t() );
	return t.Run( glsl, info, error, false );
}

bool DxsoToGLSL( const uint32_t *pCode, const DxsoVariant_t &variant, std::string &glsl, DxsoShaderInfo_t &info, std::string &error )
{
	CDxsoTranslator t( pCode, variant );
	return t.Run( glsl, info, error, true );
}
