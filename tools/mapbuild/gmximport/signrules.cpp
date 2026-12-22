// Sign import rules (rules.h)

#include "rules.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <tuple>
#include <unordered_map>

namespace signrules
{
	const char *const g_PlaceNames[PlaceCount] = { "At Node", "Where Value Changes", "At Junction", "At Approach", "Before Junction", "Across Road", "Across Approach" };
	const char *const g_SideNames[SideCount] = { "Right Side", "Left Side" };

	namespace
	{
		// how far onto a road its Where Value Changes sign stands
		const double AfterStartMetres = 20.0;
		// roads and nodes this close to a road are on it
		const double NearMetres = 3.0;
		// how far from a road's lanes a sign stands, and how far over or under one it isn't in its way
		const double ClearMetres = 0.4, OverMetres = 4.0;
		// a place that isn't clear moves along its road by steps
		const double LookStepMetres = 2.0;
		const int LookSteps = 8;
		// a node this near before a junction is for it, and a road between two junctions this near isn't a way to the second
		const double ApproachMetres = 45.0, BetweenMetres = 28.0;
		// past the widest road's edge at a junction, where its corners are
		const double CornerMetres = 2.0;
		// how near a road's ends and kerbs paint goes, how far behind a crosswalk one stops, and how high it's over the road, in units
		const double PaintEdgeMetres = 0.25, StopMetres = 1.2, PaintLift = 1.0;
		// the grid the roads' stretches are looked up in
		const double CellUnits = 1024.0;

		std::string Format( const char *pszFormat, ... )
		{
			char sz[512];
			va_list args;
			va_start( args, pszFormat );
			vsnprintf( sz, sizeof( sz ), pszFormat, args );
			va_end( args );
			return sz;
		}

		std::string Hash( const std::string &text )
		{
			uint64_t n = 1469598103934665603ull;
			for ( unsigned char c : text )
				n = ( n ^ c ) * 1099511628211ull;
			return Format( "%016llx", (unsigned long long)n );
		}

		// {tag} and {tag:number} filled in from the tags
		std::string Expand( const std::string &text, const Tags &tags )
		{
			std::string out;
			for ( size_t i = 0; i < text.size(); )
			{
				const size_t nClose = text[i] == '{' ? text.find( '}', i ) : std::string::npos;
				if ( nClose == std::string::npos )
				{
					out += text[i++];
					continue;
				}
				std::string name = text.substr( i + 1, nClose - i - 1 );
				const size_t nColon = name.rfind( ":number" );
				const bool bNumber = nColon != std::string::npos && nColon + 7 == name.size();
				if ( bNumber )
					name.resize( nColon );
				const std::string &value = roadrules::TagOf( tags, name.c_str() );
				if ( bNumber && roadrules::Number( value ) >= 0 )
					out += Format( "%g", roadrules::Number( value ) );
				else if ( !bNumber )
					out += value;
				i = nClose + 1;
			}
			return out;
		}

		// A road with where others meet it
		struct RoadLine
		{
			const Tags *pTags;
			std::string id;
			std::vector<DVector> points;
			// each point's distance along it
			std::vector<double> at;
			roadrules::Road road;
			double flHalf, flMiddle;
			// 1 along it, -1 against it, 0 both ways
			int nOneWay;
			// the distance along it and which junction
			std::vector<std::pair<double, int>> meets;
		};

		// A road at a junction
		struct Member
		{
			int nRoad;
			double s;
		};

		struct Junction
		{
			DVector at;
			std::vector<Member> members;
			// how many ways lead from it
			int nArms = 0;
		};

		uint64_t CellKey( int64_t x, int64_t y )
		{
			return ( (uint64_t)x << 32 ) ^ ( (uint64_t)y & 0xffffffffull );
		}

		using Made = Sign;

		void Fill( Made &made, const Rule &rule, const Tags &tags, bool bModel, double flRaise )
		{
			made.rule = rule.name;
			made.values = {
				{ "model", bModel ? rule.model : "" },
				{ "skin", std::to_string( rule.nSkin ) },
				{ "text", Expand( rule.text, tags ) },
				{ "fontmaterial", rule.fontMaterial },
				{ "textheight", Format( "%g", rule.flTextHeight ) },
				{ "textorigin", Format( "%g %g %g", rule.textOrigin[0], rule.textOrigin[1], rule.textOrigin[2] + flRaise ) },
				{ "twosided", rule.bTwoSided ? "1" : "0" },
				{ "thickness", Format( "%g", rule.flThickness ) },
				{ "panelmaterial", rule.panelMaterial },
				{ "panelwidth", Format( "%g", rule.flPanelWidth ) },
				{ "panelheight", Format( "%g", rule.flPanelHeight ) },
			};
		}

