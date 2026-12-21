#pragma once

// The geometry a curve object makes, as Blender's legacy curves do (its curve_bevel.cc and displist.cc): a cross-section
// (a round bevel, another curve, or a drawn profile, and the extrusion) swept along each spline, twisted, tilted and
// scaled by its points' radius or a taper curve, and the surfaces where curves with Junctions on meet. Textured by
// distance in world units, as brush faces are.
// C++17, for the compilers as well as Hammer. Needs a DVector (x, y, z doubles with Dot, Cross, Length, Min and Max)
// from "dvector.h", and Clipper2 (curvejoins.h)

#include "hammer/hammermesh.h"
#include "dvector.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// A curve as a line of points
namespace curveops
{
	using hammermesh::CurveData;
	using hammermesh::CurvePoint;
	using hammermesh::Spline;

	// The curve as a line, a spline at a time
	struct Sample
	{
		DVector position;
		// along the curve, unit length
		DVector tangent;
		double flTilt;
		double flRadius;
		// distance along the spline from its start
		double flDistance;
	};

	namespace detail
	{
		inline DVector Cubic( const DVector &p0, const DVector &p1, const DVector &p2, const DVector &p3, double t )
		{
			const double u = 1.0 - t;
			return p0 * ( u * u * u ) + p1 * ( 3.0 * u * u * t ) + p2 * ( 3.0 * u * t * t ) + p3 * ( t * t * t );
		}

		inline DVector CubicTangent( const DVector &p0, const DVector &p1, const DVector &p2, const DVector &p3, double t )
		{
			const double u = 1.0 - t;
			return ( p1 - p0 ) * ( 3.0 * u * u ) + ( p2 - p1 ) * ( 6.0 * u * t ) + ( p3 - p2 ) * ( 3.0 * t * t );
		}

		inline DVector Normalized( const DVector &v, const DVector &fallback )
		{
			double flLength = v.Length();
			return flLength > 1e-12 ? v * ( 1.0 / flLength ) : fallback;
		}
	}

	inline DVector Position( const CurvePoint &point )
	{
		return DVector( point.position[0], point.position[1], point.position[2] );
	}


	inline DVector Handle( const CurvePoint &point, int nSide )
	{
		return DVector( point.handles[nSide][0], point.handles[nSide][1], point.handles[nSide][2] );
	}


	inline bool IsBezier( const Spline &spline )
	{
		return spline.type == hammermesh::BezierSpline;
	}


	inline bool IsCyclic( const Spline &spline )
	{
		return ( spline.flags & hammermesh::SplineCyclic ) && spline.pointCount > 1;
	}


	// A point along a Bezier span from a point to the next, at t from 0 to 1
	inline DVector SpanPoint( const CurvePoint &a, const CurvePoint &b, double t )
	{
		return detail::Cubic( Position( a ), Handle( a, 1 ), Handle( b, 0 ), Position( b ), t );
	}


	// Its resolution's segments per span for Bezier splines, the points of poly ones. A cyclic spline's first sample
	// isn't repeated at its end
	inline std::vector<Sample> Evaluate( const CurveData &data, uint32_t nSpline, int nResolution = 0 )
	{
		std::vector<Sample> samples;
		if ( nSpline >= data.splines.size() )
			return samples;
		const Spline &spline = data.splines[nSpline];
		const uint32_t n = spline.pointCount;
		if ( !n )
			return samples;
		const CurvePoint *points = &data.points[spline.pointFirst];
		const bool bCyclic = IsCyclic( spline );

		if ( !IsBezier( spline ) || n == 1 )
		{
			for ( uint32_t k = 0; k < n; k++ )
			{
				Sample sample;
				sample.position = Position( points[k] );
				int nPrev = k > 0 ? (int)k - 1 : bCyclic ? (int)n - 1 : (int)k;
				int nNext = k + 1 < n ? (int)k + 1 : bCyclic ? 0 : (int)k;
				sample.tangent = detail::Normalized( Position( points[nNext] ) - Position( points[nPrev] ), DVector( 1, 0, 0 ) );
				sample.flTilt = points[k].tilt;
				sample.flRadius = points[k].radius;
				samples.push_back( sample );
			}
		}
		else
		{
			const int nSteps = std::max( nResolution > 0 ? nResolution : (int)spline.resolution, 1 );
			const uint32_t nSpans = bCyclic ? n : n - 1;
			for ( uint32_t s = 0; s < nSpans; s++ )
			{
				const CurvePoint &a = points[s], &b = points[( s + 1 ) % n];
				const DVector p0 = Position( a ), p1 = Handle( a, 1 ), p2 = Handle( b, 0 ), p3 = Position( b );
				for ( int k = 0; k < nSteps; k++ )
				{
					const double t = (double)k / nSteps;
					Sample sample;
					sample.position = detail::Cubic( p0, p1, p2, p3, t );
					sample.tangent = detail::Normalized( detail::CubicTangent( p0, p1, p2, p3, t ), detail::Normalized( p3 - p0, DVector( 1, 0, 0 ) ) );
					sample.flTilt = a.tilt + ( b.tilt - a.tilt ) * t;
					sample.flRadius = a.radius + ( b.radius - a.radius ) * t;
					samples.push_back( sample );
				}
			}
			if ( !bCyclic )
			{
				const CurvePoint &a = points[n - 2], &b = points[n - 1];
				Sample sample;
				sample.position = Position( b );
				sample.tangent = detail::Normalized( detail::CubicTangent( Position( a ), Handle( a, 1 ), Handle( b, 0 ), Position( b ), 1.0 ),
					detail::Normalized( Position( b ) - Position( a ), DVector( 1, 0, 0 ) ) );
				sample.flTilt = b.tilt;
				sample.flRadius = b.radius;
				samples.push_back( sample );
			}
		}
		double flDistance = 0.0;
		for ( size_t i = 0; i < samples.size(); i++ )
		{
			if ( i )
				flDistance += ( samples[i].position - samples[i - 1].position ).Length();
			samples[i].flDistance = flDistance;
		}
		return samples;
	}


	// The bounds of its points and handles
	inline bool Bounds( const CurveData &data, DVector &mins, DVector &maxs )
	{
		mins = DVector( DBL_MAX, DBL_MAX, DBL_MAX );
		maxs = DVector( -DBL_MAX, -DBL_MAX, -DBL_MAX );
		for ( const auto &spline : data.splines )
		{
			for ( uint32_t k = 0; k < spline.pointCount; k++ )
			{
				const CurvePoint &point = data.points[spline.pointFirst + k];
				mins = mins.Min( Position( point ) );
				maxs = maxs.Max( Position( point ) );
				if ( IsBezier( spline ) )
				{
					for ( int nSide = 0; nSide < 2; nSide++ )
					{
						mins = mins.Min( Handle( point, nSide ) );
						maxs = maxs.Max( Handle( point, nSide ) );
					}
				}
			}
		}
		return mins.x <= maxs.x;
	}
}

namespace curvegeometry
{
	using namespace hammermesh;

	// Blender's numbers for each
	enum TwistMode
	{
		TwistZUp = 0,
		TwistMinimum = 1,
		TwistTangent = 2,
	};

	// 3D curves: which part of the round bevel is made
	enum Fill3D
	{
		FillFull = 0,
		FillBack = 1,
		FillFront = 2,
		FillHalf = 3,
	};

	// 2D curves: which side of a closed spline is filled
	enum Fill2D
	{
		Fill2DNone = 0,
		Fill2DBack = 1,
		Fill2DFront = 2,
		Fill2DBoth = 3,
	};

	enum BevelMode
	{
		BevelRound = 0,
		BevelObject = 1,
		BevelProfile = 2,
	};

	enum TaperRadiusMode
	{
		TaperOverride = 0,
		TaperMultiply = 1,
		TaperAdd = 2,
	};

	// What Start & End Mapping's factors count along: the line's samples, the spans between points, or length
	enum FactorMapping
	{
		MapResolution = 0,
		MapSegments = 1,
		MapSpline = 2,
	};

	struct ProfilePoint
	{
		double x, y;
	};

	// A curve object's Object Data settings, saved in the VMF
	struct Settings
	{
		bool b3D = true;
		// new splines' resolution, and what Resolution Preview U sets them all to
		int nResolution = 12;
		int nTwistMode = TwistMinimum;
		int nTwistSmooth = 0;
		int nFill3D = FillFull;
		int nFill2D = Fill2DBoth;

		double flOffset = 0.0;
		double flExtrude = 0.0;
		// another curve object, by id, 0 for none
		int nTaperObject = 0;
		int nTaperRadiusMode = TaperOverride;
		bool bMapTaper = false;

		int nBevelMode = BevelRound;
		double flBevelDepth = 0.0;
		int nBevelResolution = 4;
		int nBevelObject = 0;
		// a quarter's shape for BevelProfile, from (1, 0) to (0, 1)
		std::vector<ProfilePoint> profile = { { 1.0, 0.0 }, { 0.0, 1.0 } };
		bool bFillCaps = false;

		double flFactorStart = 0.0;
		double flFactorEnd = 1.0;
		int nMappingStart = MapResolution;
		int nMappingEnd = MapResolution;

		// what the Curve modifier does with it
		bool bDeformRadius = true;
		bool bDeformStretch = false;
		bool bDeformBounds = false;

		// joins other curves with it on where they touch or overlap: one surface for them there, its corners rounded
		bool bJunctions = false;
		double flCornerRadius = 197.0;

		// texture: world units per texel across and along, and its shift, as a brush face's
		float flScale[2] = { 0.25f, 0.25f };
		float flShift[2] = { 0.0f, 0.0f };
		int nLightmapScale = 16;
		// hammermesh::CurveLighting
		int nLighting = hammermesh::CurveLightingAuto;
	};

