#pragma once

#include "editor/sculpt.h"

#include <array>
#include <cstddef>
#include <string>

namespace gmx::editor
{
	/// The brushes and what they're set to
	struct SculptSettings
	{
		SculptSettings();

		BrushKind kind = BrushKind::Draw;
		/// The one M goes back to
		BrushKind before = BrushKind::Draw;
		std::array<Brush, BrushKinds> brushes;
		/// In a view's pixels, or in the map's units
		bool inUnits = false;
		double pixels = 50.0;
		double units = 64.0;
		std::array<bool, 3> mirror{};
		/// Subdivide's
		int cuts = 1;

		Brush& Now() { return brushes[static_cast<std::size_t>(kind)]; }
		const Brush& Now() const { return brushes[static_cast<std::size_t>(kind)]; }
		double Radius() const { return inUnits ? units : pixels; }
		void SetRadius(double radius);
		static constexpr double MostPixels = 500.0;
		static constexpr double MostUnits = 16384.0;

		std::string Text() const;
		void Read(const std::string& text);
	};

	struct BrushInfo
	{
		BrushKind kind;
		/// Its tool's command
		const char* id;
		const char* name;
		const char* icon;
		const char* keys;
	};
	const std::array<BrushInfo, BrushKinds>& BrushInfos();
	const BrushInfo& InfoOf(BrushKind kind);
}