		class Maker
		{
		public:
			Maker( const std::vector<Rule> &rules, const std::vector<Road> &roads, const std::vector<Node> &nodes, const georef::Place &place )
				: m_Rules( rules ), m_Nodes( nodes ), m_Place( place )
			{
				m_flNear = georef::Units( m_Place, NearMetres );
				m_flWidest = 0.0;
				for ( const Road &road : roads )
				{
					if ( road.points.size() < 2 )
						continue;
					RoadLine line;
					line.pTags = road.pTags;
					line.id = Format( "w%lld", (long long)road.id );
					line.points = road.points;
					for ( size_t i = 0; i < road.points.size(); i++ )
						line.at.push_back( i ? line.at.back() + ( road.points[i] - road.points[i - 1] ).Length() : 0.0 );
					line.road = road.rule;
					line.flHalf = georef::Units( m_Place, road.rule.flWidth ) * 0.5;
					line.flMiddle = road.flMiddle;
					m_flWidest = std::max( m_flWidest, line.flHalf );
					line.nOneWay = !roadrules::IsOneWay( *road.pTags ) ? 0 : roadrules::TagOf( *road.pTags, "oneway" ) == "-1" ? -1 : 1;
					m_Roads.push_back( std::move( line ) );
				}
				// the same signs whatever order the roads were loaded in
				std::sort( m_Roads.begin(), m_Roads.end(), []( const RoadLine &a, const RoadLine &b ) { return a.id < b.id; } );
				for ( int r = 0; r < (int)m_Roads.size(); r++ )
				{
					const RoadLine &road = m_Roads[r];
					for ( int i = 0; i + 1 < (int)road.points.size(); i++ )
					{
						const DVector &a = road.points[i], &b = road.points[i + 1];
						const int64_t x0 = Cell( std::min( a.x, b.x ) ), x1 = Cell( std::max( a.x, b.x ) );
						const int64_t y0 = Cell( std::min( a.y, b.y ) ), y1 = Cell( std::max( a.y, b.y ) );
						for ( int64_t x = x0; x <= x1; x++ )
						{
							for ( int64_t y = y0; y <= y1; y++ )
								m_Cells[CellKey( x, y )].push_back( { r, i } );
						}
					}
				}
				FindJunctions();
			}

			Result Make()
			{
				Result result;
				std::vector<Made> &signs = result.signs;
				for ( const Rule &rule : m_Rules )
				{
					if ( rule.nPlace == PlaceAtNode )
						AtNodes( rule, signs );
					else if ( rule.nPlace == PlaceAtApproach || rule.nPlace == PlaceBeforeJunction )
						AtApproaches( rule, signs );
					else if ( rule.nPlace == PlaceAcross || rule.nPlace == PlaceAcrossApproach )
						Across( rule, result.markings );
					else if ( rule.nPlace == PlaceWhereValueChanges )
						WhereValuesChange( rule, signs );
					else
						AtJunctions( rule, signs );
				}
				return result;
			}

		private:
			// a stretch of a road between two of its points
			struct Segment
			{
				int nRoad, nPoint;
			};

			int64_t Cell( double v ) const
			{
				return (int64_t)std::floor( v / CellUnits );
			}

			// The nearest place on a segment to a point, level: how far, and the distance along the road
			double Nearest( const Segment &segment, const DVector &p, double &s, double &z ) const
			{
				const RoadLine &road = m_Roads[segment.nRoad];
				const DVector &a = road.points[segment.nPoint], &b = road.points[segment.nPoint + 1];
				const double dx = b.x - a.x, dy = b.y - a.y, flLength2 = dx * dx + dy * dy;
				const double t = flLength2 > 0 ? std::clamp( ( ( p.x - a.x ) * dx + ( p.y - a.y ) * dy ) / flLength2, 0.0, 1.0 ) : 0.0;
				s = road.at[segment.nPoint] + ( road.at[segment.nPoint + 1] - road.at[segment.nPoint] ) * t;
				z = a.z + ( b.z - a.z ) * t;
				return std::hypot( a.x + dx * t - p.x, a.y + dy * t - p.y );
			}

			// Every segment within reach of a point
			template <typename Fn>
			void Around( const DVector &p, double flReach, Fn fn ) const
			{
				for ( int64_t x = Cell( p.x - flReach ); x <= Cell( p.x + flReach ); x++ )
				{
					for ( int64_t y = Cell( p.y - flReach ); y <= Cell( p.y + flReach ); y++ )
					{
						const auto cell = m_Cells.find( CellKey( x, y ) );
						if ( cell == m_Cells.end() )
							continue;
						for ( const Segment &segment : cell->second )
							fn( segment );
					}
				}
			}