	// A spline as a path with its frames, as the geometry is swept along it: for the Curve modifier
	struct PathPoint
	{
		DVector position;
		DVector tangent, up, right;
		double flRadius;
		double flDistance;
	};
	inline std::vector<PathPoint> Path( const hammermesh::CurveData &data, const Settings &settings, uint32_t nSpline );
	// The path in the pieces left between the stretches its joins take (CurveJoins::cuts), each ending where a stretch
	// starts as the curve's geometry does
	inline std::vector<std::vector<PathPoint>> PathPieces( const hammermesh::CurveData &data, const Settings &settings, uint32_t nSpline,
		std::vector<std::pair<double, double>> cuts );
	struct CurveJoins;
	// What ground levelled to a curve loses under it where it's cut: triangles, three points each, added in the frame
	// at origin along axes, at the heights the ground meets them less flSink. bTop: it's level to the top of the
	// cross-section, and the curve's joins' outlines stand in for the stretches they take; else to its bottom
	inline void GroundCuts( const hammermesh::CurveData &data, const Settings &settings, const hammermesh::CurveData *pBevel, const CurveJoins *pJoins,
		bool bTop, double flSink, const DVector &origin, const DVector axes[3], std::vector<DVector> &triangles );

	// A curve with Junctions on, with the curve its settings name as its cross-section (nullptr for none)
	struct JoinCurve
	{
		const hammermesh::CurveData *pData;
		const Settings *pSettings;
		const hammermesh::CurveData *pBevel;
	};

	// Whether these settings make faces at all
	inline bool MakesGeometry( const Settings &settings );
	// How far the cross-section reaches across, from one side to the other (the offset in), and its lowest and highest
	// points, before a point's radius scales them, and how far across its points at the highest go. False when there's
	// no cross-section
	inline bool SectionExtent( const Settings &settings, const hammermesh::CurveData *pBevel, double &flAcrossMin, double &flAcrossMax, double &flBottom,
		double *pTop = nullptr, double *pTopMin = nullptr, double *pTopMax = nullptr );
	// The cross-section's deck: the top of its sections in the curve's own material (a road's surface, with the
	// sidewalks' sections in another), across with the offset in and how high. False without one
	inline bool DeckExtent( const Settings &settings, const hammermesh::CurveData *pBevel, double &flAcrossMin, double &flAcrossMax, double &flHeight );
	// A cross-section: points in the plane across the curve, x to the right, y up, anticlockwise when closed
	struct Section
	{
		std::vector<ProfilePoint> points;
		bool bClosed = false;
		// a profile spline's own material, empty for the curve's
		std::string material;
	};

	// A sample along a spline with its frame: tangent, up and right
	struct Row
	{
		DVector position;
		DVector tangent, up, right;
		double flRadius;
		double flDistance;
		// where it is in the spline's samples, fractional at a trimmed end
		double flIndex;
	};

	// What a curve's geometry is made from, a spline at a time
	struct ResolvedSpline
	{
		// false for one that makes nothing
		bool bMade = false;
		bool bCyclic = false;
		bool bSmooth = false;
		// joins were looked for on it
		bool bJunctions = false;
		std::string material;
	};

	// A run of a spline's rows, swept with each cross-section: the spline whole, or what's left of it between joins
	struct SweptPiece
	{
		uint32_t nSpline = 0;
		std::vector<Row> rows;
		// each row's radius, from its points or the taper curve
		std::vector<double> radii;
		// how far along its end is: its last row, or back at its first when the spline's cyclic
		double flAlongEnd = 0.0;
		// the cross-sections it's swept with, empty for all the curve's
		std::vector<Section> sections;
	};

	// A part of a join's surface: where curves with Junctions on touch or overlap, their surfaces are made as one, by
	// the widest of them
	struct JoinSurface
	{
		uint32_t nSpline = 0;
		// empty for the spline's own
		std::string material;
		// faces up
		bool bTop = false;
		// not drawn: its join's whole outline seen from above, at the heights the ground meets it. What the ground is
		// levelled to and cut by
		bool bFootprint = false;
		// a point of its join's underside: where that's on the ground the compilers have the game make the join
		DVector ground;
		std::vector<DVector> vertices;
		// each vertex's distances across and along, for its texel
		std::vector<std::pair<double, double>> coords;
		// clockwise seen from the front
		std::vector<uint32_t> triangles;
	};

	// What joins do to a curve: the stretches cut out of each spline, by its rows' distances, and the surfaces it makes
	struct CurveJoins
	{
		// a cross-section left out from one distance to another
		struct Gap
		{
			uint32_t nSection;
			double d0, d1;
		};
		// by spline: where other roads' decks cross its sidewalks
		std::vector<std::vector<Gap>> gaps;
		std::vector<std::vector<std::pair<double, double>>> cuts;
		std::vector<JoinSurface> surfaces;
	};
	// Joins as they were made, by what they were made from: those that haven't changed aren't made again
	struct JoinCache
	{
		// which of its stretches makes it, and what
		std::unordered_map<uint64_t, std::pair<uint32_t, std::vector<JoinSurface>>> joins;
	};
	// Each curve's joins with the others. They come out the same when the curves are given in the same order
	inline std::vector<CurveJoins> JoinsOf( const std::vector<JoinCurve> &curves, JoinCache *pCache = nullptr );
	// Where each curve's sidewalks (closed sections beside its deck) are left out: under the decks of the others that
	// cross it, and where another's sidewalk is there already
	inline std::vector<CurveJoins> CrossingsOf( const std::vector<JoinCurve> &curves );

	// A closed 2D spline's rows, filled
	struct Fill
	{
		uint32_t nSpline = 0;
		std::vector<Row> rows;
	};

	// joins, pieces and fills are in their splines' order
	struct Resolved
	{
		std::vector<Section> sections;
		std::vector<ResolvedSpline> splines;
		std::vector<JoinSurface> joins;
		std::vector<SweptPiece> pieces;
		std::vector<Fill> fills;
	};
	// The bevel and taper curves are the objects the settings name, nullptr when there's none
	inline Resolved Resolve( const hammermesh::CurveData &data, const Settings &settings, const hammermesh::CurveData *pBevel,
		const hammermesh::CurveData *pTaper, const CurveJoins *pJoins = nullptr );

	// How high over the ground a point can be and still lie on it, and how far into the ground: a road's skirts. The
	// compilers have a curve's rows that lie on the ground made in the game, and bake the rest
	inline constexpr double OnGroundHeight = 64.0;
	inline constexpr double UnderGroundDepth = 256.0;

	// The middle of the sections' underside, across with the offset in: the point a row lies on the ground by
	inline ProfilePoint UndersideMiddle( const std::vector<Section> &sections, double flOffset )
	{
		double flLow = 1e300, flHigh = -1e300, flBottom = 1e300;
		for ( const Section &section : sections )
		{
			for ( const ProfilePoint &p : section.points )
			{
				flLow = std::min( flLow, p.x + flOffset );
				flHigh = std::max( flHigh, p.x + flOffset );
				flBottom = std::min( flBottom, p.y );
			}
		}
		return { ( flLow + flHigh ) * 0.5, flBottom };
	}

	// A point of a row's cross-section in the world
	inline DVector RowPoint( const Row &row, double flRadius, const ProfilePoint &point )
	{
		return row.position + ( row.right * point.x + row.up * point.y ) * flRadius;
	}

	// A face's corner: its vertex and its texel
	using FaceCorner = std::pair<uint32_t, std::pair<double, double>>;
	// A distance across and along as a texel, at the curve's scale and shift
	inline std::pair<double, double> Texel( const Settings &settings, double flAcross, double flAlong )
	{
		const double flScaleU = settings.flScale[0] ? settings.flScale[0] : 1.0, flScaleV = settings.flScale[1] ? settings.flScale[1] : 1.0;
		return std::make_pair( flAcross / flScaleU + settings.flShift[0], flAlong / flScaleV + settings.flShift[1] );
	}

	// The faces of each part, into a sink with
	//   uint32_t Material( const std::string &name ), the material's number
	//   uint32_t Vertex( const DVector &position ), the vertex's number: one more than the last's
	//   void Face( const std::vector<FaceCorner> &corners, uint32_t nMaterial, bool bSmooth )
	template <class Sink>
	void EmitSweep( const SweptPiece &piece, const Section &section, const ResolvedSpline &spline, const Settings &settings, Sink &sink );
	template <class Sink>
	void EmitJoin( const JoinSurface &surface, const ResolvedSpline &spline, const Settings &settings, Sink &sink );
	template <class Sink>
	void EmitFill( const Fill &fill, const ResolvedSpline &spline, const Settings &settings, Sink &sink );
	// A cap over a closed section at a piece's first row (facing back) or last (facing forward), as EmitSweep makes with
	// Fill Caps, with vertices of its own
	template <class Sink>
	void EmitCap( const SweptPiece &piece, bool bEnd, const Section &section, const ResolvedSpline &spline, const Settings &settings, Sink &sink );

	// A sink that makes a mesh
	class MeshSink
	{
	public:
		explicit MeshSink( const Settings &settings );
		uint32_t Material( const std::string &name );
		uint32_t Vertex( const DVector &position );
		void Face( const std::vector<FaceCorner> &corners, uint32_t nMaterial, bool bSmooth );

		hammermesh::MeshData mesh;

	private:
		const Settings &m_Settings;
	};

	// The curve's faces
	inline hammermesh::MeshData Build( const Resolved &resolved, const Settings &settings );
	// The same from a curve. The bevel and taper curves are the objects the settings name, nullptr when there's none
	inline hammermesh::MeshData Build( const hammermesh::CurveData &data, const Settings &settings, const hammermesh::CurveData *pBevel,
		const hammermesh::CurveData *pTaper, const CurveJoins *pJoins = nullptr );

