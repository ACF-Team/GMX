#include "vbsp.h"
#include "gmxc_sweeps.h"

#include <atomic>
#include <memory_resource>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>

namespace
{
	using namespace curvegeometry;

	/// How far the game's vertices may be from the editor's
	const double MatchTolerance = 0.25;
	/// One cell in this many is checked for it
	const std::size_t CheckEvery = 16;
	/// Texels a texture coordinate is kept under: every texture's size goes into it
	const double TexelWrap = 4096.0;

	struct PendingRow
	{
		DVector position, right, up;
		double radius, along;
	};

	struct PendingSweep
	{
		std::uint32_t profile, material;
		bool collides;
		float scale[2], shift[2];
		double width;
		std::vector<PendingRow> rows;
	};

	struct PendingCell
	{
		std::vector<PendingSweep> sweeps;
		GmxcCellSurfaces surfaces;
		DVector mins{ 1e300, 1e300, 1e300 }, maxs{ -1e300, -1e300, -1e300 };

		void Reach( const DVector &p )
		{
			mins = mins.Min( p );
			maxs = maxs.Max( p );
		}
	};

	/// By y, then x
	using Cells = std::map<std::pair<int, int>, PendingCell>;

	struct Profile
	{
		std::vector<gmxmap::SweepSection> sections;
		std::vector<gmxmap::SweepPoint> points;

		std::string Key() const
		{
			std::string key( (const char *)sections.data(), sections.size() * sizeof( sections[0] ) );
			key.append( (const char *)points.data(), points.size() * sizeof( points[0] ) );
			return key;
		}
	};

	/// What one curve makes. Its materials and profiles are by where they are in its own lists, until Merge
	struct Sorted
	{
		Cells cells;
		std::vector<std::string> materials;
		std::vector<Profile> profiles;
		std::map<std::string, std::uint32_t> profileKeys;
		std::vector<std::pair<hammermesh::MeshData, bool>> baked;
		/// Surface made in the game, baked as set, baked off the ground
		double area[3] = {};
		bool counts = false;

		std::uint32_t Material( const std::string &name )
		{
			const auto found = std::find( materials.begin(), materials.end(), name );
			if ( found != materials.end() )
				return (std::uint32_t)( found - materials.begin() );
			materials.push_back( name );
			return (std::uint32_t)materials.size() - 1;
		}
	};

	struct State
	{
		Cells cells;
		std::map<std::string, std::uint32_t> profiles;
		gmxsweep::Data data;
		/// Surface made in the game, baked as set, baked off the ground
		double area[3] = {};
		int curves = 0;
		/// What the game makes, and how far that is from the curves' geometry at most
		std::size_t vertices = 0, triangles = 0;
		double worst = 0.0;
	};

	State &Sweeps()
	{
		static State s_State;
		return s_State;
	}

	std::pair<int, int> CellOf( const DVector &p )
	{
		return { (int)floor( p.y / gmxmap::SweepCellSize ), (int)floor( p.x / gmxmap::SweepCellSize ) };
	}

	/// The sections as a profile of a curve's, the same ones once
	std::uint32_t ProfileOf( const std::vector<Section> &sections, double offset, Sorted &sorted )
	{
		Profile profile;
		for ( const Section &section : sections )
		{
			gmxmap::SweepSection record{};
			record.material = section.material.empty() ? gmxmap::NoIndex : sorted.Material( section.material );
			record.pointFirst = (std::uint32_t)profile.points.size();
			record.pointCount = (std::uint32_t)section.points.size();
			record.flags = section.bClosed ? gmxmap::SectionClosed : 0;
			profile.sections.push_back( record );
			for ( const ProfilePoint &p : section.points )
				profile.points.push_back( { (float)( p.x + offset ), (float)p.y } );
		}
		const auto [found, added] = sorted.profileKeys.emplace( profile.Key(), (std::uint32_t)sorted.profiles.size() );
		if ( added )
			sorted.profiles.push_back( std::move( profile ) );
		return found->second;
	}