			// Two roads touching at a place go into the junction there, a new one when there's none near
			void Touch( const DVector &at, const Member &a, const Member &b )
			{
				const double flCluster = m_flNear * 2.0;
				const int64_t cx = (int64_t)std::floor( at.x / flCluster ), cy = (int64_t)std::floor( at.y / flCluster );
				int nJunction = -1;
				for ( int64_t x = cx - 1; x <= cx + 1 && nJunction < 0; x++ )
				{
					for ( int64_t y = cy - 1; y <= cy + 1 && nJunction < 0; y++ )
					{
						const auto cell = m_JunctionCells.find( CellKey( x, y ) );
						if ( cell == m_JunctionCells.end() )
							continue;
						for ( int n : cell->second )
						{
							if ( std::hypot( m_Junctions[n].at.x - at.x, m_Junctions[n].at.y - at.y ) <= flCluster )
								nJunction = n;
						}
					}
				}
				if ( nJunction < 0 )
				{
					nJunction = (int)m_Junctions.size();
					m_Junctions.push_back( Junction() );
					m_Junctions.back().at = at;
					m_JunctionCells[CellKey( cx, cy )].push_back( nJunction );
				}
				for ( const Member &member : { a, b } )
				{
					Junction &junction = m_Junctions[nJunction];
					bool bHas = false;
					for ( const Member &has : junction.members )
						bHas = bHas || has.nRoad == member.nRoad;
					if ( !bHas )
						junction.members.push_back( member );
				}
			}

			void FindJunctions()
			{
				// a road's end at another road
				for ( int r = 0; r < (int)m_Roads.size(); r++ )
				{
					const RoadLine &road = m_Roads[r];
					for ( int nEnd = 0; nEnd < 2; nEnd++ )
					{
						const DVector &end = nEnd ? road.points.back() : road.points.front();
						std::vector<std::pair<Segment, double>> found;
						Around( end, m_flNear, [&]( const Segment &segment ) {
							double s, z;
							if ( segment.nRoad != r && Nearest( segment, end, s, z ) <= m_flNear && fabs( z - end.z ) <= m_flNear * 2.0 )
								found.push_back( { segment, s } );
						} );
						for ( const auto &other : found )
							Touch( end, { r, nEnd ? road.at.back() : 0.0 }, { other.first.nRoad, other.second } );
					}
				}
				// two roads crossing
				for ( const auto &cell : m_Cells )
				{
					const std::vector<Segment> &segments = cell.second;
					for ( size_t i = 0; i < segments.size(); i++ )
					{
						for ( size_t k = i + 1; k < segments.size(); k++ )
						{
							if ( segments[i].nRoad == segments[k].nRoad )
								continue;
							const RoadLine &one = m_Roads[segments[i].nRoad], &other = m_Roads[segments[k].nRoad];
							const DVector &a = one.points[segments[i].nPoint], &b = one.points[segments[i].nPoint + 1];
							const DVector &c = other.points[segments[k].nPoint], &d = other.points[segments[k].nPoint + 1];
							const double flCross = ( b.x - a.x ) * ( d.y - c.y ) - ( b.y - a.y ) * ( d.x - c.x );
							if ( fabs( flCross ) < 1e-9 )
								continue;
							const double t = ( ( c.x - a.x ) * ( d.y - c.y ) - ( c.y - a.y ) * ( d.x - c.x ) ) / flCross;
							const double u = ( ( c.x - a.x ) * ( b.y - a.y ) - ( c.y - a.y ) * ( b.x - a.x ) ) / flCross;
							if ( t < 0 || t > 1 || u < 0 || u > 1 )
								continue;
							const DVector at = a + ( b - a ) * t;
							// one over the other is no junction
							if ( fabs( c.z + ( d.z - c.z ) * u - at.z ) > m_flNear * 2.0 )
								continue;
							Touch( at, { segments[i].nRoad, one.at[segments[i].nPoint] + ( one.at[segments[i].nPoint + 1] - one.at[segments[i].nPoint] ) * t },
								{ segments[k].nRoad, other.at[segments[k].nPoint] + ( other.at[segments[k].nPoint + 1] - other.at[segments[k].nPoint] ) * u } );
						}
					}
				}
				for ( int n = 0; n < (int)m_Junctions.size(); n++ )
				{
					Junction &junction = m_Junctions[n];
					for ( const Member &member : junction.members )
					{
						const RoadLine &road = m_Roads[member.nRoad];
						junction.nArms += member.s <= m_flNear || member.s >= road.at.back() - m_flNear ? 1 : 2;
						m_Roads[member.nRoad].meets.push_back( { member.s, n } );
					}
				}
			}