	// VMF keyvalues: each key and value, and back. False for a key that isn't one of these
	inline void WriteKeys( const Settings &settings, std::vector<std::pair<std::string, std::string>> &keys );
	inline bool ReadKey( Settings &settings, const char *pszKey, const char *pszValue );

	// A .meshes file's curve as a compiler takes it
	struct FileCurve
	{
		const hammermesh::Curve *pCurve = nullptr;
		Settings settings;
		// the curves its settings name, nullptr for none
		const hammermesh::Curve *pBevel = nullptr;
		const hammermesh::Curve *pTaper = nullptr;
		// the file leaves its geometry to the compilers: resolved has what it's made from
		bool bResolved = false;
		Resolved resolved;
		// with the file's other curves, when it has Junctions on
		CurveJoins joins;
	};
	// Each of a file's curves with its settings read, and those the file has no geometry for resolved, their joins
	// made as Hammer makes them
	inline std::vector<FileCurve> ResolveFile( const std::vector<hammermesh::Curve> &curves );
	// Whether a mesh is what Hammer made, by its record. False with what differs
	inline bool MatchesBuilt( const hammermesh::MeshData &mesh, const hammermesh::CurveBuilt &built, std::string *pWhy = nullptr );
	// The geometry of the curves a file leaves to the compilers, into their baked meshes. False with why when one
	// doesn't come out as Hammer's did
	inline bool BuildFile( std::vector<hammermesh::Curve> &curves, std::string *pError = nullptr );

	namespace detail
	{
		const double Pi = 3.14159265358979323846;

		inline DVector Normalized( const DVector &v, const DVector &fallback )
		{
			const double flLength = v.Length();
			return flLength > 1e-12 ? v * ( 1.0 / flLength ) : fallback;
		}

		inline DVector RotatedAbout( const DVector &v, const DVector &axis, double flAngle )
		{
			const double c = cos( flAngle ), s = sin( flAngle );
			return v * c + axis.Cross( v ) * s + axis * ( axis.Dot( v ) * ( 1.0 - c ) );
		}

		// up as near world Z as it can be across a tangent
		inline DVector ZUp( const DVector &tangent, const DVector &fallback )
		{
			const DVector z( 0, 0, 1 );
			DVector up = z - tangent * tangent.Dot( z );
			if ( up.Length() < 1e-6 )
				up = fallback - tangent * tangent.Dot( fallback );
			return Normalized( up, DVector( 0, 1, 0 ) );
		}

		// The two axes a profile or taper curve is drawn in: X and Y from the top view, or across and Z from a side
		inline void PlaneAxes( const CurveData &data, int &nAcross, int &nUp )
		{
			DVector mins, maxs;
			curveops::Bounds( data, mins, maxs );
			const DVector size = maxs - mins;
			nAcross = 0;
			nUp = 1;
			if ( size.z > 1e-6 && ( size.x <= 1e-6 || size.y <= 1e-6 ) )
			{
				nAcross = size.x >= size.y ? 0 : 1;
				nUp = 2;
			}
		}

		inline std::vector<ProfilePoint> QuarterShape( const Settings &settings )
		{
			// a quarter from (depth, 0) round to (0, depth), resolution + 1 points without the last
			std::vector<ProfilePoint> quarter;
			const int n = std::max( settings.nBevelResolution, 0 );
			const double r = settings.flBevelDepth;
			if ( settings.nBevelMode != BevelProfile || settings.profile.size() < 2 )
			{
				for ( int i = 0; i < n + 1; i++ )
				{
					const double angle = ( Pi * 0.5 ) / ( n + 1 ) * i;
					quarter.push_back( { cos( angle ) * r, sin( angle ) * r } );
				}
				return quarter;
			}
			// the drawn profile, sampled evenly along its length
			std::vector<double> lengths( 1, 0.0 );
			for ( size_t i = 1; i < settings.profile.size(); i++ )
			{
				const double dx = settings.profile[i].x - settings.profile[i - 1].x, dy = settings.profile[i].y - settings.profile[i - 1].y;
				lengths.push_back( lengths.back() + sqrt( dx * dx + dy * dy ) );
			}
			quarter.push_back( { r, 0.0 } );
			for ( int i = 1; i < n + 1; i++ )
			{
				const double target = lengths.back() * i / ( n + 1 );
				size_t k = 1;
				while ( k + 1 < lengths.size() && lengths[k] < target )
					k++;
				const double span = lengths[k] - lengths[k - 1];
				const double t = span > 0.0 ? ( target - lengths[k - 1] ) / span : 0.0;
				const ProfilePoint &a = settings.profile[k - 1], &b = settings.profile[k];
				quarter.push_back( { ( a.x + ( b.x - a.x ) * t ) * r, ( a.y + ( b.y - a.y ) * t ) * r } );
			}
			return quarter;
		}

		// BKE_curve_bevel_make: the cross-sections the settings give
		inline std::vector<Section> MakeSections( const Settings &settings, const CurveData *pBevel )
		{
			std::vector<Section> sections;
			if ( settings.nBevelMode == BevelObject )
			{
				if ( !pBevel || pBevel->Empty() )
					return sections;
				int nAcross, nUp;
				PlaneAxes( *pBevel, nAcross, nUp );
				DVector mins, maxs;
				curveops::Bounds( *pBevel, mins, maxs );
				// round the middle of its bounds; across is mirrored, as Blender's, so one drawn left to right faces up
				const DVector center = ( mins + maxs ) * 0.5;
				for ( uint32_t s = 0; s < pBevel->splines.size(); s++ )
				{
					Section section;
					for ( const auto &sample : curveops::Evaluate( *pBevel, s ) )
						section.points.push_back( { -( sample.position[nAcross] - center[nAcross] ), sample.position[nUp] - center[nUp] } );
					section.bClosed = curveops::IsCyclic( pBevel->splines[s] );
					const uint32_t nMaterial = pBevel->splines[s].material;
					if ( nMaterial < pBevel->materials.size() )
						section.material = pBevel->materials[nMaterial];
					if ( section.points.size() >= 2 )
						sections.push_back( section );
				}
				return sections;
			}

			const double e = settings.flExtrude, r = settings.flBevelDepth;
			const bool bExtrude = e != 0.0, bBevel = r != 0.0;
			if ( !bExtrude && !bBevel )
				return sections;
			Section section;
			if ( bExtrude && !bBevel )
			{
				section.points = { { 0.0, -e }, { 0.0, e } };
				sections.push_back( section );
				return sections;
			}
			const int fill = settings.b3D ? settings.nFill3D : FillFull;
			if ( !bExtrude && fill == FillFull && settings.nBevelMode == BevelRound )
			{
				// curve_bevel_make_full_circle
				const int nr = 4 + 2 * std::max( settings.nBevelResolution, 0 );
				const double dangle = 2.0 * Pi / nr;
				double angle = -( nr - 1 ) * dangle;
				for ( int i = 0; i < nr; i++, angle += dangle )
					section.points.push_back( { cos( angle ) * r, sin( angle ) * r - e } );
				section.bClosed = true;
				sections.push_back( section );
				return sections;
			}
			// curve_bevel_make_extrude_and_fill
			const auto quarter = QuarterShape( settings );
			const int n = (int)quarter.size() - 1;
			auto &p = section.points;
			if ( fill == FillBack || fill == FillHalf || fill == FillFull )
			{
				p.push_back( { 0.0, -e - r } );
				for ( int i = n; i >= 0; i-- )
					p.push_back( { quarter[i].x, -quarter[i].y - e } );
			}
			if ( bExtrude && ( fill == FillFront || fill == FillBack ) )
				p.push_back( { r, fill == FillFront ? -e : e } );
			if ( fill == FillFront || fill == FillHalf || fill == FillFull )
			{
				const int nStart = ( !bExtrude && ( fill == FillHalf || fill == FillFull ) ) ? 1 : 0;
				for ( int i = nStart; i < n + 1; i++ )
					p.push_back( { quarter[i].x, quarter[i].y + e } );
				p.push_back( { 0.0, e + r } );
			}
			if ( fill == FillFull )
			{
				for ( int i = n; i > 0; i-- )
					p.push_back( { -quarter[i].x, quarter[i].y + e } );
				if ( bExtrude )
					p.push_back( { -r, e } );
				for ( int i = 0; i < n + 1; i++ )
					p.push_back( { -quarter[i].x, -quarter[i].y - e } );
			}
			section.bClosed = fill == FillFull;
			sections.push_back( section );
			return sections;
		}

