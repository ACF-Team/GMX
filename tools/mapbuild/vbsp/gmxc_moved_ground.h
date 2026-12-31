#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

/// When a heightmap's points last moved, by blocks of them
class MovedGround
{
public:
	static constexpr std::uint32_t Rows = 32, Columns = 32;

	MovedGround( std::uint32_t pointsX, std::uint32_t pointsY ) : m_Across( pointsX / Columns + 1 ), m_PointsX( pointsX ), m_Last( ( pointsY / Rows + 2 ) * m_Across, 0 ) {}

	/// The last band has only the last row when there's one point more than whole bands. That row's square starts in the band before
	void Mark( std::size_t point, int pass ) { m_Last[point / m_PointsX / Rows * m_Across + point % m_PointsX / Columns] = pass; }

	/// Whether points of a band or the next one moved in a pass or later, in the squares from one column to another
	bool Since( std::size_t band, std::uint32_t first, std::uint32_t last, int pass ) const
	{
		for ( std::size_t b = first / Columns; first <= last && b <= ( last + 1 ) / Columns; b++ )
		{
			if ( std::max( m_Last[band * m_Across + b], m_Last[( band + 1 ) * m_Across + b] ) >= pass )
				return true;
		}
		return false;
	}

private:
	std::size_t m_Across, m_PointsX;
	std::vector<int> m_Last;
};