			// The road's way at a distance along it, level
			DVector Along( const RoadLine &road, double s, DVector &at ) const
			{
				s = std::clamp( s, 0.0, road.at.back() );
				size_t i = std::upper_bound( road.at.begin(), road.at.end(), s ) - road.at.begin();
				i = std::clamp<size_t>( i, 1, road.points.size() - 1 );
				const DVector &a = road.points[i - 1], &b = road.points[i];
				const double flSpan = road.at[i] - road.at[i - 1];
				at = a + ( b - a ) * ( flSpan > 0 ? ( s - road.at[i - 1] ) / flSpan : 0.0 );
				DVector way( b.x - a.x, b.y - a.y, 0 );
				const double flLength = way.Length();
				return flLength > 0 ? way * ( 1.0 / flLength ) : DVector( 1, 0, 0 );
			}

			// Beside the road at a distance along it, for traffic going nWay (1 along the curve, -1 against it), facing
			// that traffic
			void Beside( const RoadLine &road, double s, int nWay, const Rule &rule, Made &made ) const
			{
				DVector at;
				const DVector travel = Along( road, s, at ) * (double)nWay;
				const double flSide = rule.nSide == SideRight ? 1.0 : -1.0;
				const DVector right( travel.y, -travel.x, 0 );
				// which side of the curve that is
				const bool bCurveRight = nWay * flSide > 0;
				const int nSides = road.road.nSides;
				const bool bSidewalk = nSides == roadrules::SidesBoth || nSides == ( bCurveRight ? roadrules::SidesRight : roadrules::SidesLeft );
				made.origin = at + right * ( flSide * ( road.flHalf + georef::Units( m_Place, rule.flOffset ) ) );
				made.bSidewalk = bSidewalk;
				made.origin.z = at.z - road.flMiddle + ( bSidewalk ? roadrules::KerbHeight( m_Place ) : 0.0 );
				made.flYaw = atan2( -travel.y, -travel.x ) * 180.0 / georef::Pi;
			}

			// Whether a sign there stands clear of every road's lanes
			bool Clear( const DVector &p ) const
			{
				const double flMargin = georef::Units( m_Place, ClearMetres ), flOver = georef::Units( m_Place, OverMetres );
				bool bClear = true;
				Around( p, m_flWidest + flMargin, [&]( const Segment &segment ) {
					double s, z;
					bClear = bClear && ( Nearest( segment, p, s, z ) >= m_Roads[segment.nRoad].flHalf + flMargin || fabs( z - p.z ) > flOver );
				} );
				return bClear;
			}

			// Beside the road at the nearest place to s that's clear, looking the way nLook goes along it, or both ways for 0.
			// False with none
			bool BesideClear( const RoadLine &road, double s, int nWay, int nLook, const Rule &rule, Made &made ) const
			{
				const double flStep = georef::Units( m_Place, LookStepMetres );
				for ( int i = 0; i <= LookSteps; i++ )
				{
					for ( int nTo : { 1, -1 } )
					{
						const double at = s + nTo * i * flStep;
						if ( ( nLook && nTo != nLook ) || at < 0.0 || at > road.at.back() )
							continue;
						Beside( road, at, nWay, rule, made );
						if ( Clear( made.origin ) )
							return true;
					}
				}
				return false;
			}

			// The road a node is on and how far along it, -1 for none
			int RoadOf( const Node &node, double &s ) const
			{
				const DVector at( node.x, node.y, 0 );
				int nRoad = -1;
				double flNearest = m_flNear;
				Around( at, m_flNear, [&]( const Segment &segment ) {
					double flAlong, z;
					const double flAway = Nearest( segment, at, flAlong, z );
					if ( flAway <= flNearest )
						flNearest = flAway, nRoad = segment.nRoad, s = flAlong;
				} );
				return nRoad;
			}

			// Which way along its road the traffic goes that a node is for
			int WayOf( const Node &node, const RoadLine &road, double s ) const
			{
				std::string direction = roadrules::TagOf( node.tags, "direction" );
				if ( direction.empty() )
					direction = roadrules::TagOf( node.tags, "traffic_signals:direction" );
				if ( direction == "forward" || direction == "backward" )
					return direction == "forward" ? 1 : -1;
				if ( road.nOneWay )
					return road.nOneWay;
				// for the traffic coming to the nearest junction
				int nWay = 1;
				double flJunction = DBL_MAX;
				for ( const auto &meet : road.meets )
				{
					if ( m_Junctions[meet.second].nArms < 3 )
						continue;
					const double flAway = meet.first - s;
					if ( fabs( flAway ) < flJunction )
						flJunction = fabs( flAway ), nWay = flAway >= 0 ? 1 : -1;
				}
				return nWay;
			}

			// A way traffic comes to a junction
			struct Approach
			{
				int nRoad, nWay, nJunction;
				// where the junction is along the road
				double s;
				bool operator<( const Approach &other ) const { return std::tie( nJunction, nRoad, nWay ) < std::tie( other.nJunction, other.nRoad, other.nWay ); }
			};