	/// What a curve makes, into the map's. In the curves' order, so the lumps are the same every time
	void Merge( Sorted &sorted, const GmxcSweepHooks &hooks )
	{
		State &state = Sweeps();
		gmxsweep::Data &data = state.data;
		std::vector<std::uint32_t> materials, profiles;
		for ( const std::string &name : sorted.materials )
			materials.push_back( hooks.material( name ) );
		auto materialOf = [&]( std::uint32_t index ) { return index == gmxmap::NoIndex ? index : materials[index]; };
		for ( Profile &profile : sorted.profiles )
		{
			for ( gmxmap::SweepSection &section : profile.sections )
				section.material = materialOf( section.material );
			const auto [found, added] = state.profiles.emplace( profile.Key(), (std::uint32_t)data.profiles.size() );
			profiles.push_back( found->second );
			if ( !added )
				continue;
			data.profiles.push_back( { (std::uint32_t)data.sections.size(), (std::uint32_t)profile.sections.size() } );
			for ( gmxmap::SweepSection section : profile.sections )
			{
				section.pointFirst += (std::uint32_t)data.points.size();
				data.sections.push_back( section );
			}
			data.points.insert( data.points.end(), profile.points.begin(), profile.points.end() );
		}
		for ( auto &[key, cell] : sorted.cells )
		{
			PendingCell &into = state.cells[key];
			for ( PendingSweep &sweep : cell.sweeps )
			{
				sweep.material = materialOf( sweep.material );
				sweep.profile = profiles[sweep.profile];
				into.sweeps.push_back( std::move( sweep ) );
			}
			for ( GmxcSurface &surface : cell.surfaces.surfaces )
			{
				surface.material = materialOf( surface.material );
				into.surfaces.surfaces.push_back( std::move( surface ) );
			}
			into.mins = into.mins.Min( cell.mins );
			into.maxs = into.maxs.Max( cell.maxs );
		}
		for ( const auto &[mesh, collides] : sorted.baked )
			hooks.bake( mesh, collides );
		for ( int k = 0; k < 3; k++ )
			state.area[k] += sorted.area[k];
		state.curves += sorted.counts;
	}

	DVector SectionPoint( const Row &row, double radius, const ProfilePoint &p, double offset )
	{
		return row.position + ( row.right * ( p.x + offset ) + row.up * p.y ) * radius;
	}

	/// The surface a run of a piece's rows sweeps
	double SweptArea( const SweptPiece &piece, std::size_t first, std::size_t last, const std::vector<Section> &sections )
	{
		double across = 0.0;
		for ( const Section &section : sections )
		{
			const std::size_t n = section.points.size();
			for ( std::size_t c = 0; c + 1 < n + ( section.bClosed ? 1 : 0 ); c++ )
			{
				const ProfilePoint &p = section.points[c], &q = section.points[( c + 1 ) % n];
				across += sqrt( ( q.x - p.x ) * ( q.x - p.x ) + ( q.y - p.y ) * ( q.y - p.y ) );
			}
		}
		double area = 0.0;
		for ( std::size_t r = first; r < last; r++ )
			area += fabs( piece.rows[r + 1].flDistance - piece.rows[r].flDistance ) * across * ( piece.radii[r] + piece.radii[r + 1] ) * 0.5;
		return area;
	}

	/// A run of a piece's rows into the cells its rows are in, cut where it goes from one to the next
	void AddSweep( const SweptPiece &piece, std::size_t first, std::size_t last, bool closes, const std::vector<Section> &sections, std::uint32_t profile,
		std::uint32_t material, const Settings &settings, bool collides, Cells &cells )
	{
		double low = 1e300, high = -1e300;
		for ( const Section &section : sections )
		{
			for ( const ProfilePoint &p : section.points )
			{
				low = std::min( low, p.x + settings.flOffset );
				high = std::max( high, p.x + settings.flOffset );
			}
		}
		// a cyclic one's end is its first row again, further along
		const std::size_t count = last - first + 1 + ( closes ? 1 : 0 );
		auto rowAt = [&]( std::size_t i ) {
			const bool wrapped = closes && i + 1 == count;
			const std::size_t r = wrapped ? first : first + i;
			const Row &row = piece.rows[r];
			return PendingRow{ row.position, row.right, row.up, piece.radii[r], wrapped ? piece.flAlongEnd : row.flDistance };
		};
		std::size_t start = 0;
		auto cell = CellOf( rowAt( 0 ).position );
		for ( std::size_t i = 1; i < count; i++ )
		{
			const PendingRow row = rowAt( i );
			const auto here = CellOf( row.position );
			if ( here == cell && i + 1 < count )
				continue;
			PendingCell &into = cells[cell];
			PendingSweep sweep{};
			sweep.profile = profile;
			sweep.material = material;
			sweep.collides = collides;
			for ( int k = 0; k < 2; k++ )
			{
				sweep.scale[k] = settings.flScale[k];
				sweep.shift[k] = settings.flShift[k];
			}
			double widest = 0.0;
			for ( std::size_t k = start; k <= i; k++ )
			{
				sweep.rows.push_back( rowAt( k ) );
				const PendingRow &added = sweep.rows.back();
				widest = std::max( widest, added.radius );
				for ( const Section &section : sections )
				{
					for ( const ProfilePoint &p : section.points )
						into.Reach( added.position + ( added.right * ( p.x + settings.flOffset ) + added.up * p.y ) * added.radius );
				}
			}
			sweep.width = ( high - low ) * widest;
			// whole runs of the texture taken off, so its coordinates stay small
			const double scaleV = settings.flScale[1] ? settings.flScale[1] : 1.0;
			const double wraps = floor( ( sweep.rows.front().along / scaleV + settings.flShift[1] ) / TexelWrap ) * TexelWrap * scaleV;
			for ( PendingRow &added : sweep.rows )
				added.along -= wraps;
			into.sweeps.push_back( std::move( sweep ) );
			start = i;
			cell = here;
		}
	}

