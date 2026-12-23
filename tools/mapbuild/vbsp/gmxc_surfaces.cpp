#include "vbsp.h"
#include "gmxc_surfaces.h"
#include "gmxc_sweeps.h"
#include "hammer/curvegeometry.h"
#include "recipe/build.h"
#include "recipe/builtin.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <unordered_map>

namespace
{
	using namespace gmx::recipe;

	/// Points are on a grid of this many a unit
	constexpr double Fine = 16.0;
	/// Texels this near are the same
	constexpr double Texel = 1.5;
	/// Further than this from what it was made of, a square comes out wrong
	constexpr double MatchTolerance = 0.25;
	/// One in so many squares is made as the game does and looked at
	constexpr std::size_t CheckEvery = 16;

	/// The materials there are, once each, as shared rows
	class Materials
	{
	public:
		void Add( std::uint32_t material )
		{
			if ( rows_.emplace( material, (std::uint32_t)rows_.size() ).second )
				list_.Add( { (double)material } );
		}
		double Row( std::uint32_t material ) const { return rows_.at( material ); }
		const gmxlists::Rows &List() const { return list_; }

	private:
		std::map<std::uint32_t, std::uint32_t> rows_;
		gmxlists::Rows list_;
	};

	/// A square's surfaces sorted into fans that share a mapping, walls and what's left
	class Sorter
	{
	public:
		Sorter( const DVector &corner, const Materials &materials ) : corner_( corner ), materials_( materials ), rows( SurfaceListCount ) {}

		void Add( const GmxcSurface &surface )
		{
			bool fresh = true;
			auto begin = [&]( SurfaceKind kind, double mapping, double u, double v ) {
				rows[SurfacePieces].Add( { (double)kind, surface.collides ? 1.0 : 0.0, fresh ? 1.0 : 0.0, materials_.Row( surface.material ), mapping, u, v, 0.0 } );
				fresh = false;
				kind_ = kind;
			};
			kind_ = -1;
			double plane[6] = {}, across = 0.0, down = 0.0, u0 = 0.0, v0 = 0.0;
			const std::size_t count = surface.indices.size() / 3;
			auto vertex = [&]( std::size_t triangle, int k ) -> const GmxcSurface::Vertex & { return surface.vertices[surface.indices[triangle * 3 + k]]; };
			for ( std::size_t t = 0; t < count; )
			{
				const GmxcSurface::Vertex &a = vertex( t, 0 ), &b = vertex( t, 1 ), &c = vertex( t, 2 );
				const DVector n = ( c.position - a.position ).Cross( b.position - a.position );
				const double size = n.Length();
				std::uint32_t point[3];
				for ( int k = 0; k < 3; k++ )
					point[k] = Point( vertex( t, k ).position );
				if ( size < 1e-9 || point[0] == point[1] || point[1] == point[2] || point[2] == point[0] )
				{
					t++;
					continue;
				}

				// an upright rectangle or nearly: along its top from A to B, then down
				if ( t + 1 < count && fabs( n.z ) < 0.1 * size )
				{
					const std::uint16_t *i = &surface.indices[t * 3];
					int q[4] = { -1, -1, -1, -1 };
					double turned = 0.0;
					if ( i[0] == i[3] && i[1] == i[5] )
						q[0] = i[0], q[1] = i[2], q[2] = i[1], q[3] = i[4], turned = 1.0;
					else if ( i[0] == i[3] && i[2] == i[4] )
						q[0] = i[0], q[1] = i[1], q[2] = i[2], q[3] = i[5];
					if ( q[0] >= 0 && Wall( surface, q, turned, begin, across, down, u0, v0 ) )
					{
						t += 2;
						continue;
					}
				}

				if ( n.z > 0.7 * size )
				{
					auto fits = [&]( const GmxcSurface::Vertex &p ) {
						for ( int j = 0; j < 2; j++ )
						{
							if ( fabs( plane[j * 3] * ( p.position.x - corner_.x ) + plane[j * 3 + 1] * ( p.position.y - corner_.y ) + plane[j * 3 + 2] - p.uv[j] ) >= Texel )
								return false;
						}
						return true;
					};
					bool ok = kind_ == SurfaceFlat && fits( a ) && fits( b ) && fits( c );
					if ( !ok && Mapping( surface, t, plane ) )
					{
						begin( SurfaceFlat, MappingRow( plane[0], plane[1], plane[3], plane[4] ), plane[2], plane[5] );
						ok = true;
					}
					if ( ok )
					{
						// triangles that go on round the same corner
						std::size_t end = t + 1;
						const std::uint16_t *i = surface.indices.data();
						while ( end < count && i[end * 3] == i[t * 3] && i[end * 3 + 1] == i[( end - 1 ) * 3 + 2] && fits( vertex( end, 2 ) ) )
							end++;
						rows[SurfaceFans].Add( { (double)( end - t + 2 ) } );
						for ( std::uint32_t p : { point[0], point[1] } )
							rows[SurfaceCorners].Add( { (double)p } );
						for ( ; t < end; t++ )
							rows[SurfaceCorners].Add( { (double)Point( vertex( t, 2 ).position ) } );
						Count();
						continue;
					}
				}

				if ( kind_ != SurfaceOther )
					begin( SurfaceOther, MappingRow( 0, 0, 0, 0 ), 0.0, 0.0 );
				for ( int k = 0; k < 3; k++ )
				{
					rows[SurfaceLoose].Add( { (double)point[k], floor( vertex( t, k ).uv[0] + 0.5 ), floor( vertex( t, k ).uv[1] + 0.5 ) } );
					Count();
				}
				t++;
			}
		}