			// How far the lanes a way go to each side of the road's middle, to the right of the curve
			void LanesOf( const RoadLine &road, int nWay, double &flFrom, double &flTo ) const
			{
				double flForward = -road.flHalf, flBackward = road.flHalf;
				if ( !road.nOneWay )
					roadrules::LanesPart( road.road, m_Place, flForward, flBackward );
				flFrom = nWay > 0 ? flForward : -road.flHalf;
				flTo = nWay > 0 ? road.flHalf : flBackward;
			}

			Tags TagsAt( const Node &node, const RoadLine &road, int nWay ) const
			{
				Tags tags = node.tags;
				for ( const auto &[key, value] : *road.pTags )
					tags.push_back( { "road:" + key, value } );
				double flFrom, flTo;
				LanesOf( road, nWay, flFrom, flTo );
				tags.push_back( { "approach:width", Format( "%.2f", ( flTo - flFrom ) / georef::Units( m_Place, 1.0 ) ) } );
				return tags;
			}

			// Every way to a junction that the matching nodes are for, once
			std::vector<std::pair<Approach, const Node *>> Approaches( const Rule &rule ) const
			{
				std::map<Approach, const Node *> found;
				auto add = [&]( const Approach &approach, const Node &node ) {
					const RoadLine &road = m_Roads[approach.nRoad];
					if ( road.nOneWay && road.nOneWay != approach.nWay )
						return;
					for ( const auto &meet : road.meets )
					{
						const double flBefore = ( approach.s - meet.first ) * approach.nWay;
						if ( meet.second != approach.nJunction && m_Junctions[meet.second].nArms >= 3 && flBefore > 0.0 && flBefore < georef::Units( m_Place, BetweenMetres ) )
							return;
					}
					if ( ( approach.nWay > 0 ? approach.s : road.at.back() - approach.s ) > m_flNear * 2.0 && roadrules::Matches( rule.conditions, TagsAt( node, road, approach.nWay ) ) )
						found.insert( { approach, &node } );
				};
				for ( const Node &node : m_Nodes )
				{
					double s;
					const int nRoad = node.tags.empty() ? -1 : RoadOf( node, s );
					if ( nRoad < 0 )
						continue;
					const RoadLine &road = m_Roads[nRoad];
					const int nWay = WayOf( node, road, s );
					int nAt = -1, nAhead = -1;
					double flAhead = georef::Units( m_Place, ApproachMetres ), sAhead = 0.0;
					for ( const auto &meet : road.meets )
					{
						if ( m_Junctions[meet.second].nArms < 3 )
							continue;
						const double flAway = ( meet.first - s ) * nWay;
						if ( fabs( flAway ) <= m_flNear )
							nAt = meet.second;
						if ( flAway > 0.0 && flAway < flAhead )
							flAhead = flAway, nAhead = meet.second, sAhead = meet.first;
					}
					if ( nAt >= 0 )
					{
						for ( const Member &member : m_Junctions[nAt].members )
						{
							for ( int nTo : { 1, -1 } )
								add( { member.nRoad, nTo, nAt, member.s }, node );
						}
					}
					else if ( nAhead >= 0 )
						add( { nRoad, nWay, nAhead, sAhead }, node );
				}
				return { found.begin(), found.end() };
			}

			// How far before the middle of a junction the roads across this one start
			double EdgeOf( const Approach &approach ) const
			{
				DVector at;
				const DVector way = Along( m_Roads[approach.nRoad], approach.s - approach.nWay * m_flNear, at );
				double flEdge = 0.0;
				for ( const Member &member : m_Junctions[approach.nJunction].members )
				{
					const DVector other = Along( m_Roads[member.nRoad], member.s, at );
					const double flAcross = fabs( way.x * other.y - way.y * other.x );
					if ( member.nRoad != approach.nRoad && flAcross > 0.35 )
						flEdge = std::max( flEdge, m_Roads[member.nRoad].flHalf / flAcross );
				}
				return flEdge + georef::Units( m_Place, CornerMetres );
			}