		// The frames along a spline's samples (BKE_curve_bevelList_make's twist modes), tilt turned in
		inline void MakeFrames( std::vector<Row> &rows, const std::vector<curveops::Sample> &samples, const Settings &settings, bool bCyclic )
		{
			const size_t n = samples.size();
			std::vector<DVector> tangents( n );
			for ( size_t i = 0; i < n; i++ )
			{
				tangents[i] = samples[i].tangent;
				if ( !settings.b3D )
					tangents[i] = Normalized( DVector( tangents[i].x, tangents[i].y, 0.0 ), DVector( 1, 0, 0 ) );
			}
			// Twist Smooth: the tangents averaged with their neighbours, that many times
			for ( int k = 0; k < settings.nTwistSmooth && n > 2; k++ )
			{
				std::vector<DVector> smoothed = tangents;
				for ( size_t i = 0; i < n; i++ )
				{
					if ( !bCyclic && ( i == 0 || i == n - 1 ) )
						continue;
					const DVector &a = tangents[( i + n - 1 ) % n], &b = tangents[( i + 1 ) % n];
					smoothed[i] = Normalized( a * 0.25 + tangents[i] * 0.5 + b * 0.25, tangents[i] );
				}
				tangents = smoothed;
			}

			const int nMode = settings.b3D ? settings.nTwistMode : TwistZUp;
			std::vector<DVector> ups( n );
			DVector previous( 0, 1, 0 );
			for ( size_t i = 0; i < n; i++ )
			{
				if ( nMode == TwistMinimum && i > 0 )
				{
					// the last up carried over the smallest turn from the last tangent to this one
					const DVector axis = tangents[i - 1].Cross( tangents[i] );
					const double flSin = axis.Length(), flCos = tangents[i - 1].Dot( tangents[i] );
					DVector up = ups[i - 1];
					if ( flSin > 1e-12 )
						up = RotatedAbout( up, axis * ( 1.0 / flSin ), atan2( flSin, flCos ) );
					ups[i] = Normalized( up - tangents[i] * tangents[i].Dot( up ), ZUp( tangents[i], previous ) );
				}
				else if ( nMode == TwistTangent && n > 2 )
				{
					// the way the tangent turns, as a Frenet frame; Z up where it's straight
					const DVector a = tangents[i > 0 ? i - 1 : ( bCyclic ? n - 1 : 0 )], b = tangents[i + 1 < n ? i + 1 : ( bCyclic ? 0 : n - 1 )];
					DVector bend = b - a;
					bend = bend - tangents[i] * tangents[i].Dot( bend );
					ups[i] = bend.Length() > 1e-6 ? Normalized( bend, previous ) * -1.0 : ZUp( tangents[i], previous );
				}
				else
					ups[i] = ZUp( tangents[i], previous );
				previous = ups[i];
			}
			// a cyclic spline's minimum twist closes: what's left over at the end spread along it
			if ( nMode == TwistMinimum && bCyclic && n > 2 )
			{
				const DVector axis = tangents[n - 1].Cross( tangents[0] );
				const double flSin = axis.Length(), flCos = tangents[n - 1].Dot( tangents[0] );
				DVector carried = ups[n - 1];
				if ( flSin > 1e-12 )
					carried = RotatedAbout( carried, axis * ( 1.0 / flSin ), atan2( flSin, flCos ) );
				carried = Normalized( carried - tangents[0] * tangents[0].Dot( carried ), ups[0] );
				const double flMismatch = atan2( tangents[0].Dot( carried.Cross( ups[0] ) ), carried.Dot( ups[0] ) );
				for ( size_t i = 1; i < n; i++ )
					ups[i] = RotatedAbout( ups[i], tangents[i], flMismatch * (double)i / n );
			}

			rows.resize( n );
			for ( size_t i = 0; i < n; i++ )
			{
				Row &row = rows[i];
				row.position = samples[i].position;
				if ( !settings.b3D )
					row.position.z = samples[0].position.z;
				row.tangent = tangents[i];
				row.up = ups[i];
				const double flTilt = samples[i].flTilt * Pi / 180.0;
				if ( flTilt != 0.0 )
					row.up = RotatedAbout( row.up, row.tangent, flTilt );
				row.right = row.tangent.Cross( row.up );
				row.flRadius = samples[i].flRadius;
				row.flDistance = samples[i].flDistance;
				row.flIndex = (double)i;
			}
		}

		inline Row Blend( const Row &a, const Row &b, double t )
		{
			Row row;
			row.position = a.position + ( b.position - a.position ) * t;
			row.tangent = Normalized( a.tangent + ( b.tangent - a.tangent ) * t, a.tangent );
			row.up = Normalized( a.up + ( b.up - a.up ) * t, a.up );
			row.up = Normalized( row.up - row.tangent * row.tangent.Dot( row.up ), a.up );
			row.right = row.tangent.Cross( row.up );
			row.flRadius = a.flRadius + ( b.flRadius - a.flRadius ) * t;
			row.flDistance = a.flDistance + ( b.flDistance - a.flDistance ) * t;
			row.flIndex = a.flIndex + ( b.flIndex - a.flIndex ) * t;
			return row;
		}

		// A Start & End Mapping factor as a fractional sample index (calc_bevfac_mapping)
		inline double FactorIndex( const std::vector<Row> &rows, double flFactor, int nMapping, int nPerSpan )
		{
			const size_t n = rows.size();
			if ( n < 2 )
				return 0.0;
			const double flTotal = rows.back().flDistance;
			if ( nMapping == MapSpline && flTotal > 0.0 )
			{
				const double target = flFactor * flTotal;
				for ( size_t i = 1; i < n; i++ )
				{
					if ( rows[i].flDistance >= target )
					{
						const double span = rows[i].flDistance - rows[i - 1].flDistance;
						return ( i - 1 ) + ( span > 0.0 ? ( target - rows[i - 1].flDistance ) / span : 0.0 );
					}
				}
				return (double)( n - 1 );
			}
			if ( nMapping == MapSegments && flTotal > 0.0 && nPerSpan > 0 )
			{
				// each span between points a share of the factor by its length, its samples even within it
				double flSum = 0.0;
				for ( size_t first = 0; first + 1 < n; first += nPerSpan )
				{
					const size_t last = std::min( first + nPerSpan, n - 1 );
					const double flShare = ( rows[last].flDistance - rows[first].flDistance ) / flTotal;
					if ( flSum + flShare >= flFactor || last == n - 1 )
						return first + ( flShare > 0.0 ? ( flFactor - flSum ) / flShare : 0.0 ) * ( last - first );
					flSum += flShare;
				}
			}
			return flFactor * ( n - 1 );
		}

		// The taper curve's height at a fraction across it, its lowest point 0 and its highest 1 (displist_calc_taper)
		inline double TaperAt( const CurveData &taper, double flFraction )
		{
			if ( taper.Empty() )
				return 1.0;
			int nAcross, nUp;
			PlaneAxes( taper, nAcross, nUp );
			const auto samples = curveops::Evaluate( taper, 0 );
			if ( samples.size() < 2 )
				return 1.0;
			double flLow = DBL_MAX, flHigh = -DBL_MAX;
			for ( const auto &sample : samples )
			{
				flLow = std::min( flLow, sample.position[nUp] );
				flHigh = std::max( flHigh, sample.position[nUp] );
			}
			const double flHeight = flHigh - flLow;
			auto height = [&]( const curveops::Sample &sample ) { return flHeight > 1e-9 ? ( sample.position[nUp] - flLow ) / flHeight : 1.0; };
			const double flStart = samples.front().position[nAcross], flWidth = samples.back().position[nAcross] - flStart;
			if ( fabs( flWidth ) < 1e-9 )
				return 1.0;
			for ( size_t i = 0; i < samples.size(); i++ )
			{
				const double f = ( samples[i].position[nAcross] - flStart ) / flWidth;
				if ( f >= flFraction )
				{
					if ( i > 0 )
					{
						const double f0 = ( samples[i - 1].position[nAcross] - flStart ) / flWidth;
						if ( f != f0 )
							return height( samples[i - 1] ) + ( height( samples[i] ) - height( samples[i - 1] ) ) * ( flFraction - f0 ) / ( f - f0 );
					}
					return height( samples[i] );
				}
			}
			return height( samples.back() );
		}

		inline uint32_t MaterialIndex( MeshData &mesh, const std::string &name )
		{
			for ( uint32_t i = 0; i < mesh.materials.size(); i++ )
			{
				if ( mesh.materials[i] == name )
					return i;
			}
			mesh.materials.push_back( name );
			return (uint32_t)mesh.materials.size() - 1;
		}

		inline uint32_t AddVertex( MeshData &mesh, const DVector &p )
		{
			mesh.positions.push_back( { p.x, p.y, p.z } );
			return mesh.VertexCount() - 1;
		}

		// A face over vertices with their texels
		inline void AddFace( MeshData &mesh, const std::vector<std::pair<uint32_t, std::pair<double, double>>> &corners, uint32_t nMaterial,
			const Settings &settings, bool bSmooth )
		{
			const uint32_t f = mesh.FaceCount();
			mesh.faceFirst.push_back( mesh.CornerCount() );
			mesh.faceSize.push_back( (uint32_t)corners.size() );
			for ( const auto &[nVertex, uv] : corners )
			{
				mesh.cornerVerts.push_back( nVertex );
				mesh.cornerEdges.push_back( 0 );
				const Float2 texel{ (float)uv.first, (float)uv.second };
				if ( !mesh.uvs.empty() )
					mesh.uvs.push_back( texel );
				else
					mesh.SetUv( mesh.CornerCount() - 1, texel );
			}
			if ( !mesh.faceMaterials.empty() )
				mesh.faceMaterials.push_back( 0 );
			if ( !mesh.lightmapScales.empty() )
				mesh.lightmapScales.push_back( DefaultLightmapScale );
			if ( !mesh.smoothingGroups.empty() )
				mesh.smoothingGroups.push_back( 0 );
			mesh.SetMaterial( f, nMaterial );
			mesh.SetLightmapScale( f, settings.nLightmapScale );
			mesh.SetSmoothing( f, bSmooth ? 1 : 0 );
		}
	}
	using namespace detail;


	inline std::vector<PathPoint> Path( const CurveData &data, const Settings &settings, uint32_t nSpline )
	{
		std::vector<PathPoint> path;
		if ( nSpline >= data.splines.size() )
			return path;
		const auto samples = curveops::Evaluate( data, nSpline );
		if ( samples.size() < 2 )
			return path;
		const bool bCyclic = curveops::IsCyclic( data.splines[nSpline] );
		std::vector<Row> rows;
		MakeFrames( rows, samples, settings, bCyclic );
		for ( const Row &row : rows )
			path.push_back( { row.position, row.tangent, row.up, row.right, row.flRadius, row.flDistance } );
		// a cyclic path ends back at its start
		if ( bCyclic )
		{
			PathPoint end = path.front();
			end.flDistance = path.back().flDistance + ( path.front().position - path.back().position ).Length();
			path.push_back( end );
		}
		return path;
	}