	private:
		struct Key
		{
			std::int64_t x, y, z;
			bool operator==( const Key &other ) const { return x == other.x && y == other.y && z == other.z; }
		};
		struct KeyHash
		{
			std::size_t operator()( const Key &k ) const { return (std::size_t)( k.x * 73856093 ^ k.y * 19349663 ^ k.z * 83492791 ); }
		};

		std::uint32_t Point( const DVector &position )
		{
			const DVector p = position - corner_;
			const Key key{ llround( p.x * Fine ), llround( p.y * Fine ), llround( p.z * Fine ) };
			const auto [at, fresh] = points_.emplace( key, (std::uint32_t)points_.size() );
			if ( fresh )
				rows[SurfacePoints].Add( { key.x / Fine, key.y / Fine, key.z / Fine } );
			return at->second;
		}

		double MappingRow( double ux, double uy, double vx, double vy )
		{
			const std::array<float, 4> key = { (float)ux, (float)uy, (float)vx, (float)vy };
			const auto [at, fresh] = mappings_.emplace( key, (std::uint32_t)mappings_.size() );
			if ( fresh )
				rows[SurfaceMappings].Add( { key[0], key[1], key[2], key[3] } );
			return at->second;
		}

		/// One more in the last piece
		void Count() { rows[SurfacePieces].values.back() += 1.0; }

		template <class Begin>
		bool Wall( const GmxcSurface &surface, const int ( &q )[4], double turned, Begin &begin, double &across, double &down, double &u0, double &v0 )
		{
			const GmxcSurface::Vertex &A = surface.vertices[q[0]], &B = surface.vertices[q[1]], &C = surface.vertices[q[2]], &D = surface.vertices[q[3]];
			auto over = []( const GmxcSurface::Vertex &p, const GmxcSurface::Vertex &r ) {
				return fabs( p.position.x - r.position.x ) < 0.05 && fabs( p.position.y - r.position.y ) < 0.05 && p.position.z > r.position.z;
			};
			const double length = std::hypot( B.position.x - A.position.x, B.position.y - A.position.y ), high = A.position.z - D.position.z;
			if ( !over( A, D ) || !over( B, C ) || high <= 0.5 )
				return false;
			auto fits = [&]( double su, double sv, double u, double v ) {
				auto near = []( double x, double y ) { return fabs( x - y ) < Texel; };
				return near( A.uv[0], u ) && near( D.uv[0], u ) && near( B.uv[0], u + length * su ) && near( C.uv[0], u + length * su ) && near( A.uv[1], v ) &&
					near( B.uv[1], v + ( B.position.z - A.position.z ) * sv ) && near( D.uv[1], v - high * sv ) && near( C.uv[1], v + ( C.position.z - A.position.z ) * sv );
			};
			if ( kind_ != SurfaceWall || !fits( across, down, u0, v0 ) )
			{
				// eighths of a texel a unit are what materials are set to
				const double sv = floor( ( A.uv[1] - D.uv[1] ) / high * 8.0 + 0.5 ) / 8.0;
				const double su = length > 8.0 ? floor( ( B.uv[0] - A.uv[0] ) / length * 8.0 + 0.5 ) / 8.0 : sv;
				if ( !fits( su, sv, A.uv[0], A.uv[1] ) )
					return false;
				across = su, down = sv;
				u0 = floor( A.uv[0] * 4.0 + 0.5 ) / 4.0, v0 = floor( A.uv[1] * 4.0 + 0.5 ) / 4.0;
				begin( SurfaceWall, MappingRow( su, 0.0, sv, 0.0 ), u0, v0 );
			}
			const double a = Point( A.position ), b = Point( B.position ), left = floor( high * Fine + 0.5 ) / Fine, right = floor( ( B.position.z - C.position.z ) * Fine + 0.5 ) / Fine;
			rows[SurfaceWalls].Add( { a, b, left, right - left, turned } );
			Count();
			return true;
		}