			void AtApproaches( const Rule &rule, std::vector<Made> &signs ) const
			{
				const double flStep = georef::Units( m_Place, LookStepMetres );
				for ( const auto &[approach, pNode] : Approaches( rule ) )
				{
					const RoadLine &road = m_Roads[approach.nRoad];
					DVector at;
					const DVector travel = Along( road, approach.s - approach.nWay * m_flNear, at ) * (double)approach.nWay, right( travel.y, -travel.x, 0 );
					Along( road, approach.s, at );
					const double flEdge = EdgeOf( approach );
					const double flBeside = ( rule.nSide == SideRight ? 1.0 : -1.0 ) * ( road.flHalf + georef::Units( m_Place, rule.flOffset ) );
					Made made;
					bool bFound = false;
					for ( double flPast = flEdge; !bFound && rule.nPlace == PlaceAtApproach && flPast < georef::Units( m_Place, ApproachMetres ); flPast += flStep )
					{
						made.origin = at + travel * flPast + right * flBeside;
						bFound = Clear( made.origin );
					}
					if ( bFound )
					{
						// as high as the road beside it
						double flNearest = georef::Units( m_Place, 4.0 );
						const DVector p = made.origin;
						made.origin.z = at.z - road.flMiddle;
						made.bSidewalk = false;
						Around( p, m_flWidest + flNearest, [&]( const Segment &segment ) {
							double s, z;
							const RoadLine &other = m_Roads[segment.nRoad];
							const double flAway = Nearest( segment, p, s, z ) - other.flHalf;
							if ( flAway >= flNearest || fabs( z - at.z ) > georef::Units( m_Place, OverMetres ) )
								return;
							flNearest = flAway;
							made.bSidewalk = other.road.nSides != roadrules::SidesNone;
							made.origin.z = z - other.flMiddle + ( made.bSidewalk ? roadrules::KerbHeight( m_Place ) : 0.0 );
						} );
						made.flYaw = atan2( -travel.y, -travel.x ) * 180.0 / georef::Pi;
					}
					else if ( !BesideClear( road, approach.s - approach.nWay * flEdge, approach.nWay, -approach.nWay, rule, made ) )
						continue;
					Rule turned = rule;
					const Member &first = m_Junctions[approach.nJunction].members[0];
					const DVector way = Along( m_Roads[first.nRoad], first.s, at );
					turned.nSkin += rule.bSkinByWay && fabs( way.x * travel.x + way.y * travel.y ) < 0.7 ? 1 : 0;
					Fill( made, turned, TagsAt( *pNode, road, approach.nWay ), true, 0.0 );
					signs.push_back( std::move( made ) );
				}
			}

			// Paint already on a road, from one distance along it to another
			struct Painted
			{
				double from, to;
				bool bLanesOnly;
			};

			void Across( const Rule &rule, std::vector<Marking> &markings )
			{
				const double flDepth = georef::Units( m_Place, rule.flDepth ), flStop = georef::Units( m_Place, StopMetres ), flReach = georef::Units( m_Place, 15.0 );
				const double flPaintEdge = georef::Units( m_Place, PaintEdgeMetres );
				auto paint = [&]( int nRoad, int nWay, double s ) {
					const RoadLine &road = m_Roads[nRoad];
					std::vector<Painted> &painted = m_Painted[nRoad];
					if ( rule.bLanesOnly )
					{
						// behind the crosswalk
						for ( const Painted &other : painted )
						{
							const double flBack = nWay > 0 ? other.from : other.to;
							if ( !other.bLanesOnly && ( s - flBack ) * nWay > -flStop && ( s - flBack ) * nWay < flReach )
								s = flBack - nWay * ( flStop + flDepth * 0.5 );
						}
					}
					if ( s < flDepth * 0.5 || s > road.at.back() - flDepth * 0.5 )
						return;
					for ( const Painted &other : painted )
					{
						if ( s - flDepth * 0.5 < other.to && s + flDepth * 0.5 > other.from && ( !rule.bLanesOnly || !other.bLanesOnly || road.nOneWay ) )
							return;
						if ( !rule.bLanesOnly && !other.bLanesOnly && rule.nPlace == PlaceAcrossApproach && fabs( ( other.from + other.to ) * 0.5 - s ) < flReach )
							return;
					}
					DVector at, before, after;
					Along( road, s - flDepth * 0.5, before );
					Along( road, s + flDepth * 0.5, after );
					const DVector way = Along( road, s, at ), right( way.y, -way.x, 0 );
					double flFrom = -road.flHalf, flTo = road.flHalf;
					if ( rule.bLanesOnly )
						LanesOf( road, nWay, flFrom, flTo );
					flFrom += flPaintEdge, flTo -= flPaintEdge;
					if ( flTo - flFrom < flPaintEdge * 4.0 )
						return;
					painted.push_back( { s - flDepth * 0.5, s + flDepth * 0.5, rule.bLanesOnly } );
					at.z = ( before.z + after.z ) * 0.5 - road.flMiddle + PaintLift;
					markings.push_back( { (int)( &rule - m_Rules.data() ), at + right * flFrom, at + right * flTo,
						atan2( after.z - before.z, std::hypot( after.x - before.x, after.y - before.y ) ) * 180.0 / georef::Pi } );
				};
				if ( rule.nPlace == PlaceAcrossApproach )
				{
					for ( const auto &[approach, pNode] : Approaches( rule ) )
						paint( approach.nRoad, approach.nWay, approach.s - approach.nWay * ( EdgeOf( approach ) + georef::Units( m_Place, rule.flOffset ) + flDepth * 0.5 ) );
					return;
				}
				for ( const Node &node : m_Nodes )
				{
					double s;
					const int nRoad = node.tags.empty() ? -1 : RoadOf( node, s );
					if ( nRoad < 0 )
						continue;
					const int nWay = WayOf( node, m_Roads[nRoad], s );
					if ( roadrules::Matches( rule.conditions, TagsAt( node, m_Roads[nRoad], nWay ) ) )
						paint( nRoad, nWay, s );
				}
			}