	/// Collects faces for a shape
	struct ShapeSink
	{
		struct ShapeFace
		{
			std::vector<FaceCorner> corners;
		};
		std::vector<DVector> positions;
		std::vector<ShapeFace> faces;

		std::uint32_t Material( const std::string & ) { return 0; }
		std::uint32_t Vertex( const DVector &position )
		{
			positions.push_back( position );
			return (std::uint32_t)positions.size() - 1;
		}
		void Face( const std::vector<FaceCorner> &corners, std::uint32_t, bool ) { faces.push_back( { corners } ); }
	};

	/// Faces as a surface. Their area
	double AddShape( const ShapeSink &sink, std::uint32_t material, bool collides, Cells &cells )
	{
		if ( sink.faces.empty() )
			return 0.0;
		struct Triangle
		{
			std::uint32_t corners[3];
			std::pair<double, double> texels[3];
		};
		std::vector<Triangle> triangles;
		// the first of the positions at each one's place: faces given the same place share it
		std::vector<std::uint32_t> first( sink.positions.size() );
		{
			std::map<std::tuple<double, double, double>, std::uint32_t> places;
			for ( std::uint32_t i = 0; i < first.size(); i++ )
				first[i] = places.emplace( std::make_tuple( sink.positions[i].x, sink.positions[i].y, sink.positions[i].z ), i ).first->second;
		}
		double total = 0.0;
		std::vector<std::uint32_t> cut;
		for ( const auto &face : sink.faces )
		{
			// cut into triangles as a mesh's faces are
			hammermesh::TriangulatePolygon(
				(std::uint32_t)face.corners.size(), [&]( std::uint32_t k ) { return &sink.positions[face.corners[k].first].x; }, cut );
			for ( std::size_t k = 0; k + 2 < cut.size(); k += 3 )
			{
				Triangle triangle;
				for ( int c = 0; c < 3; c++ )
				{
					triangle.corners[c] = first[face.corners[cut[k + c]].first];
					triangle.texels[c] = face.corners[cut[k + c]].second;
				}
				const DVector &a = sink.positions[triangle.corners[0]], &b = sink.positions[triangle.corners[1]], &c = sink.positions[triangle.corners[2]];
				// clockwise seen from the front
				const double size = ( c - a ).Cross( b - a ).Length();
				if ( size < 1e-9 )
					continue;
				total += size * 0.5;
				triangles.push_back( triangle );
			}
		}
		if ( triangles.empty() )
			return 0.0;
		double lowU = 1e300, lowV = 1e300;
		for ( const Triangle &triangle : triangles )
		{
			for ( const auto &texel : triangle.texels )
			{
				lowU = std::min( lowU, texel.first );
				lowV = std::min( lowV, texel.second );
			}
		}
		const double originU = floor( lowU / TexelWrap ) * TexelWrap, originV = floor( lowV / TexelWrap ) * TexelWrap;

		// each triangle in the cell its middle is in: a join's surface can run on across many
		std::stable_sort( triangles.begin(), triangles.end(), [&]( const Triangle &a, const Triangle &b ) {
			auto cell = [&]( const Triangle &t ) {
				return CellOf( ( sink.positions[t.corners[0]] + sink.positions[t.corners[1]] + sink.positions[t.corners[2]] ) * ( 1.0 / 3.0 ) );
			};
			return cell( a ) < cell( b );
		} );
		PendingCell *into = nullptr;
		GmxcSurface shape;
		shape.material = material;
		shape.collides = collides;
		// faces share a vertex where their texels are the same
		std::map<std::tuple<std::uint32_t, double, double>, std::uint16_t> shared;
		auto flush = [&] {
			if ( !shape.indices.empty() )
				into->surfaces.surfaces.push_back( shape );
			shape.vertices.clear();
			shape.indices.clear();
			shared.clear();
		};
		for ( const Triangle &triangle : triangles )
		{
			PendingCell *cell = &cells[CellOf( ( sink.positions[triangle.corners[0]] + sink.positions[triangle.corners[1]] + sink.positions[triangle.corners[2]] ) * ( 1.0 / 3.0 ) )];
			if ( cell != into || shape.vertices.size() + 3 > 65536 )
			{
				if ( into )
					flush();
				into = cell;
			}
			for ( int c = 0; c < 3; c++ )
			{
				const std::uint32_t corner = triangle.corners[c];
				GmxcSurface::Vertex vertex;
				vertex.position = sink.positions[corner];
				vertex.uv[0] = triangle.texels[c].first - originU;
				vertex.uv[1] = triangle.texels[c].second - originV;
				const auto key = std::make_tuple( corner, vertex.uv[0], vertex.uv[1] );
				const auto found = shared.find( key );
				if ( found != shared.end() )
				{
					shape.indices.push_back( found->second );
					continue;
				}
				shared.emplace( key, (std::uint16_t)shape.vertices.size() );
				shape.indices.push_back( (std::uint16_t)shape.vertices.size() );
				shape.vertices.push_back( vertex );
			}
			for ( std::uint32_t corner : triangle.corners )
				into->Reach( sink.positions[corner] );
		}
		flush();
		return total;
	}