		/// The mapping of the widest of the next triangles that this one fits, in plane. False with none
		bool Mapping( const GmxcSurface &surface, std::size_t from, double ( &plane )[6] ) const
		{
			const std::size_t count = surface.indices.size() / 3;
			double best = 0.0, found[6] = {};
			for ( std::size_t t = from; t < std::min( count, from + 64 ); t++ )
			{
				const GmxcSurface::Vertex *v[3];
				double x[3], y[3];
				for ( int k = 0; k < 3; k++ )
				{
					v[k] = &surface.vertices[surface.indices[t * 3 + k]];
					x[k] = v[k]->position.x - corner_.x, y[k] = v[k]->position.y - corner_.y;
				}
				const double ax = x[1] - x[0], ay = y[1] - y[0], bx = x[2] - x[0], by = y[2] - y[0], det = ax * by - ay * bx;
				if ( fabs( det ) <= best * 1.5 || fabs( det ) < 1e-6 )
					continue;
				double g[6];
				bool even = true;
				for ( int j = 0; j < 2; j++ )
				{
					const double du = v[1]->uv[j] - v[0]->uv[j], dv = v[2]->uv[j] - v[0]->uv[j];
					g[j * 3] = ( du * by - dv * ay ) / det;
					g[j * 3 + 1] = ( dv * ax - du * bx ) / det;
					for ( int axis = 0; axis < 2; axis++ )
						even = even && fabs( g[j * 3 + axis] * 8.0 - floor( g[j * 3 + axis] * 8.0 + 0.5 ) ) < 0.02;
				}
				for ( int j = 0; j < 2; j++ )
				{
					// even ones as they were set
					for ( int axis = 0; even && axis < 2; axis++ )
						g[j * 3 + axis] = floor( g[j * 3 + axis] * 8.0 + 0.5 ) / 8.0;
					g[j * 3 + 2] = floor( ( v[0]->uv[j] - g[j * 3] * x[0] - g[j * 3 + 1] * y[0] ) * 4.0 + 0.5 ) / 4.0;
				}
				bool fits = true;
				for ( int k = 0; k < 3; k++ )
				{
					const GmxcSurface::Vertex &p = surface.vertices[surface.indices[from * 3 + k]];
					for ( int j = 0; j < 2; j++ )
						fits = fits && fabs( g[j * 3] * ( p.position.x - corner_.x ) + g[j * 3 + 1] * ( p.position.y - corner_.y ) + g[j * 3 + 2] - p.uv[j] ) < Texel;
				}
				if ( fits )
				{
					best = fabs( det );
					std::copy( std::begin( g ), std::end( g ), found );
				}
			}
			if ( best > 0.0 )
				std::copy( std::begin( found ), std::end( found ), plane );
			return best > 0.0;
		}

		DVector corner_;
		const Materials &materials_;
		int kind_ = -1;
		std::unordered_map<Key, std::uint32_t, KeyHash> points_;
		std::map<std::array<float, 4>, std::uint32_t> mappings_;

	public:
		std::vector<gmxlists::Rows> rows;
	};

