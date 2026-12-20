#pragma once

// The geometry a curve object makes, as Blender's legacy curves do (its curve_bevel.cc and displist.cc): a cross-section
// (a round bevel, another curve, or a drawn profile, and the extrusion) swept along each spline, twisted, tilted and
// scaled by its points' radius or a taper curve, and the surfaces where curves with Junctions on meet. Textured by
// distance in world units, as brush faces are.
// Header only and C++17, for the compilers as well as Hammer. Needs a DVector (x, y, z doubles with Dot, Cross, Length,
// Min and Max) from "dvector.h"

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

		// joins other curves with it on where their points meet: a junction's surface between them, its corners rounded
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

	// A sample of a spline going out along an arm, as the curve's surface is made from it
	struct ArmRow
	{
		// from the arm's point
		double flAlong;
		DVector position, tangent, up;
		double flRadius;
	};

	// A spline leaving a point where curves meet
	struct JunctionArm
	{
		// level, away from the point
		DVector direction;
		// the point, at the cross-section's top
		DVector origin;
		// across the top, or the whole cross-section when it has no flat top
		double flHalfWidth;
		// how far the cross-section goes under its top
		double flDepth;
		// height it gains a unit along
		double flSlope;
		// how far it goes before its spline ends
		double flReach;
		// -1 towards the point before, 1 towards the one after
		int nSide;
		uint32_t nPoint;
		double flCornerRadius;
		// how far along it another point of the same junction is, 0 when it leaves the junction
		double flInside = 0.0;
		// the spline's samples along it, and where the edges of the cross-section's top are in them, for where it's cut
		std::vector<ArmRow> rows;
		double flEdgeMin = 0.0, flEdgeMax = 0.0, flEdgeY = 0.0;
	};

	// Where curves meet: one point, or points close enough that their junctions would overlap, as one
	struct Junction
	{
		// the middle of its points, at the cross-sections' top
		DVector center;
		// the curve's own arms at its points, and the other curves' arms that leave it
		std::vector<JunctionArm> own, others;
	};

	// A point's arms: towards the point before and the one after, where it has them, with their rows when asked
	inline void Arms( const hammermesh::CurveData &data, const Settings &settings, const hammermesh::CurveData *pBevel, uint32_t nPoint,
		std::vector<JunctionArm> &arms, bool bRows = false );
	// How many spline ends a point is: 2 in a spline's middle, 1 at an end
	inline int Ends( const hammermesh::CurveData &data, uint32_t nPoint );

	// A curve with Junctions on that has a point somewhere
	struct CurveAt
	{
		const hammermesh::CurveData *pData;
		const Settings *pSettings;
		const hammermesh::CurveData *pBevel;
		uint32_t nPoint;
	};
	// The curves with Junctions on that have a point at a position (this one too)
	using CurvesAt = std::function<void( const double *position, std::vector<CurveAt> &curves )>;
	// A curve's junctions, from the curves at its points and the points near them
	inline std::vector<Junction> Junctions( const hammermesh::CurveData &data, const CurvesAt &curvesAt );

	// A junction's surface, the parts a curve makes: for each of its own arms that leaves the junction, anticlockwise
	// seen from above, the middle, the arm's cut end from right to left, round the corner to the next arm's cut end's
	// right (empty for arms inside it), and how far each own arm is cut back from its point
	inline void JunctionPieces( const Junction &junction, std::vector<std::vector<DVector>> &pieces, std::vector<double> &cutBack );

	// Whether these settings make faces at all
	inline bool MakesGeometry( const Settings &settings );
	// How far the cross-section reaches across, from one side to the other (the offset in), and its lowest and highest
	// points, before a point's radius scales them, and how far across its points at the highest go. False when there's
	// no cross-section
	inline bool SectionExtent( const Settings &settings, const hammermesh::CurveData *pBevel, double &flAcrossMin, double &flAcrossMax, double &flBottom,
		double *pTop = nullptr, double *pTopMin = nullptr, double *pTopMax = nullptr );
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
		// junctions were looked for on it
		bool bJunctions = false;
		std::string material;
	};

	// A run of a spline's rows, swept with each cross-section: the spline whole, or what's left of it between junctions
	struct SweptPiece
	{
		uint32_t nSpline = 0;
		std::vector<Row> rows;
		// each row's radius, from its points or the taper curve
		std::vector<double> radii;
		// how far along its end is: its last row, or back at its first when the spline's cyclic
		double flAlongEnd = 0.0;
	};

	// A spline's part of a junction's surface: the middle, then the outline round it, with a skirt so far down from its
	// edge round the corner
	struct JunctionSurface
	{
		uint32_t nSpline = 0;
		std::vector<DVector> outline;
		double flDepth = 0.0;
	};

	// A closed 2D spline's rows, filled
	struct Fill
	{
		uint32_t nSpline = 0;
		std::vector<Row> rows;
	};

	// surfaces, pieces and fills are in their splines' order
	struct Resolved
	{
		std::vector<Section> sections;
		std::vector<ResolvedSpline> splines;
		std::vector<JunctionSurface> surfaces;
		std::vector<SweptPiece> pieces;
		std::vector<Fill> fills;
	};
	// The bevel and taper curves are the objects the settings name, nullptr when there's none
	inline Resolved Resolve( const hammermesh::CurveData &data, const Settings &settings, const hammermesh::CurveData *pBevel,
		const hammermesh::CurveData *pTaper, const std::vector<Junction> *pJunctions = nullptr );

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
	void EmitSurface( const JunctionSurface &surface, const ResolvedSpline &spline, const Settings &settings, Sink &sink );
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
		const hammermesh::CurveData *pTaper, const std::vector<Junction> *pJunctions = nullptr );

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
	};
	// Each of a file's curves with its settings read, and those the file has no geometry for resolved, their junctions
	// found as Hammer finds them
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


	inline int Ends( const CurveData &data, uint32_t nPoint )
	{
		for ( const Spline &spline : data.splines )
		{
			if ( nPoint < spline.pointFirst || nPoint >= spline.pointFirst + spline.pointCount || spline.pointCount < 2 )
				continue;
			if ( curveops::IsCyclic( spline ) )
				return 2;
			const uint32_t i = nPoint - spline.pointFirst;
			return i == 0 || i + 1 == spline.pointCount ? 1 : 2;
		}
		return 0;
	}


	inline void Arms( const CurveData &data, const Settings &settings, const CurveData *pBevel, uint32_t nPoint, std::vector<JunctionArm> &arms, bool bRows )
	{
		arms.clear();
		double flMin, flMax, flBottom, flTop, flTopMin, flTopMax;
		double flSection = 0.0;
		if ( SectionExtent( settings, pBevel, flMin, flMax, flBottom, &flTop, &flTopMin, &flTopMax ) )
			flSection = flTopMax > flTopMin ? ( flTopMax - flTopMin ) * 0.5 : ( flMax - flMin ) * 0.5;
		else
			flTop = flBottom = 0.0;
		// a junction is at the top of the sections in the curve's own material: a road's deck, not its kerbs
		double flDeck = flTop;
		bool bDeck = false;
		for ( const Section &section : MakeSections( settings, pBevel ) )
		{
			if ( !section.material.empty() )
				continue;
			for ( const ProfilePoint &q : section.points )
			{
				flDeck = bDeck ? std::max( flDeck, q.y ) : q.y;
				bDeck = true;
			}
		}
		if ( !bDeck )
			flDeck = flTop;
		for ( uint32_t s = 0; s < data.splines.size(); s++ )
		{
			const Spline &spline = data.splines[s];
			if ( nPoint < spline.pointFirst || nPoint >= spline.pointFirst + spline.pointCount || spline.pointCount < 2 )
				continue;
			const bool bCyclic = curveops::IsCyclic( spline );
			const uint32_t n = spline.pointCount, i = nPoint - spline.pointFirst;
			std::vector<Row> all;
			if ( bRows )
				MakeFrames( all, curveops::Evaluate( data, s ), settings, bCyclic );
			const CurvePoint &point = data.points[nPoint];
			const DVector p( point.position[0], point.position[1], point.position[2] );
			auto position = [&]( uint32_t k ) {
				const CurvePoint &q = data.points[spline.pointFirst + k];
				return DVector( q.position[0], q.position[1], q.position[2] );
			};
			for ( int nSide : { -1, 1 } )
			{
				if ( !bCyclic && ( ( nSide < 0 && i == 0 ) || ( nSide > 0 && i + 1 == n ) ) )
					continue;
				const uint32_t next = ( i + n + nSide ) % n;
				const DVector q = position( next );
				// a Bezier point leaves along its handle
				DVector towards = q;
				if ( curveops::IsBezier( spline ) )
				{
					const double *h = point.handles[nSide < 0 ? 0 : 1];
					const DVector handle( h[0], h[1], h[2] );
					if ( ( handle - p ).Length() > 1e-6 )
						towards = handle;
				}
				JunctionArm arm;
				DVector level = towards - p;
				level.z = 0;
				arm.direction = Normalized( level, DVector( 1, 0, 0 ) );
				DVector flat = q - p;
				flat.z = 0;
				arm.flSlope = flat.Length() > 1e-6 ? ( q.z - p.z ) / flat.Length() : 0.0;
				arm.flHalfWidth = flSection * point.radius;
				arm.origin = p + DVector( 0, 0, flDeck * point.radius );
				arm.flDepth = ( flDeck - flBottom ) * point.radius;
				arm.nPoint = nPoint;
				arm.flCornerRadius = settings.flCornerRadius;
				// along the points to the spline's end, or halfway round a cyclic one
				double flReach = 0.0;
				uint32_t at = i;
				for ( uint32_t k = 0; k + 1 < n; k++ )
				{
					if ( !bCyclic && ( ( nSide < 0 && at == 0 ) || ( nSide > 0 && at + 1 == n ) ) )
						break;
					const uint32_t to = ( at + n + nSide ) % n;
					flReach += ( position( to ) - position( at ) ).Length();
					at = to;
				}
				arm.flReach = bCyclic ? flReach * 0.5 : flReach;
				arm.nSide = nSide;
				if ( flTopMax > flTopMin )
					arm.flEdgeMin = flTopMin, arm.flEdgeMax = flTopMax;
				else
					arm.flEdgeMin = flMin, arm.flEdgeMax = flMax;
				arm.flEdgeY = flTop;
				if ( !all.empty() )
				{
					// as far as it can be cut back
					const int nPerSpan = curveops::IsBezier( spline ) ? std::max( (int)spline.resolution, 1 ) : 1;
					const size_t nRows = all.size();
					const size_t nFrom = std::min<size_t>( (size_t)i * nPerSpan, nRows - 1 );
					const double flFar = std::min( arm.flReach * 0.5, 2.0 * ( arm.flCornerRadius + 4.0 * arm.flHalfWidth ) + 2048.0 );
					double flAlong = 0.0;
					for ( size_t k = 0, r = nFrom; k < nRows; k++ )
					{
						const Row &row = all[r];
						arm.rows.push_back( { flAlong, row.position, row.tangent, row.up, row.flRadius } );
						if ( flAlong > flFar || ( !bCyclic && ( ( nSide < 0 && r == 0 ) || ( nSide > 0 && r + 1 == nRows ) ) ) )
							break;
						const size_t next = ( r + nRows + nSide ) % nRows;
						// the same distances the surface is cut by
						flAlong += bCyclic ? ( all[next].position - row.position ).Length() : fabs( all[next].flDistance - row.flDistance );
						r = next;
					}
				}
				arms.push_back( arm );
			}
			break;
		}
	}


	namespace detail
	{
		// The shape a junction makes: how far each arm is cut back, and the corners between arms next to each other
		// going anticlockwise. Every curve at it works the same out from the same arms
		struct Corner
		{
			// a straight edge across, the edges' meeting point, or rounded through it
			enum { Straight, Sharp, Round } nKind = Straight;
			// seen from above, where they are
			DVector point;
			// on the arm's left edge and the next arm's right edge, and the circle's middle
			DVector tangentA, tangentB, center;
		};

		struct Shape
		{
			std::vector<const JunctionArm *> arms;
			// the index in the junction's own arms, -1 for another curve's
			std::vector<int> own;
			std::vector<double> pullback;
			std::vector<Corner> corners;
		};

		inline DVector Left( const DVector &direction ) { return DVector( -direction.y, direction.x, 0 ); }
		inline DVector Flat( const DVector &v ) { return DVector( v.x, v.y, 0 ); }

		// The edge of an arm's top where it's cut back so far, on its left or right looking out along it: on its rows as
		// the surface is, or straight out without them
		inline DVector EdgeAt( const JunctionArm &arm, double t, bool bLeft )
		{
			if ( arm.rows.empty() )
			{
				const DVector flat = Flat( arm.origin ) + Left( arm.direction ) * ( bLeft ? arm.flHalfWidth : -arm.flHalfWidth ) + arm.direction * t;
				return DVector( flat.x, flat.y, arm.origin.z + arm.flSlope * t );
			}
			size_t k = std::min<size_t>( 1, arm.rows.size() - 1 );
			while ( k + 1 < arm.rows.size() && arm.rows[k].flAlong < t )
				k++;
			const ArmRow &a = arm.rows[k ? k - 1 : 0], &b = arm.rows[k];
			const double flSpan = b.flAlong - a.flAlong;
			const double f = flSpan > 0.0 ? std::clamp( ( t - a.flAlong ) / flSpan, 0.0, 1.0 ) : 0.0;
			Row ra, rb;
			ra.position = a.position, ra.tangent = a.tangent, ra.up = a.up, ra.flRadius = a.flRadius, ra.flDistance = ra.flIndex = 0.0;
			rb.position = b.position, rb.tangent = b.tangent, rb.up = b.up, rb.flRadius = b.flRadius, rb.flDistance = rb.flIndex = 0.0;
			ra.right = ra.tangent.Cross( ra.up ), rb.right = rb.tangent.Cross( rb.up );
			const Row row = Blend( ra, rb, f );
			// the spline runs the other way along an arm towards the point before
			const double x = ( bLeft == ( arm.nSide > 0 ) ) ? arm.flEdgeMin : arm.flEdgeMax;
			return row.position + ( row.right * x + row.up * arm.flEdgeY ) * row.flRadius;
		}

		inline Shape MakeShape( const std::vector<std::pair<const JunctionArm *, int>> &arms, const DVector &middle )
		{
			Shape shape;
			const size_t n = arms.size();
			if ( !n )
				return shape;
			double flRadius = 0.0, flFar = 0.0, flWidest = 0.0;
			for ( const auto &[pArm, nOwn] : arms )
			{
				flRadius = std::max( flRadius, pArm->flCornerRadius );
				flFar = std::max( flFar, Flat( pArm->origin - middle ).Length() );
				flWidest = std::max( flWidest, pArm->flHalfWidth );
			}
			// round the middle by where each arm goes, a little way out: arms side by side from different points keep
			// their order across
			const double flOut = flFar + 2.0 * flWidest + flRadius + 1.0;
			std::vector<std::pair<double, size_t>> order;
			for ( size_t i = 0; i < n; i++ )
			{
				const DVector p = Flat( arms[i].first->origin - middle ) + arms[i].first->direction * flOut;
				order.push_back( { atan2( p.y, p.x ), i } );
			}
			std::stable_sort( order.begin(), order.end(), [&]( const auto &a, const auto &b ) {
				if ( a.first != b.first )
					return a.first < b.first;
				const JunctionArm &x = *arms[a.second].first, &y = *arms[b.second].first;
				if ( x.flHalfWidth != y.flHalfWidth )
					return x.flHalfWidth < y.flHalfWidth;
				return x.flReach < y.flReach;
			} );
			for ( const auto &[flAngle, i] : order )
			{
				shape.arms.push_back( arms[i].first );
				shape.own.push_back( arms[i].second );
				shape.pullback.push_back( arms[i].first->flHalfWidth );
			}
			shape.corners.resize( n );
			for ( size_t a = 0; n > 1 && a < n; a++ )
			{
				const size_t b = ( a + 1 ) % n;
				const JunctionArm &A = *shape.arms[a], &B = *shape.arms[b];
				double flAngle = atan2( B.direction.y, B.direction.x ) - atan2( A.direction.y, A.direction.x );
				while ( flAngle <= 0.0 )
					flAngle += 2.0 * Pi;
				if ( flAngle >= Pi - 1e-3 )
					continue;
				// A's left edge meets B's right edge: A.d ta - B.d tb = (B.o - A.o) - (left B) wb - (left A) wa
				const DVector oa = Flat( A.origin ), ob = Flat( B.origin );
				const DVector la = Left( A.direction ), lb = Left( B.direction );
				const DVector rhs = ob - oa + la * -A.flHalfWidth + lb * -B.flHalfWidth;
				const double det = A.direction.x * -B.direction.y + B.direction.x * A.direction.y;
				if ( fabs( det ) < 1e-9 )
					continue;
				const double ta = ( rhs.x * -B.direction.y + B.direction.x * rhs.y ) / det;
				const double tb = ( A.direction.x * rhs.y - A.direction.y * rhs.x ) / det;
				const double flCorner = std::max( A.flCornerRadius, B.flCornerRadius );
				const double e = flCorner / tan( flAngle * 0.5 );
				// near the middle or not at all: roads meeting at a narrow angle would round far down them
				const double flLimit = flCorner + 2.0 * ( A.flHalfWidth + B.flHalfWidth );
				Corner &corner = shape.corners[a];
				if ( ta < 0.0 || tb < 0.0 || ta > flLimit || tb > flLimit )
					continue;
				corner.point = oa + la * A.flHalfWidth + A.direction * ta;
				if ( ta + e > flLimit || tb + e > flLimit )
				{
					corner.nKind = Corner::Sharp;
					shape.pullback[a] = std::max( shape.pullback[a], ta );
					shape.pullback[b] = std::max( shape.pullback[b], tb );
					continue;
				}
				corner.nKind = Corner::Round;
				corner.tangentA = corner.point + A.direction * e;
				corner.tangentB = ob + lb * -B.flHalfWidth + B.direction * ( tb + e );
				corner.center = corner.point + Normalized( A.direction + B.direction, la ) * ( flCorner / sin( flAngle * 0.5 ) );
				shape.pullback[a] = std::max( shape.pullback[a], ta + e );
				shape.pullback[b] = std::max( shape.pullback[b], tb + e );
			}
			// arms side by side going the same way (a divided road's two sides) cut back as far as each other
			for ( size_t a = 0; n > 1 && a < n; a++ )
			{
				const size_t b = ( a + 1 ) % n;
				const JunctionArm &A = *shape.arms[a], &B = *shape.arms[b];
				if ( shape.corners[a].nKind != Corner::Straight || A.direction.Dot( B.direction ) < 0.85 )
					continue;
				const DVector d = Normalized( A.direction + B.direction, A.direction );
				const double fa = Flat( A.origin - middle ).Dot( d ), fb = Flat( B.origin - middle ).Dot( d );
				const double flAcross = std::max( fa + shape.pullback[a] * A.direction.Dot( d ), fb + shape.pullback[b] * B.direction.Dot( d ) );
				shape.pullback[a] = std::max( shape.pullback[a], ( flAcross - fa ) / std::max( A.direction.Dot( d ), 0.5 ) );
				shape.pullback[b] = std::max( shape.pullback[b], ( flAcross - fb ) / std::max( B.direction.Dot( d ), 0.5 ) );
			}
			for ( size_t a = 0; a < n; a++ )
				shape.pullback[a] = std::min( shape.pullback[a], shape.arms[a]->flReach * 0.5 );
			return shape;
		}

		// How far a point's arms are cut back when it's a junction on its own
		inline std::vector<double> Pullbacks( const std::vector<JunctionArm> &arms )
		{
			std::vector<std::pair<const JunctionArm *, int>> all;
			for ( size_t i = 0; i < arms.size(); i++ )
				all.push_back( { &arms[i], (int)i } );
			const Shape shape = MakeShape( all, arms.empty() ? DVector( 0, 0, 0 ) : arms[0].origin );
			std::vector<double> pullbacks( arms.size(), 0.0 );
			for ( size_t a = 0; a < shape.arms.size(); a++ )
				pullbacks[shape.own[a]] = shape.pullback[a];
			return pullbacks;
		}

		// The spline a point is on, -1 for none
		inline int SplineOf( const CurveData &data, uint32_t nPoint )
		{
			for ( uint32_t s = 0; s < data.splines.size(); s++ )
			{
				const Spline &spline = data.splines[s];
				if ( nPoint >= spline.pointFirst && nPoint < spline.pointFirst + spline.pointCount && spline.pointCount >= 2 )
					return (int)s;
			}
			return -1;
		}

		inline DVector PointAt( const CurveData &data, uint32_t nPoint )
		{
			const double *p = data.points[nPoint].position;
			return DVector( p[0], p[1], p[2] );
		}
	}


	inline std::vector<Junction> Junctions( const CurveData &data, const CurvesAt &curvesAt )
	{
		struct ArmOf
		{
			CurveAt curve;
			JunctionArm arm;
		};
		std::vector<CurveAt> found;
		std::vector<JunctionArm> arms;
		// a point's arms, and whether curves meet there: two of them, and more than two spline ends
		auto armsAt = [&]( const double *position, std::vector<ArmOf> &out ) {
			out.clear();
			found.clear();
			curvesAt( position, found );
			if ( found.size() < 2 )
				return false;
			int nEnds = 0;
			std::vector<const CurveData *> curves;
			for ( const CurveAt &c : found )
			{
				nEnds += Ends( *c.pData, c.nPoint );
				if ( std::find( curves.begin(), curves.end(), c.pData ) == curves.end() )
					curves.push_back( c.pData );
				Arms( *c.pData, *c.pSettings, c.pBevel, c.nPoint, arms );
				for ( const JunctionArm &arm : arms )
					out.push_back( { c, arm } );
			}
			if ( curves.size() < 2 )
				return false;
			// two ends meeting carry on, unless they turn a corner
			if ( nEnds == 2 && out.size() == 2 )
				return out[0].arm.direction.Dot( out[1].arm.direction ) > -0.85;
			return nEnds > 2;
		};
		auto pullbacksOf = [&]( const std::vector<ArmOf> &at ) {
			std::vector<JunctionArm> plain;
			for ( const ArmOf &a : at )
				plain.push_back( a.arm );
			return Pullbacks( plain );
		};

		// Along an arm to the next point where curves meet, on through ends where only two splines meet: the point, the
		// arm there back the way it came, and how far along
		struct Reached
		{
			DVector position;
			const CurveData *pData;
			uint32_t nPoint;
			int nSide;
			double flDistance;
		};
		std::vector<ArmOf> scratch;
		auto walk = [&]( const ArmOf &from, Reached &reached ) {
			CurveAt curve = from.curve;
			int nSide = from.arm.nSide;
			double flDistance = 0.0;
			for ( int nSteps = 0; nSteps < 100000; nSteps++ )
			{
				const int s = SplineOf( *curve.pData, curve.nPoint );
				if ( s < 0 )
					return false;
				const Spline &spline = curve.pData->splines[s];
				if ( curveops::IsCyclic( spline ) )
					return false;
				const uint32_t i = curve.nPoint - spline.pointFirst;
				if ( ( nSide < 0 && i == 0 ) || ( nSide > 0 && i + 1 == spline.pointCount ) )
				{
					// an end: carry on along the one other spline that ends here
					found.clear();
					curvesAt( curve.pData->points[curve.nPoint].position, found );
					const CurveAt *pNext = nullptr;
					int nOthers = 0;
					for ( const CurveAt &c : found )
					{
						if ( c.pData == curve.pData && c.nPoint == curve.nPoint )
							continue;
						nOthers++;
						pNext = &c;
					}
					if ( nOthers != 1 || Ends( *pNext->pData, pNext->nPoint ) != 1 )
						return false;
					const int t = SplineOf( *pNext->pData, pNext->nPoint );
					if ( t < 0 )
						return false;
					nSide = pNext->nPoint == pNext->pData->splines[t].pointFirst ? 1 : -1;
					curve = *pNext;
					continue;
				}
				const uint32_t nNext = curve.nPoint + nSide;
				flDistance += ( PointAt( *curve.pData, nNext ) - PointAt( *curve.pData, curve.nPoint ) ).Length();
				curve.nPoint = nNext;
				if ( armsAt( curve.pData->points[nNext].position, scratch ) )
				{
					reached = { PointAt( *curve.pData, nNext ), curve.pData, nNext, -nSide, flDistance };
					return true;
				}
			}
			return false;
		};

		std::vector<Junction> junctions;
		std::vector<DVector> done;
		auto same = []( const DVector &a, const DVector &b ) { return fabs( a.x - b.x ) < 1.0 / 32 && fabs( a.y - b.y ) < 1.0 / 32 && fabs( a.z - b.z ) < 1.0 / 32; };
		std::vector<ArmOf> at, there;
		for ( uint32_t k = 0; k < data.points.size(); k++ )
		{
			const DVector start = PointAt( data, k );
			if ( std::any_of( done.begin(), done.end(), [&]( const DVector &p ) { return same( p, start ); } ) )
				continue;
			if ( !armsAt( data.points[k].position, at ) )
				continue;
			// the points whose junctions would overlap, each linked to the next along a curve
			std::vector<DVector> members = { start };
			std::vector<ArmOf> all;
			for ( size_t m = 0; m < members.size() && members.size() <= 32; m++ )
			{
				const double p[3] = { members[m].x, members[m].y, members[m].z };
				armsAt( p, at );
				const std::vector<double> pullbacks = pullbacksOf( at );
				for ( size_t i = 0; i < at.size(); i++ )
				{
					ArmOf arm = at[i];
					Reached reached;
					if ( walk( arm, reached ) )
					{
						const double q[3] = { reached.position.x, reached.position.y, reached.position.z };
						armsAt( q, there );
						const std::vector<double> back = pullbacksOf( there );
						for ( size_t j = 0; j < there.size(); j++ )
						{
							const ArmOf &b = there[j];
							if ( b.curve.pData != reached.pData || b.curve.nPoint != reached.nPoint || b.arm.nSide != reached.nSide )
								continue;
							if ( pullbacks[i] + back[j] > reached.flDistance )
							{
								arm.arm.flInside = reached.flDistance;
								if ( !std::any_of( members.begin(), members.end(), [&]( const DVector &p ) { return same( p, reached.position ); } ) )
									members.push_back( reached.position );
							}
							break;
						}
					}
					all.push_back( arm );
				}
			}
			done.insert( done.end(), members.begin(), members.end() );
			Junction junction;
			junction.center = DVector( 0, 0, 0 );
			for ( const DVector &p : members )
				junction.center = junction.center + Flat( p ) * ( 1.0 / members.size() );
			double flHeight = 0.0;
			for ( const ArmOf &a : all )
				flHeight += a.arm.origin.z / all.size();
			junction.center.z = flHeight;
			// the arms that make the surface, with their rows
			for ( ArmOf &a : all )
			{
				if ( a.curve.pData != &data && a.arm.flInside > 0.0 )
					continue;
				Arms( *a.curve.pData, *a.curve.pSettings, a.curve.pBevel, a.curve.nPoint, arms, true );
				for ( JunctionArm &arm : arms )
				{
					if ( arm.nSide == a.arm.nSide )
						a.arm.rows = std::move( arm.rows );
				}
			}
			bool bLeaves = false;
			for ( const ArmOf &a : all )
			{
				if ( a.curve.pData == &data )
					junction.own.push_back( a.arm );
				else if ( a.arm.flInside <= 0.0 )
					junction.others.push_back( a.arm );
				bLeaves |= a.arm.flInside <= 0.0;
			}
			if ( bLeaves && !junction.own.empty() )
				junctions.push_back( std::move( junction ) );
		}
		return junctions;
	}


	inline void JunctionPieces( const Junction &junction, std::vector<std::vector<DVector>> &pieces, std::vector<double> &cutBack )
	{
		pieces.assign( junction.own.size(), {} );
		cutBack.assign( junction.own.size(), 0.0 );
		std::vector<std::pair<const JunctionArm *, int>> leaving;
		for ( size_t i = 0; i < junction.own.size(); i++ )
		{
			if ( junction.own[i].flInside > 0.0 )
				cutBack[i] = junction.own[i].flInside;
			else
				leaving.push_back( { &junction.own[i], (int)i } );
		}
		for ( const JunctionArm &arm : junction.others )
			leaving.push_back( { &arm, -1 } );
		const Shape shape = MakeShape( leaving, junction.center );
		const size_t n = shape.arms.size();
		// on an arm's top, so far along it
		auto at = [&]( const DVector &flat, const JunctionArm &arm ) {
			return DVector( flat.x, flat.y, arm.origin.z + arm.flSlope * ( flat - Flat( arm.origin ) ).Dot( arm.direction ) );
		};
		for ( size_t a = 0; a < n; a++ )
		{
			if ( shape.own[a] < 0 )
				continue;
			const JunctionArm &arm = *shape.arms[a];
			const double t = shape.pullback[a];
			cutBack[shape.own[a]] = t;
			if ( n < 2 )
				continue;
			const size_t b = ( a + 1 ) % n;
			const JunctionArm &next = *shape.arms[b];
			std::vector<DVector> &outline = pieces[shape.own[a]];
			outline.push_back( junction.center );
			outline.push_back( EdgeAt( arm, t, false ) );
			outline.push_back( EdgeAt( arm, t, true ) );
			const Corner &corner = shape.corners[a];
			if ( corner.nKind == Corner::Sharp )
				outline.push_back( at( corner.point, arm ) );
			if ( corner.nKind == Corner::Round )
			{
				const DVector ta = at( corner.tangentA, arm ), tb = at( corner.tangentB, next );
				outline.push_back( ta );
				const DVector &c = corner.center;
				double a0 = atan2( ta.y - c.y, ta.x - c.x ), a1 = atan2( tb.y - c.y, tb.x - c.x );
				while ( a1 - a0 > Pi )
					a1 -= 2.0 * Pi;
				while ( a0 - a1 > Pi )
					a1 += 2.0 * Pi;
				const double flRadius = sqrt( ( ta.x - c.x ) * ( ta.x - c.x ) + ( ta.y - c.y ) * ( ta.y - c.y ) );
				const int nSteps = 6;
				for ( int k = 1; k < nSteps; k++ )
				{
					const double f = (double)k / nSteps, angle = a0 + ( a1 - a0 ) * f;
					outline.push_back( DVector( c.x + cos( angle ) * flRadius, c.y + sin( angle ) * flRadius, ta.z + ( tb.z - ta.z ) * f ) );
				}
				outline.push_back( tb );
			}
			const double tn = shape.pullback[b];
			outline.push_back( EdgeAt( next, tn, false ) );
		}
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


	inline Resolved Resolve( const CurveData &data, const Settings &settings, const CurveData *pBevel, const CurveData *pTaper,
		const std::vector<Junction> *pJunctions )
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
			made.bJunctions = pJunctions && !bCyclic;
			if ( spline.material < data.materials.size() )
				made.material = data.materials[spline.material];

			// junctions on it cut it back from their points, and each adds its part of their surfaces
			std::vector<std::pair<double, double>> cuts;
			if ( pJunctions && !bCyclic )
			{
				const int nPerSpan = curveops::IsBezier( spline ) ? std::max( (int)spline.resolution, 1 ) : 1;
				std::vector<std::vector<DVector>> surfaces;
				std::vector<double> cutBack;
				for ( const Junction &junction : *pJunctions )
				{
					JunctionPieces( junction, surfaces, cutBack );
					double flDepth = 0.0;
					for ( const JunctionArm &arm : junction.own )
						flDepth = std::max( flDepth, arm.flDepth );
					for ( const JunctionArm &arm : junction.others )
						flDepth = std::max( flDepth, arm.flDepth );
					for ( size_t i = 0; i < junction.own.size(); i++ )
					{
						const JunctionArm &arm = junction.own[i];
						if ( arm.nPoint < spline.pointFirst || arm.nPoint >= spline.pointFirst + spline.pointCount )
							continue;
						const size_t nSample = std::min<size_t>( (size_t)( arm.nPoint - spline.pointFirst ) * nPerSpan, all.size() - 1 );
						const double flAt = all[nSample].flDistance, t = cutBack[i];
						cuts.push_back( arm.nSide < 0 ? std::make_pair( flAt - t, flAt ) : std::make_pair( flAt, flAt + t ) );
						if ( surfaces[i].size() >= 3 )
							resolved.surfaces.push_back( { s, surfaces[i], flDepth } );
					}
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
				resolved.pieces.push_back( std::move( swept ) );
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
	void EmitSurface( const JunctionSurface &surface, const ResolvedSpline &spline, const Settings &settings, Sink &sink )
	{
		const std::vector<DVector> &outline = surface.outline;
		const uint32_t nMaterial = sink.Material( spline.material );
		// triangles round the middle, clockwise seen from above: the outline needn't be convex
		std::vector<FaceCorner> corners;
		const uint32_t nMiddle = sink.Vertex( outline[0] );
		uint32_t nLast = UINT32_MAX;
		DVector last;
		for ( size_t k = 1; k < outline.size(); k++ )
		{
			if ( nLast != UINT32_MAX && ( outline[k] - last ).Length() < 1e-3 )
				continue;
			const uint32_t nVertex = sink.Vertex( outline[k] );
			// where the outline turns back on itself along an edge, the triangle would face down
			const double flTurn = ( last.x - outline[0].x ) * ( outline[k].y - outline[0].y ) - ( last.y - outline[0].y ) * ( outline[k].x - outline[0].x );
			if ( nLast != UINT32_MAX && flTurn > 1e-6 )
			{
				corners = { { nMiddle, Texel( settings, outline[0].x, -outline[0].y ) }, { nVertex, Texel( settings, outline[k].x, -outline[k].y ) },
					{ nLast, Texel( settings, last.x, -last.y ) } };
				sink.Face( corners, nMaterial, false );
			}
			nLast = nVertex;
			last = outline[k];
		}
		// a skirt down from its edge round the corner, as deep as the cross-sections go
		const double flDepth = surface.flDepth;
		if ( flDepth <= 0.0 )
			return;
		double flAlong = 0.0;
		for ( size_t k = 2; k + 1 < outline.size(); k++ )
		{
			const DVector &p = outline[k], &q = outline[k + 1];
			const double flLength = ( q - p ).Length();
			if ( flLength < 1e-3 )
				continue;
			const DVector down( 0, 0, flDepth );
			// each corner's vertex before the next's, as their order in the mesh
			const uint32_t a = sink.Vertex( p );
			const uint32_t b = sink.Vertex( q );
			const uint32_t c = sink.Vertex( q - down );
			const uint32_t d = sink.Vertex( p - down );
			corners = { { a, Texel( settings, flAlong, -p.z ) }, { b, Texel( settings, flAlong + flLength, -q.z ) },
				{ c, Texel( settings, flAlong + flLength, -( q.z - flDepth ) ) }, { d, Texel( settings, flAlong, -( p.z - flDepth ) ) } };
			sink.Face( corners, nMaterial, false );
			flAlong += flLength;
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
		size_t nSurface = 0, nPiece = 0, nFill = 0;
		for ( uint32_t s = 0; s < resolved.splines.size(); s++ )
		{
			const ResolvedSpline &spline = resolved.splines[s];
			if ( !spline.bMade )
				continue;
			if ( spline.bJunctions )
				sink.Material( spline.material );
			for ( ; nSurface < resolved.surfaces.size() && resolved.surfaces[nSurface].nSpline == s; nSurface++ )
				EmitSurface( resolved.surfaces[nSurface], spline, settings, sink );
			for ( ; nPiece < resolved.pieces.size() && resolved.pieces[nPiece].nSpline == s; nPiece++ )
			{
				for ( const Section &section : resolved.sections )
					EmitSweep( resolved.pieces[nPiece], section, spline, settings, sink );
			}
			for ( ; nFill < resolved.fills.size() && resolved.fills[nFill].nSpline == s; nFill++ )
				EmitFill( resolved.fills[nFill], spline, settings, sink );
		}
		RebuildEdges( sink.mesh );
		return std::move( sink.mesh );
	}


	inline MeshData Build( const CurveData &data, const Settings &settings, const CurveData *pBevel, const CurveData *pTaper,
		const std::vector<Junction> *pJunctions )
	{
		return Build( Resolve( data, settings, pBevel, pTaper, pJunctions ), settings );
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


	//-----------------------------------------------------------------------------
	// A .meshes file's curves
	//-----------------------------------------------------------------------------
	namespace detail
	{
		// a sixteenth of a unit, as Hammer indexes the points curves meet at
		struct PointKey
		{
			int64_t x, y, z;
			bool operator==( const PointKey &other ) const { return x == other.x && y == other.y && z == other.z; }
		};

		struct PointKeyHash
		{
			size_t operator()( const PointKey &key ) const
			{
				uint64_t h = 14695981039346656037ull;
				for ( int64_t n : { key.x, key.y, key.z } )
					h = ( h ^ (uint64_t)n ) * 1099511628211ull;
				return (size_t)h;
			}
		};

		inline PointKey KeyOf( const double *p )
		{
			return { std::llround( p[0] * 16.0 ), std::llround( p[1] * 16.0 ), std::llround( p[2] * 16.0 ) };
		}
	}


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

		// the curves with Junctions on at each point, in their ids' order
		std::unordered_map<PointKey, std::vector<size_t>, PointKeyHash> points;
		std::vector<size_t> order( curves.size() );
		for ( size_t c = 0; c < curves.size(); c++ )
			order[c] = c;
		std::sort( order.begin(), order.end(), [&]( size_t a, size_t b ) { return curves[a].id < curves[b].id; } );
		for ( size_t c : order )
		{
			if ( !curves[c].hasSettings || !file[c].settings.bJunctions )
				continue;
			for ( const CurvePoint &point : curves[c].data.points )
			{
				std::vector<size_t> &at = points[KeyOf( point.position )];
				if ( at.empty() || at.back() != c )
					at.push_back( c );
			}
		}
		const CurvesAt curvesAt = [&]( const double *position, std::vector<CurveAt> &found ) {
			const PointKey key = KeyOf( position );
			// one curve alone doesn't meet anything
			auto it = points.find( key );
			if ( it == points.end() || it->second.size() < 2 )
				return;
			for ( size_t c : it->second )
			{
				const CurveData &data = curves[c].data;
				for ( uint32_t m = 0; m < data.points.size(); m++ )
				{
					if ( KeyOf( data.points[m].position ) == key )
						found.push_back( { &data, &file[c].settings, file[c].pBevel ? &file[c].pBevel->data : nullptr, m } );
				}
			}
		};

		for ( size_t c = 0; c < curves.size(); c++ )
		{
			FileCurve &curve = file[c];
			if ( !curves[c].hasSettings || curves[c].hasBaked )
				continue;
			curve.bResolved = true;
			if ( !MakesGeometry( curve.settings ) )
				continue;
			std::vector<Junction> junctions;
			if ( curve.settings.bJunctions )
				junctions = Junctions( curves[c].data, curvesAt );
			curve.resolved = Resolve( curves[c].data, curve.settings, curve.pBevel ? &curve.pBevel->data : nullptr,
				curve.pTaper ? &curve.pTaper->data : nullptr, junctions.empty() ? nullptr : &junctions );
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
