//========= Copyright Valve Corporation, All rights reserved. ============//
//
// A gmx_sign's panel and text as quads, for the editor's views and the compilers. In the sign's own space: x the way
// it faces, y to its left, z up, from the foot of its post
//
//=============================================================================//

#ifndef SIGNGEOMETRY_H
#define SIGNGEOMETRY_H
#pragma once

#include <cstdlib>
#include <string>
#include <vector>

namespace signgeometry
{
	// A font material: the characters from nFirst on in a grid, left to right then down, each at the left of its
	// cell. Its VMT has the grid as "%fontgrid" "columns rows", the first character as "%fontfirst" and each one's
	// width as a share of the cell in "%fontwidths"
	struct Font
	{
		int nColumns = 16, nRows = 6, nFirst = 32;
		// a character without one is as wide as the cell
		std::vector<float> widths;
		// a cell's width over its height, from the texture's size
		double flCellAspect = 1.0;
	};

	struct Settings
	{
		// 0 fits the text
		double flPanelWidth = 0.0;
		double flPanelHeight = 16.0;
		// the panel's middle over the foot
		double flPanelZ = 96.0;
		// how far in front of the foot its face is
		double flPanelOffset = 2.0;
		double flTextHeight = 8.0;
		// the text's middle over the panel's
		double flTextZ = 0.0;
		bool bTwoSided = true;
		std::string text;
	};

	struct Vertex
	{
		double position[3];
		// across and down the material, 0 to 1
		double uv[2];
	};

	// Clockwise seen from its front
	struct Quad
	{
		Vertex corners[4];
		// in the font material, else the panel's
		bool bFont;
	};

	inline Font ParseFont( const char *pszGrid, const char *pszFirst, const char *pszWidths, int nTextureWidth, int nTextureHeight )
	{
		Font font;
		if ( pszGrid && *pszGrid )
		{
			char *pEnd = nullptr;
			const long nColumns = strtol( pszGrid, &pEnd, 10 ), nRows = strtol( pEnd, nullptr, 10 );
			if ( nColumns > 0 && nRows > 0 )
				font.nColumns = (int)nColumns, font.nRows = (int)nRows;
		}
		if ( pszFirst && *pszFirst )
			font.nFirst = atoi( pszFirst );
		for ( const char *p = pszWidths; p && *p; )
		{
			char *pEnd = nullptr;
			const double flWidth = strtod( p, &pEnd );
			if ( pEnd == p )
				break;
			font.widths.push_back( (float)flWidth );
			p = pEnd;
		}
		if ( nTextureWidth > 0 && nTextureHeight > 0 )
			font.flCellAspect = ( (double)nTextureWidth / font.nColumns ) / ( (double)nTextureHeight / font.nRows );
		return font;
	}

	// How wide the text is at a height
	inline double TextWidth( const std::string &text, const Font &font, double flHeight )
	{
		double flWidth = 0.0;
		for ( unsigned char c : text )
		{
			const int nGlyph = (int)c - font.nFirst;
			if ( nGlyph < 0 || nGlyph >= font.nColumns * font.nRows )
				continue;
			flWidth += ( nGlyph < (int)font.widths.size() ? font.widths[nGlyph] : 1.0 ) * font.flCellAspect * flHeight;
		}
		return flWidth;
	}

	// The panel's width: its own, or the text's with half the text's height to each side
	inline double PanelWidth( const Settings &settings, const Font &font )
	{
		return settings.flPanelWidth > 0.0 ? settings.flPanelWidth : TextWidth( settings.text, font, settings.flTextHeight ) + settings.flTextHeight;
	}

	inline std::vector<Quad> Build( const Settings &settings, const Font &font )
	{
		std::vector<Quad> quads;
		const double flWidth = PanelWidth( settings, font ), flHeight = settings.flPanelHeight;
		if ( flWidth <= 0.0 || flHeight <= 0.0 )
			return quads;
		// the back is a thin panel's other face, the text just clear of each
		const double flThick = 0.25, flClear = 0.1;
		const double flText = TextWidth( settings.text, font, settings.flTextHeight );
		for ( int nSide = 0; nSide < ( settings.bTwoSided ? 2 : 1 ); nSide++ )
		{
			// a reader's left to right is -y to y on the front, the other way on the back
			const double flWay = nSide ? -1.0 : 1.0;
			const double x = nSide ? settings.flPanelOffset - flThick : settings.flPanelOffset;
			auto quad = [&]( double flLeft, double flRight, double flTop, double flBottom, double flOut, double u0, double v0, double u1, double v1, bool bFont ) {
				Quad q;
				q.bFont = bFont;
				const double across[4] = { flLeft, flRight, flRight, flLeft }, up[4] = { flTop, flTop, flBottom, flBottom };
				const double us[4] = { u0, u1, u1, u0 }, vs[4] = { v0, v0, v1, v1 };
				for ( int i = 0; i < 4; i++ )
				{
					q.corners[i].position[0] = x + flOut * flWay;
					q.corners[i].position[1] = across[i] * flWay;
					q.corners[i].position[2] = settings.flPanelZ + up[i];
					q.corners[i].uv[0] = us[i];
					q.corners[i].uv[1] = vs[i];
				}
				quads.push_back( q );
			};
			quad( -flWidth * 0.5, flWidth * 0.5, flHeight * 0.5, -flHeight * 0.5, 0.0, 0.0, 0.0, 1.0, 1.0, false );
			double flAt = -flText * 0.5;
			for ( unsigned char c : settings.text )
			{
				const int nGlyph = (int)c - font.nFirst;
				if ( nGlyph < 0 || nGlyph >= font.nColumns * font.nRows )
					continue;
				const double flShare = nGlyph < (int)font.widths.size() ? font.widths[nGlyph] : 1.0;
				const double flAdvance = flShare * font.flCellAspect * settings.flTextHeight;
				const int nColumn = nGlyph % font.nColumns, nRow = nGlyph / font.nColumns;
				if ( c != ' ' && flAdvance > 0.0 )
					quad( flAt, flAt + flAdvance, settings.flTextZ + settings.flTextHeight * 0.5, settings.flTextZ - settings.flTextHeight * 0.5, flClear, (double)nColumn / font.nColumns,
						(double)nRow / font.nRows, ( nColumn + flShare ) / font.nColumns, ( nRow + 1.0 ) / font.nRows, true );
				flAt += flAdvance;
			}
		}
		return quads;
	}
}

#endif // SIGNGEOMETRY_H