	double MeshArea( const hammermesh::MeshData &mesh )
	{
		double area = 0.0;
		for ( std::uint32_t f = 0; f < mesh.FaceCount(); f++ )
		{
			const std::uint32_t first = mesh.FaceStart( f ), n = mesh.FaceSize( f );
			auto at = [&]( std::uint32_t c ) {
				const hammermesh::Double3 &p = mesh.positions[mesh.cornerVerts[first + c]];
				return DVector( p.x, p.y, p.z );
			};
			for ( std::uint32_t c = 1; c + 1 < n; c++ )
				area += ( at( c ) - at( 0 ) ).Cross( at( c + 1 ) - at( 0 ) ).Length() * 0.5;
		}
		return area;
	}

	void SortCurve( const hammermesh::Curve &curve, const FileCurve &file, bool bakeAll, const GmxcSweepHooks &hooks, Sorted &sorted )
	{
		const Resolved &resolved = file.resolved;
		const Settings &settings = file.settings;
		const bool collides = curve.collision != hammermesh::CollisionNone;
		if ( resolved.pieces.empty() && resolved.joins.empty() && resolved.fills.empty() )
			return;
		sorted.counts = true;
		// the game makes sweeps, their caps and joins' surfaces: a curve with fills is baked whole
		if ( bakeAll || curve.lighting == hammermesh::CurveLightingBaked || !resolved.fills.empty() )
		{
			hammermesh::MeshData mesh = Build( resolved, settings );
			sorted.area[curve.lighting == hammermesh::CurveLightingBaked ? 1 : 2] += MeshArea( mesh );
			sorted.baked.emplace_back( std::move( mesh ), collides );
			return;
		}

		const bool always = curve.lighting == hammermesh::CurveLightingFromGround;
		MeshSink baked( settings );
		// a piece's runs are swept without caps: its own ends get theirs after
		Settings uncapped = settings;
		uncapped.bFillCaps = false;
		for ( const JoinSurface &surface : resolved.joins )
		{
			const ResolvedSpline &spline = resolved.splines[surface.nSpline];
			if ( !always && !hooks.onGround( surface.ground ) )
			{
				const double before = MeshArea( baked.mesh );
				EmitJoin( surface, spline, settings, baked );
				sorted.area[2] += MeshArea( baked.mesh ) - before;
				continue;
			}
			ShapeSink sink;
			EmitJoin( surface, spline, settings, sink );
			sorted.area[0] += AddShape( sink, sorted.Material( surface.material.empty() ? spline.material : surface.material ), collides, sorted.cells );
		}
		for ( const SweptPiece &piece : resolved.pieces )
		{
			const ResolvedSpline &spline = resolved.splines[piece.nSpline];
			const std::vector<Section> &sections = piece.sections.empty() ? resolved.sections : piece.sections;
			const std::uint32_t profile = ProfileOf( sections, settings.flOffset, sorted );
			// the whole road's, though a sidewalk's stretches are pieces of their own
			const ProfilePoint under = UndersideMiddle( resolved.sections, settings.flOffset );
			const std::size_t rows = piece.rows.size();
			// a row lies on the ground when the middle of the sections' underside does there: its sides can stand
			// clear of ground that slopes across it
			std::vector<char> ground( rows, 1 );
			for ( std::size_t r = 0; !always && r < rows; r++ )
				ground[r] = hooks.onGround( RowPoint( piece.rows[r], piece.radii[r], under ) );
			// its own material, or a section's when they all have one
			std::uint32_t material = gmxmap::NoIndex;
			if ( !spline.material.empty() )
				material = sorted.Material( spline.material );
			for ( const Section &section : sections )
			{
				if ( material == gmxmap::NoIndex )
					material = sorted.Material( section.material.empty() ? spline.material : section.material );
			}
			const bool closes = spline.bCyclic && rows > 2;
			if ( closes )
			{
				// a cyclic one whole
				if ( std::find( ground.begin(), ground.end(), 0 ) == ground.end() )
				{
					AddSweep( piece, 0, rows - 1, true, sections, profile, material, settings, collides, sorted.cells );
					sorted.area[0] += SweptArea( piece, 0, rows - 1, sections );
				}
				else
				{
					for ( const Section &section : sections )
						EmitSweep( piece, section, spline, settings, baked );
					sorted.area[2] += SweptArea( piece, 0, rows - 1, sections );
				}
				continue;
			}
			// runs of spans between rows that both lie on the ground, and the runs between them
			for ( std::size_t first = 0; first + 1 < rows; )
			{
				const bool on = ground[first] && ground[first + 1];
				std::size_t last = first + 1;
				while ( last + 1 < rows && ( ground[last] && ground[last + 1] ) == on )
					last++;
				if ( on )
					AddSweep( piece, first, last, false, sections, profile, material, settings, collides, sorted.cells );
				else
				{
					SweptPiece part;
					part.nSpline = piece.nSpline;
					part.rows.assign( piece.rows.begin() + first, piece.rows.begin() + last + 1 );
					part.radii.assign( piece.radii.begin() + first, piece.radii.begin() + last + 1 );
					part.flAlongEnd = part.rows.back().flDistance;
					for ( const Section &section : sections )
						EmitSweep( part, section, spline, uncapped, baked );
				}
				sorted.area[on ? 0 : 2] += SweptArea( piece, first, last, sections );
				first = last;
			}
			// the caps at its own two ends, with the run each end is in
			for ( int end = 0; settings.bFillCaps && end < 2; end++ )
			{
				const bool on = end ? ground[rows - 2] && ground[rows - 1] : ground[0] && ground[1];
				for ( const Section &section : sections )
				{
					if ( !on )
					{
						EmitCap( piece, end != 0, section, spline, settings, baked );
						continue;
					}
					ShapeSink sink;
					EmitCap( piece, end != 0, section, spline, settings, sink );
					sorted.area[0] += AddShape( sink, sorted.Material( section.material.empty() ? spline.material : section.material ), collides, sorted.cells );
				}
			}
		}
		if ( baked.mesh.FaceCount() )
		{
			hammermesh::RebuildEdges( baked.mesh );
			sorted.baked.emplace_back( std::move( baked.mesh ), collides );
		}
	}