	inline bool MakesGeometry( const Settings &settings )
	{
		if ( settings.nBevelMode == BevelObject )
			return settings.nBevelObject != 0;
		return settings.flExtrude != 0.0 || settings.flBevelDepth != 0.0 || !settings.b3D;
	}


	inline bool SectionExtent( const Settings &settings, const CurveData *pBevel, double &flAcrossMin, double &flAcrossMax, double &flBottom, double *pTop,
		double *pTopMin, double *pTopMax )
	{
		flAcrossMin = flAcrossMax = flBottom = 0.0;
		double flTop = 0.0;
		bool bAny = false;
		const std::vector<Section> sections = MakeSections( settings, pBevel );
		for ( const Section &section : sections )
		{
			for ( const ProfilePoint &p : section.points )
			{
				const double flAcross = p.x + settings.flOffset;
				flAcrossMin = bAny ? std::min( flAcrossMin, flAcross ) : flAcross;
				flAcrossMax = bAny ? std::max( flAcrossMax, flAcross ) : flAcross;
				flBottom = bAny ? std::min( flBottom, p.y ) : p.y;
				flTop = bAny ? std::max( flTop, p.y ) : p.y;
				bAny = true;
			}
		}
		if ( pTop )
			*pTop = flTop;
		double flTopMin = DBL_MAX, flTopMax = -DBL_MAX;
		for ( const Section &section : sections )
		{
			for ( const ProfilePoint &p : section.points )
			{
				if ( p.y >= flTop - 1e-6 )
					flTopMin = std::min( flTopMin, p.x + settings.flOffset ), flTopMax = std::max( flTopMax, p.x + settings.flOffset );
			}
		}
		if ( pTopMin )
			*pTopMin = bAny ? flTopMin : 0.0;
		if ( pTopMax )
			*pTopMax = bAny ? flTopMax : 0.0;
		return bAny;
	}


	namespace detail
	{
		// The row at a distance along a spline's rows
		inline Row RowAt( const std::vector<Row> &rows, double flDistance )
		{
			if ( flDistance <= rows.front().flDistance )
				return rows.front();
			if ( flDistance >= rows.back().flDistance )
				return rows.back();
			auto it = std::lower_bound( rows.begin(), rows.end(), flDistance, []( const Row &r, double d ) { return r.flDistance < d; } );
			const Row &b = *it, &a = *( it - 1 );
			const double flSpan = b.flDistance - a.flDistance;
			return Blend( a, b, flSpan > 0.0 ? ( flDistance - a.flDistance ) / flSpan : 0.0 );
		}
	}


	inline bool DeckExtent( const Settings &settings, const CurveData *pBevel, double &flAcrossMin, double &flAcrossMax, double &flHeight )
	{
		const std::vector<Section> sections = MakeSections( settings, pBevel );
		bool bDeck = false;
		for ( const Section &section : sections )
		{
			if ( !section.material.empty() )
				continue;
			for ( const ProfilePoint &q : section.points )
			{
				flHeight = bDeck ? std::max( flHeight, q.y ) : q.y;
				bDeck = true;
			}
		}
		if ( !bDeck )
			return false;
		flAcrossMin = DBL_MAX, flAcrossMax = -DBL_MAX;
		for ( const Section &section : sections )
		{
			if ( !section.material.empty() )
				continue;
			for ( const ProfilePoint &q : section.points )
			{
				if ( q.y >= flHeight - 1e-6 )
					flAcrossMin = std::min( flAcrossMin, q.x + settings.flOffset ), flAcrossMax = std::max( flAcrossMax, q.x + settings.flOffset );
			}
		}
		return flAcrossMax - flAcrossMin > 1e-6;
	}


	inline std::vector<std::vector<PathPoint>> PathPieces( const CurveData &data, const Settings &settings, uint32_t nSpline, std::vector<std::pair<double, double>> cuts )
	{
		std::vector<std::vector<PathPoint>> pieces;
		if ( nSpline >= data.splines.size() )
			return pieces;
		if ( cuts.empty() || curveops::IsCyclic( data.splines[nSpline] ) )
		{
			pieces.push_back( Path( data, settings, nSpline ) );
			return pieces;
		}
		const auto samples = curveops::Evaluate( data, nSpline );
		if ( samples.size() < 2 )
			return pieces;
		std::vector<Row> rows;
		MakeFrames( rows, samples, settings, false );
		auto point = []( const Row &row ) { return PathPoint{ row.position, row.tangent, row.up, row.right, row.flRadius, row.flDistance }; };
		auto piece = [&]( double d0, double d1 ) {
			if ( d1 - d0 < 1e-3 )
				return;
			std::vector<PathPoint> path;
			path.push_back( point( RowAt( rows, d0 ) ) );
			for ( const Row &row : rows )
			{
				if ( row.flDistance > d0 + 1e-6 && row.flDistance < d1 - 1e-6 )
					path.push_back( point( row ) );
			}
			path.push_back( point( RowAt( rows, d1 ) ) );
			pieces.push_back( std::move( path ) );
		};
		std::sort( cuts.begin(), cuts.end() );
		double flFrom = rows.front().flDistance;
		for ( const auto &[d0, d1] : cuts )
		{
			piece( flFrom, std::min( d0, rows.back().flDistance ) );
			flFrom = std::max( flFrom, d1 );
		}
		piece( flFrom, rows.back().flDistance );
		return pieces;
	}


	inline Resolved Resolve( const CurveData &data, const Settings &settings, const CurveData *pBevel, const CurveData *pTaper, const CurveJoins *pJoins )
	{
		Resolved resolved;
		resolved.sections = MakeSections( settings, pBevel );
		resolved.splines.resize( data.splines.size() );

		for ( uint32_t s = 0; s < data.splines.size(); s++ )
		{
			const Spline &spline = data.splines[s];
			const bool bCyclic = curveops::IsCyclic( spline );
			const auto samples = curveops::Evaluate( data, s );
			if ( samples.size() < 2 )
				continue;
			std::vector<Row> all;
			MakeFrames( all, samples, settings, bCyclic );

			// Start & End Mapping trims an open spline's rows
			std::vector<Row> trimmed = all;
			if ( !bCyclic && ( std::min( settings.flFactorStart, settings.flFactorEnd ) > 0.0 || std::max( settings.flFactorStart, settings.flFactorEnd ) < 1.0 ) )
			{
				const int nPerSpan = curveops::IsBezier( spline ) ? std::max( (int)spline.resolution, 1 ) : 1;
				double a = FactorIndex( all, std::clamp( settings.flFactorStart, 0.0, 1.0 ), settings.nMappingStart, nPerSpan );
				double b = FactorIndex( all, std::clamp( settings.flFactorEnd, 0.0, 1.0 ), settings.nMappingEnd, nPerSpan );
				if ( a > b )
					std::swap( a, b );
				if ( b - a < 1e-9 )
					continue;
				const size_t nLast = all.size() - 1;
				auto at = [&]( double f ) {
					const size_t i = std::min( (size_t)floor( f ), nLast - 1 );
					return Blend( all[i], all[i + 1], f - i );
				};
				trimmed.clear();
				trimmed.push_back( at( a ) );
				for ( size_t i = (size_t)floor( a ) + 1; i < b && i <= nLast; i++ )
				{
					if ( i > a + 1e-9 )
						trimmed.push_back( all[i] );
				}
				trimmed.push_back( at( b ) );
			}

			ResolvedSpline &made = resolved.splines[s];
			made.bMade = true;
			made.bCyclic = bCyclic;
			made.bSmooth = ( spline.flags & SplineSmooth ) != 0;
			made.bJunctions = pJoins && !bCyclic;
			if ( spline.material < data.materials.size() )
				made.material = data.materials[spline.material];

			// joins cut their stretches out of it, and it makes the surfaces of those that are its own
			std::vector<std::pair<double, double>> cuts;
			if ( pJoins && !bCyclic )
			{
				if ( s < pJoins->cuts.size() )
					cuts.insert( cuts.end(), pJoins->cuts[s].begin(), pJoins->cuts[s].end() );
				for ( const JoinSurface &surface : pJoins->surfaces )
				{
					if ( surface.nSpline == s && !surface.bFootprint )
						resolved.joins.push_back( surface );
				}
			}
			// the pieces left between the cuts
			std::vector<std::vector<Row>> pieces;
			if ( cuts.empty() )
				pieces.push_back( trimmed );
			else
			{
				std::sort( cuts.begin(), cuts.end() );
				double flFrom = trimmed.front().flDistance;
				auto piece = [&]( double d0, double d1 ) {
					if ( d1 - d0 < 1e-3 )
						return;
					std::vector<Row> rows;
					rows.push_back( RowAt( trimmed, d0 ) );
					for ( const Row &row : trimmed )
					{
						if ( row.flDistance > d0 + 1e-6 && row.flDistance < d1 - 1e-6 )
							rows.push_back( row );
					}
					rows.push_back( RowAt( trimmed, d1 ) );
					pieces.push_back( std::move( rows ) );
				};
				for ( const auto &[d0, d1] : cuts )
				{
					piece( flFrom, std::min( d0, trimmed.back().flDistance ) );
					flFrom = std::max( flFrom, d1 );
				}
				piece( flFrom, trimmed.back().flDistance );
			}

			for ( std::vector<Row> &rows : pieces )
			{
				if ( rows.size() < 2 )
					continue;
				SweptPiece swept;
				swept.nSpline = s;
				// the radius at each row, from the points or the taper curve
				swept.radii.resize( rows.size() );
				for ( size_t r = 0; r < rows.size(); r++ )
				{
					double flRadius = rows[r].flRadius;
					if ( pTaper && !pTaper->Empty() )
					{
						const double flFraction = settings.bMapTaper ? ( rows.size() > 1 ? (double)r / ( rows.size() - 1 ) : 0.0 ) :
							( all.size() > 1 ? rows[r].flIndex / ( all.size() - 1 ) : 0.0 );
						const double flTaper = TaperAt( *pTaper, flFraction );
						flRadius = settings.nTaperRadiusMode == TaperMultiply ? flTaper * rows[r].flRadius :
							settings.nTaperRadiusMode == TaperAdd ? flTaper + rows[r].flRadius : flTaper;
					}
					swept.radii[r] = flRadius;
				}
				swept.flAlongEnd = rows.back().flDistance + ( bCyclic ? ( rows.front().position - rows.back().position ).Length() : 0.0 );
				swept.rows = std::move( rows );
				if ( !pJoins || s >= pJoins->gaps.size() || pJoins->gaps[s].empty() )
				{
					resolved.pieces.push_back( std::move( swept ) );
					continue;
				}
				// the sections with gaps in stretches of their own, the rest whole
				const std::vector<CurveJoins::Gap> &gaps = pJoins->gaps[s];
				for ( uint32_t n = 0; n < resolved.sections.size(); n++ )
				{
					if ( std::none_of( gaps.begin(), gaps.end(), [&]( const CurveJoins::Gap &gap ) { return gap.nSection == n; } ) )
						swept.sections.push_back( resolved.sections[n] );
				}
				if ( !swept.sections.empty() )
					resolved.pieces.push_back( swept );
				auto radiusAt = [&]( double d ) {
					size_t r = 1;
					while ( r + 1 < swept.rows.size() && swept.rows[r].flDistance < d )
						r++;
					const double flSpan = swept.rows[r].flDistance - swept.rows[r - 1].flDistance;
					const double t = flSpan > 1e-9 ? std::clamp( ( d - swept.rows[r - 1].flDistance ) / flSpan, 0.0, 1.0 ) : 0.0;
					return swept.radii[r - 1] + ( swept.radii[r] - swept.radii[r - 1] ) * t;
				};
				for ( uint32_t n = 0; n < resolved.sections.size(); n++ )
				{
					double flFrom = swept.rows.front().flDistance;
					bool bAny = false;
					auto stretch = [&]( double d1 ) {
						// a stub shorter than this isn't worth having
						if ( d1 - flFrom < 32.0 )
							return;
						SweptPiece part;
						part.nSpline = s;
						part.sections = { resolved.sections[n] };
						part.rows.push_back( RowAt( swept.rows, flFrom ) );
						for ( const Row &row : swept.rows )
						{
							if ( row.flDistance > flFrom + 1e-6 && row.flDistance < d1 - 1e-6 )
								part.rows.push_back( row );
						}
						part.rows.push_back( RowAt( swept.rows, d1 ) );
						for ( const Row &row : part.rows )
							part.radii.push_back( radiusAt( row.flDistance ) );
						part.flAlongEnd = d1;
						resolved.pieces.push_back( std::move( part ) );
					};
					for ( const CurveJoins::Gap &gap : gaps )
					{
						if ( gap.nSection != n )
							continue;
						bAny = true;
						stretch( std::min( gap.d0, swept.rows.back().flDistance ) );
						flFrom = std::max( flFrom, gap.d1 );
					}
					if ( bAny )
						stretch( swept.rows.back().flDistance );
				}
			}

			// a closed 2D spline is filled: flat without a cross-section, else over its top and bottom
			if ( !settings.b3D && bCyclic && settings.nFill2D != Fill2DNone && trimmed.size() >= 3 )
				resolved.fills.push_back( { s, std::move( trimmed ) } );
		}
		return resolved;
	}


