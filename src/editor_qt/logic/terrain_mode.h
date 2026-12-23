#pragma once

#include "editor/terrain_brush.h"
#include "editor_qt/logic/operation.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/// Sculpt Mode for heightmaps: making them, their brushes and their layers
namespace gmx::editor
{
	/// What the brushes are set to
	struct GroundBrushes
	{
		static constexpr double LeastRadius = 1.0;
		static constexpr double MostRadius = 1048576.0;

		/// In the world, or in a view's pixels
		bool inUnits = true;
		double radius = 512.0;
		double pixels = 50.0;
		static constexpr double MostPixels = 500.0;
		// a pen's
		bool radiusPressure = false;
		bool strengthPressure = true;
		/// By GroundTool
		std::array<double, 7> strengths{0.5, 0.5, 0.5, 1.0, 0.5, 1.0, 1.0};
		Falloff falloff = Falloff::Smooth;
		/// Of the heightmap's materials
		int slot = 0;
		/// Its layer the brushes paint on, -1 for the highest that can be
		int layer = -1;
		/// Sculpt Mode starts with the last one
		std::string tool = "tool.ground_raise";

		std::string Text() const;
		void Read(const std::string& text);
	};

	/// Of a toolbar tool. None for one that isn't a brush for heightmaps
	std::optional<GroundTool> GroundToolOf(const std::string& tool);

	/// Whether the active object is one
	bool HasGround(const Editor& editor);
	/// The one in Sculpt Mode, as it's shown. Null for none
	ObjectPtr SculptedGround(const Editor& editor);
	/// Where it's under the mouse, in its own space
	std::optional<math::Vector3d> GroundAt(const Editor& editor, const Object& ground, const Pointer& at);

	/// A brush going over a heightmap
	class GroundStrokeOperation final : public Operation
	{
	public:
		/// With a pen's pressure on the brush's size and strength
		GroundStrokeOperation(Id ground, const GroundBrush& brush, int layer, bool sizes = false, bool strengths = false)
			: ground_(ground), brush_(brush), layer_(layer), sizes_(sizes), strengths_(strengths)
		{
		}

		std::string Name() const override;
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

		bool Wraps() const override { return false; }

	private:
		void Add(const math::Vector3d& place, double pressure);

		const Id ground_;
		/// Its radius is in the world
		GroundBrush brush_;
		const int layer_;
		/// A ramp's two ends, or all the places it went
		std::vector<math::Vector3d> path_;
		std::vector<double> pressures_;
		const bool sizes_;
		const bool strengths_;
		/// The heightmap it started from, the brush as it was, and how much of the path is painted
		HeightmapPtr from_;
		GroundBrush painted_;
		std::size_t done_ = 0;
		std::unique_ptr<GroundStroke> stroke_;
	};

	class AddGroundOperation final : public Operation
	{
	public:
		explicit AddGroundOperation(std::vector<std::string> materials) : materials_(std::move(materials)) {}
		/// With heights from a picture
		AddGroundOperation(std::vector<std::string> materials, std::string source, HeightPicture picture);

		std::string Name() const override { return "Add Heightmap"; }
		void Do(Stage& stage, bool last) override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		const std::vector<std::string> materials_;
		const std::string source_;
		const HeightPicture picture_;
		const Id id_ = Id::New();
		double sizeX_ = 32768.0;
		double sizeY_ = 32768.0;
		double spacing_ = 32.0;
		double low_ = 0.0;
		double high_ = 4096.0;
	};

	/// As the header and the Tool tab have them
	Property GroundRadius(Editor& editor);
	Property GroundStrength(Editor& editor);

	/// The highest first, as they're listed
	struct GroundLayerLine
	{
		int layer = 0;
		std::string icon;
		std::string name;
		double strength = 1.0;
		bool shown = true;
	};
	std::vector<GroundLayerLine> LayersOf(const Object& ground);
	/// The one the settings are of: the picked one, or the highest
	int PickedLayer(const Editor& editor, const Object& ground);
	/// Changes to the active heightmap's layers, each an edit of its own
	void ChangeLayer(Editor& editor, std::string_view name, bool again, int layer, const std::function<void(gmx::editor::Settings&)>& fn);
	void AddLayer(Editor& editor, LayerKind kind);
	void RemoveLayer(Editor& editor, int layer);
	/// By how many places, down for less than 0
	void MoveLayer(Editor& editor, int layer, int up);
	void ResizeActiveGround(Editor& editor, bool again, double sizeX, double sizeY, double spacing);
	/// The heightmap's materials
	void AddGroundMaterial(Editor& editor, const std::string& material);

	/// The active one's layers and size
	PropertyPanels GroundPanels(Editor& editor);

	/// Its commands, brushes and panels
	void AddTerrainMode(Editor& editor);
}