	std::int16_t Unit( double value )
	{
		return (std::int16_t)std::clamp( llround( value * 32767.0 ), -32767ll, 32767ll );
	}

	/// One in CheckEvery cells as the game makes it, against where the editor's vertices are: every one of either within
	/// MatchTolerance of one of the other. The cells' records are data's from first on
	void Check( const std::vector<PendingCell *> &cells, std::size_t first )
	{
		State &state = Sweeps();
		const gmxsweep::Data &data = state.data;
		struct Key
		{
			std::int64_t x, y, z;
			bool operator==( const Key &other ) const { return x == other.x && y == other.y && z == other.z; }
		};
		struct KeyHash
		{
			std::size_t operator()( const Key &key ) const
			{
				return (std::size_t)( (std::uint64_t)key.x * 0x9E3779B97F4A7C15ull ^ (std::uint64_t)key.y * 0xC2B2AE3D27D4EB4Full ^
									  (std::uint64_t)key.z * 0x165667B19E3779F9ull );
			}
		};
		auto keyOf = []( const DVector &p ) { return Key{ (std::int64_t)floor( p.x ), (std::int64_t)floor( p.y ), (std::int64_t)floor( p.z ) }; };
		using Grid = std::pmr::unordered_multimap<Key, DVector, KeyHash>;
		// how far a point is from the nearest of a grid's, 1e30 with none within a unit
		auto nearest = [&]( const Grid &grid, const DVector &p ) {
			double best = 1e30;
			const Key at = keyOf( p );
			for ( std::int64_t x = at.x - 1; x <= at.x + 1; x++ )
				for ( std::int64_t y = at.y - 1; y <= at.y + 1; y++ )
					for ( std::int64_t z = at.z - 1; z <= at.z + 1; z++ )
					{
						const auto range = grid.equal_range( Key{ x, y, z } );
						for ( auto it = range.first; it != range.second; ++it )
							best = std::min( best, ( it->second - p ).Length() );
					}
			return best;
		};
		std::vector<double> off( cells.size(), 0.0 );
		std::atomic<std::size_t> vertices{ 0 }, triangles{ 0 };
		curvegeometry::detail::ForEach( cells.size(), 1, [&]( std::size_t c ) {
			const PendingCell &cell = *cells[c];
			const gmxmap::SweepCell &record = data.cells[first + c];
			double &worst = off[c];
			thread_local gmxsweep::Cell built;
			gmxsweep::Build( data, (std::uint32_t)( first + c ), built );
			for ( const gmxsweep::Part &part : built.parts )
				triangles += part.indices.size() / 3;
			vertices += built.vertices.size();
			if ( g_bGMXFast || ( first + c ) % CheckEvery )
				return;
			// in a block its thread keeps
			thread_local std::vector<std::byte> block( 32u << 20 );
			std::pmr::monotonic_buffer_resource memory( block.data(), block.size() );
			const DVector corner( record.index[0] * gmxmap::SweepCellSize, record.index[1] * gmxmap::SweepCellSize, record.base );
			std::pmr::vector<DVector> points( &memory );
			for ( const PendingSweep &sweep : cell.sweeps )
			{
				const gmxmap::SweepProfile &profile = data.profiles[sweep.profile];
				for ( const PendingRow &row : sweep.rows )
				{
					for ( std::uint32_t s = profile.sectionFirst; s < profile.sectionFirst + profile.sectionCount; s++ )
					{
						for ( std::uint32_t p = data.sections[s].pointFirst; p < data.sections[s].pointFirst + data.sections[s].pointCount; p++ )
							points.push_back( row.position + ( row.right * data.points[p].x + row.up * data.points[p].y ) * row.radius );
					}
				}
			}
			Grid made( &memory ), expected( &memory );
			made.reserve( built.vertices.size() );
			expected.reserve( points.size() );
			for ( const gmxsweep::Vertex &vertex : built.vertices )
			{
				const DVector p = corner + DVector( vertex.position[0], vertex.position[1], vertex.position[2] );
				made.emplace( keyOf( p ), p );
			}
			for ( const DVector &p : points )
				expected.emplace( keyOf( p ), p );
			for ( const DVector &p : points )
				worst = std::max( worst, nearest( made, p ) );
			for ( const auto &entry : made )
				worst = std::max( worst, nearest( expected, entry.second ) );
		} );
		for ( std::size_t c = 0; c < cells.size(); c++ )
		{
			state.worst = std::max( state.worst, off[c] );
			if ( off[c] > MatchTolerance )
				Error( "gmxbsp: the sweeps of the cell at %d %d come out %g units from the curves' geometry\n", data.cells[first + c].index[0], data.cells[first + c].index[1], off[c] );
		}
		state.vertices += vertices;
		state.triangles += triangles;
	}