	template <class Sink>
	void EmitSweep( const SweptPiece &piece, const Section &section, const ResolvedSpline &spline, const Settings &settings, Sink &sink )
	{
		const std::vector<Row> &rows = piece.rows;
		const std::vector<double> &radii = piece.radii;
		const bool bCyclic = spline.bCyclic;
		const size_t nCols = section.points.size(), nRows = rows.size();
		const uint32_t nMaterial = sink.Material( section.material.empty() ? spline.material : section.material );
		// distance across the section at each point, before the radius scales it
		std::vector<double> across( nCols + 1, 0.0 );
		for ( size_t c = 1; c <= nCols; c++ )
		{
			const ProfilePoint &p = section.points[c - 1], &q = section.points[c % nCols];
			across[c] = across[c - 1] + sqrt( ( q.x - p.x ) * ( q.x - p.x ) + ( q.y - p.y ) * ( q.y - p.y ) );
		}
		uint32_t nFirst = 0;
		for ( size_t r = 0; r < nRows; r++ )
		{
			for ( size_t c = 0; c < nCols; c++ )
			{
				const ProfilePoint &p = section.points[c];
				const DVector offset = rows[r].right * ( p.x + settings.flOffset ) + rows[r].up * p.y;
				const uint32_t nVertex = sink.Vertex( rows[r].position + offset * radii[r] );
				if ( !r && !c )
					nFirst = nVertex;
			}
		}
		auto vertex = [&]( size_t r, size_t c ) { return nFirst + (uint32_t)( ( r % nRows ) * nCols + c % nCols ); };
		const size_t nRowSpans = bCyclic && nRows > 2 ? nRows : nRows - 1;
		const size_t nColSpans = section.bClosed ? nCols : nCols - 1;
		for ( size_t r = 0; r < nRowSpans; r++ )
		{
			const double flAlong0 = rows[r].flDistance, flAlong1 = r + 1 < nRows ? rows[r + 1].flDistance : piece.flAlongEnd;
			for ( size_t c = 0; c < nColSpans; c++ )
			{
				// anticlockwise sections face out of the curve this way round
				const size_t r1 = r + 1, c1 = c + 1;
				sink.Face(
					{ { vertex( r, c ), Texel( settings, across[c] * radii[r], flAlong0 ) },
						{ vertex( r, c1 ), Texel( settings, across[c1] * radii[r], flAlong0 ) },
						{ vertex( r1, c1 ), Texel( settings, across[c1] * radii[r1 % nRows], flAlong1 ) },
						{ vertex( r1, c ), Texel( settings, across[c] * radii[r1 % nRows], flAlong1 ) } },
					nMaterial, spline.bSmooth );
			}
		}
		// caps over a closed section's ends: the start one faces back, the end one forward
		if ( settings.bFillCaps && section.bClosed && !bCyclic && nCols >= 3 )
		{
			std::vector<FaceCorner> start, end;
			for ( size_t c = 0; c < nCols; c++ )
			{
				const ProfilePoint &p = section.points[c];
				start.push_back( { vertex( 0, nCols - 1 - c ), Texel( settings, -section.points[nCols - 1 - c].x * radii[0], section.points[nCols - 1 - c].y * radii[0] ) } );
				end.push_back( { vertex( nRows - 1, c ), Texel( settings, p.x * radii[nRows - 1], p.y * radii[nRows - 1] ) } );
			}
			sink.Face( start, nMaterial, false );
			sink.Face( end, nMaterial, false );
		}
	}


	template <class Sink>
	void EmitJoin( const JoinSurface &surface, const ResolvedSpline &spline, const Settings &settings, Sink &sink )
	{
		const uint32_t nMaterial = sink.Material( surface.material.empty() ? spline.material : surface.material );
		uint32_t nFirst = 0;
		for ( size_t v = 0; v < surface.vertices.size(); v++ )
		{
			const uint32_t nVertex = sink.Vertex( surface.vertices[v] );
			if ( !v )
				nFirst = nVertex;
		}
		for ( size_t t = 0; t + 2 < surface.triangles.size(); t += 3 )
		{
			std::vector<FaceCorner> corners;
			for ( int k = 0; k < 3; k++ )
			{
				const uint32_t v = surface.triangles[t + k];
				corners.push_back( { nFirst + v, Texel( settings, surface.coords[v].first, surface.coords[v].second ) } );
			}
			sink.Face( corners, nMaterial, false );
		}
	}


	template <class Sink>
	void EmitFill( const Fill &fill, const ResolvedSpline &spline, const Settings &settings, Sink &sink )
	{
		const std::vector<Row> &rows = fill.rows;
		const double flHeight = settings.nBevelMode == BevelObject ? 0.0 : fabs( settings.flExtrude ) + fabs( settings.flBevelDepth );
		double flArea = 0.0;
		for ( size_t i = 0; i < rows.size(); i++ )
		{
			const DVector &a = rows[i].position, &b = rows[( i + 1 ) % rows.size()].position;
			flArea += a.x * b.y - b.x * a.y;
		}
		const uint32_t nMaterial = sink.Material( spline.material );
		for ( int nSide = 0; nSide < 2; nSide++ )
		{
			const bool bFront = nSide == 0;
			if ( ( bFront && settings.nFill2D == Fill2DBack ) || ( !bFront && settings.nFill2D == Fill2DFront ) )
				continue;
			// clockwise seen from the side it faces
			const bool bReverse = bFront ? flArea > 0.0 : flArea < 0.0;
			std::vector<FaceCorner> corners;
			for ( size_t k = 0; k < rows.size(); k++ )
			{
				const size_t i = bReverse ? rows.size() - 1 - k : k;
				const DVector p = rows[i].position + rows[i].right * settings.flOffset + DVector( 0, 0, bFront ? flHeight : -flHeight );
				corners.push_back( { sink.Vertex( p ), Texel( settings, p.x, p.y ) } );
			}
			sink.Face( corners, nMaterial, false );
		}
	}