	std::vector<gmxlists::Rows> PanelRows( const std::vector<GmxcPanel> &panels, const DVector &corner, const Materials &materials )
	{
		std::vector<gmxlists::Rows> rows( 2 );
		for ( const GmxcPanel &panel : panels )
		{
			const DVector p = panel.origin - corner;
			rows[PanelPlanes].Add( { p.x, p.y, p.z, panel.right.x, panel.right.y, panel.right.z, panel.up.x, panel.up.y, panel.up.z, materials.Row( panel.material ), (double)panel.quads.size() } );
			for ( const GmxcPanel::Quad &q : panel.quads )
				rows[PanelQuads].Add( { q.left * GmxcPanel::QuadStep, q.right * GmxcPanel::QuadStep, q.top * GmxcPanel::QuadStep, q.bottom * GmxcPanel::QuadStep, q.u0 / 16.0, q.v0 / 16.0, q.u1 / 16.0,
					q.v1 / 16.0 } );
		}
		return rows;
	}

	/// How far any of them is from the nearest of the others, 1e30 over a unit
	double Furthest( const std::vector<DVector> &from, const std::vector<DVector> &to )
	{
		struct KeyHash
		{
			std::size_t operator()( const std::array<std::int64_t, 3> &k ) const { return (std::size_t)( k[0] * 73856093 ^ k[1] * 19349663 ^ k[2] * 83492791 ); }
		};
		using Grid = std::unordered_multimap<std::array<std::int64_t, 3>, const DVector *, KeyHash>;
		auto keyOf = []( const DVector &p ) { return std::array<std::int64_t, 3>{ (std::int64_t)floor( p.x ), (std::int64_t)floor( p.y ), (std::int64_t)floor( p.z ) }; };
		double worst = 0.0;
		Grid grid;
		grid.reserve( to.size() );
		for ( const DVector &p : to )
			grid.emplace( keyOf( p ), &p );
		for ( const DVector &p : from )
		{
			double best = 1e30;
			const auto at = keyOf( p );
			for ( int near = 0; near < 27; near++ )
			{
				const auto range = grid.equal_range( { at[0] + near % 3 - 1, at[1] + near / 3 % 3 - 1, at[2] + near / 9 - 1 } );
				for ( auto it = range.first; it != range.second; ++it )
					best = std::min( best, ( *it->second - p ).Length() );
			}
			worst = std::max( worst, best );
		}
		return worst;
	}
}