	/// The pending cells as the lumps' records, checked and let go some at a time
	void Write()
	{
		State &state = Sweeps();
		gmxsweep::Data &data = state.data;
		std::vector<PendingCell *> batch;
		auto check = [&] {
			Check( batch, data.cells.size() - batch.size() );
			for ( PendingCell *cell : batch )
				cell->sweeps = {};
			batch.clear();
		};
		for ( auto &[key, cell] : state.cells )
		{
			const DVector &mins = cell.mins, &maxs = cell.maxs;
			gmxmap::SweepCell record{};
			record.index[0] = key.second;
			record.index[1] = key.first;
			record.base = floor( mins.z );
			const DVector corner( key.second * gmxmap::SweepCellSize, key.first * gmxmap::SweepCellSize, record.base );
			for ( int axis = 0; axis < 3; axis++ )
			{
				record.boundsMin[axis] = (float)( mins[axis] - corner[axis] );
				record.boundsMax[axis] = (float)( maxs[axis] - corner[axis] );
			}
			record.sweepFirst = (std::uint32_t)data.sweeps.size();
			record.sweepCount = (std::uint32_t)cell.sweeps.size();
			for ( const PendingSweep &sweep : cell.sweeps )
			{
				gmxmap::Sweep out{};
				out.profile = sweep.profile;
				out.material = sweep.material;
				out.rowFirst = (std::uint32_t)data.rows.size();
				out.rowCount = (std::uint32_t)sweep.rows.size();
				out.flags = sweep.collides ? gmxmap::SweepCollides : 0;
				for ( int k = 0; k < 2; k++ )
				{
					out.scale[k] = sweep.scale[k];
					out.shift[k] = sweep.shift[k];
				}
				out.width = (float)sweep.width;
				data.sweeps.push_back( out );
				for ( const PendingRow &row : sweep.rows )
				{
					gmxmap::SweepRow r{};
					for ( int axis = 0; axis < 3; axis++ )
					{
						r.position[axis] = (float)( row.position[axis] - corner[axis] );
						r.right[axis] = Unit( row.right[axis] );
						r.up[axis] = Unit( row.up[axis] );
					}
					r.radius = (float)row.radius;
					r.along = (float)row.along;
					data.rows.push_back( r );
				}
			}
			data.cells.push_back( record );
			batch.push_back( &cell );
			if ( batch.size() >= 8192 )
				check();
		}
		check();
		if ( data.cells.empty() )
			return;
		Msg( "gmxbsp: %zu sweeps of %zu rows in %zu cells, %zu profiles: %zu vertices and %zu triangles in the game\n", data.sweeps.size(),
			data.rows.size(), data.cells.size(), data.profiles.size(), state.vertices, state.triangles );
		if ( !g_bGMXFast )
			Msg( "gmxbsp: the game's are within %.4f units of the curves'\n", state.worst );
	}

}