	template <class Sink>
	void EmitCap( const SweptPiece &piece, bool bEnd, const Section &section, const ResolvedSpline &spline, const Settings &settings, Sink &sink )
	{
		const size_t nCols = section.points.size();
		if ( !section.bClosed || nCols < 3 || piece.rows.empty() )
			return;
		const size_t r = bEnd ? piece.rows.size() - 1 : 0;
		const Row &row = piece.rows[r];
		const double flRadius = piece.radii[r];
		const uint32_t nMaterial = sink.Material( section.material.empty() ? spline.material : section.material );
		std::vector<FaceCorner> corners;
		for ( size_t k = 0; k < nCols; k++ )
		{
			// the start's the other way round
			const ProfilePoint &p = section.points[bEnd ? k : nCols - 1 - k];
			const DVector offset = row.right * ( p.x + settings.flOffset ) + row.up * p.y;
			corners.push_back( { sink.Vertex( row.position + offset * flRadius ), Texel( settings, ( bEnd ? p.x : -p.x ) * flRadius, p.y * flRadius ) } );
		}
		sink.Face( corners, nMaterial, false );
	}


	inline MeshSink::MeshSink( const Settings &settings ) : m_Settings( settings )
	{
		// every face is mapped by its corners' texels, at the curve's scale
		mesh.defaultMapping = FaceMapping{ UvMapping, { 1, 0, 0, 0 }, { 0, -1, 0, 0 }, { settings.flScale[0], settings.flScale[1] }, 0 };
	}

	inline uint32_t MeshSink::Material( const std::string &name ) { return MaterialIndex( mesh, name ); }
	inline uint32_t MeshSink::Vertex( const DVector &position ) { return AddVertex( mesh, position ); }
	inline void MeshSink::Face( const std::vector<FaceCorner> &corners, uint32_t nMaterial, bool bSmooth ) { AddFace( mesh, corners, nMaterial, m_Settings, bSmooth ); }


	inline MeshData Build( const Resolved &resolved, const Settings &settings )
	{
		MeshSink sink( settings );
		size_t nJoin = 0, nPiece = 0, nFill = 0;
		for ( uint32_t s = 0; s < resolved.splines.size(); s++ )
		{
			const ResolvedSpline &spline = resolved.splines[s];
			if ( !spline.bMade )
				continue;
			if ( spline.bJunctions )
				sink.Material( spline.material );
			for ( ; nJoin < resolved.joins.size() && resolved.joins[nJoin].nSpline == s; nJoin++ )
				EmitJoin( resolved.joins[nJoin], spline, settings, sink );
			for ( ; nPiece < resolved.pieces.size() && resolved.pieces[nPiece].nSpline == s; nPiece++ )
			{
				const SweptPiece &piece = resolved.pieces[nPiece];
				for ( const Section &section : piece.sections.empty() ? resolved.sections : piece.sections )
					EmitSweep( piece, section, spline, settings, sink );
			}
			for ( ; nFill < resolved.fills.size() && resolved.fills[nFill].nSpline == s; nFill++ )
				EmitFill( resolved.fills[nFill], spline, settings, sink );
		}
		RebuildEdges( sink.mesh );
		return std::move( sink.mesh );
	}


	inline MeshData Build( const CurveData &data, const Settings &settings, const CurveData *pBevel, const CurveData *pTaper, const CurveJoins *pJoins )
	{
		return Build( Resolve( data, settings, pBevel, pTaper, pJoins ), settings );
	}


	//-----------------------------------------------------------------------------
	// The VMF
	//-----------------------------------------------------------------------------
	namespace detail
	{
		// whatever their case
		inline bool SameKey( const char *a, const char *b )
		{
			for ( ; *a && *b; a++, b++ )
			{
				if ( tolower( (unsigned char)*a ) != tolower( (unsigned char)*b ) )
					return false;
			}
			return *a == *b;
		}

		inline std::string Number( double flValue )
		{
			char sz[64];
			snprintf( sz, sizeof( sz ), "%.9g", flValue );
			return sz;
		}
	}


	inline void WriteKeys( const Settings &s, std::vector<std::pair<std::string, std::string>> &keys )
	{
		const Settings d;
		auto put = [&]( const char *pszKey, double flValue, double flDefault ) {
			if ( flValue != flDefault )
				keys.emplace_back( pszKey, Number( flValue ) );
		};
		put( "dimensions", s.b3D ? 3 : 2, 3 );
		put( "resolution", s.nResolution, d.nResolution );
		put( "twist", s.nTwistMode, d.nTwistMode );
		put( "twistsmooth", s.nTwistSmooth, d.nTwistSmooth );
		put( "fill3d", s.nFill3D, d.nFill3D );
		put( "fill2d", s.nFill2D, d.nFill2D );
		put( "offset", s.flOffset, d.flOffset );
		put( "extrude", s.flExtrude, d.flExtrude );
		put( "taperobject", s.nTaperObject, d.nTaperObject );
		put( "taperradius", s.nTaperRadiusMode, d.nTaperRadiusMode );
		put( "maptaper", s.bMapTaper, d.bMapTaper );
		put( "bevelmode", s.nBevelMode, d.nBevelMode );
		put( "beveldepth", s.flBevelDepth, d.flBevelDepth );
		put( "bevelresolution", s.nBevelResolution, d.nBevelResolution );
		put( "bevelobject", s.nBevelObject, d.nBevelObject );
		put( "fillcaps", s.bFillCaps, d.bFillCaps );
		put( "junctions", s.bJunctions, d.bJunctions );
		put( "cornerradius", s.flCornerRadius, d.flCornerRadius );
		put( "factorstart", s.flFactorStart, d.flFactorStart );
		put( "factorend", s.flFactorEnd, d.flFactorEnd );
		put( "mappingstart", s.nMappingStart, d.nMappingStart );
		put( "mappingend", s.nMappingEnd, d.nMappingEnd );
		put( "deformradius", s.bDeformRadius, d.bDeformRadius );
		put( "deformstretch", s.bDeformStretch, d.bDeformStretch );
		put( "deformbounds", s.bDeformBounds, d.bDeformBounds );
		put( "uscale", s.flScale[0], d.flScale[0] );
		put( "vscale", s.flScale[1], d.flScale[1] );
		put( "ushift", s.flShift[0], d.flShift[0] );
		put( "vshift", s.flShift[1], d.flShift[1] );
		put( "lightmapscale", s.nLightmapScale, d.nLightmapScale );
		put( "lighting", s.nLighting, d.nLighting );
		bool bDefaultProfile = s.profile.size() == d.profile.size();
		for ( size_t i = 0; bDefaultProfile && i < s.profile.size(); i++ )
			bDefaultProfile = s.profile[i].x == d.profile[i].x && s.profile[i].y == d.profile[i].y;
		if ( !bDefaultProfile )
		{
			std::string profile;
			for ( const auto &p : s.profile )
				profile += ( profile.empty() ? "" : " " ) + Number( p.x ) + " " + Number( p.y );
			keys.emplace_back( "profile", profile );
		}
	}


	inline bool ReadKey( Settings &s, const char *pszKey, const char *pszValue )
	{
		const double v = atof( pszValue );
		const int n = atoi( pszValue );
		struct IntKey_t { const char *pszKey; int *pValue; };
		struct DoubleKey_t { const char *pszKey; double *pValue; };
		struct BoolKey_t { const char *pszKey; bool *pValue; };
		const IntKey_t ints[] = { { "resolution", &s.nResolution }, { "twist", &s.nTwistMode }, { "twistsmooth", &s.nTwistSmooth },
			{ "fill3d", &s.nFill3D }, { "fill2d", &s.nFill2D }, { "taperobject", &s.nTaperObject }, { "taperradius", &s.nTaperRadiusMode },
			{ "bevelmode", &s.nBevelMode }, { "bevelresolution", &s.nBevelResolution }, { "bevelobject", &s.nBevelObject },
			{ "mappingstart", &s.nMappingStart }, { "mappingend", &s.nMappingEnd }, { "lightmapscale", &s.nLightmapScale },
			{ "lighting", &s.nLighting } };
		const DoubleKey_t doubles[] = { { "offset", &s.flOffset }, { "extrude", &s.flExtrude }, { "beveldepth", &s.flBevelDepth },
			{ "factorstart", &s.flFactorStart }, { "factorend", &s.flFactorEnd }, { "cornerradius", &s.flCornerRadius } };
		const BoolKey_t bools[] = { { "maptaper", &s.bMapTaper }, { "fillcaps", &s.bFillCaps }, { "junctions", &s.bJunctions }, { "deformradius", &s.bDeformRadius },
			{ "deformstretch", &s.bDeformStretch }, { "deformbounds", &s.bDeformBounds } };
		for ( const auto &key : ints )
		{
			if ( detail::SameKey( pszKey, key.pszKey ) )
				return *key.pValue = n, true;
		}
		for ( const auto &key : doubles )
		{
			if ( detail::SameKey( pszKey, key.pszKey ) )
				return *key.pValue = v, true;
		}
		for ( const auto &key : bools )
		{
			if ( detail::SameKey( pszKey, key.pszKey ) )
				return *key.pValue = n != 0, true;
		}
		if ( detail::SameKey( pszKey, "dimensions" ) )
			return s.b3D = n != 2, true;
		if ( detail::SameKey( pszKey, "uscale" ) )
			return s.flScale[0] = (float)v, true;
		if ( detail::SameKey( pszKey, "vscale" ) )
			return s.flScale[1] = (float)v, true;
		if ( detail::SameKey( pszKey, "ushift" ) )
			return s.flShift[0] = (float)v, true;
		if ( detail::SameKey( pszKey, "vshift" ) )
			return s.flShift[1] = (float)v, true;
		if ( detail::SameKey( pszKey, "profile" ) )
		{
			s.profile.clear();
			const char *p = pszValue;
			char *pEnd;
			while ( true )
			{
				const double x = strtod( p, &pEnd );
				if ( pEnd == p )
					break;
				p = pEnd;
				const double y = strtod( p, &pEnd );
				if ( pEnd == p )
					break;
				p = pEnd;
				s.profile.push_back( { x, y } );
			}
			if ( s.profile.size() < 2 )
				s.profile = Settings().profile;
			return true;
		}
		return false;
	}