void GmxcWriteSurfaces( gmxrecipes::Writer &writer, std::map<std::pair<int, int>, GmxcCellSurfaces> &cells, const gmxsweep::Data &sweeps )
{
	Materials surfaceMaterials, panelMaterials;
	std::uint32_t most = 0;
	for ( const auto &[key, cell] : cells )
	{
		for ( const GmxcSurface &surface : cell.surfaces )
			surfaceMaterials.Add( surface.material ), most = std::max( most, surface.material + 1 );
		for ( const GmxcPanel &panel : cell.panels )
			panelMaterials.Add( panel.material ), most = std::max( most, panel.material + 1 );
	}
	gmxrecipes::Recipe recipes[2] = { SurfaceRecipe(), PanelRecipe() };
	recipes[0].sharedRows = { surfaceMaterials.List() };
	recipes[1].sharedRows = { panelMaterials.List() };
	std::uint32_t numbers[2] = {};
	std::unique_ptr<gmx::recipe::Builder> builders[2];
	for ( int r = 0; r < 2; r++ )
	{
		if ( !recipes[r].sharedRows[0].count )
			continue;
		numbers[r] = writer.Add( recipes[r] );
		builders[r] = std::make_unique<gmx::recipe::Builder>( recipes[r], most );
	}

	struct Made
	{
		gmxmap::RecipeCell cell{};
		std::vector<std::uint8_t> packed;
		std::size_t full = 0;
	};
	std::vector<std::pair<const std::pair<int, int>, GmxcCellSurfaces> *> list;
	for ( auto &entry : cells )
		list.push_back( &entry );
	std::map<std::pair<int, int>, const gmxmap::SweepCell *> cellOf;
	for ( const gmxmap::SweepCell &cell : sweeps.cells )
		cellOf[{ cell.index[1], cell.index[0] }] = &cell;
	std::vector<double> off( list.size(), 0.0 );
	std::atomic<std::size_t> vertices{ 0 }, triangles{ 0 };
	// some thousands at a time: what they're made of is let go as they are
	for ( std::size_t first = 0; first < list.size(); first += 8192 )
	{
		std::vector<std::array<Made, 2>> made( std::min<std::size_t>( 8192, list.size() - first ) );
		curvegeometry::detail::ForEach( made.size(), 1, [&]( std::size_t n ) {
			auto &[key, cell] = *list[first + n];
			const gmxmap::SweepCell &in = *cellOf.at( key );
			const DVector corner( key.second * gmxmap::SweepCellSize, key.first * gmxmap::SweepCellSize, in.base );
			for ( int r = 0; r < 2; r++ )
			{
				if ( r ? cell.panels.empty() : cell.surfaces.empty() )
					continue;
				std::vector<gmxlists::Rows> rows;
				if ( r )
					rows = PanelRows( cell.panels, corner, panelMaterials );
				else
				{
					Sorter sorter( corner, surfaceMaterials );
					for ( const GmxcSurface &surface : cell.surfaces )
						sorter.Add( surface );
					rows = std::move( sorter.rows );
				}
				const std::vector<std::uint8_t> block = gmxlists::Pack( recipes[r].lists, rows );
				Made &out = made[n][r];
				out.cell.index[0] = key.second, out.cell.index[1] = key.first;
				out.cell.recipe = numbers[r];
				out.cell.base = in.base;
				std::copy( std::begin( in.boundsMin ), std::end( in.boundsMin ), out.cell.boundsMin );
				std::copy( std::begin( in.boundsMax ), std::end( in.boundsMax ), out.cell.boundsMax );
				out.full = block.size();
				out.packed = writer.Compress( block );
				if ( g_bGMXFast || ( first + n ) % CheckEvery )
					continue;

				// as the game makes it, against what it's made of
				gmxsweep::Cell built;
				std::string error;
				if ( !builders[r]->Build( block, 0, gmx::recipe::Detail::Near, built, error ) )
					Error( "gmxbsp: the %s recipe makes nothing of the square at %d %d: %s\n", recipes[r].name.c_str(), key.second, key.first, error.c_str() );
				std::vector<DVector> all, wanted, have;
				for ( const GmxcSurface &surface : cell.surfaces )
				{
					for ( std::size_t t = 0; r == 0 && t + 2 < surface.indices.size(); t += 3 )
					{
						const DVector p[3] = { surface.vertices[surface.indices[t]].position, surface.vertices[surface.indices[t + 1]].position, surface.vertices[surface.indices[t + 2]].position };
						all.insert( all.end(), std::begin( p ), std::end( p ) );
						// what's too thin for the grid doesn't have to be there
						if ( ( p[1] - p[0] ).Length() > 0.25 && ( p[2] - p[1] ).Length() > 0.25 && ( p[0] - p[2] ).Length() > 0.25 )
							wanted.insert( wanted.end(), std::begin( p ), std::end( p ) );
					}
				}
				for ( const GmxcPanel &panel : cell.panels )
				{
					for ( const GmxcPanel::Quad &q : panel.quads )
					{
						for ( std::int16_t across : { q.left, q.right } )
						{
							for ( std::int16_t along : { q.top, q.bottom } )
							{
								if ( r )
									wanted.push_back( panel.origin + panel.right * ( across * GmxcPanel::QuadStep ) + panel.up * ( along * GmxcPanel::QuadStep ) );
							}
						}
					}
				}
				for ( const gmxsweep::Vertex &vertex : built.vertices )
					have.push_back( corner + DVector( vertex.position[0], vertex.position[1], vertex.position[2] ) );
				off[first + n] = std::max( { off[first + n], Furthest( wanted, have ), Furthest( have, r ? wanted : all ) } );
				vertices += built.vertices.size();
				for ( const gmxsweep::Part &part : built.parts )
					triangles += part.indices.size() / 3;
			}
			cell = {};
		} );
		for ( std::array<Made, 2> &both : made )
		{
			for ( Made &one : both )
			{
				if ( !one.packed.empty() )
					writer.AddCell( one.cell, one.packed, one.full );
			}
		}
	}
	double worst = 0.0;
	for ( std::size_t n = 0; n < list.size(); n++ )
	{
		worst = std::max( worst, off[n] );
		if ( off[n] > MatchTolerance )
			Error( "gmxbsp: the surfaces at %d %d come out %g units from what they're made of\n", list[n]->first.second, list[n]->first.first, off[n] );
	}
	if ( !list.empty() && !g_bGMXFast )
		Msg( "gmxbsp: surfaces and signs in %zu squares, one in %zu of them looked at: %zu vertices and %zu triangles in the game, within %.4f units\n", list.size(), CheckEvery,
			(std::size_t)vertices, (std::size_t)triangles, worst );
}