void GmxcAddSweepQuads( const std::vector<DVector> &corners, const std::vector<std::pair<double, double>> &texels, std::uint32_t material, bool collides )
{
	State &state = Sweeps();
	// what doesn't fit a panel goes as a surface: solid ones, ones too big or not square
	ShapeSink sink;
	GmxcPanel *set = nullptr;
	PendingCell *cell = nullptr;
	auto steps = []( double v ) { return floor( v / GmxcPanel::QuadStep + 0.5 ); };
	for ( std::size_t i = 0; i + 3 < corners.size(); i += 4 )
	{
		const DVector &leftTop = corners[i], &rightTop = corners[i + 1], &rightBottom = corners[i + 2], &leftBottom = corners[i + 3];
		DVector right = rightTop - leftTop, up = leftTop - leftBottom;
		const double wide = right.Length(), high = up.Length();
		bool fits = !collides && wide > 1e-6 && high > 1e-6;
		if ( fits )
		{
			right = right * ( 1.0 / wide );
			up = up * ( 1.0 / high );
			// a rectangle, its texels square with it
			fits = fabs( right.Dot( up ) ) < 1e-6 && ( rightBottom - ( leftBottom + ( rightTop - leftTop ) ) ).Length() < 1e-3 &&
				texels[i].second == texels[i + 1].second && texels[i + 2].second == texels[i + 3].second && texels[i].first == texels[i + 3].first &&
				texels[i + 1].first == texels[i + 2].first;
		}
		GmxcPanel::Quad quad{};
		if ( fits )
		{
			// on the plane of the set before, or a new set's
			const DVector front = right.Cross( up );
			if ( !set || set->material != material || ( set->right - right ).Length() > 1e-6 || ( set->up - up ).Length() > 1e-6 ||
				fabs( ( leftTop - set->origin ).Dot( front ) ) > 1e-3 )
			{
				cell = &state.cells[CellOf( leftTop )];
				cell->surfaces.panels.push_back( GmxcPanel{ leftTop, right, up, material, {} } );
				set = &cell->surfaces.panels.back();
			}
			const double left = steps( ( leftTop - set->origin ).Dot( right ) ), top = steps( ( leftTop - set->origin ).Dot( up ) );
			const double rightAt = steps( ( rightBottom - set->origin ).Dot( right ) ), bottom = steps( ( rightBottom - set->origin ).Dot( up ) );
			const double texel[4] = { texels[i].first * 16.0, texels[i].second * 16.0, texels[i + 2].first * 16.0, texels[i + 2].second * 16.0 };
			for ( double v : { left, top, rightAt, bottom } )
				fits = fits && fabs( v ) <= 32767.0;
			for ( double v : texel )
				fits = fits && v >= -0.5 && v <= 65535.5;
			if ( fits )
			{
				quad.left = (std::int16_t)left, quad.top = (std::int16_t)top, quad.right = (std::int16_t)rightAt, quad.bottom = (std::int16_t)bottom;
				quad.u0 = (std::uint16_t)std::clamp( floor( texel[0] + 0.5 ), 0.0, 65535.0 );
				quad.v0 = (std::uint16_t)std::clamp( floor( texel[1] + 0.5 ), 0.0, 65535.0 );
				quad.u1 = (std::uint16_t)std::clamp( floor( texel[2] + 0.5 ), 0.0, 65535.0 );
				quad.v1 = (std::uint16_t)std::clamp( floor( texel[3] + 0.5 ), 0.0, 65535.0 );
			}
		}
		if ( fits )
		{
			set->quads.push_back( quad );
			// where the game makes its corners
			const double across[4] = { (double)quad.left, (double)quad.right, (double)quad.right, (double)quad.left };
			const double along[4] = { (double)quad.top, (double)quad.top, (double)quad.bottom, (double)quad.bottom };
			for ( int k = 0; k < 4; k++ )
				cell->Reach( set->origin + set->right * ( across[k] * GmxcPanel::QuadStep ) + set->up * ( along[k] * GmxcPanel::QuadStep ) );
			continue;
		}
		std::vector<curvegeometry::FaceCorner> face;
		for ( std::size_t k = i; k < i + 4; k++ )
			face.push_back( { sink.Vertex( corners[k] ), texels[k] } );
		sink.Face( face, 0, false );
	}
	AddShape( sink, material, collides, state.cells );
}