	inline void GroundCuts( const CurveData &data, const Settings &settings, const CurveData *pBevel, const CurveJoins *pJoins, bool bTop, double flSink,
		const DVector &origin, const DVector axes[3], std::vector<DVector> &triangles )
	{
		if ( data.Empty() )
			return;
		auto direction = [&]( const DVector &d ) { return DVector( d.Dot( axes[0] ), d.Dot( axes[1] ), d.Dot( axes[2] ) ); };
		auto point = [&]( const DVector &p ) { return direction( p - origin ); };
		double flMin, flMax, flBottom, flTop, flTopMin, flTopMax;
		SectionExtent( settings, pBevel, flMin, flMax, flBottom, &flTop, &flTopMin, &flTopMax );
		// across the cross-section's width, or its top's when the ground goes there, out to its deck's edge on a side
		// the deck is the outermost of
		double flCutMin = flMin, flCutMax = flMax;
		if ( bTop )
		{
			flBottom = flTop;
			if ( flTopMax > flTopMin )
				flCutMin = flTopMin, flCutMax = flTopMax;
		}
		double flBottomMax = flBottom;
		double flDeckMin, flDeckMax, flDeck;
		if ( bTop && DeckExtent( settings, pBevel, flDeckMin, flDeckMax, flDeck ) )
		{
			if ( flDeckMin < flCutMin - 1e-6 )
				flCutMin = flDeckMin, flBottom = flDeck;
			if ( flDeckMax > flCutMax + 1e-6 )
				flCutMax = flDeckMax, flBottomMax = flDeck;
		}
		auto height = [&]( double flAcross ) {
			if ( flCutMax - flCutMin < 1e-9 )
				return flBottom;
			return flBottom + ( flBottomMax - flBottom ) * std::clamp( ( flAcross - flCutMin ) / ( flCutMax - flCutMin ), 0.0, 1.0 );
		};
		// a side's point where it's cut, at the height the ground is levelled to there
		auto side = [&]( const PathPoint &p, double flCut ) {
			const double flKept = std::clamp( flCut, std::min( flMin, flMax ), std::max( flMin, flMax ) ) * p.flRadius;
			DVector at = p.position + p.right * ( flCut * p.flRadius );
			at.z = p.position.z + p.right.z * flKept + p.up.z * height( flCut ) * p.flRadius - flSink;
			return at;
		};
		for ( uint32_t s = 0; s < data.splines.size(); s++ )
		{
			std::vector<std::pair<double, double>> cuts;
			if ( bTop && pJoins && s < pJoins->cuts.size() )
				cuts = pJoins->cuts[s];
			for ( auto &path : PathPieces( data, settings, s, cuts ) )
			{
				for ( PathPoint &p : path )
				{
					p.position = point( p.position );
					p.tangent = direction( p.tangent );
					p.up = direction( p.up );
					p.right = direction( p.right );
				}
				for ( size_t i = 1; i < path.size(); i++ )
				{
					const DVector a0 = side( path[i - 1], flCutMin ), a1 = side( path[i - 1], flCutMax );
					const DVector b0 = side( path[i], flCutMin ), b1 = side( path[i], flCutMax );
					triangles.insert( triangles.end(), { a0, b0, b1, a0, b1, a1 } );
				}
			}
		}
		if ( !bTop || !pJoins )
			return;
		for ( const JoinSurface &surface : pJoins->surfaces )
		{
			if ( !surface.bFootprint )
				continue;
			for ( size_t t = 0; t + 2 < surface.triangles.size(); t += 3 )
			{
				for ( size_t k : { t, t + 2, t + 1 } )
					triangles.push_back( point( surface.vertices[surface.triangles[k]] ) - DVector( 0, 0, flSink ) );
			}
		}
	}


	//-----------------------------------------------------------------------------
	// A .meshes file's curves
	//-----------------------------------------------------------------------------
	inline std::vector<FileCurve> ResolveFile( const std::vector<hammermesh::Curve> &curves )
	{
		std::vector<FileCurve> file( curves.size() );
		std::unordered_map<int32_t, size_t> byId;
		for ( size_t c = 0; c < curves.size(); c++ )
		{
			file[c].pCurve = &curves[c];
			for ( const auto &[key, value] : curves[c].settings )
				ReadKey( file[c].settings, key.c_str(), value.c_str() );
			byId[curves[c].id] = c;
		}
		auto find = [&]( size_t nFrom, int nID ) -> const hammermesh::Curve * {
			auto it = nID ? byId.find( nID ) : byId.end();
			return it != byId.end() && it->second != nFrom ? &curves[it->second] : nullptr;
		};
		for ( size_t c = 0; c < curves.size(); c++ )
		{
			file[c].pBevel = file[c].settings.nBevelMode == BevelObject ? find( c, file[c].settings.nBevelObject ) : nullptr;
			file[c].pTaper = find( c, file[c].settings.nTaperObject );
		}

		// the joins of the curves with Junctions on, in their ids' order
		std::vector<JoinCurve> joined;
		std::vector<size_t> joinedCurve;
		std::vector<size_t> order( curves.size() );
		for ( size_t c = 0; c < curves.size(); c++ )
			order[c] = c;
		std::sort( order.begin(), order.end(), [&]( size_t a, size_t b ) { return curves[a].id < curves[b].id; } );
		for ( size_t c : order )
		{
			if ( !curves[c].hasSettings || !file[c].settings.bJunctions )
				continue;
			joined.push_back( { &curves[c].data, &file[c].settings, file[c].pBevel ? &file[c].pBevel->data : nullptr } );
			joinedCurve.push_back( c );
		}
		std::vector<CurveJoins> made = JoinsOf( joined );
		std::vector<const CurveJoins *> joins( curves.size(), nullptr );
		{
			// roads that aren't joined
			std::vector<JoinCurve> roads;
			std::vector<size_t> roadCurve;
			for ( size_t c : order )
			{
				double x0, x1, y;
				if ( !curves[c].hasSettings || file[c].settings.bJunctions || !file[c].pBevel || !DeckExtent( file[c].settings, &file[c].pBevel->data, x0, x1, y ) )
					continue;
				roads.push_back( { &curves[c].data, &file[c].settings, &file[c].pBevel->data } );
				roadCurve.push_back( c );
			}
			std::vector<CurveJoins> crossings = CrossingsOf( roads );
			for ( size_t k = 0; k < roadCurve.size(); k++ )
			{
				file[roadCurve[k]].joins = std::move( crossings[k] );
				joins[roadCurve[k]] = &file[roadCurve[k]].joins;
			}
		}
		for ( size_t k = 0; k < joinedCurve.size(); k++ )
		{
			file[joinedCurve[k]].joins = std::move( made[k] );
			joins[joinedCurve[k]] = &file[joinedCurve[k]].joins;
		}

		for ( size_t c = 0; c < curves.size(); c++ )
		{
			FileCurve &curve = file[c];
			if ( !curves[c].hasSettings || curves[c].hasBaked )
				continue;
			curve.bResolved = true;
			if ( !MakesGeometry( curve.settings ) )
				continue;
			curve.resolved = Resolve( curves[c].data, curve.settings, curve.pBevel ? &curve.pBevel->data : nullptr,
				curve.pTaper ? &curve.pTaper->data : nullptr, joins[c] );
		}
		return file;
	}


	inline bool MatchesBuilt( const hammermesh::MeshData &mesh, const hammermesh::CurveBuilt &built, std::string *pWhy )
	{
		char sz[256];
		if ( mesh.VertexCount() != built.vertexCount || mesh.FaceCount() != built.faceCount )
		{
			snprintf( sz, sizeof( sz ), "%u vertices and %u faces, Hammer made %u and %u", mesh.VertexCount(), mesh.FaceCount(), built.vertexCount,
				built.faceCount );
			if ( pWhy )
				*pWhy = sz;
			return false;
		}
		if ( !mesh.VertexCount() )
			return true;
		double mins[3] = { DBL_MAX, DBL_MAX, DBL_MAX }, maxs[3] = { -DBL_MAX, -DBL_MAX, -DBL_MAX };
		for ( uint32_t v = 0; v < mesh.VertexCount(); v++ )
		{
			const Double3 &position = mesh.positions[v];
			const double p[3] = { position.x, position.y, position.z };
			for ( int k = 0; k < 3; k++ )
			{
				mins[k] = std::min( mins[k], p[k] );
				maxs[k] = std::max( maxs[k], p[k] );
			}
		}
		for ( int k = 0; k < 3; k++ )
		{
			const double flOff = std::max( fabs( mins[k] - built.mins[k] ), fabs( maxs[k] - built.maxs[k] ) );
			if ( flOff > 1.0 / 64 )
			{
				snprintf( sz, sizeof( sz ), "its bounds are %g units from what Hammer made", flOff );
				if ( pWhy )
					*pWhy = sz;
				return false;
			}
		}
		return true;
	}


	inline bool BuildFile( std::vector<hammermesh::Curve> &curves, std::string *pError )
	{
		const std::vector<FileCurve> file = ResolveFile( curves );
		for ( size_t c = 0; c < curves.size(); c++ )
		{
			if ( !file[c].bResolved )
				continue;
			curves[c].baked = Build( file[c].resolved, file[c].settings );
			std::string why;
			if ( curves[c].hasBuilt && !MatchesBuilt( curves[c].baked, curves[c].built, &why ) )
			{
				if ( pError )
					*pError = "curve " + std::to_string( curves[c].id ) + ": " + why;
				return false;
			}
		}
		return true;
	}
}

#include "hammer/curvejoins.h"
#include "hammer/curvecrossings.h"