			void AtNodes( const Rule &rule, std::vector<Made> &signs ) const
			{
				for ( const Node &node : m_Nodes )
				{
					double s;
					const int nRoad = node.tags.empty() ? -1 : RoadOf( node, s );
					if ( nRoad < 0 )
						continue;
					const RoadLine &road = m_Roads[nRoad];
					const int nWay = WayOf( node, road, s );
					if ( !roadrules::Matches( rule.conditions, TagsAt( node, road, nWay ) ) )
						continue;
					Made made;
					if ( !BesideClear( road, s, nWay, 0, rule, made ) )
						continue;
					Fill( made, rule, node.tags, true, 0.0 );
					signs.push_back( std::move( made ) );
				}
			}

			void WhereValuesChange( const Rule &rule, std::vector<Made> &signs ) const
			{
				for ( int r = 0; r < (int)m_Roads.size(); r++ )
				{
					const RoadLine &road = m_Roads[r];
					const Tags &tags = road.pTags[0];
					if ( !roadrules::Matches( rule.conditions, tags ) )
						continue;
					for ( int nEnd = 0; nEnd < 2; nEnd++ )
					{
						// traffic comes on at its start going along it, at its end going against it
						const int nWay = nEnd ? -1 : 1;
						if ( road.nOneWay && road.nOneWay != nWay )
							continue;
						const double flEnd = nEnd ? road.at.back() : 0.0;
						bool bChanges = false;
						for ( const auto &meet : road.meets )
						{
							if ( fabs( meet.first - flEnd ) > m_flNear )
								continue;
							for ( const Member &member : m_Junctions[meet.second].members )
							{
								if ( member.nRoad == r )
									continue;
								const Tags &others = m_Roads[member.nRoad].pTags[0];
								for ( const roadrules::Condition &condition : rule.conditions )
									bChanges = bChanges || roadrules::TagOf( others, condition.tag.c_str() ) != roadrules::TagOf( tags, condition.tag.c_str() );
							}
						}
						if ( !bChanges )
							continue;
						const double flIn = std::min( georef::Units( m_Place, AfterStartMetres ), road.at.back() * 0.4 );
						Made made;
						if ( !BesideClear( road, nEnd ? road.at.back() - flIn : flIn, nWay, nWay, rule, made ) )
							continue;
						Fill( made, rule, tags, true, 0.0 );
						signs.push_back( std::move( made ) );
					}
				}
			}

			void AtJunctions( const Rule &rule, std::vector<Made> &signs ) const
			{
				for ( const Junction &junction : m_Junctions )
				{
					if ( junction.nArms < 3 )
						continue;
					// one sign for each text the roads here give, in the texts' order
					std::map<std::string, Member> texts;
					double flWidest = 0;
					for ( const Member &member : junction.members )
					{
						const RoadLine &road = m_Roads[member.nRoad];
						flWidest = std::max( flWidest, road.flHalf );
						const Tags &tags = road.pTags[0];
						if ( roadrules::Matches( rule.conditions, tags ) )
							texts.insert( { Expand( rule.text, tags ), member } );
					}
					if ( texts.empty() )
						continue;
					// at a corner before the junction, on the first of the roads that has room for it
					const double flBack = flWidest + georef::Units( m_Place, rule.flOffset );
					Made base;
					bool bFound = false;
					for ( auto text = texts.begin(); text != texts.end() && !bFound; ++text )
					{
						const Member &member = text->second;
						const RoadLine &corner = m_Roads[member.nRoad];
						// 1 for the arm that comes to it, -1 for the one that starts there
						for ( int nWay : { 1, -1 } )
						{
							const bool bArm = nWay > 0 ? member.s > m_flNear : member.s < corner.at.back() - m_flNear;
							if ( !bFound && bArm )
								bFound = BesideClear( corner, member.s - nWay * flBack, nWay, -nWay, rule, base );
						}
					}
					if ( !bFound )
						continue;
					int nSign = 0;
					for ( const auto &text : texts )
					{
						const RoadLine &road = m_Roads[text.second.nRoad];
						DVector at;
						const DVector way = Along( road, text.second.s, at );
						Made made;
						made.origin = base.origin;
						made.bSidewalk = base.bSidewalk;
						// read along its road
						made.flYaw = atan2( way.y, way.x ) * 180.0 / georef::Pi + 90.0;
						// the first has the model, the others' texts go over it
						Fill( made, rule, road.pTags[0], nSign == 0, nSign * rule.flPanelHeight );
						signs.push_back( std::move( made ) );
						nSign++;
					}
				}
			}

