#pragma once

#include "hammer/ihammerextension.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// GMX's generated world in Hammer's views: gmx_map's ground and sea, the gmx_grounds, and the gmx_layer entities' meshes
// and props, made by the generators gmxbsp runs, a tile at a time around the 3D views' cameras. Hammer's picks land on it

namespace gmx::hammer
{
	class TerrainGrid;

	class WorldPreview
	{
	public:
		WorldPreview();
		~WorldPreview();

		void Init(IHammerHost* host);
		void Shutdown();

		void OnDocumentOpened(IHammerDocument* doc);
		void OnDocumentClosed(IHammerDocument* doc);
		void OnDocumentSaved(IHammerDocument* doc);
		void OnEntityAdded(IHammerEntity* entity);
		void OnEntityRemoved(IHammerEntity* entity);
		void OnEntityChanged(IHammerEntity* entity);
		void OnFrame();

		/// The map's files changed on disk (a heightmap or blend map): what's made from them is made again
		void Reload(IHammerDocument* doc);
		/// A heightmap ground's samples as the Terrain tool has them, instead of its files, by its entity's ID. It changed
		/// between min and max, nullptr for the files'
		void SetGround(IHammerDocument* doc, int entity, std::shared_ptr<const TerrainGrid> grid, double minX, double minY, double maxX,
			double maxY);
		/// A file the layers read as a tool has it, instead of what's on disk, until Reload. It changed between min and max
		void SetFile(IHammerDocument* doc, const std::filesystem::path& path, std::vector<std::uint8_t> bytes, double minX, double minY,
			double maxX, double maxY);

		void Render3D(IHammerRender* render);
		void Render2D(IHammerRender* render);
		bool PickRay(IHammerDocument* doc, const HammerVector& start, const HammerVector& end, double& fraction, HammerVector& normal);

		/// What the map's world is, or why it can't be shown, for a panel
		std::string Describe(IHammerDocument* doc);

		/// The height of the highest ground at x and y that's no higher than below, as gmxbsp compiles it, and its entity's
		/// ID. False where the map has none
		bool GroundAt(IHammerDocument* doc, double x, double y, double& height, double below = 1e300, int* entity = nullptr);

		/// The entity ID of the ground a layer placed at a point is on, as gmxbsp picks it. 0 for none
		int GroundOfLayer(IHammerDocument* doc, double x, double y, double z);

		bool IsVisible() const { return visible_; }
		void SetVisible(bool visible);

	private:
		struct Document;
		class Workers;

		Document& DocumentOf(IHammerDocument* doc);
		void Refresh(Document& document);
		/// What's made between min and max is made again, all of it when min is past max
		void Changed(Document& document, double minX, double minY, double maxX, double maxY);

		IHammerHost* host_ = nullptr;
		std::unique_ptr<Workers> workers_;
		std::map<IHammerDocument*, std::unique_ptr<Document>> documents_;
		/// In texels, -1 for a material the game doesn't have
		std::unordered_map<std::string, std::pair<int, int>> materialSizes_;
		bool visible_ = true;
	};
}