void GmxcSortCurves( GmxcObjects &objects, bool bakeAll, const GmxcSweepHooks &hooks )
{
	State &state = Sweeps();
	const std::size_t AtOnce = 16384;
	for ( std::size_t first = 0; first < objects.curves.size(); first += AtOnce )
	{
		std::vector<Sorted> sorted( std::min( AtOnce, objects.curves.size() - first ) );
		curvegeometry::detail::ForEach( sorted.size(), 16, [&]( std::size_t n ) {
			hammermesh::Curve &curve = objects.curves[first + n];
			FileCurve &file = objects.file[first + n];
			if ( file.bResolved )
				SortCurve( curve, file, bakeAll, hooks, sorted[n] );
			else if ( !curve.baked.Empty() )
				sorted[n].baked.emplace_back( std::move( curve.baked ), curve.collision != hammermesh::CollisionNone );
			file.resolved = {};
			curve.baked = {};
		} );
		for ( Sorted &one : sorted )
			Merge( one, hooks );
	}
	const double total = std::max( state.area[0] + state.area[1] + state.area[2], 1e-9 );
	if ( state.curves )
		Msg( "gmxbsp: %d curves: %.1f%% of their surface made in the game, %.1f%% baked as set, %.1f%% baked off the ground\n", state.curves,
			100.0 * state.area[0] / total, 100.0 * state.area[1] / total, 100.0 * state.area[2] / total );
}

void GmxcReachSweepCell( int x, int y, const DVector &mins, const DVector &maxs )
{
	PendingCell &cell = Sweeps().cells[{ y, x }];
	cell.Reach( mins );
	cell.Reach( maxs );
}

gmxsweep::Data GmxcTakeSweeps( gmxrecipes::Writer &writer )
{
	Write();
	State &state = Sweeps();
	gmxsweep::Data data = std::move( state.data );
	std::map<std::pair<int, int>, GmxcCellSurfaces> surfaces;
	for ( auto &[key, cell] : state.cells )
	{
		if ( !cell.surfaces.surfaces.empty() || !cell.surfaces.panels.empty() )
			surfaces[key] = std::move( cell.surfaces );
	}
	state = State();
	GmxcWriteSurfaces( writer, surfaces, data );
	return data;
}