			const std::vector<Rule> &m_Rules;
			const std::vector<Node> &m_Nodes;
			georef::Place m_Place;
			// roads this close, level, touch
			double m_flNear;
			// the widest road's half
			double m_flWidest;
			std::vector<RoadLine> m_Roads;
			std::unordered_map<uint64_t, std::vector<Segment>> m_Cells;
			std::vector<Junction> m_Junctions;
			std::map<int, std::vector<Painted>> m_Painted;
			std::unordered_map<uint64_t, std::vector<int>> m_JunctionCells;
		};

	}


	void LoadKey( std::vector<Rule> &rules, const char *pszKey, const char *pszValue )
	{
		if ( !_stricmp( pszKey, "rule" ) )
		{
			rules.push_back( Rule() );
			rules.back().name = pszValue;
			return;
		}
		if ( rules.empty() )
			return;
		Rule &rule = rules.back();
		if ( !_stricmp( pszKey, "condition" ) )
		{
			const std::string text = pszValue;
			const size_t nFirst = text.find( '|' ), nSecond = nFirst == std::string::npos ? nFirst : text.find( '|', nFirst + 1 );
			if ( nSecond == std::string::npos )
				return;
			roadrules::Condition condition;
			condition.tag = text.substr( 0, nFirst );
			const std::string op = text.substr( nFirst + 1, nSecond - nFirst - 1 );
			for ( int i = 0; i < roadrules::OpCount; i++ )
			{
				if ( op == roadrules::g_OpNames[i] )
					condition.nOp = i;
			}
			condition.value = text.substr( nSecond + 1 );
			rule.conditions.push_back( std::move( condition ) );
		}
		else if ( !_stricmp( pszKey, "place" ) )
			rule.nPlace = roadrules::Choice( pszValue, g_PlaceNames, PlaceCount );
		else if ( !_stricmp( pszKey, "side" ) )
			rule.nSide = roadrules::Choice( pszValue, g_SideNames, SideCount );
		else if ( !_stricmp( pszKey, "offset" ) )
			rule.flOffset = atof( pszValue );
		else if ( !_stricmp( pszKey, "model" ) )
			rule.model = pszValue;
		else if ( !_stricmp( pszKey, "skin" ) )
			rule.nSkin = atoi( pszValue );
		else if ( !_stricmp( pszKey, "text" ) )
			rule.text = pszValue;
		else if ( !_stricmp( pszKey, "fontmaterial" ) )
			rule.fontMaterial = pszValue;
		else if ( !_stricmp( pszKey, "textheight" ) )
			rule.flTextHeight = atof( pszValue );
		else if ( !_stricmp( pszKey, "textorigin" ) )
			sscanf( pszValue, "%lf %lf %lf", &rule.textOrigin[0], &rule.textOrigin[1], &rule.textOrigin[2] );
		else if ( !_stricmp( pszKey, "twosided" ) )
			rule.bTwoSided = atoi( pszValue ) != 0;
		else if ( !_stricmp( pszKey, "thickness" ) )
			rule.flThickness = atof( pszValue );
		else if ( !_stricmp( pszKey, "panelmaterial" ) )
			rule.panelMaterial = pszValue;
		else if ( !_stricmp( pszKey, "panelwidth" ) )
			rule.flPanelWidth = atof( pszValue );
		else if ( !_stricmp( pszKey, "panelheight" ) )
			rule.flPanelHeight = atof( pszValue );
		else if ( !_stricmp( pszKey, "skinbyway" ) )
			rule.bSkinByWay = atoi( pszValue ) != 0;
		else if ( !_stricmp( pszKey, "material" ) )
			rule.material = pszValue;
		else if ( !_stricmp( pszKey, "depth" ) )
			rule.flDepth = atof( pszValue );
		else if ( !_stricmp( pszKey, "scale" ) )
			sscanf( pszValue, "%lf %lf", &rule.flScale[0], &rule.flScale[1] );
		else if ( !_stricmp( pszKey, "lanesonly" ) )
			rule.bLanesOnly = atoi( pszValue ) != 0;
	}


	Result Make( const std::vector<Rule> &rules, const std::vector<Road> &roads, const std::vector<Node> &nodes, const georef::Place &place )
	{
		return Maker( rules, roads, nodes, place ).Make();
	}
}
