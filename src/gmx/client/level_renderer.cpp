#include "gmx/client/level_renderer.h"

#include "gmx/client/air.h"
#include "gmx/client/detail_objects.h"
#include "gmx/client/draw_host.h"
#include "gmx/client/frame_profile.h"
#include "gmx/client/game_files.h"
#include "gmx/client/lamp_heads.h"
#include "gmx/client/lamp_shadows.h"
#include "gmx/client/lamps.h"
#include "gmx/client/level_renderer_sites.h"
#include "gmx/client/light_above.h"
#include "gmx/client/live_meshes.h"
#include "gmx/math/transform.h"
#include "gmx/client/mesh_desc.h"
#include "gmx/client/render_space.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/sky_cubemap_sites.h"
#include "gmx/client/sun_shadows.h"
#include "gmx/client/plants.h"
#include "gmx/client/rivers.h"
#include "gmx/client/static_props.h"
#include "gmx/client/water.h"
#include "gmx/client/world_overlays.h"
#include "gmx/client/world_overlays_sites.h"
#include "gmx/level/level.h"
#include "gmx/level/level_trace.h"
#include "gmx/log.h"
#include "gmx/platform/device_memory.h"
#include "gmx/platform/process.h"
#include "gmx/level/glow_walls.h"
#include "gmx/world/glow.h"
#include "gmx/world/ground_look.h"
#include "gmx/world/prop.h"
#include "gmx/world/model_lighting.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <execution>
#include <format>
#include <cfloat>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <d3d9.h>

namespace gmx::client
{
	namespace
	{
		/// The engine's depth only material (WriteZ_DX9), which writes no colour
		constexpr const char* WriteZMaterial = "engine/writez";
		/// What gmxbsp gives a map to draw plain colours with, white all over
		constexpr const char* FlatMaterial = "gmx/lod_flat";
		/// RT_SIZE_NO_CHANGE and MATERIAL_RT_DEPTH_NONE
		constexpr int RenderTargetSizeAsGiven = 0;
		constexpr int RenderTargetNoDepth = 2;
		/// The light passes' depth range: about 16 of the depth buffer's 24 bit steps nearer at the far end
		constexpr float LightPassDepth = 1.0f - 1.0f / (1 << 20);
		/// The same as a share of the distance, for GMX's shader API
		constexpr float LightPassNearer = 1.0f / (1 << 18);
		using mesh_desc::DrawSlot;
		using mesh_desc::LockMeshSlot;
		using mesh_desc::UnlockMeshSlot;
		/// MATERIAL_PROPERTY_NEEDS_BUMPED_LIGHTMAPS
		constexpr int NeedsBumpedLightmaps = 3;
		/// MATERIAL_SYSTEM_LIGHTMAP_PAGE_WHITE and _WHITE_BUMP, the pages the engine draws an unlit map with
		constexpr int WhitePage = -1;
		constexpr int WhiteBumpPage = -2;

		/// The interfaces' slots and CTexture's count (level_renderer_sites.h) for this build, taken once on install
		struct Layout
		{
			int findMaterialSlot = 0;
			int getRenderContextSlot = 0;
			int createTextureFromBitsSlot = 0;
			int createRenderTargetSlot = 0;
			int getHdrTypeSlot = 0;
			int beginRenderSlot = 0;
			int endRenderSlot = 0;
			int bindSlot = 0;
			int bindLightmapPageSlot = 0;
			int clearBuffersSlot = 0;
			int matrixModeSlot = 0;
			int pushMatrixSlot = 0;
			int popMatrixSlot = 0;
			int loadMatrixSlot = 0;
			int getMatrixSlot = 0;
			int translateSlot = 0;
			int createStaticMeshSlot = 0;
			int destroyStaticMeshSlot = 0;
			int bindLightmapTextureSlot = 0;
			int pushCustomClipPlaneSlot = 0;
			int popCustomClipPlaneSlot = 0;
			int enableClippingSlot = 0;
			int overrideAlphaWriteSlot = 0;
			int overrideColorWriteSlot = 0;
			int depthRangeSlot = 0;
			int getViewportSlot = 0;
			int setFlashlightModeSlot = 0;
			int setFlashlightStateExSlot = 0;
			int setScissorRectSlot = 0;
			int mappingWidthSlot = 0;
			int mappingHeightSlot = 0;
			int materialAddRefSlot = 0;
			int materialReleaseSlot = 0;
			int isTranslucentSlot = 0;
			int isAlphaTestedSlot = 0;
			int vertexFormatSlot = 0;
			int getPropertyFlagSlot = 0;
			int findVarSlot = 0;
			int varFloatSlot = 0;
			int findTextureSlot = 0;
			int textureAddRefSlot = 0;
			int textureIsErrorSlot = 0;
			int textureReleaseSlot = 0;
			int textureDeleteIfUnreferencedSlot = 0;
			std::ptrdiff_t textureCountOffset = 0;
		};
		Layout layout;

		/// Fills layout, or says what this build has no number for
		std::expected<void, std::string> TakeLayout()
		{
			std::string error;
			auto take = [&](auto& field, const auto& value) {
				if (auto got = value.Get())
					field = *got;
				else if (error.empty())
					error = got.error();
			};
			take(layout.findMaterialSlot, sites::FindMaterialSlot);
			take(layout.getRenderContextSlot, sites::GetRenderContextSlot);
			take(layout.createTextureFromBitsSlot, sites::CreateTextureFromBitsSlot);
			take(layout.createRenderTargetSlot, sites::CreateRenderTargetSlot);
			take(layout.getHdrTypeSlot, sites::GetHdrTypeSlot);
			take(layout.beginRenderSlot, sites::BeginRenderSlot);
			take(layout.endRenderSlot, sites::EndRenderSlot);
			take(layout.bindSlot, sites::BindSlot);
			take(layout.bindLightmapPageSlot, sites::BindLightmapPageSlot);
			take(layout.clearBuffersSlot, sites::ClearBuffersSlot);
			take(layout.matrixModeSlot, sites::MatrixModeSlot);
			take(layout.pushMatrixSlot, sites::PushMatrixSlot);
			take(layout.popMatrixSlot, sites::PopMatrixSlot);
			take(layout.loadMatrixSlot, sites::LoadMatrixSlot);
			take(layout.getMatrixSlot, sites::GetMatrixSlot);
			take(layout.translateSlot, sites::TranslateSlot);
			take(layout.createStaticMeshSlot, sites::CreateStaticMeshSlot);
			take(layout.destroyStaticMeshSlot, sites::DestroyStaticMeshSlot);
			take(layout.bindLightmapTextureSlot, sites::BindLightmapTextureSlot);
			take(layout.pushCustomClipPlaneSlot, sites::PushCustomClipPlaneSlot);
			take(layout.popCustomClipPlaneSlot, sites::PopCustomClipPlaneSlot);
			take(layout.enableClippingSlot, sites::EnableClippingSlot);
			take(layout.overrideAlphaWriteSlot, sites::OverrideAlphaWriteSlot);
			take(layout.overrideColorWriteSlot, sites::OverrideColorWriteSlot);
			take(layout.depthRangeSlot, sites::DepthRangeSlot);
			take(layout.getViewportSlot, sites::GetViewportSlot);
			take(layout.setFlashlightModeSlot, sites::SetFlashlightModeSlot);
			take(layout.setFlashlightStateExSlot, sites::SetFlashlightStateExSlot);
			take(layout.setScissorRectSlot, sites::SetScissorRectSlot);
			take(layout.mappingWidthSlot, sites::MappingWidthSlot);
			take(layout.mappingHeightSlot, sites::MappingHeightSlot);
			take(layout.materialAddRefSlot, sites::MaterialAddRefSlot);
			take(layout.materialReleaseSlot, sites::MaterialReleaseSlot);
			take(layout.isTranslucentSlot, sites::IsTranslucentSlot);
			take(layout.isAlphaTestedSlot, sites::IsAlphaTestedSlot);
			take(layout.vertexFormatSlot, sites::VertexFormatSlot);
			take(layout.getPropertyFlagSlot, sites::GetPropertyFlagSlot);
			take(layout.findVarSlot, sites::FindVarSlot);
			take(layout.varFloatSlot, sites::VarFloatSlot);
			take(layout.findTextureSlot, sites::FindTextureSlot);
			take(layout.textureAddRefSlot, sites::TextureAddRefSlot);
			take(layout.textureIsErrorSlot, sites::TextureIsErrorSlot);
			take(layout.textureReleaseSlot, sites::TextureReleaseSlot);
			take(layout.textureDeleteIfUnreferencedSlot, sites::TextureDeleteIfUnreferencedSlot);
			take(layout.textureCountOffset, sites::TextureCountOffset);
			if (!error.empty())
				return std::unexpected(error);
			return {};
		}

		constexpr int MaterialModel = 10;
		constexpr int MaterialProjection = 1;
		/// Only without GMX's shader API, which keeps far depth as fine as near. The view depth the main view's is split at:
		/// GMX's world past it is drawn first, with the near plane there, then the depth buffer is cleared and what's nearer
		/// drawn as the engine projects it. Its 24 bits are then about 0.3 units apart at the split with a near plane of 3,
		/// and 0.6 units 200,000 units away.
		/// What's past it then goes in the depth buffer again as the engine projects it, depth only, so the engine's own
		/// entities out there are hidden behind it
		constexpr double DepthSplit = 4096.0;

		/// Rows, for column vectors
		struct ViewMatrix
		{
			float m[4][4];

			bool operator==(const ViewMatrix&) const = default;
		};
		/// VERTEX_FORMAT_COMPRESSED, which WorldStaticMeshCreate clears
		constexpr std::uint64_t CompressedVertices = 0x400;
		constexpr std::uint64_t VertexPosition = 0x1;
		constexpr std::uint64_t VertexNormal = 0x2;
		/// VERTEX_TANGENT_S and VERTEX_TANGENT_T
		constexpr std::uint64_t VertexTangents = 0x30;
		/// DRAWWORLDLISTS_DRAW_REFLECTION
		constexpr unsigned long ReflectionPass = 0x100;
		/// DRAWWORLDLISTS_DRAW_STRICTLYABOVEWATER and _STRICTLYUNDERWATER
		constexpr unsigned long AboveWater = 0x1;
		constexpr unsigned long UnderWater = 0x2;
		/// DRAWWORLDLISTS_DRAW_REFRACTION
		constexpr unsigned long RefractionPass = 0x80;
		// ImageFormat
		constexpr int Rgba8888 = 0;
		constexpr int Bgra8888 = 12;
		constexpr int Dxt1 = 13;
		constexpr int Rgba16161616F = 24;
		constexpr int Rgba16161616 = 25;
		// TEXTUREFLAGS: clamped, no mips or LOD, and sRGB for LDR as the engine's own pages
		constexpr int TextureFlags = 0x4 | 0x8 | 0x100 | 0x200;
		constexpr int SrgbFlag = 0x40;
		/// TEXTUREFLAGS_SINGLECOPY: without it CTexture::AllocateShaderAPITextures gives a texture made from bits 6 copies
		/// (materialsystem.dll 0x18003baac in 2026.12.03)
		constexpr int SingleCopyFlag = 0x40000;
		/// Lightmap pages' size, or a lightmap's when it's bigger
		constexpr int PageSize = 4096;

		template <class Fn>
		Fn Virtual(void* object, int slot)
		{
			return reinterpret_cast<Fn>((*static_cast<void***>(object))[slot]);
		}

		template <class T>
		T Get(const std::byte* base, std::ptrdiff_t offset)
		{
			T value;
			std::memcpy(&value, base + offset, sizeof(T));
			return value;
		}

		/// BeginRender and EndRender around what's done with it
		class RenderContext
		{
		public:
			explicit RenderContext(void* materials)
				: context_(Virtual<void* (*)(void*)>(materials, layout.getRenderContextSlot)(materials))
			{
				if (context_)
					Virtual<void (*)(void*)>(context_, layout.beginRenderSlot)(context_);
			}
			~RenderContext()
			{
				if (context_)
					Virtual<void (*)(void*)>(context_, layout.endRenderSlot)(context_);
			}
			RenderContext(const RenderContext&) = delete;
			RenderContext& operator=(const RenderContext&) = delete;

			void* operator*() const { return context_; }
			explicit operator bool() const { return context_ != nullptr; }

		private:
			void* context_;
		};

		struct Vertex
		{
			math::Vector3f position;
			math::Vector3f normal;
			math::Vector3f tangentS;
			math::Vector3f tangentT;
			/// In texels: divided by the material's mapping size when drawn
			float base[2] = {};
			float lightmap[2] = {};
			/// A bumped lightmap's: one of its four maps' width on its page, as the engine's third texture coordinate
			float lightmapOffset = 0.0f;
			std::uint32_t color = 0xffffffff;
			/// The engine's vertex specular: a four-way blend material's weights
			std::uint32_t specular = 0;
		};

		/// A material that glows. Held for as long as what's drawn with it
		struct GlowLook
		{
			void* material = nullptr;
			world::Glow keys;
			world::GlowMask mask;
			/// The material system's texture, and the device's for it
			void* texture = nullptr;
			IDirect3DTexture9* device = nullptr;
			/// Nothing shows through it: its vertices' alpha is a number for their wall
			bool numbered = false;
			/// It has to be bound for them to run
			bool proxies = false;
			/// In Graphics::farGlows
			int farGlow = 0;
		};
		using GlowLooks = std::vector<std::unique_ptr<GlowLook>>;

		/// No page: drawn with the engine's white page
		constexpr int NoPage = -1;
		constexpr std::uint32_t NoNode = 0xFFFFFFFFu;

		/// Linear light, as luxels hold it: r, g and b times 2^exponent, over 255
		struct Page
		{
			int width = 0;
			int height = 0;
			std::vector<math::Vector3f> texels;
		};

		/// One of the map's meshes in a Drawn: MESHES, or LOD_MESHES for a lod one, from the Drawn's corner, and where its
		/// light is on the Drawn's page
		struct DrawnPiece
		{
			std::uint32_t mesh = 0;
			bool lod = false;
			bool lit = false;
			math::Vector3f offset;
			int lightX = 0;
			int lightY = 0;
			int mapWidth = 0;
		};

		/// The map's meshes of a material and page merged, made into a static mesh when it's first drawn and let go again
		/// once it hasn't been for a while
		struct Drawn
		{
			void* mesh = nullptr;
			void* material = nullptr;
			int page = NoPage;
			bool translucent = false;
			math::Vector3d corner;
			/// In the world
			partition::Bounds bounds;
			/// With a LOD tree: the node it's drawn for, as its own simplified meshes (lod) or its tiles' (a level 1 node's)
			std::uint32_t node = NoNode;
			bool lod = false;
			std::uint32_t triangles = 0;
			std::uint32_t vertices = 0;
			std::vector<DrawnPiece> pieces;
			/// Its material's vertices have tangents
			bool tangents = false;
			/// Null for none
			const GlowLook* glow = nullptr;
			/// Its mesh couldn't be made
			mutable bool failed = false;
			/// Prepared, waiting in Graphics::prepared
			mutable bool preparing = false;
			/// The frames it was last drawn and last asked for
			mutable std::uint64_t used = 0;
			mutable std::uint64_t wanted = 0;
		};

		/// A Drawn's vertices and indices, ready to be made into its mesh
		struct PreparedDrawn
		{
			std::uint32_t index = 0;
			std::vector<Vertex> vertices;
			std::vector<std::uint16_t> indices;
		};

		/// A material the sweeps are drawn with, held while the map's graphics are
		struct SweepMaterial
		{
			void* material = nullptr;
			/// Its vertices have tangents
			bool tangents = false;
			/// Drawn from the shader API's world meshes: a mesh in the material's format to draw in their place, null to
			/// make meshes of the material system's
			void* carrier = nullptr;
			float width = 1.0f;
			float height = 1.0f;
			bool alphaTested = false;
			/// Null for none
			const GlowLook* glow = nullptr;
			/// Nothing shows through it, whatever its vertices' alpha is
			bool opaque = false;
			/// FlatMaterial
			bool flat = false;
			/// What follows a path is made of it
			bool street = false;
		};

		/// Sweeps in one world mesh of the shader API's: a cell's, or a far node's
		struct WorldPart
		{
			/// MATERIALS
			std::uint32_t material = 0;
			std::uint32_t first = 0;
			std::uint32_t count = 0;
			/// Of the mesh's pieces
			std::uint32_t firstPiece = 0;
			std::uint32_t pieces = 0;
		};
		struct WorldCell
		{
			GmxWorldMesh mesh{};
			math::Vector3d corner;
			/// In the world
			partition::Bounds bounds;
			/// In the order of their triangles, the alpha tested last
			std::vector<WorldPart> parts;
			/// Indices before the first alpha tested one
			std::uint32_t solid = 0;
			std::uint32_t triangles = 0;
			std::uint32_t vertices = 0;
		};

		/// The walls of a cell's or a far node's that light the ground, as the pieces of a mesh of the shader API's
		struct GlowWalls
		{
			GmxWorldMesh mesh{};
			LightAbove::Walls walls;
		};

		/// A sweep cell's triangles as drawn: a Drawn for each material and lightmap page they have, lit by the ground under
		/// them. Made when the cell is first near the eye and let go again once it hasn't been for a while
		struct SweepDraws
		{
			std::vector<Drawn> drawn;
			std::vector<WorldCell> cells;
			std::vector<GlowWalls> glowWalls;
			std::uint32_t vertices = 0;
			bool made = false;
			/// Prepared, waiting in Graphics::preparedSweeps
			bool preparing = false;
			/// The frames it was last drawn and last asked for
			std::uint64_t used = 0;
			/// The frame a view that's seen last drew it
			std::uint64_t viewed = 0;
			std::uint64_t wanted = 0;
		};

		/// A square of sweep cells drawn as one: at level 0 a block of cells, at level L 2^L blocks a side. Far off it's drawn
		/// as strips, coarser the higher it is, and a block is drawn in full near the eye. Graphics::sweeps has its strips'
		/// SweepDraws at its own place, a block's cells in full as far again past the nodes, and those with recipes' plain ones
		/// as far again past them
		struct SweepFarNode
		{
			int level = 0;
			/// In the world, with room for how far its strips are lifted
			partition::Bounds bounds;
			math::Vector3d corner;
			std::array<std::int32_t, 4> children{-1, -1, -1, -1};
			/// SWEEP_CELLS
			std::vector<std::uint32_t> cells;
			/// Its square for recipes (gmxmap::RecipeCell), 0 for none
			std::uint32_t recipeLevel = 0;
			std::int32_t recipeX = 0, recipeY = 0;
			/// Nothing coarser is drawn past it
			bool last = false;
		};

		/// A sweep cell's or far node's vertices and indices, ready to be made into its meshes
		struct PreparedSweeps
		{
			struct Batch
			{
				/// MATERIALS
				std::uint32_t material = 0;
				int page = NoPage;
				std::vector<Vertex> vertices;
				std::vector<std::uint16_t> indices;
				/// In the world
				partition::Bounds bounds;
			};
			std::uint32_t index = 0;
			math::Vector3d corner;
			std::vector<Batch> batches;
			std::vector<WorldCell> cells;
			std::vector<GlowWalls> glowWalls;
		};

		/// Prepares what's asked for by index on threads of its own, in the order asked, a few ahead of the main thread at most
		template <class Prepared>
		class Worker
		{
		public:
			explicit Worker(std::function<Prepared(std::uint32_t)> prepare, std::size_t threads = 1)
				: prepare_(std::move(prepare)), ahead_(Ahead * threads)
			{
				for (std::size_t t = 0; t < threads; ++t)
					threads_.emplace_back([this](std::stop_token stop) { Run(stop); });
			}
			Worker(const Worker&) = delete;
			Worker& operator=(const Worker&) = delete;

			/// What's wanted now, the first most. Those not started yet are dropped for them
			void Want(const std::vector<std::uint32_t>& order)
			{
				{
					std::scoped_lock lock(mutex_);
					queue_.assign(order.rbegin(), order.rend());
					std::erase_if(queue_, [&](std::uint32_t index) { return std::ranges::find(current_, index) != current_.end(); });
				}
				wake_.notify_all();
			}

			/// What's been prepared since the last take
			std::vector<Prepared> Take()
			{
				std::vector<Prepared> taken;
				{
					std::scoped_lock lock(mutex_);
					taken.swap(done_);
				}
				wake_.notify_all();
				return taken;
			}

			/// Stops it. What it had prepared
			std::vector<Prepared> Stop()
			{
				threads_.clear();
				return std::move(done_);
			}

		private:
			void Run(std::stop_token stop)
			{
				std::unique_lock lock(mutex_);
				while (!stop.stop_requested())
				{
					if (queue_.empty() || done_.size() >= ahead_)
					{
						wake_.wait(lock, stop, [&] { return !queue_.empty() && done_.size() < ahead_; });
						continue;
					}
					auto index = queue_.back();
					queue_.pop_back();
					current_.push_back(index);
					lock.unlock();
					auto prepared = prepare_(index);
					lock.lock();
					std::erase(current_, index);
					done_.push_back(std::move(prepared));
				}
			}

			static constexpr std::size_t Ahead = 4;
			std::function<Prepared(std::uint32_t)> prepare_;
			std::size_t ahead_;
			std::mutex mutex_;
			std::condition_variable_any wake_;
			/// Reversed: the next at the back
			std::vector<std::uint32_t> queue_;
			std::vector<Prepared> done_;
			std::vector<std::uint32_t> current_;
			std::vector<std::jthread> threads_;
		};

		/// A LOD node's draws (level::Level::lodNodes): its own, and a level 1 node's tiles', and its bounds in the world with
		/// its children's
		struct LodDraw
		{
			std::vector<std::uint32_t> own;
			std::vector<std::uint32_t> detail;
			partition::Bounds bounds;
		};

		/// A square seen from above
		struct Square
		{
			double x0, y0, x1, y1;
		};

		struct WaterMesh
		{
			void* mesh = nullptr;
			void* material = nullptr;
			double surface = 0.0;
			/// Level::liquidBodies'
			std::uint32_t body = 0;
			/// What it covers from the node's corner, for GMX's own drawing of it (client/water.h), and the box of that
			std::shared_ptr<const WaterPiece[]> pieces;
			int pieceCount = 0;
			partition::Bounds bounds;
			/// It's over all of the node
			bool whole = false;
			/// Seen from under the surface, with the sea's underside material
			bool underside = false;
		};

		/// A node of a heightmap's quadtree: at level L it covers 2^L chunks a side, from their level L copies, with as many
		/// cells as a chunk
		struct GroundNode
		{
			int level = 0;
			/// In 2^level chunks
			std::int32_t x = 0;
			std::int32_t y = 0;
			/// HEIGHTMAPS
			std::uint32_t heightmap = 0;
			/// In the world
			partition::Bounds bounds;
			/// How high its ground gets, bounds has the water over it too
			double top = 0.0;
			/// Its first point at height 0, in the world: its meshes are drawn from there
			math::Vector3d corner;
			/// How far across it is
			double size = 0.0;
			/// The heightmap's slots it draws, from the lowest up
			std::array<int, gmxmap::BlendSlots> slots{};
			int slotCount = 1;
			std::array<std::int32_t, 4> children{-1, -1, -1, -1};
			/// Its light block's page and place on it, its luxels a cell, and a bumped block's map width
			int lightPage = NoPage;
			double lightX = 0.0;
			double lightY = 0.0;
			double lightPerCell = 1.0;
			int mapWidth = 0;
			void* mesh = nullptr;
			void* drawnMaterial = nullptr;
			/// The surfaces of the seas its ground dips under, made and let go with its mesh
			std::vector<WaterMesh> waters;
			/// Of Level::liquids, those over it
			std::vector<std::uint32_t> seas;
			/// Its mesh's indices before the skirts'
			int topIndices = 0;
			/// Its mesh is never let go
			bool kept = false;
			/// The frames it was last drawn and last asked for
			std::uint64_t used = 0;
			std::uint64_t wanted = 0;
		};

		/// A heightmap slot's material: its own look, and how wide and high its texture is
		struct GroundSlot
		{
			world::GroundLook look;
			double width = 1.0;
			double height = 1.0;
		};

		struct Ground
		{
			/// By heightmap, then slot
			std::vector<std::vector<GroundSlot>> slots;
			std::vector<GroundNode> nodes;
			std::vector<std::int32_t> roots;
			/// Nodes asked for this frame, without meshes
			std::vector<std::int32_t> requests;
			/// Nodes drawn in this view with water over them
			std::vector<std::int32_t> watered;
			std::uint64_t frame = 0;
			int meshes = 0;
			/// Made since the map loaded
			std::uint64_t made = 0;
			/// Of meshes, those of kept nodes
			int keptMeshes = 0;
		};

		struct Graphics
		{
			std::vector<void*> pages;
			std::vector<std::pair<int, int>> pageSizes;
			std::vector<Drawn> drawn;
			/// Those of them that are translucent
			std::vector<std::uint32_t> seeThrough;
			/// Drawn asked for this frame, without meshes, and the vertices of those with
			mutable std::vector<std::uint32_t> drawnRequests;
			std::size_t drawnVertices = 0;
			int drawnFrames = 0;
			/// Prepared, waiting for the main thread
			std::vector<PreparedDrawn> prepared;
			/// The main view's eye, in the world
			math::Vector3d eye;
			/// By LOD node, empty without a tree
			std::vector<LodDraw> lod;
			std::vector<PropPlacement> props;
			std::shared_ptr<const PropField> field;
			Ground ground;
			level::LightLayout light;
			/// By MATERIALS record, those the sweeps use
			std::vector<SweepMaterial> sweepMaterials;
			GlowLooks glows;
			/// By IMaterial, null for those that don't
			std::map<void*, const GlowLook*> glowOf;
			/// What far off boxes can glow like, the first null
			std::vector<const GlowLook*> farGlows;
			/// Its trees and bushes, what they are drawn with by Plants::Materials, and how high a unit was in the last view
			std::unique_ptr<Plants> plants;
			std::unique_ptr<Rivers> rivers;
			/// Their surfaces from under them, made once an eye's in one
			struct RiverUnderside
			{
				void* mesh = nullptr;
				void* material = nullptr;
				std::uint32_t body = 0;
			};
			std::map<const liquid::Surface*, std::vector<RiverUnderside>> riverUndersides;
			std::vector<SweepMaterial> plantMaterials;
			float plantPixels = 1.0f;
			/// What's on of the map's lights. Null for a map without any
			std::unique_ptr<LightSwitches> switches;
			/// The lamps' light and the glowing walls'. Null for a map without either
			std::unique_ptr<LightAbove> lightAbove;
			std::unique_ptr<LampHeads> lampHeads;
			std::unique_ptr<LampShadows> lampShadows;
			/// Counts the sweep cells made near the eye
			std::uint64_t nearSweeps = 0;
			/// By MATERIALS, what light the sweeps' walls give. Empty for none
			std::vector<level::GlowSurface> glowSurfaces;
			/// The furthest one's light reaches
			float glowReach = 0.0f;
			/// What each far node's walls that light the ground were last taken from: the node of this level over it, or itself in full.
			/// plain: without what's only near
			struct GlowShown
			{
				static constexpr std::int8_t None = -2, Full = -1;
				std::int8_t level = None;
				bool plain = false;
			};
			std::vector<GlowShown> glowShown;
			/// ViewZoom of the view being drawn, the last one's for its sun shadows
			double zoom = 1.0;
			/// gmx_mesh_detail: what goes by distance counts as that many times nearer
			double detail = 1.0;
			/// The view being drawn has no perspective, and its eye is moved back for that (client/level_view.h)
			bool orthographic = false;
			/// By far node: its strips, then its cells in full
			std::vector<SweepDraws> sweeps;
			/// How much room WorldDraws makes by material, from the last view
			std::vector<std::size_t> worldDrawCounts;
			std::vector<SweepFarNode> sweepFar;
			std::vector<std::int32_t> sweepFarRoots;
			/// Cells asked for this frame, without meshes, and the vertices of those with
			std::vector<std::uint32_t> sweepRequests;
			std::size_t sweepVertices = 0;
			/// The sweeps are drawn from the shader API's world meshes
			bool worldMeshes = false;
			/// Prepared, waiting for the main thread
			std::vector<PreparedSweeps> preparedSweeps;
			/// Last: they read the rest until they're gone
			std::unique_ptr<Worker<PreparedDrawn>> worker;
			std::unique_ptr<Worker<PreparedSweeps>> sweepWorker;
		};

		/// A sea's surface over a square in the world
		struct SeaArea
		{
			double x0 = 0.0;
			double y0 = 0.0;
			double x1 = 0.0;
			double y1 = 0.0;
			double surface = 0.0;
		};

		/// Squares SeaNearView gives at most
		constexpr std::size_t SeaAreasKept = 64;

		struct LivePlace
		{
			math::Matrix3x4d matrix;
			/// Different when that is
			std::uint64_t version = 0;
		};
		/// A heightmap's piece: where its materials are laid from, in its place, and its slots
		struct LiveGroundPart
		{
			math::Vector3d start;
			std::vector<std::pair<int, const GroundSlot*>> slots;
		};
		struct LiveMesh
		{
			int place = 0;
			math::Vector3d corner;
			/// By name, in Live::materials
			const std::string* material = nullptr;
			/// The shader API's, or one of the material system's
			GmxWorldMesh mesh{};
			void* own = nullptr;
			/// From its corner
			partition::Bounds bounds;
			/// Its indices
			std::uint32_t count = 0;
			/// In the world, as its place was at version
			partition::Bounds world;
			std::uint64_t version = 0;
			std::optional<LiveGroundPart> ground;
		};
		struct LiveMarks
		{
			int place = 0;
			math::Vector3d corner;
			LiveMarkKind kind{};
			int layer = 0;
			GmxMarks marks{};
			partition::Bounds bounds;
		};
		/// What an editor draws with the level (client/live_meshes.h)
		struct Live
		{
			std::unordered_map<int, LivePlace> places;
			std::unordered_map<int, LiveMesh> meshes;
			std::unordered_map<int, LiveMarks> marks;
			/// Held once they're used
			std::map<std::string, SweepMaterial> materials;
			GlowLooks glows;
			/// By material
			std::map<std::string, GroundSlot> grounds;
			/// How many chunks of a heightmap of the level's are shown before each column and row, for those that aren't whole
			std::unordered_map<std::uint32_t, std::vector<int>> shownChunks;
			int last = 0;
			std::uint64_t changes = 1;
			bool shown = true;
		};

		struct State
		{
			/// A level with baked light hasn't been drawn yet
			bool firstDraw = false;
			void* materials = nullptr;
			void* hardware = nullptr;
			std::shared_ptr<const level::Level> level;
			std::unique_ptr<Graphics> graphics;
			int uploads = 0;
			/// Pages let go of, deleted once nothing else holds them: the render context keeps the one it bound last
			std::vector<void*> releasedPages;
			/// The device's resets when the graphics were made
			int resets = 0;
			/// The view whose depth was last split, by its frame, eye and projection: its later world lists are drawn
			/// nearer than the split only
			std::uint64_t splitFrame = 0;
			math::Vector3d splitEye;
			ViewMatrix splitProjection{};
			/// The seas' surfaces in or near the main view (SeaNearView), from where (in the world) and in which ground frame.
			/// Unknown without the view's frustum
			struct SeaSight
			{
				math::Vector3d eye;
				std::uint64_t frame = 0;
				bool known = false;
				std::vector<SeaArea> areas;
			};
			std::optional<SeaSight> seaSight;
			/// The surface over the eye that was last in a river, in the world
			double riverOver = 0.0;
			/// WriteZMaterial, kept from the first
			void* writeZ = nullptr;
			/// The dynamic lights' texture, kept from the first
			void* cookie = nullptr;
			Live live;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		int HdrType(const State& state)
		{
			return state.hardware ? Virtual<int (*)(void*)>(state.hardware, layout.getHdrTypeSlot)(state.hardware) : 0;
		}

		std::uint16_t Half(float value)
		{
			auto bits = std::bit_cast<std::uint32_t>(value);
			std::uint32_t sign = (bits >> 16) & 0x8000;
			int exponent = static_cast<int>((bits >> 23) & 0xff) - 127 + 15;
			std::uint32_t mantissa = bits & 0x7fffff;
			if (exponent <= 0)
				return static_cast<std::uint16_t>(sign);
			if (exponent >= 31)
				return static_cast<std::uint16_t>(sign | 0x7bff);
			return static_cast<std::uint16_t>(sign | (exponent << 10) | (mantissa >> 13));
		}

		/// lineartovertex as a lightmap byte: linear light to gamma 2.2, halved for overbright 2, at most 1 (BuildGammaTable).
		/// A table of the engine's 4096 steps
		std::byte LinearToLightmapByte(double linear)
		{
			static const auto table = [] {
				std::array<std::byte, 4096> bytes{};
				for (int index = 0; index < 4096; ++index)
				{
					float value = std::min(std::pow(index / 1024.0f, 1.0f / 2.2f) * 0.5f, 1.0f);
					bytes[static_cast<std::size_t>(index)] = static_cast<std::byte>(std::clamp(static_cast<int>(std::lround(value * 255.0f)), 0, 255));
				}
				return bytes;
			}();
			double scaled = linear * 1024.0;
			auto index = scaled > 0.0 ? static_cast<std::size_t>(std::min(scaled, 4095.0) + 0.5) : std::size_t{0};
			return table[index];
		}

		/// The page as the engine fills its own: LDR through lineartolightmap (blue first), HDR integer scaled by 1/16, HDR
		/// float as it is
		std::vector<std::byte> PageBits(const Page& page, int hdrType, int& format)
		{
			std::vector<std::byte> bits;
			// a row of the page at a time, the rows on all threads
			std::vector<int> rows(static_cast<std::size_t>(page.height));
			std::iota(rows.begin(), rows.end(), 0);
			auto width = static_cast<std::size_t>(page.width);
			if (hdrType == 0)
			{
				format = Bgra8888;
				bits.resize(page.texels.size() * 4);
				std::for_each(std::execution::par, rows.begin(), rows.end(), [&](int row) {
					for (std::size_t i = row * width; i < (row + 1) * width; ++i)
					{
						bits[i * 4 + 0] = LinearToLightmapByte(page.texels[i].z);
						bits[i * 4 + 1] = LinearToLightmapByte(page.texels[i].y);
						bits[i * 4 + 2] = LinearToLightmapByte(page.texels[i].x);
						bits[i * 4 + 3] = std::byte{255};
					}
				});
				return bits;
			}
			bits.resize(page.texels.size() * 8);
			auto* out = reinterpret_cast<std::uint16_t*>(bits.data());
			std::for_each(std::execution::par, rows.begin(), rows.end(), [&](int row) {
				for (std::size_t i = row * width; i < (row + 1) * width; ++i)
				{
					const auto& texel = page.texels[i];
					const float channels[3] = {texel.x, texel.y, texel.z};
					for (std::size_t c = 0; c < 3; ++c)
					{
						auto linear = channels[c];
						out[i * 4 + c] = hdrType == 1 ? static_cast<std::uint16_t>(std::clamp(linear * 4096.0f, 0.0f, 65535.0f)) : Half(linear);
					}
					out[i * 4 + 3] = hdrType == 1 ? std::uint16_t{65535} : Half(1.0f);
				}
			});
			format = hdrType == 1 ? Rgba16161616 : Rgba16161616F;
			return bits;
		}

		/// DXT1 blocks of BGRA bits, width and height multiples of 4: each 4x4 block's two end colours along the line its texels
		/// spread most along, and each texel the nearest of the four colours from one to the other
		std::vector<std::byte> Dxt1Of(const std::vector<std::byte>& bgra, int width, int height)
		{
			int across = width / 4;
			std::vector<std::byte> out(static_cast<std::size_t>(across) * (height / 4) * 8);
			std::vector<int> blockRows(static_cast<std::size_t>(height / 4));
			std::iota(blockRows.begin(), blockRows.end(), 0);
			auto pack = [](const std::array<float, 3>& c) {
				auto q = [](float v, int top) { return static_cast<unsigned>(std::lround(std::clamp(v, 0.0f, 255.0f) * top / 255.0f)); };
				return static_cast<std::uint16_t>((q(c[0], 31) << 11) | (q(c[1], 63) << 5) | q(c[2], 31));
			};
			auto unpack = [](std::uint16_t c) {
				unsigned r = c >> 11, g = (c >> 5) & 63, b = c & 31;
				return std::array<float, 3>{static_cast<float>((r << 3) | (r >> 2)), static_cast<float>((g << 2) | (g >> 4)),
					static_cast<float>((b << 3) | (b >> 2))};
			};
			std::for_each(std::execution::par, blockRows.begin(), blockRows.end(), [&](int by) {
				for (int bx = 0; bx < across; ++bx)
				{
					// r, g, b
					std::array<std::array<float, 3>, 16> texels;
					std::array<float, 3> mean{};
					for (int t = 0; t < 16; ++t)
					{
						const auto* at = &bgra[(static_cast<std::size_t>(by * 4 + t / 4) * width + static_cast<std::size_t>(bx * 4 + t % 4)) * 4];
						texels[t] = {static_cast<float>(at[2]), static_cast<float>(at[1]), static_cast<float>(at[0])};
						for (int c = 0; c < 3; ++c)
							mean[c] += texels[t][c] / 16.0f;
					}
					float covariance[3][3]{};
					for (const auto& texel : texels)
					{
						for (int i = 0; i < 3; ++i)
							for (int j = 0; j < 3; ++j)
								covariance[i][j] += (texel[i] - mean[i]) * (texel[j] - mean[j]);
					}
					std::array<float, 3> axis{1.0f, 1.0f, 1.0f};
					for (int iteration = 0; iteration < 8; ++iteration)
					{
						std::array<float, 3> next{};
						for (int i = 0; i < 3; ++i)
							for (int j = 0; j < 3; ++j)
								next[i] += covariance[i][j] * axis[j];
						float length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
						if (length < 1e-6f)
							break;
						for (int i = 0; i < 3; ++i)
							axis[i] = next[i] / length;
					}
					float low = 0.0f, high = 0.0f;
					for (const auto& texel : texels)
					{
						float along = (texel[0] - mean[0]) * axis[0] + (texel[1] - mean[1]) * axis[1] + (texel[2] - mean[2]) * axis[2];
						low = std::min(low, along);
						high = std::max(high, along);
					}
					std::array<float, 3> end0, end1;
					for (int c = 0; c < 3; ++c)
					{
						end0[c] = mean[c] + axis[c] * high;
						end1[c] = mean[c] + axis[c] * low;
					}
					auto c0 = pack(end0), c1 = pack(end1);
					// four colours need the first end above the second
					if (c0 < c1)
						std::swap(c0, c1);
					std::uint32_t indices = 0;
					if (c0 != c1)
					{
						auto p0 = unpack(c0), p1 = unpack(c1);
						std::array<std::array<float, 3>, 4> palette{p0, p1, {}, {}};
						for (int c = 0; c < 3; ++c)
						{
							palette[2][c] = (2.0f * p0[c] + p1[c]) / 3.0f;
							palette[3][c] = (p0[c] + 2.0f * p1[c]) / 3.0f;
						}
						for (int t = 0; t < 16; ++t)
						{
							int best = 0;
							float bestDistance = 1e30f;
							for (int k = 0; k < 4; ++k)
							{
								float d = 0.0f;
								for (int c = 0; c < 3; ++c)
									d += (texels[t][c] - palette[k][c]) * (texels[t][c] - palette[k][c]);
								if (d < bestDistance)
								{
									bestDistance = d;
									best = k;
								}
							}
							indices |= static_cast<std::uint32_t>(best) << (t * 2);
						}
					}
					auto* block = &out[(static_cast<std::size_t>(by) * across + bx) * 8];
					std::memcpy(block, &c0, 2);
					std::memcpy(block + 2, &c1, 2);
					std::memcpy(block + 4, &indices, 4);
				}
			});
			return out;
		}

		/// LDR lightmap pages as DXT1, an eighth of the memory, unless -gmx_lightmap_rgba: uncompressed, a big map's pages outgrow
		/// DXVK's share of video memory, and are read across PCIe every frame
		bool DxtPages()
		{
			static const bool on = !platform::HasLaunchOption("-gmx_lightmap_rgba");
			return on;
		}

		/// The D3D format a page's ImageFormat is drawn from
		D3DFORMAT DeviceFormatOf(int format)
		{
			return format == Bgra8888 ? D3DFMT_A8R8G8B8 : format == Rgba16161616F ? D3DFMT_A16B16G16R16F : D3DFMT_A16B16G16R16;
		}

		/// A lightmap page texture with PageBits' bits, with a reference held. Null if it can't be made.
		/// A render target, which the material system keeps nothing more of than the device's texture, the bits copied into it
		/// on the render thread. Made from the bits the material system copies where the device's texture isn't seen
		void* MakePage(State& state, const Page& page, std::vector<std::byte>& bits, int format, int hdrType)
		{
			platform::DeviceMemoryTag tag("lightmap pages");
			// every page its own name: one of the same name is found instead of made
			auto name = std::format("gmx/level_lightmaps/{}", state.uploads++);
			void* texture = nullptr;
			IDirect3DTexture9* made = nullptr;
			// a render target can't be compressed
			if (format != Dxt1)
			{
				HostNow().WatchTexturesMade(
					[&] {
						texture = Virtual<void* (*)(void*, const char*, int, int, int, int, int, unsigned, unsigned)>(state.materials, layout.createRenderTargetSlot)(
							state.materials, name.c_str(), page.width, page.height, RenderTargetSizeAsGiven, format, RenderTargetNoDepth, TextureFlags, 0);
					},
					[&](void* seen) {
						if (!made)
							made = static_cast<IDirect3DTexture9*>(seen);
					});
			}
			D3DSURFACE_DESC desc{};
			auto deviceFormat = DeviceFormatOf(format);
			if (texture && made && SUCCEEDED(made->GetLevelDesc(0, &desc)) && desc.Width == static_cast<UINT>(page.width) &&
				desc.Height == static_cast<UINT>(page.height) && desc.Format == deviceFormat)
			{
				// it comes with a reference
				made->AddRef();
				auto rowBytes = bits.size() / static_cast<std::size_t>(page.height);
				OnRenderThread([made, bits = std::move(bits), rowBytes, width = desc.Width, height = desc.Height, deviceFormat](IDirect3DDevice9& device) {
					IDirect3DSurface9* staging = nullptr;
					if (SUCCEEDED(device.CreateOffscreenPlainSurface(width, height, deviceFormat, D3DPOOL_SYSTEMMEM, &staging, nullptr)))
					{
						D3DLOCKED_RECT rect{};
						if (SUCCEEDED(staging->LockRect(&rect, nullptr, 0)))
						{
							for (UINT row = 0; row < height; ++row)
								std::memcpy(static_cast<std::byte*>(rect.pBits) + static_cast<std::size_t>(row) * static_cast<std::size_t>(rect.Pitch),
									bits.data() + row * rowBytes, rowBytes);
							staging->UnlockRect();
							IDirect3DSurface9* target = nullptr;
							if (SUCCEEDED(made->GetSurfaceLevel(0, &target)))
							{
								device.UpdateSurface(staging, nullptr, target, nullptr);
								target->Release();
							}
						}
						staging->Release();
					}
					made->Release();
				});
				return texture;
			}
			if (texture && format != Dxt1)
			{
				Log::Warning("lightmap page {}: its render target's texture wasn't seen made, the material system keeps a copy of it", name);
				// the render target goes: kept, it holds a page's worth of video memory beside the copy
				Virtual<void (*)(void*)>(texture, layout.textureReleaseSlot)(texture);
				state.releasedPages.push_back(texture);
			}
			if (format == Bgra8888)
			{
				for (std::size_t i = 0; i + 3 < bits.size(); i += 4)
					std::swap(bits[i], bits[i + 2]);
				format = Rgba8888;
			}
			name += "_bits";
			int flags = TextureFlags | SingleCopyFlag | (hdrType == 0 ? SrgbFlag : 0);
			texture = Virtual<void* (*)(void*, const char*, const char*, int, int, int, int, int, std::byte*, int)>(state.materials,
				layout.createTextureFromBitsSlot)(state.materials, name.c_str(), "Lightmaps", page.width, page.height, 1, format,
				static_cast<int>(bits.size()), bits.data(), flags);
			// it comes with a reference too
			return texture;
		}

		/// A material a mesh is drawn with, without a reference held. Null for none
		void* WorldMaterial(State& state, const std::string& name)
		{
			return Virtual<void* (*)(void*, const char*, const char*, bool, const char*)>(state.materials, layout.findMaterialSlot)(state.materials,
				name.c_str(), "World textures", true, nullptr);
		}

		/// The white page the engine draws a material with on an unlit map
		int WhitePageOf(void* material)
		{
			return Virtual<bool (*)(void*, int)>(material, layout.getPropertyFlagSlot)(material, NeedsBumpedLightmaps) ? WhiteBumpPage : WhitePage;
		}

		/// The tangents the engine gives a surface: s along the texture's u, t along its v, both across the normal
		template <class Index>
		void Tangents(std::vector<Vertex>& vertices, const std::vector<Index>& indices)
		{
			std::vector<math::Vector3d> s(vertices.size()), t(vertices.size());
			for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
			{
				const auto& a = vertices[indices[i]];
				const auto& b = vertices[indices[i + 1]];
				const auto& c = vertices[indices[i + 2]];
				auto e1 = math::Vector3d(b.position) - math::Vector3d(a.position);
				auto e2 = math::Vector3d(c.position) - math::Vector3d(a.position);
				double du1 = b.base[0] - a.base[0], dv1 = b.base[1] - a.base[1];
				double du2 = c.base[0] - a.base[0], dv2 = c.base[1] - a.base[1];
				double det = du1 * dv2 - du2 * dv1;
				if (std::abs(det) < 1e-12)
					continue;
				auto sDir = (e1 * dv2 - e2 * dv1) / det;
				auto tDir = (e2 * du1 - e1 * du2) / det;
				for (int k = 0; k < 3; ++k)
				{
					s[indices[i + k]] += sDir;
					t[indices[i + k]] += tDir;
				}
			}
			for (std::size_t v = 0; v < vertices.size(); ++v)
			{
				math::Vector3d normal(vertices[v].normal);
				auto across = s[v] - normal * math::Dot(normal, s[v]);
				if (math::LengthSqr(across) < 1e-18)
					across = std::abs(normal.z) < 0.9 ? math::Cross(normal, {0.0, 0.0, 1.0}) : math::Cross(normal, {1.0, 0.0, 0.0});
				across = math::Normalized(across);
				auto up = math::Cross(normal, across);
				if (math::Dot(up, t[v]) < 0.0)
					up = -up;
				vertices[v].tangentS = across.ToFloat();
				vertices[v].tangentT = up.ToFloat();
			}
		}

		/// Vertices and indices into a static mesh in the material's own vertex format
		void* MakeMesh(void* context, void* material, const std::vector<Vertex>& vertices, const std::vector<std::uint16_t>& indices)
		{
			// the mapping size precaches the material, which its vertex format needs
			float width = static_cast<float>(std::max(1, Virtual<int (*)(void*)>(material, layout.mappingWidthSlot)(material)));
			float height = static_cast<float>(std::max(1, Virtual<int (*)(void*)>(material, layout.mappingHeightSlot)(material)));
			// with normals whether the material needs them or not, as the engine makes the world's: lit by a flashlight
			// it does
			auto format = (Virtual<std::uint64_t (*)(void*)>(material, layout.vertexFormatSlot)(material) & ~CompressedVertices) | VertexNormal;
			if (!(format & VertexPosition))
				return nullptr;
			auto* mesh = Virtual<void* (*)(void*, std::uint64_t, const char*, void*)>(context, layout.createStaticMeshSlot)(context, format,
				"World Verts", material);
			if (!mesh)
				return nullptr;
			auto vertexCount = static_cast<int>(vertices.size());
			auto indexCount = static_cast<int>(indices.size());
			alignas(16) std::byte desc[mesh_desc::Size]{};
			Virtual<void (*)(void*, int, int, void*)>(mesh, LockMeshSlot)(mesh, vertexCount, indexCount, desc);
			for (int v = 0; v < vertexCount; ++v)
			{
				const auto& vertex = vertices[static_cast<std::size_t>(v)];
				if (auto* at = mesh_desc::Attribute(desc, mesh_desc::PositionSize, mesh_desc::Position, v))
					std::memcpy(at, &vertex.position, sizeof(vertex.position));
				if (auto* at = mesh_desc::Attribute(desc, mesh_desc::NormalSize, mesh_desc::Normal, v))
					std::memcpy(at, &vertex.normal, sizeof(vertex.normal));
				if (auto* at = mesh_desc::Attribute(desc, mesh_desc::ColorSize, mesh_desc::Color, v))
					std::memcpy(at, &vertex.color, sizeof(vertex.color));
				if (auto* at = mesh_desc::Attribute(desc, mesh_desc::SpecularSize, mesh_desc::Specular, v))
					std::memcpy(at, &vertex.specular, sizeof(vertex.specular));
				float base[2] = {vertex.base[0] / width, vertex.base[1] / height};
				float bump[2] = {vertex.lightmapOffset, 0.0f};
				const float* coords[3] = {base, vertex.lightmap, bump};
				for (int i = 0; i < 3; ++i)
				{
					if (auto* at = mesh_desc::TexCoordAt(desc, i, v))
						std::memcpy(at, coords[i], sizeof(float) * 2);
				}
				if (auto* at = mesh_desc::Attribute(desc, mesh_desc::TangentSSize, mesh_desc::TangentS, v))
					std::memcpy(at, &vertex.tangentS, sizeof(vertex.tangentS));
				if (auto* at = mesh_desc::Attribute(desc, mesh_desc::TangentTSize, mesh_desc::TangentT, v))
					std::memcpy(at, &vertex.tangentT, sizeof(vertex.tangentT));
			}
			mesh_desc::WriteIndices(desc, indices.data(), indexCount);
			Virtual<void (*)(void*, int, int, void*)>(mesh, UnlockMeshSlot)(mesh, vertexCount, indexCount, desc);
			return mesh;
		}

		void Grow(partition::Bounds& bounds, const math::Vector3d& point)
		{
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				bounds.min[axis] = std::min(bounds.min[axis], point[axis]);
				bounds.max[axis] = std::max(bounds.max[axis], point[axis]);
			}
		}

		constexpr partition::Bounds Empty{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};

		void ReleaseWaters(void* context, GroundNode& node)
		{
			for (auto& water : node.waters)
			{
				if (context)
					Virtual<void (*)(void*, void*)>(context, layout.destroyStaticMeshSlot)(context, water.mesh);
				Virtual<void (*)(void*)>(water.material, layout.materialReleaseSlot)(water.material);
			}
			node.waters.clear();
		}

		void FreeSweepMeshes(std::vector<WorldCell>& cells, std::vector<GlowWalls>& walls);

		/// Once what's queued to be drawn with it has been
		void LetGoOfMask(GlowLook& glow)
		{
			if (!glow.device)
				return;
			auto free = [device = glow.device] { device->Release(); };
			if (!QueueOnRenderThread(free))
				free();
			glow.device = nullptr;
		}

		/// The masks reloading materials made again
		void UpdateMasks(GlowLooks& glows)
		{
			auto* api = glows.empty() ? nullptr : HostNow().ShaderApi();
			for (auto& glow : glows)
			{
				if (!api || (glow->device && !api->TextureLetGo(glow->device)))
					continue;
				LetGoOfMask(*glow);
				glow->device = static_cast<IDirect3DTexture9*>(api->TextureNamed(glow->keys.mask.c_str()));
			}
		}

		void TakeMaterials(State& state)
		{
			if (state.materials)
				return;
			state.materials = HostNow().Materials();
			state.hardware = HostNow().HardwareConfig();
		}

		void Release(State& state)
		{
			if (!state.graphics)
				return;
			RenderContext context(state.materials);
			for (auto& drawn : state.graphics->drawn)
			{
				if (drawn.mesh && context)
					Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, drawn.mesh);
				Virtual<void (*)(void*)>(drawn.material, layout.materialReleaseSlot)(drawn.material);
			}
			// nothing more is prepared
			if (state.graphics->sweepWorker)
			{
				for (auto& prepared : state.graphics->sweepWorker->Stop())
					FreeSweepMeshes(prepared.cells, prepared.glowWalls);
			}
			state.graphics->sweepWorker.reset();
			state.graphics->lightAbove.reset();
			state.graphics->lampHeads.reset();
			state.graphics->lampShadows.reset();
			for (auto& prepared : state.graphics->preparedSweeps)
				FreeSweepMeshes(prepared.cells, prepared.glowWalls);
			for (auto& draws : state.graphics->sweeps)
			{
				for (auto& drawn : draws.drawn)
				{
					if (context)
						Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, drawn.mesh);
				}
				FreeSweepMeshes(draws.cells, draws.glowWalls);
			}
			state.graphics->plants.reset();
			state.graphics->rivers.reset();
			for (auto& [surface, undersides] : state.graphics->riverUndersides)
			{
				for (auto& underside : undersides)
				{
					if (context)
						Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, underside.mesh);
					Virtual<void (*)(void*)>(underside.material, layout.materialReleaseSlot)(underside.material);
				}
			}
			for (auto& material : state.graphics->plantMaterials)
				state.graphics->sweepMaterials.push_back(material);
			for (auto& material : state.graphics->sweepMaterials)
			{
				if (material.carrier && context)
					Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, material.carrier);
				if (material.material)
					Virtual<void (*)(void*)>(material.material, layout.materialReleaseSlot)(material.material);
			}
			for (auto& node : state.graphics->ground.nodes)
			{
				if (node.mesh && context)
					Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, node.mesh);
				if (node.drawnMaterial)
					Virtual<void (*)(void*)>(node.drawnMaterial, layout.materialReleaseSlot)(node.drawnMaterial);
				ReleaseWaters(context ? *context : nullptr, node);
			}
			for (auto& glow : state.graphics->glows)
			{
				LetGoOfMask(*glow);
				Virtual<void (*)(void*)>(glow->texture, layout.textureReleaseSlot)(glow->texture);
			}
			for (auto* page : state.graphics->pages)
			{
				Virtual<void (*)(void*)>(page, layout.textureReleaseSlot)(page);
				state.releasedPages.push_back(page);
			}
			state.graphics.reset();
		}


		/// A map mesh's vertices and indices as drawn, its light where piece says on a page that size
		void ConvertMesh(const level::Level& level, const DrawnPiece& piece, std::pair<int, int> pageSize, std::vector<Vertex>& vertices,
			std::vector<std::uint16_t>& indices)
		{
			thread_local std::vector<gmxmap::Vertex> whole;
			level.MeshGeometry(piece.mesh, piece.lod, whole, indices);
			vertices.clear();
			for (const auto& in : whole)
			{
				Vertex out;
				out.position = {in.position[0], in.position[1], in.position[2]};
				float nx = 0, ny = 0, nz = 0;
				gmxmap::UnpackNormal(in.normal, nx, ny, nz);
				out.normal = math::Normalized(math::Vector3d{nx, ny, nz}).ToFloat();
				out.base[0] = in.uv[0];
				out.base[1] = in.uv[1];
				out.color = in.colour;
				out.specular = in.blend;
				if (piece.lit)
				{
					out.lightmap[0] = (static_cast<float>(piece.lightX) + in.luxel[0]) / static_cast<float>(pageSize.first);
					out.lightmap[1] = (static_cast<float>(piece.lightY) + in.luxel[1]) / static_cast<float>(pageSize.second);
					out.lightmapOffset = static_cast<float>(piece.mapWidth) / static_cast<float>(pageSize.first);
				}
				vertices.push_back(out);
			}
		}

		const gmxmap::Mesh& MeshOf(const level::Level& level, const DrawnPiece& piece)
		{
			return piece.lod ? level.lodMeshes[piece.mesh] : level.meshes[piece.mesh];
		}

		/// Its pieces' vertices and indices as drawn. Any thread
		PreparedDrawn Prepare(const level::Level& level, const Graphics& graphics, std::uint32_t index)
		{
			const auto& drawn = graphics.drawn[index];
			auto pageSize = drawn.page >= 0 ? graphics.pageSizes[static_cast<std::size_t>(drawn.page)] : std::pair{1, 1};
			PreparedDrawn out{index};
			std::vector<Vertex> part;
			std::vector<std::uint16_t> partIndices;
			out.vertices.reserve(drawn.vertices);
			out.indices.reserve(static_cast<std::size_t>(drawn.triangles) * 3);
			for (const auto& piece : drawn.pieces)
			{
				ConvertMesh(level, piece, pageSize, part, partIndices);
				if (drawn.tangents)
					Tangents(part, partIndices);
				auto first = static_cast<std::uint16_t>(out.vertices.size());
				for (auto vertex : part)
				{
					vertex.position = {vertex.position.x + piece.offset.x, vertex.position.y + piece.offset.y, vertex.position.z + piece.offset.z};
					out.vertices.push_back(vertex);
				}
				for (auto i : partIndices)
					out.indices.push_back(static_cast<std::uint16_t>(first + i));
			}
			return out;
		}

		/// Its static mesh from what was prepared. Main thread
		void MakeDrawnMesh(Graphics& graphics, void* context, const PreparedDrawn& prepared)
		{
			auto& drawn = graphics.drawn[prepared.index];
			drawn.preparing = false;
			if (drawn.mesh)
				return;
			platform::DeviceMemoryTag tag(drawn.lod ? "LOD meshes" : "tile meshes");
			drawn.mesh = MakeMesh(context, drawn.material, prepared.vertices, prepared.indices);
			if (!drawn.mesh)
			{
				drawn.failed = true;
				return;
			}
			graphics.drawnVertices += drawn.vertices;
			// asked for this frame or the last: not one to let go yet
			drawn.used = drawn.wanted;
		}

		/// Whether it has a mesh to draw. One without is asked for
		bool DrawnReady(const Graphics& graphics, const Drawn& drawn)
		{
			if (drawn.mesh)
			{
				drawn.used = graphics.ground.frame;
				return true;
			}
			if (!drawn.failed && drawn.wanted != graphics.ground.frame)
			{
				drawn.wanted = graphics.ground.frame;
				graphics.drawnRequests.push_back(static_cast<std::uint32_t>(&drawn - graphics.drawn.data()));
			}
			return false;
		}

		/// A square's planned Drawn so far, its pieces from corner
		struct Planned
		{
			math::Vector3d corner;
			std::vector<DrawnPiece> pieces;
			std::uint32_t vertices = 0;
			std::uint32_t indices = 0;
			partition::Bounds bounds = Empty;
		};

		void Add(Graphics& graphics, void* material, Planned& planned, int page, std::uint32_t node = NoNode, bool lod = false)
		{
			if (planned.pieces.empty())
				return;
			Virtual<void (*)(void*)>(material, layout.materialAddRefSlot)(material);
			Drawn drawn{nullptr, material, page, Virtual<bool (*)(void*)>(material, layout.isTranslucentSlot)(material), planned.corner, planned.bounds,
				node, lod, planned.indices / 3, planned.vertices, std::move(planned.pieces),
				(Virtual<std::uint64_t (*)(void*)>(material, layout.vertexFormatSlot)(material) & VertexTangents) != 0};
			if (const auto glow = graphics.glowOf.find(material); glow != graphics.glowOf.end())
				drawn.glow = glow->second;
			graphics.drawn.push_back(std::move(drawn));
			planned.pieces.clear();
			planned.vertices = planned.indices = 0;
			planned.bounds = Empty;
		}

		/// Light textures laid out on pages, each copied where it's placed: as low on the page as it fits along the tops of
		/// those placed before, the leftmost of those spots. A page is handed to filled once nothing more goes on it: when
		/// the next one starts, and the last at Finish
		class Pages
		{
		public:
			std::vector<Page> pages;
			std::function<void(Page&)> filled;
			/// Each map placed in whole blocks of this many texels a side, its edges repeated out to them: 4 for DXT pages,
			/// whose blocks would otherwise mix the light of unrelated charts
			int align = 1;

			struct Place
			{
				std::size_t page = 0;
				int x = 0;
				int y = 0;
				/// From one of its maps to the next on the page
				int mapWidth = 0;
			};

			/// texture holds maps side by side, each as wide
			Place Add(const Page& texture, int maps = 1)
			{
				int mapWidth = texture.width / maps;
				int stride = RoundUp(mapWidth), width = stride * maps, height = RoundUp(texture.height);
				auto spot = pages.empty() ? std::nullopt : Lowest(width, height);
				if (!spot)
				{
					if (!pages.empty() && filled)
						filled(pages.back());
					auto& page = pages.emplace_back();
					page.width = std::max(PageSize, width);
					page.height = std::max(PageSize, height);
					page.texels.assign(static_cast<std::size_t>(page.width) * page.height, math::Vector3f{});
					skyline_ = {{0, 0, page.width}};
					spot = Lowest(width, height);
				}
				auto& page = pages.back();
				for (int row = 0; row < height; ++row)
				{
					int from = std::min(row, texture.height - 1);
					for (int column = 0; column < width; ++column)
					{
						int map = column / stride;
						int x = map * mapWidth + std::min(column - map * stride, mapWidth - 1);
						page.texels[static_cast<std::size_t>(spot->y + row) * page.width + static_cast<std::size_t>(spot->x + column)] =
							texture.texels[static_cast<std::size_t>(from) * texture.width + x];
					}
				}
				Raise(spot->x, width, spot->y + height);
				return {pages.size() - 1, spot->x, spot->y, stride};
			}

			void Finish()
			{
				if (!pages.empty() && filled)
					filled(pages.back());
			}

		private:
			int RoundUp(int size) const { return (size + align - 1) / align * align; }

			/// A stretch of the page's width and how high it's filled there, left to right, covering the page
			struct Segment
			{
				int x = 0;
				int y = 0;
				int width = 0;
			};
			std::vector<Segment> skyline_;

			struct Spot
			{
				int x = 0;
				int y = 0;
			};

			/// The lowest spot on the last page a texture fits, the leftmost of those
			std::optional<Spot> Lowest(int width, int height) const
			{
				const auto& page = pages.back();
				std::optional<Spot> best;
				for (std::size_t first = 0; first < skyline_.size(); ++first)
				{
					int x = skyline_[first].x;
					if (x + width > page.width)
						break;
					int y = 0;
					for (std::size_t i = first; i < skyline_.size() && skyline_[i].x < x + width; ++i)
						y = std::max(y, skyline_[i].y);
					if (y + height <= page.height && (!best || y < best->y))
						best = Spot{x, y};
				}
				return best;
			}

			/// The skyline with x to x + width filled to top
			void Raise(int x, int width, int top)
			{
				std::vector<Segment> next;
				next.reserve(skyline_.size() + 2);
				for (const auto& segment : skyline_)
				{
					int end = segment.x + segment.width;
					if (end <= x || segment.x >= x + width)
					{
						next.push_back(segment);
						continue;
					}
					if (segment.x < x)
						next.push_back({segment.x, segment.y, x - segment.x});
					if (segment.x <= x)
						next.push_back({x, top, width});
					if (end > x + width)
						next.push_back({x + width, segment.y, end - x - width});
				}
				// neighbours as high as each other are one
				skyline_.clear();
				for (const auto& segment : next)
				{
					if (!skyline_.empty() && skyline_.back().y == segment.y)
						skyline_.back().width += segment.width;
					else
						skyline_.push_back(segment);
				}
			}
		};

		/// A lightmap's light as a block of a page: its styles added up, each as the engine draws it while it's on, and a
		/// bumped one's four maps side by side
		Page BlockOf(const gmxmap::Lightmap& lightmap)
		{
			Page block;
			int maps = lightmap.MapCount();
			block.width = lightmap.width * maps;
			block.height = lightmap.height;
			block.texels.assign(static_cast<std::size_t>(block.width) * block.height, math::Vector3f{});
			std::size_t luxels = static_cast<std::size_t>(lightmap.width) * lightmap.height;
			for (int style = 0; style < lightmap.StyleCount(); ++style)
			{
				for (int map = 0; map < maps; ++map)
				{
					const auto* in = lightmap.luxels.data() + (static_cast<std::size_t>(style) * maps + map) * luxels;
					for (int y = 0; y < lightmap.height; ++y)
					{
						for (int x = 0; x < lightmap.width; ++x)
						{
							const auto& c = in[static_cast<std::size_t>(y) * lightmap.width + x];
							float scale = std::ldexp(1.0f / 255.0f, c.exponent);
							auto& out = block.texels[static_cast<std::size_t>(y) * block.width + static_cast<std::size_t>(map * lightmap.width + x)];
							out.x += c.r * scale;
							out.y += c.g * scale;
							out.z += c.b * scale;
						}
					}
				}
			}
			return block;
		}

		/// How far from the eye, in its own sizes, a node gives way to its children
		constexpr double GroundSplit = 2.5;
		/// World units a sea's texture's texel spans, Hammer's default scale
		constexpr double SeaTexelSize = 0.25;

		/// Whether water's surface is over a square of ground that's lowest at low
		bool SeaOver(const level::Level& level, const liquid::Area& sea, double x0, double y0, double x1, double y1, double low)
		{
			return low < level.HighestOf(sea) && sea.Over(x0, y0, x1, y1) != liquid::Area::Cover::None;
		}

		/// Ground meshes made a frame at most, and for how long, and kept at most besides the kept levels' meshes
		constexpr int GroundMeshesPerFrame = 48;
		constexpr auto GroundMeshTime = std::chrono::milliseconds(4);
		constexpr int GroundMeshesKept = 3072;
		/// Nodes this many levels below the roots have their meshes from the start, and keep them
		constexpr int GroundLevelsKept = 2;
		/// 16 bit indices
		constexpr std::size_t MeshVertexLimit = 65536;
		/// How long a frame makes Drawn meshes for (one at least), and their vertices kept at most
		constexpr auto DrawnMeshTime = std::chrono::milliseconds(3);
		constexpr std::size_t DrawnVerticesKept = 12'000'000;
		/// How far from the eye sweep cells are drawn, how long a frame makes their meshes for (a cell's at least), and their
		/// vertices kept at most
		constexpr double SweepReach = 65536.0;
		/// How far off sweeps throw shadows
		constexpr double SweepShadowReach = 131072.0;
		/// Past this, a block's cells in full have what recipes make of them as it is a little way off
		constexpr double SweepFullReach = 40960.0;
		constexpr auto SweepMeshTime = std::chrono::milliseconds(2);
		constexpr std::size_t SweepVerticesKept = 6'000'000;

		/// What a big card keeps at most, on this one
		template <class Count>
		Count Kept(Count most)
		{
			return static_cast<Count>(static_cast<double>(most) * HostNow().KeptShare());
		}

		/// The cells are drawn in blocks of two to this a side, for fewer draws than a cell at a time, and how far across
		/// a block is
		constexpr int SweepBlockCells = 2;
		constexpr double SweepBlockSize = gmxmap::SweepCellSize * (1 << SweepBlockCells);
		/// A far node's strips at level 0 stay within this of their paths, and twice as far each level up
		constexpr float SweepFarTolerance = 24.0f;
		/// A strip narrower than this times the distance its node is drawn from is left out
		constexpr double SweepFarNarrowest = 0.0009;
		/// From this level on strips go on past their ends, over the junctions that are left out there
		constexpr int SweepFarJoined = 2;
		constexpr float SweepFarOverrun = 480.0f;

		/// What a far node at a level keeps
		gmxsweep::FarDetail SweepFarDetail(int farLevel)
		{
			auto scale = static_cast<float>(1 << farLevel);
			return {SweepFarTolerance * scale, 4096.0f * scale, static_cast<float>(SweepReach * SweepFarNarrowest) * scale, farLevel >= SweepFarJoined ? SweepFarOverrun : 0.0f};
		}

		double SweepFarLift(const level::Level& level, const math::Vector3d& point, int farLevel, bool last);

		/// The least side of the squares a world mesh's triangles are cut into, a far node's are a 32nd of it
		constexpr float PieceSize = 2048.0f;
		/// A piece takes on the next squares' until it has this many triangles, and ends at the most
		constexpr std::size_t PieceTriangles = 128;
		constexpr std::size_t PieceTrianglesMost = 512;

		/// Sorts triangles by the square their middle is in, and adds the pieces they're cut into. first is how many indices
		/// their part has before them
		void CutPieces(std::span<std::uint32_t> indices, std::uint32_t first, const std::vector<GmxWorldBumpVertex>& vertices, float size,
			std::vector<GmxWorldPiece>& pieces)
		{
			struct Placed
			{
				std::uint32_t square, a, b, c;
			};
			thread_local std::vector<Placed> placed;
			placed.clear();
			auto position = [&](std::uint32_t i) { return vertices[i].vertex.position; };
			auto spread = [](std::uint32_t v) {
				v = (v | v << 8) & 0x00ff00ff;
				v = (v | v << 4) & 0x0f0f0f0f;
				v = (v | v << 2) & 0x33333333;
				return (v | v << 1) & 0x55555555;
			};
			for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
			{
				std::uint32_t square[2];
				for (int axis = 0; axis < 2; ++axis)
				{
					float middle = (position(indices[t])[axis] + position(indices[t + 1])[axis] + position(indices[t + 2])[axis]) / 3.0f;
					square[axis] = static_cast<std::uint32_t>(std::clamp(std::floor(middle / size) + 32768.0f, 0.0f, 65535.0f));
				}
				placed.push_back({spread(square[0]) | spread(square[1]) << 1, indices[t], indices[t + 1], indices[t + 2]});
			}
			std::ranges::stable_sort(placed, {}, &Placed::square);
			for (std::size_t from = 0; from < placed.size();)
			{
				std::size_t to = from;
				float low[3] = {FLT_MAX, FLT_MAX, FLT_MAX}, high[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
				while (to < placed.size() && to - from < PieceTrianglesMost &&
					   (to - from < PieceTriangles || placed[to].square == placed[to - 1].square))
				{
					const std::uint32_t corners[3] = {placed[to].a, placed[to].b, placed[to].c};
					for (int k = 0; k < 3; ++k)
					{
						indices[to * 3 + k] = corners[k];
						for (int axis = 0; axis < 3; ++axis)
						{
							low[axis] = std::min(low[axis], position(corners[k])[axis]);
							high[axis] = std::max(high[axis], position(corners[k])[axis]);
						}
					}
					++to;
				}
				GmxWorldPiece piece{};
				for (int axis = 0; axis < 3; ++axis)
				{
					piece.middle[axis] = (low[axis] + high[axis]) * 0.5f;
					piece.extent[axis] = (high[axis] - low[axis]) * 0.5f + 0.25f;
				}
				piece.firstIndex = first + static_cast<std::uint32_t>(from * 3);
				piece.indexCount = static_cast<std::uint32_t>((to - from) * 3);
				pieces.push_back(piece);
				from = to;
			}
		}

		/// Where on its material's texture a sweep's vertex is, once across it. A far off box's says what it glows like
		std::pair<float, float> TexelOf(const Graphics& graphics, const SweepMaterial& material, const gmxsweep::Vertex& in)
		{
			if (!material.flat || graphics.farGlows.empty())
				return {in.uv[0] / material.width, in.uv[1] / material.height};
			const auto wall = world::ReadFarGlow(in.uv, in.colour);
			auto texel = [&](std::size_t k) {
				const auto which = static_cast<std::size_t>(wall.materials[k]);
				const auto* glow = wall.materials[k] >= 0 && which < graphics.sweepMaterials.size() ? graphics.sweepMaterials[which].glow : nullptr;
				return world::FarGlowTexel(glow ? glow->farGlow : 0, glow ? wall.shares[k] : 0.0f);
			};
			return {texel(0), texel(1)};
		}

		/// With the alpha only where the shader has a use for it
		std::uint32_t ColourOf(const SweepMaterial& material, std::uint32_t colour)
		{
			return material.opaque && !material.glow ? colour | 0xFF000000u : colour;
		}

		/// A sweep's, whose alpha is its wall's number and never lets anything through, a far off box's with FarGlow::above there
		std::uint32_t ColourOf(const Graphics& graphics, const SweepMaterial& material, const gmxsweep::Vertex& in)
		{
			if (!material.flat || graphics.farGlows.empty())
				return material.glow && material.glow->numbered ? in.colour : in.colour | 0xFF000000u;
			return (in.colour & 0xFFFFFFu) | static_cast<std::uint32_t>(world::ReadFarGlow(in.uv, in.colour).above) << 24;
		}

		/// A far node's triangles as drawn, by its place in Graphics::sweeps: its strips, or past the nodes its cells in full.
		/// They're sorted by material and by the lightmap page of the ground under each: a triangle takes the light of the
		/// chunk under its middle, its corners held inside that chunk. Any thread
		/// A cell's or far node's triangles into world meshes, the bump mapped materials' into one of their own. Any thread
		void AddWorldCell(const Graphics& graphics, const level::BuiltSweeps& built, PreparedSweeps& out)
		{
			auto* api = HostNow().ShaderApi();
			if (!api)
				return;
			auto signedBytes = [](signed char (&bytes)[4], const float* from) {
				for (int k = 0; k < 3; ++k)
					bytes[k] = static_cast<signed char>(std::lround(std::clamp(from[k], -1.0f, 1.0f) * 127.0f));
				bytes[3] = 0;
			};
			thread_local std::vector<GmxWorldBumpVertex> vertices;
			thread_local std::vector<GmxWorldVertex> plain;
			thread_local std::vector<std::uint32_t> indices, places;
			thread_local std::vector<GmxWorldPiece> pieces;
			float low[2] = {FLT_MAX, FLT_MAX}, high[2] = {-FLT_MAX, -FLT_MAX};
			for (const auto& vertex : built.vertices)
			{
				for (int axis = 0; axis < 2; ++axis)
				{
					low[axis] = std::min(low[axis], vertex.position[axis]);
					high[axis] = std::max(high[axis], vertex.position[axis]);
				}
			}
			float pieceSize = std::max({PieceSize, (high[0] - low[0]) / 32.0f, (high[1] - low[1]) / 32.0f});
			for (bool bump : {false, true})
			{
				WorldCell cell;
				cell.corner = built.corner;
				cell.bounds = Empty;
				vertices.clear();
				indices.clear();
				pieces.clear();
				// where each of the cell's vertices went. A vertex is one material's
				places.assign(built.vertices.size(), NoNode);
				for (bool alphaTested : {false, true})
				{
					for (const auto& part : built.parts)
					{
						if (part.material >= graphics.sweepMaterials.size() || part.indices.empty())
							continue;
						const auto& material = graphics.sweepMaterials[part.material];
						if (!material.carrier || material.tangents != bump || material.alphaTested != alphaTested)
							continue;
						auto first = static_cast<std::uint32_t>(indices.size());
						auto firstVertex = static_cast<std::uint32_t>(vertices.size());
						for (auto i : part.indices)
						{
							if (places[i] == NoNode)
							{
								places[i] = static_cast<std::uint32_t>(vertices.size());
								const auto& in = built.vertices[i];
								GmxWorldBumpVertex v{};
								std::memcpy(v.vertex.position, in.position, sizeof(in.position));
								float normal[3];
								gmxmap::UnpackNormal(in.normal, normal[0], normal[1], normal[2]);
								signedBytes(v.vertex.normal, normal);
								std::tie(v.vertex.uv[0], v.vertex.uv[1]) = TexelOf(graphics, material, in);
								v.vertex.color = ColourOf(graphics, material, in);
								vertices.push_back(v);
								Grow(cell.bounds, built.corner + math::Vector3d{in.position[0], in.position[1], in.position[2]});
							}
							indices.push_back(places[i]);
						}
						if (bump)
						{
							std::vector<Vertex> whole(vertices.size() - firstVertex);
							std::vector<std::uint32_t> of(indices.begin() + first, indices.end());
							for (auto& i : of)
								i -= firstVertex;
							for (std::size_t v = 0; v < whole.size(); ++v)
							{
								const auto& in = vertices[firstVertex + v].vertex;
								whole[v].position = {in.position[0], in.position[1], in.position[2]};
								whole[v].normal = {in.normal[0] / 127.0f, in.normal[1] / 127.0f, in.normal[2] / 127.0f};
								whole[v].base[0] = in.uv[0];
								whole[v].base[1] = in.uv[1];
							}
							Tangents(whole, of);
							for (std::size_t v = 0; v < whole.size(); ++v)
							{
								signedBytes(vertices[firstVertex + v].tangentS, &whole[v].tangentS.x);
								signedBytes(vertices[firstVertex + v].tangentT, &whole[v].tangentT.x);
							}
						}
						auto count = static_cast<std::uint32_t>(part.indices.size());
						auto firstPiece = static_cast<std::uint32_t>(pieces.size());
						bool more = !cell.parts.empty() && cell.parts.back().material == part.material;
						CutPieces(std::span(indices).subspan(first), more ? first - cell.parts.back().first : 0, vertices, pieceSize, pieces);
						auto cut = static_cast<std::uint32_t>(pieces.size()) - firstPiece;
						if (more)
						{
							cell.parts.back().count += count;
							cell.parts.back().pieces += cut;
						}
						else
							cell.parts.push_back({part.material, first, count, firstPiece, cut});
					}
					if (!alphaTested)
						cell.solid = static_cast<std::uint32_t>(indices.size());
				}
				if (indices.empty())
					continue;
				cell.triangles = static_cast<std::uint32_t>(indices.size() / 3);
				cell.vertices = static_cast<std::uint32_t>(vertices.size());
				const void* made = vertices.data();
				if (!bump)
				{
					plain.resize(vertices.size());
					std::ranges::transform(vertices, plain.begin(), &GmxWorldBumpVertex::vertex);
					made = plain.data();
				}
				if (api->MakeWorldMesh(made, static_cast<int>(vertices.size()), bump, indices.data(), static_cast<int>(indices.size()),
						pieces.data(), static_cast<int>(pieces.size()), cell.mesh))
					out.cells.push_back(std::move(cell));
			}
		}

		/// Lets go of world meshes once what's queued to draw them has been
		void FreeSweepMeshes(std::vector<WorldCell>& cells, std::vector<GlowWalls>& walls)
		{
			std::vector<GmxWorldMesh> meshes;
			for (const auto& cell : cells)
				meshes.push_back(cell.mesh);
			for (const auto& of : walls)
				meshes.push_back(of.mesh);
			cells.clear();
			walls.clear();
			if (meshes.empty())
				return;
			auto free = [meshes = std::move(meshes)] {
				if (auto* api = HostNow().ShaderApi())
				{
					for (const auto& mesh : meshes)
						api->FreeWorldMesh(mesh);
				}
			};
			if (!QueueOnRenderThread(free))
				free();
		}

		/// The walls of a cell's or far node's that light the ground. Any thread
		void AddGlowWalls(const Graphics& graphics, const level::BuiltSweeps& built, PreparedSweeps& out)
		{
			auto* api = HostNow().ShaderApi();
			auto walls = api && !graphics.glowSurfaces.empty() ? level::GlowWallsOf(built, graphics.glowSurfaces) : std::vector<level::GlowWall>();
			if (walls.empty())
				return;
			GlowWalls mesh;
			auto& made = mesh.walls.walls;
			float low[2] = {FLT_MAX, FLT_MAX}, high[2] = {-FLT_MAX, -FLT_MAX};
			auto middle = [](const level::GlowWall& wall, std::size_t axis) { return wall.what & level::GlowWallBox ? wall.from[axis] : (wall.from[axis] + wall.to[axis]) * 0.5f; };
			for (const auto& wall : walls)
			{
				made.around = std::max(made.around, graphics.glowReach +
					(wall.what & level::GlowWallBox ? std::hypot(wall.to[0], wall.to[1]) : std::hypot(wall.to[0] - wall.from[0], wall.to[1] - wall.from[1]) * 0.5f));
				for (std::size_t axis = 0; axis < 2; ++axis)
				{
					// as far as a box goes from its middle, any way it's turned
					const float around = wall.what & level::GlowWallBox ? std::hypot(wall.to[0], wall.to[1]) : 0.0f, to = around > 0.0f ? wall.from[axis] : wall.to[axis];
					low[axis] = std::min({low[axis], wall.from[axis] - around, to});
					high[axis] = std::max({high[axis], wall.from[axis] + around, to});
				}
			}
			for (std::size_t axis = 0; axis < 3; ++axis)
				made.corner[axis] = built.corner[axis];
			for (std::size_t axis = 0; axis < 2; ++axis)
			{
				made.low[axis] = built.corner[axis] + low[axis] - graphics.glowReach;
				made.high[axis] = built.corner[axis] + high[axis] + graphics.glowReach;
			}
			made.count = static_cast<int>(walls.size());
			made.square = std::max({high[0], high[1], 1.0f}) / GMX_GLOW_SQUARES;
			auto squareOf = [&](const level::GlowWall& wall) {
				auto at = [&](std::size_t axis) { return std::clamp(static_cast<int>(std::floor(middle(wall, axis) / made.square)), 0, GMX_GLOW_SQUARES - 1); };
				return static_cast<std::size_t>(at(1) * GMX_GLOW_SQUARES + at(0));
			};
			auto firsts = std::make_shared<std::vector<unsigned>>(static_cast<std::size_t>(GMX_GLOW_SQUARES * GMX_GLOW_SQUARES + 1));
			for (const auto& wall : walls)
				++(*firsts)[squareOf(wall) + 1];
			std::partial_sum(firsts->begin(), firsts->end(), firsts->begin());
			std::ranges::stable_sort(walls, {}, squareOf);
			made.first = firsts->data();
			mesh.walls.first = std::move(firsts);
			// as a world mesh of one triangle, the walls for its pieces
			static_assert(sizeof(level::PackedGlowWall) == sizeof(GmxGlowWall) && sizeof(GmxGlowWall) == sizeof(GmxWorldPiece));
			std::vector<GmxWorldPiece> pieces(walls.size());
			std::ranges::transform(walls, pieces.begin(), [](const level::GlowWall& wall) { return std::bit_cast<GmxWorldPiece>(level::Packed(wall)); });
			GmxWorldVertex corner{};
			const std::uint32_t indices[3] = {0, 0, 0};
			if (!api->MakeWorldMesh(&corner, 1, false, indices, 3, pieces.data(), static_cast<int>(pieces.size()), mesh.mesh))
				return;
			made.walls = mesh.mesh.pieces;
			out.glowWalls.push_back(std::move(mesh));
		}

		void AddSweepMeshes(const Graphics& graphics, const level::BuiltSweeps& built, PreparedSweeps& out)
		{
			AddWorldCell(graphics, built, out);
			AddGlowWalls(graphics, built, out);
		}

		PreparedSweeps PrepareSweeps(const level::Level& level, const Graphics& graphics, std::uint32_t index)
		{
			PreparedSweeps out{index};
			std::shared_ptr<const level::BuiltSweeps> built;
			if (index >= graphics.sweepFar.size())
			{
				const auto& node = graphics.sweepFar[index % graphics.sweepFar.size()];
				if (graphics.worldMeshes)
				{
					bool plain = index >= graphics.sweepFar.size() * 2;
					for (auto cell : node.cells)
					{
						if (plain)
							AddSweepMeshes(graphics, level.sweeps.Plain(cell), out);
						else
							AddSweepMeshes(graphics, *level.sweeps.Built(cell), out);
					}
					return out;
				}
				auto whole = std::make_shared<level::BuiltSweeps>();
				whole->corner = node.corner;
				for (auto cell : node.cells)
				{
					auto made = level.sweeps.Built(cell);
					auto offset = made->corner - node.corner;
					auto base = static_cast<std::uint32_t>(whole->vertices.size());
					for (auto vertex : made->vertices)
					{
						for (std::size_t axis = 0; axis < 3; ++axis)
							vertex.position[axis] = static_cast<float>(vertex.position[axis] + offset[axis]);
						whole->vertices.push_back(vertex);
					}
					for (const auto& part : made->parts)
					{
						auto into = std::ranges::find_if(whole->parts, [&](const gmxsweep::Part& have) { return have.material == part.material; });
						if (into == whole->parts.end())
						{
							whole->parts.push_back({part.material, false, {}});
							into = whole->parts.end() - 1;
						}
						for (auto i : part.indices)
							into->indices.push_back(base + i);
					}
				}
				built = std::move(whole);
			}
			else
			{
				const auto& node = graphics.sweepFar[index];
				auto strips = std::make_shared<level::BuiltSweeps>(level.sweeps.Far(node.cells, SweepFarDetail(node.level), static_cast<std::uint32_t>(node.level), node.corner));
				// over the coarse ground drawn out there
				for (std::size_t v = 0; v < strips->vertices.size(); ++v)
				{
					auto& vertex = strips->vertices[v];
					math::Vector3d point = node.corner + math::Vector3d{vertex.position[0], vertex.position[1], vertex.position[2]};
					vertex.position[2] += static_cast<float>(SweepFarLift(level, point, node.level, node.last));
				}
				if (node.recipeLevel)
				{
					gmxsweep::Cell made;
					level.sweeps.recipes.Add(node.recipeLevel, node.recipeX, node.recipeY, node.corner.z, 0, recipe::Detail::Far, made, 0, SweepFarDetail(node.level).narrowest);
					const auto base = static_cast<std::uint32_t>(strips->vertices.size());
					strips->vertices.insert(strips->vertices.end(), made.vertices.begin(), made.vertices.end());
					for (auto& part : made.parts)
					{
						for (auto& i : part.indices)
							i += base;
						strips->parts.push_back(std::move(part));
					}
				}
				built = std::move(strips);
			}
			out.corner = built->corner;
			if (graphics.worldMeshes)
			{
				AddSweepMeshes(graphics, *built, out);
				return out;
			}
			// by material and page, the batch being filled
			std::map<std::pair<std::uint32_t, int>, std::size_t> filling;
			// a batch's vertex made from a cell's vertex with a chunk's light
			std::vector<std::unordered_map<std::uint64_t, std::uint16_t>> made;
			std::uint32_t under = gmxmap::NoIndex;
			for (const auto& part : built->parts)
			{
				if (part.material >= graphics.sweepMaterials.size() || !graphics.sweepMaterials[part.material].material)
					continue;
				for (std::size_t t = 0; t + 2 < part.indices.size(); t += 3)
				{
					math::Vector3d corners[3];
					for (int k = 0; k < 3; ++k)
					{
						const auto& position = built->vertices[part.indices[t + k]].position;
						corners[k] = built->corner + math::Vector3d{position[0], position[1], position[2]};
					}
					if (!graphics.pages.empty())
						under = level::GroundLightAt(level, (corners[0] + corners[1] + corners[2]) / 3.0, under).chunk;
					level::LightPlace place;
					if (under < graphics.light.chunks.size())
						place = graphics.light.chunks[under];
					auto [found, added] = filling.try_emplace({part.material, place.page}, out.batches.size());
					if (!added && out.batches[found->second].vertices.size() + 3 > MeshVertexLimit)
					{
						found->second = out.batches.size();
						added = true;
					}
					if (added)
					{
						out.batches.push_back({part.material, place.page, {}, {}, Empty});
						made.emplace_back();
					}
					auto& batch = out.batches[found->second];
					auto pageSize = place.page >= 0 ? graphics.pageSizes[static_cast<std::size_t>(place.page)] : std::pair{1, 1};
					double perCell = place.luxelsPerCell > 0.0 ? place.luxelsPerCell : 1.0;
					for (int k = 0; k < 3; ++k)
					{
						auto source = part.indices[t + k];
						auto key = (static_cast<std::uint64_t>(source) << 32) | under;
						auto [vertex, fresh] = made[found->second].try_emplace(key, static_cast<std::uint16_t>(batch.vertices.size()));
						if (fresh)
						{
							const auto& in = built->vertices[source];
							Vertex v;
							v.position = {in.position[0], in.position[1], in.position[2]};
							float nx = 0, ny = 0, nz = 0;
							gmxmap::UnpackNormal(in.normal, nx, ny, nz);
							v.normal = math::Normalized(math::Vector3d{nx, ny, nz}).ToFloat();
							const auto& material = graphics.sweepMaterials[part.material];
							const auto [across, down] = TexelOf(graphics, material, in);
							v.base[0] = across * material.width;
							v.base[1] = down * material.height;
							v.color = ColourOf(graphics, material, in);
							if (place.page >= 0)
							{
								auto at = level::GroundLightIn(level, under, corners[k]);
								v.lightmap[0] = static_cast<float>((place.x + at.u * perCell + 0.5) / pageSize.first);
								v.lightmap[1] = static_cast<float>((place.y + at.v * perCell + 0.5) / pageSize.second);
								v.lightmapOffset = static_cast<float>(place.mapWidth) / static_cast<float>(pageSize.first);
							}
							batch.vertices.push_back(v);
							Grow(batch.bounds, corners[k]);
						}
						batch.indices.push_back(vertex->second);
					}
				}
			}
			for (auto& batch : out.batches)
			{
				if (graphics.sweepMaterials[batch.material].tangents)
					Tangents(batch.vertices, batch.indices);
			}
			return out;
		}

		/// The far nodes over the sweep cells: a level 0 node for each block of cells, and the squares of four over them up to
		/// one that holds them all
		void MakeSweepFar(const level::Level& level, Graphics& graphics)
		{
			const auto& sweeps = level.sweeps;
			auto& nodes = graphics.sweepFar;
			std::unordered_map<std::uint64_t, std::int32_t> index;
			auto key = [](std::int32_t x, std::int32_t y) { return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y); };
			std::vector<std::int32_t> current;
			const auto& cells = sweeps.Data().cells;
			std::vector<std::pair<std::int32_t, std::int32_t>> places;
			for (std::uint32_t cell = 0; cell < cells.size(); ++cell)
			{
				std::int32_t x = cells[cell].index[0] >> SweepBlockCells, y = cells[cell].index[1] >> SweepBlockCells;
				auto [found, added] = index.try_emplace(key(x, y), static_cast<std::int32_t>(nodes.size()));
				if (added)
				{
					SweepFarNode node;
					node.bounds = sweeps.BoundsOf(cell);
					node.corner = {static_cast<double>(x) * SweepBlockSize, static_cast<double>(y) * SweepBlockSize, sweeps.CornerOf(cell).z};
					current.push_back(found->second);
					places.emplace_back(x, y);
					nodes.push_back(std::move(node));
				}
				auto& node = nodes[static_cast<std::size_t>(found->second)];
				node.cells.push_back(cell);
				const auto& bounds = sweeps.BoundsOf(cell);
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					node.bounds.min[axis] = std::min(node.bounds.min[axis], bounds.min[axis]);
					node.bounds.max[axis] = std::max(node.bounds.max[axis], bounds.max[axis]);
				}
			}
			// a node's level is this many under its square's
			constexpr int RecipeLevels = SweepBlockCells;
			int lastRecipes = 0;
			std::set<std::tuple<std::uint32_t, std::int32_t, std::int32_t>> recipes;
			for (const auto& square : sweeps.recipes.FarSquares())
			{
				recipes.insert(square);
				lastRecipes = std::max(lastRecipes, static_cast<int>(std::get<0>(square)) - RecipeLevels);
			}
			float widest = 0.0f;
			for (const auto& sweep : sweeps.Data().sweeps)
				widest = std::max(widest, sweep.width);
			for (int farLevel = 1; current.size() > 1 && farLevel < 24; ++farLevel)
			{
				// a level past one that leaves everything out has nothing to add
				if (SweepFarDetail(farLevel - 1).narrowest > widest && farLevel > lastRecipes)
					break;
				std::vector<std::int32_t> parents;
				std::vector<std::pair<std::int32_t, std::int32_t>> parentPlaces;
				index.clear();
				for (std::size_t k = 0; k < current.size(); ++k)
				{
					auto [x, y] = places[k];
					std::int32_t px = x >> 1, py = y >> 1;
					auto [found, added] = index.try_emplace(key(px, py), static_cast<std::int32_t>(nodes.size()));
					if (added)
					{
						SweepFarNode parent;
						parent.level = farLevel;
						parent.bounds = nodes[static_cast<std::size_t>(current[k])].bounds;
						parent.corner = {static_cast<double>(px) * SweepBlockSize * static_cast<double>(1 << farLevel),
							static_cast<double>(py) * SweepBlockSize * static_cast<double>(1 << farLevel), nodes[static_cast<std::size_t>(current[k])].corner.z};
						if (const auto square = static_cast<std::uint32_t>(farLevel + RecipeLevels); recipes.contains({square, px, py}))
						{
							parent.recipeLevel = square;
							parent.recipeX = px;
							parent.recipeY = py;
						}
						parents.push_back(found->second);
						parentPlaces.emplace_back(px, py);
						nodes.push_back(std::move(parent));
					}
					auto& parent = nodes[static_cast<std::size_t>(found->second)];
					const auto& child = nodes[static_cast<std::size_t>(current[k])];
					parent.children[static_cast<std::size_t>((x & 1) | ((y & 1) << 1))] = current[k];
					parent.cells.insert(parent.cells.end(), child.cells.begin(), child.cells.end());
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						parent.bounds.min[axis] = std::min(parent.bounds.min[axis], child.bounds.min[axis]);
						parent.bounds.max[axis] = std::max(parent.bounds.max[axis], child.bounds.max[axis]);
					}
				}
				current = std::move(parents);
				places = std::move(parentPlaces);
			}
			graphics.sweepFarRoots = current;
			for (auto root : current)
				nodes[static_cast<std::size_t>(root)].last = true;
			// room for the lift: the strips' own, and the coarse ground's over the fine, which a node's height covers
			for (auto& node : nodes)
				node.bounds.max.z += SweepFarTolerance * static_cast<double>(1 << node.level) + (node.bounds.max.z - node.bounds.min.z) + 256.0;
		}

		/// What a far node's meshes hold, by their place in Graphics::sweeps
		const partition::Bounds& SweepBounds(const Graphics& graphics, std::uint32_t index)
		{
			return graphics.sweepFar[index % graphics.sweepFar.size()].bounds;
		}

		/// What's nearer than this can be in a lamp's shadow map
		constexpr double NearSweeps = 8192.0;

		/// A sweep cell's static meshes from what was prepared. Main thread
		void MakeSweepMeshes(Graphics& graphics, void* context, PreparedSweeps& prepared)
		{
			auto& draws = graphics.sweeps[prepared.index];
			draws.preparing = false;
			if (draws.made)
			{
				FreeSweepMeshes(prepared.cells, prepared.glowWalls);
				return;
			}
			draws.cells = std::move(prepared.cells);
			draws.glowWalls = std::move(prepared.glowWalls);
			for (const auto& cell : draws.cells)
				draws.vertices += cell.vertices;
			platform::DeviceMemoryTag tag("sweep meshes");
			for (const auto& batch : prepared.batches)
			{
				const auto& material = graphics.sweepMaterials[batch.material];
				auto* mesh = MakeMesh(context, material.material, batch.vertices, batch.indices);
				if (!mesh)
					continue;
				Drawn drawn{};
				drawn.mesh = mesh;
				drawn.material = material.material;
				drawn.page = batch.page;
				drawn.corner = prepared.corner;
				drawn.bounds = batch.bounds;
				drawn.triangles = static_cast<std::uint32_t>(batch.indices.size() / 3);
				drawn.vertices = static_cast<std::uint32_t>(batch.vertices.size());
				drawn.tangents = material.tangents;
				drawn.glow = material.glow;
				draws.vertices += drawn.vertices;
				draws.drawn.push_back(std::move(drawn));
			}
			draws.made = true;
			graphics.nearSweeps += partition::DistanceTo(SweepBounds(graphics, prepared.index), graphics.eye) < NearSweeps;
			graphics.sweepVertices += draws.vertices;
			// asked for this frame or the last: not one to let go yet
			draws.used = draws.wanted;
		}

		/// A ground node mesh's vertices: its points, then two for each edge cell of its skirts
		std::size_t GroundVertices(std::uint32_t cells)
		{
			std::size_t n = static_cast<std::size_t>(cells) + 1;
			return n * n + 8 * (n - 1);
		}

		std::uint64_t NodeKey(int level, std::int32_t x, std::int32_t y)
		{
			return (static_cast<std::uint64_t>(level) << 58) | ((static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) & 0x1FFFFFFF) << 29) |
				(static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) & 0x1FFFFFFF);
		}

		/// A heightmap's chunk at chunk x and y with ground in it, or null
		const level::Chunk* ChunkOf(const level::Level& level, const level::Heightmap& heightmap, std::int64_t x, std::int64_t y)
		{
			const auto& r = heightmap.record;
			if (x < 0 || y < 0 || x >= r.chunksX || y >= r.chunksY)
				return nullptr;
			const auto& chunk = level.chunks[r.chunkFirst + static_cast<std::size_t>(y) * r.chunksX + static_cast<std::size_t>(x)];
			return (chunk.record.flags & gmxmap::ChunkEmpty) ? nullptr : &chunk;
		}

		/// A heightmap's point, counted from its point (0, 0), in a chunk's copy at a level: that chunk and its place in it. A
		/// point on a chunk's edge is in either chunk there, the one it's the first corner of first
		struct GroundPoint
		{
			const level::Chunk* chunk = nullptr;
			std::uint32_t i = 0;
			std::uint32_t j = 0;
		};

		std::int64_t FloorDivide(std::int64_t a, std::int64_t b)
		{
			return a >= 0 ? a / b : -((-a + b - 1) / b);
		}

		GroundPoint PointAt(const level::Level& level, const level::Heightmap& heightmap, int lod, std::int64_t gx, std::int64_t gy)
		{
			std::int64_t cells = heightmap.record.chunkCells;
			auto cx = FloorDivide(gx, cells), cy = FloorDivide(gy, cells);
			auto i = gx - cx * cells, j = gy - cy * cells;
			for (int k = 0; k < 4; ++k)
			{
				bool left = k & 1, down = k & 2;
				if ((left && i != 0) || (down && j != 0))
					continue;
				if (const auto* chunk = ChunkOf(level, heightmap, cx - left, cy - down))
					return {chunk, static_cast<std::uint32_t>((left ? cells : i) >> lod), static_cast<std::uint32_t>((down ? cells : j) >> lod)};
			}
			return {};
		}

		double HeightAt(const level::Level& level, const GroundPoint& point, int lod)
		{
			const auto& chunk = *point.chunk;
			return chunk.record.base + chunk.view.levels[static_cast<std::size_t>(lod)].Steps(point.i, point.j) * level.HeightmapOf(chunk).record.heightStep;
		}

		/// How far up a far node's vertex goes to stay over the ground as it's drawn where the node is: its strips' tolerance,
		/// and how far the ground's coarser copies in use out there rise over it
		double SweepFarLift(const level::Level& level, const math::Vector3d& point, int farLevel, bool last)
		{
			double lift = SweepFarTolerance * static_cast<double>(1 << farLevel);
			auto under = level::GroundLightAt(level, point);
			if (under.chunk == gmxmap::NoIndex)
				return lift;
			const auto& chunk = level.chunks[under.chunk];
			const auto& heightmap = level.HeightmapOf(chunk);
			const auto& r = heightmap.record;
			const auto cells = static_cast<std::int64_t>(r.chunkCells);
			double gx = static_cast<double>(chunk.record.x * cells) + under.u, gy = static_cast<double>(chunk.record.y * cells) + under.v;
			auto height = [&](int lod) -> std::optional<double> {
				std::int64_t step = 1ll << lod;
				auto first = [&](double g, std::int64_t count) {
					return std::clamp(FloorDivide(static_cast<std::int64_t>(std::floor(g)), step) * step, std::int64_t{0}, count * cells - step);
				};
				auto i = first(gx, r.chunksX), j = first(gy, r.chunksY);
				double h[4];
				for (int k = 0; k < 4; ++k)
				{
					auto at = PointAt(level, heightmap, lod, i + ((k & 1) ? step : 0), j + ((k & 2) ? step : 0));
					if (!at.chunk)
						return std::nullopt;
					h[k] = HeightAt(level, at, lod);
				}
				double u = std::clamp((gx - static_cast<double>(i)) / static_cast<double>(step), 0.0, 1.0);
				double v = std::clamp((gy - static_cast<double>(j)) / static_cast<double>(step), 0.0, 1.0);
				// split as a node's mesh splits its cells
				return u >= v ? h[0] + (h[1] - h[0]) * u + (h[3] - h[1]) * v : h[0] + (h[2] - h[0]) * v + (h[3] - h[2]) * u;
			};
			// an upright heightmap's heights are the world's from its origin
			if (heightmap.axes[2].z < 0.999)
				return lift;
			// the copies a node's ground can be drawn from between where it starts being drawn and where the next takes over
			double chunkSize = static_cast<double>(cells) * std::max(r.spacing[0], r.spacing[1]);
			double nearest = SweepReach * static_cast<double>(1 << farLevel);
			auto levelAt = [&](double distance) { return static_cast<int>(std::floor(std::log2(std::max(distance / chunkSize, 1.0)))); };
			int lowest = std::max(levelAt(nearest / (GroundSplit + 1.5)), 1);
			int highest = last ? static_cast<int>(r.lodCount) : std::min(levelAt(nearest * 2.5 / GroundSplit), static_cast<int>(r.lodCount));
			double over = 0.0;
			for (int lod = lowest; lod <= highest; ++lod)
			{
				if (auto coarse = height(lod))
					over = std::max(over, heightmap.origin.z + *coarse - point.z);
			}
			return lift + over;
		}

		/// A node's light block, with its luxels a heightmap point
		struct NodeLight
		{
			Page block;
			double perPoint = 0.0;
		};

		/// A node's light at a heightmap point, between its luxels. Its origin is the node's first point
		bool NodeLightAt(const NodeLight& light, double gx0, double gy0, double gx, double gy, math::Vector3d& out)
		{
			if (light.block.texels.empty())
				return false;
			double u = (gx - gx0) * light.perPoint, v = (gy - gy0) * light.perPoint;
			// a bumped block's flat map is its first
			int width = light.block.width, height = light.block.height;
			if (u < -1e-6 || v < -1e-6 || v > height - 1 + 1e-6)
				return false;
			int last = height - 1;
			u = std::clamp(u, 0.0, static_cast<double>(last));
			v = std::clamp(v, 0.0, static_cast<double>(last));
			int i = std::min(static_cast<int>(u), std::max(last - 1, 0)), j = std::min(static_cast<int>(v), std::max(last - 1, 0));
			double fu = std::clamp(u - i, 0.0, 1.0), fv = std::clamp(v - j, 0.0, 1.0);
			auto at = [&](int a, int b) {
				return math::Vector3d(light.block.texels[static_cast<std::size_t>(std::min(b, last)) * width + static_cast<std::size_t>(std::min(a, last))]);
			};
			out = (at(i, j) * (1.0 - fu) + at(i + 1, j) * fu) * (1.0 - fv) + (at(i, j + 1) * (1.0 - fu) + at(i + 1, j + 1) * fu) * fv;
			return true;
		}

		/// The slots a node draws: the gmxmap::BlendSlots of its heightmap's with the most of them, from the lowest slot up. All
		/// of them when it has no more
		void PickSlots(GroundNode& node, const std::vector<double>& totals)
		{
			std::vector<int> order(totals.size());
			std::iota(order.begin(), order.end(), 0);
			std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return totals[static_cast<std::size_t>(a)] > totals[static_cast<std::size_t>(b)]; });
			node.slotCount = std::min(static_cast<int>(order.size()), gmxmap::BlendSlots);
			std::sort(order.begin(), order.begin() + node.slotCount);
			for (int k = 0; k < node.slotCount; ++k)
				node.slots[static_cast<std::size_t>(k)] = order[static_cast<std::size_t>(k)];
		}

		/// Each heightmap's chunks as the quadtree's leaves, and the nodes above them, a level each of the chunks' coarser
		/// copies, up to the roots. With baked light, each node gets a light block on a page: a chunk its own lightmap, a
		/// coarser node a luxel per vertex taken from its children's light
		void BuildGround(const level::Level& level, Pages& packed, Ground& ground)
		{
			if (level.chunks.empty())
				return;
			bool baked = level.light.Baked();
			for (std::uint32_t h = 0; h < level.heightmaps.size(); ++h)
			{
				const auto& heightmap = level.heightmaps[h];
				const auto& r = heightmap.record;
				const int cells = static_cast<int>(r.chunkCells);
				const double spacing = std::max(r.spacing[0], r.spacing[1]);
				std::unordered_map<std::uint64_t, std::int32_t> index;
				std::vector<std::int32_t> current;
				std::unordered_map<std::int32_t, NodeLight> lights;
				std::unordered_map<std::int32_t, std::vector<double>> totals;
				auto place = [&](GroundNode& node, double gx0, double gy0) {
					node.corner = heightmap.Point(gx0, gy0, 0.0);
					node.size = static_cast<double>(cells) * spacing * static_cast<double>(1ll << node.level);
					// up to the surfaces of the seas over it, which show where the seabed is out of view
					level.liquidCells.Near(node.bounds.min.x, node.bounds.min.y, node.bounds.max.x, node.bounds.max.y, [&](std::uint32_t index) {
						const auto& sea = level.liquids[index];
						if (!SeaOver(level, sea, node.bounds.min.x, node.bounds.min.y, node.bounds.max.x, node.bounds.max.y, node.bounds.min.z))
							return;
						node.bounds.max.z = std::max(node.bounds.max.z, level.HighestOf(sea));
						node.seas.push_back(index);
					});
				};
				// the leaves
				for (std::uint32_t c = r.chunkFirst; c < r.chunkFirst + r.chunksX * r.chunksY; ++c)
				{
					const auto& chunk = level.chunks[c];
					if (chunk.record.flags & gmxmap::ChunkEmpty)
						continue;
					GroundNode node;
					node.heightmap = h;
					node.x = chunk.record.x;
					node.y = chunk.record.y;
					node.bounds = chunk.bounds;
					node.top = chunk.bounds.max.z;
					place(node, static_cast<double>(node.x) * cells, static_cast<double>(node.y) * cells);
					std::vector<double> sums(heightmap.slots.size(), 0.0);
					const auto& points = chunk.view.levels[0];
					for (std::uint32_t j = 0; j < points.side; ++j)
						for (std::uint32_t i = 0; i < points.side; ++i)
							for (int k = 0; k < chunk.view.slotCount; ++k)
								sums[chunk.view.slots[k]] += points.Amount(k, i, j);
					PickSlots(node, sums);
					auto n = static_cast<std::int32_t>(ground.nodes.size());
					const auto& lightmap = c < level.light.lightmaps.chunks.size() ? level.light.lightmaps.chunks[c] : gmxmap::Lightmap{};
					if (baked && !lightmap.luxels.empty() && lightmap.width > 1)
					{
						Page full = BlockOf(lightmap);
						auto at = packed.Add(full, lightmap.MapCount());
						node.lightPage = static_cast<int>(at.page);
						node.lightX = at.x;
						node.lightY = at.y;
						node.lightPerCell = (lightmap.width - 1.0) / cells;
						node.mapWidth = lightmap.bumped ? at.mapWidth : 0;
						// the flat map is all a coarser node reads
						NodeLight light{Page{lightmap.width, lightmap.height, {}}, node.lightPerCell};
						light.block.texels.reserve(static_cast<std::size_t>(lightmap.width) * lightmap.height);
						for (int y = 0; y < lightmap.height; ++y)
							for (int x = 0; x < lightmap.width; ++x)
								light.block.texels.push_back(full.texels[static_cast<std::size_t>(y) * full.width + static_cast<std::size_t>(x)]);
						lights.emplace(n, std::move(light));
					}
					totals.emplace(n, std::move(sums));
					ground.nodes.push_back(node);
					index.emplace(NodeKey(0, node.x, node.y), n);
					current.push_back(n);
				}
				if (current.empty())
					continue;

				for (int levelIndex = 1;; ++levelIndex)
				{
					auto levelEnd = ground.nodes.size();
					std::unordered_map<std::uint64_t, int> parents;
					for (auto n : current)
						++parents[NodeKey(levelIndex, ground.nodes[static_cast<std::size_t>(n)].x >> 1, ground.nodes[static_cast<std::size_t>(n)].y >> 1)];
					// up to the chunks' coarsest copies, or where nothing merges any more
					if (levelIndex > static_cast<int>(r.lodCount) || current.size() <= 1 || parents.size() == current.size())
					{
						ground.roots.insert(ground.roots.end(), current.begin(), current.end());
						break;
					}
					for (auto n : current)
					{
						auto child = ground.nodes[static_cast<std::size_t>(n)];
						std::int32_t px = child.x >> 1, py = child.y >> 1;
						auto [found, added] = index.try_emplace(NodeKey(levelIndex, px, py), static_cast<std::int32_t>(ground.nodes.size()));
						if (added)
						{
							GroundNode parent;
							parent.level = levelIndex;
							parent.x = px;
							parent.y = py;
							parent.heightmap = h;
							parent.bounds = child.bounds;
							parent.top = child.top;
							ground.nodes.push_back(parent);
							totals.emplace(found->second, std::vector<double>(heightmap.slots.size(), 0.0));
						}
						auto& parent = ground.nodes[static_cast<std::size_t>(found->second)];
						parent.children[static_cast<std::size_t>((child.x & 1) | ((child.y & 1) << 1))] = n;
						for (std::size_t axis = 0; axis < 3; ++axis)
						{
							parent.bounds.min[axis] = std::min(parent.bounds.min[axis], child.bounds.min[axis]);
							parent.bounds.max[axis] = std::max(parent.bounds.max[axis], child.bounds.max[axis]);
						}
						parent.top = std::max(parent.top, child.top);
						auto& sums = totals[found->second];
						const auto& childSums = totals[n];
						for (std::size_t s = 0; s < sums.size(); ++s)
							sums[s] += childSums[s];
					}
					const double points = static_cast<double>(cells) * static_cast<double>(1ll << levelIndex);
					for (auto n = levelEnd; n < ground.nodes.size(); ++n)
					{
						auto& node = ground.nodes[n];
						place(node, node.x * points, node.y * points);
						PickSlots(node, totals[static_cast<std::int32_t>(n)]);
					}
					// a coarser node's light without its bump maps: each vertex the light below around it, weighted 1 2 1 each
					// way, as a mip is made: point samples of the ground under a road, in its shadow, would spread it over the
					// coarse cells
					if (baked)
					{
						const double lowerStep = static_cast<double>(1ll << (levelIndex - 1));
						const double lowerPoints = points * 0.5;
						auto lightBelow = [&](double gx, double gy, math::Vector3d& out) {
							auto bx = static_cast<std::int64_t>(std::floor(gx / lowerPoints)), by = static_cast<std::int64_t>(std::floor(gy / lowerPoints));
							// a point on a node's edge is in either
							for (int k = 0; k < 4; ++k)
							{
								auto nx = bx - (k & 1), ny = by - (k >> 1);
								auto found = index.find(NodeKey(levelIndex - 1, static_cast<std::int32_t>(nx), static_cast<std::int32_t>(ny)));
								if (found == index.end())
									continue;
								auto light = lights.find(found->second);
								if (light == lights.end())
									continue;
								if (NodeLightAt(light->second, nx * lowerPoints, ny * lowerPoints, gx, gy, out))
									return true;
							}
							return false;
						};
						std::vector<NodeLight> blocks(ground.nodes.size() - levelEnd);
						std::vector<std::size_t> order(blocks.size());
						std::iota(order.begin(), order.end(), std::size_t{0});
						std::for_each(std::execution::par, order.begin(), order.end(), [&](std::size_t k) {
							const auto& node = ground.nodes[levelEnd + k];
							const double step = lowerStep * 2.0;
							Page block{cells + 1, cells + 1, {}};
							block.texels.resize(static_cast<std::size_t>(block.width) * block.height);
							constexpr double Weights[3] = {1.0, 2.0, 1.0};
							for (int j = 0; j <= cells; ++j)
							{
								for (int i = 0; i <= cells; ++i)
								{
									math::Vector3d sum{}, value{};
									double weight = 0.0;
									for (int dy = -1; dy <= 1; ++dy)
									{
										for (int dx = -1; dx <= 1; ++dx)
										{
											if (!lightBelow(node.x * points + i * step + dx * lowerStep, node.y * points + j * step + dy * lowerStep, value))
												continue;
											double w = Weights[dx + 1] * Weights[dy + 1];
											sum += value * w;
											weight += w;
										}
									}
									if (weight > 0.0)
										block.texels[static_cast<std::size_t>(j) * block.width + static_cast<std::size_t>(i)] = (sum / weight).ToFloat();
								}
							}
							blocks[k] = NodeLight{std::move(block), 1.0 / step};
						});
						for (std::size_t k = 0; k < blocks.size(); ++k)
						{
							auto& node = ground.nodes[levelEnd + k];
							auto at = packed.Add(blocks[k].block);
							node.lightPage = static_cast<int>(at.page);
							node.lightX = at.x;
							node.lightY = at.y;
							node.lightPerCell = 1.0;
							node.mapWidth = 0;
							lights.emplace(static_cast<std::int32_t>(levelEnd + k), std::move(blocks[k]));
						}
					}
					current.clear();
					for (auto n = levelEnd; n < ground.nodes.size(); ++n)
						current.push_back(static_cast<std::int32_t>(n));
				}
			}
		}

		/// A node's mesh: its cells from its chunks' copies at its level, and skirts hanging from its edges that hide the cracks
		/// against coarser neighbours
		void MakeGroundMesh(State& state, void* context, const level::Level& level, const Graphics& graphics, GroundNode& node)
		{
			const auto& heightmap = level.heightmaps[node.heightmap];
			const auto& r = heightmap.record;
			const auto cells = static_cast<std::int64_t>(r.chunkCells);
			const int lod = node.level;
			std::int64_t step = 1ll << lod;
			auto* material = WorldMaterial(state, gmxmap::BlendMaterialName(level.name, node.heightmap, node.slots.data(), node.slotCount));
			if (!material)
				return;
			if (GroundVertices(r.chunkCells) > MeshVertexLimit)
				return;
			double texelSize = r.texelSize > 0.0 ? r.texelSize : 1.0;
			double textureWidth = std::max(1, Virtual<int (*)(void*)>(material, layout.mappingWidthSlot)(material));
			double textureHeight = std::max(1, Virtual<int (*)(void*)>(material, layout.mappingHeightSlot)(material));
			std::int64_t baseX = node.x * cells * step, baseY = node.y * cells * step;
			double originU = std::floor(baseX * r.spacing[0] / texelSize / textureWidth) * textureWidth;
			double originV = std::floor(-baseY * r.spacing[1] / texelSize / textureHeight) * textureHeight;
			auto point = [&](std::int64_t i, std::int64_t j) { return PointAt(level, heightmap, lod, baseX + i * step, baseY + j * step); };
			auto height = [&](std::int64_t i, std::int64_t j, double fallback) {
				auto at = point(i, j);
				return at.chunk ? HeightAt(level, at, lod) : fallback;
			};
			// a chunk's own slot for each slot the node draws
			auto amounts = [&](const GroundPoint& at, std::array<double, 4>& out) {
				double sum = 0.0;
				for (int k = 0; k < node.slotCount; ++k)
				{
					out[static_cast<std::size_t>(k)] = 0.0;
					for (int s = 0; s < at.chunk->view.slotCount; ++s)
					{
						if (at.chunk->view.slots[s] == node.slots[static_cast<std::size_t>(k)])
							out[static_cast<std::size_t>(k)] = at.chunk->view.levels[static_cast<std::size_t>(lod)].Amount(s, at.i, at.j);
					}
					sum += out[static_cast<std::size_t>(k)];
				}
				if (sum <= 0.0)
					out = {1.0, 0.0, 0.0, 0.0};
				else
					for (auto& a : out)
						a /= sum;
			};
			auto n = static_cast<int>(cells + 1);
			const double cellX = r.spacing[0] * static_cast<double>(step), cellY = r.spacing[1] * static_cast<double>(step);
			std::vector<Vertex> vertices;
			std::vector<std::uint16_t> indices;
			std::vector<bool> present(static_cast<std::size_t>(n) * n);
			for (int j = 0; j < n; ++j)
			{
				for (int i = 0; i < n; ++i)
				{
					auto at = point(i, j);
					present[static_cast<std::size_t>(j) * n + i] = at.chunk != nullptr;
					double h = at.chunk ? HeightAt(level, at, lod) : node.bounds.min.z;
					Vertex out;
					auto world = heightmap.Point(static_cast<double>(baseX + i * step), static_cast<double>(baseY + j * step), h);
					out.position = (world - node.corner).ToFloat();
					double dx = (height(i + 1, j, h) - height(i - 1, j, h)) / (2.0 * cellX);
					double dy = (height(i, j + 1, h) - height(i, j - 1, h)) / (2.0 * cellY);
					auto up = math::Normalized(math::Vector3d{-dx, -dy, 1.0});
					out.normal = (heightmap.axes[0] * up.x + heightmap.axes[1] * up.y + heightmap.axes[2] * up.z).ToFloat();
					out.base[0] = static_cast<float>((baseX + i * step) * r.spacing[0] / texelSize - originU);
					out.base[1] = static_cast<float>(-(baseY + j * step) * r.spacing[1] / texelSize - originV);
					if (node.lightPage != NoPage)
					{
						auto [pageWidth, pageHeight] = graphics.pageSizes[static_cast<std::size_t>(node.lightPage)];
						out.lightmap[0] = static_cast<float>((node.lightX + i * node.lightPerCell + 0.5) / pageWidth);
						out.lightmap[1] = static_cast<float>((node.lightY + j * node.lightPerCell + 0.5) / pageHeight);
						out.lightmapOffset = static_cast<float>(node.mapWidth) / static_cast<float>(pageWidth);
					}
					if (at.chunk && node.slotCount > 1)
					{
						// as Lightmapped_4WayBlend lays its textures: each over those before it by its weight
						std::array<double, 4> f{};
						amounts(at, f);
						std::array<double, 4> w{};
						double left = 1.0;
						for (int k = node.slotCount - 1; k >= 1; --k)
						{
							w[static_cast<std::size_t>(k)] = left > 1e-6 ? std::clamp(f[static_cast<std::size_t>(k)] / left, 0.0, 1.0) : 0.0;
							left *= 1.0 - w[static_cast<std::size_t>(k)];
						}
						auto byte = [](double v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
						out.specular = (byte(w[3]) << 24) | (byte(w[1]) << 8) | byte(w[2]);
					}
					vertices.push_back(out);
				}
			}
			auto vertex = [n](int i, int j) { return static_cast<std::uint16_t>(j * n + i); };
			// how far down the skirts go: as deep as the node's ground rises, at most a cell
			double skirtDepth = std::min(std::max(cellX, cellY), node.bounds.max.z - node.bounds.min.z + 64.0);
			auto hole = [&](int i, int j) {
				auto corner = point(i, j);
				return corner.chunk && corner.chunk->view.levels[static_cast<std::size_t>(lod)].Hole(corner.i, corner.j);
			};
			for (int j = 0; j + 1 < n; ++j)
			{
				for (int i = 0; i + 1 < n; ++i)
				{
					auto at = [&](int a, int b) { return present[static_cast<std::size_t>(b) * n + a]; };
					if (!at(i, j) || !at(i + 1, j) || !at(i, j + 1) || !at(i + 1, j + 1) || hole(i, j))
						continue;
					// clockwise seen from above
					indices.insert(indices.end(), {vertex(i, j), vertex(i + 1, j + 1), vertex(i + 1, j), vertex(i, j), vertex(i, j + 1),
						vertex(i + 1, j + 1)});
				}
			}
			node.topIndices = static_cast<int>(indices.size());
			// skirts: each edge's vertices again lower, faces both ways. None across a hole
			auto skirt = [&](int i0, int j0, int di, int dj) {
				for (int k = 0; k + 1 < n; ++k)
				{
					int ai = i0 + di * k, aj = j0 + dj * k, bi = ai + di, bj = aj + dj;
					if (!present[static_cast<std::size_t>(aj) * n + ai] || !present[static_cast<std::size_t>(bj) * n + bi] || hole(std::min(ai, n - 2), std::min(aj, n - 2)))
						continue;
					auto top0 = vertex(ai, aj), top1 = vertex(bi, bj);
					auto low0 = static_cast<std::uint16_t>(vertices.size());
					for (auto from : {top0, top1})
					{
						auto lowered = vertices[from];
						lowered.position.z -= static_cast<float>(skirtDepth);
						vertices.push_back(lowered);
					}
					auto low1 = static_cast<std::uint16_t>(low0 + 1);
					indices.insert(indices.end(), {top0, top1, low1, top0, low1, low0, top0, low1, top1, top0, low0, low1});
				}
			};
			skirt(0, 0, 1, 0);
			skirt(0, n - 1, 1, 0);
			skirt(0, 0, 0, 1);
			skirt(n - 1, 0, 0, 1);
			if (indices.empty())
				return;
			Tangents(vertices, indices);
			platform::DeviceMemoryTag tag("ground meshes");
			node.mesh = MakeMesh(context, material, vertices, indices);
			if (node.mesh)
			{
				Virtual<void (*)(void*)>(material, layout.materialAddRefSlot)(material);
				node.drawnMaterial = material;
			}
		}

		/// A heightmap's rectangle seen from above, when it lies flat along the world's axes
		std::optional<Square> FlatFootprint(const level::Heightmap& heightmap)
		{
			const auto& x = heightmap.axes[0];
			const auto& y = heightmap.axes[1];
			bool flat = heightmap.upright && heightmap.axes[2].z > 0.9999;
			bool alongAxes = (std::abs(x.x) > 0.9999 && std::abs(y.y) > 0.9999) || (std::abs(x.y) > 0.9999 && std::abs(y.x) > 0.9999);
			if (!flat || !alongAxes)
				return std::nullopt;
			auto a = heightmap.Point(0.0, 0.0, 0.0);
			auto b = heightmap.Point(heightmap.record.pointsX - 1.0, heightmap.record.pointsY - 1.0, 0.0);
			return Square{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
		}

		/// What's left of squares with cut taken out of them
		std::vector<Square> Without(const std::vector<Square>& squares, const Square& cut)
		{
			std::vector<Square> out;
			for (const auto& s : squares)
			{
				if (cut.x0 >= s.x1 || cut.x1 <= s.x0 || cut.y0 >= s.y1 || cut.y1 <= s.y0)
				{
					out.push_back(s);
					continue;
				}
				// the strips below and above the cut, then the pieces left and right of it between them
				double y0 = std::max(s.y0, cut.y0), y1 = std::min(s.y1, cut.y1);
				if (cut.y0 > s.y0)
					out.push_back({s.x0, s.y0, s.x1, cut.y0});
				if (cut.y1 < s.y1)
					out.push_back({s.x0, cut.y1, s.x1, s.y1});
				if (cut.x0 > s.x0)
					out.push_back({s.x0, y0, cut.x0, y1});
				if (cut.x1 < s.x1)
					out.push_back({cut.x1, y0, s.x1, y1});
			}
			return out;
		}

		/// The surfaces of the seas over a node's ground: quads over the part of its box each covers, and the same facing down
		/// with its underside material. Not where a later heightmap is on top, or past its own heightmap's edges, when they lie
		/// flat along the world's axes: the seas there are the other heightmap's to draw
		void MakeSeaMeshes(State& state, void* context, const level::Level& level, GroundNode& node)
		{
			if (!node.waters.empty())
				return;
			math::Vector3d corner{node.bounds.min.x, node.bounds.min.y, 0.0};
			const double sizeX = node.bounds.max.x - node.bounds.min.x, sizeY = node.bounds.max.y - node.bounds.min.y;
			std::vector<Square> own{{corner.x, corner.y, corner.x + sizeX, corner.y + sizeY}};
			if (node.heightmap < level.heightmaps.size())
			{
				if (auto footprint = FlatFootprint(level.heightmaps[node.heightmap]))
				{
					own[0] = {std::max(own[0].x0, footprint->x0), std::max(own[0].y0, footprint->y0), std::min(own[0].x1, footprint->x1),
						std::min(own[0].y1, footprint->y1)};
				}
				for (std::size_t later = node.heightmap + 1; later < level.heightmaps.size(); ++later)
				{
					if (auto footprint = FlatFootprint(level.heightmaps[later]))
						own = Without(own, *footprint);
				}
			}
			level.liquidCells.Near(corner.x, corner.y, corner.x + sizeX, corner.y + sizeY, [&](std::uint32_t area) {
				const auto& sea = level.liquids[area];
				if (!SeaOver(level, sea, corner.x, corner.y, corner.x + sizeX, corner.y + sizeY, node.bounds.min.z))
					return;
				const bool whole = own.size() == 1 && own[0].x0 == corner.x && own[0].y0 == corner.y && own[0].x1 == corner.x + sizeX && own[0].y1 == corner.y + sizeY &&
					sea.Over(own[0].x0, own[0].y0, own[0].x1, own[0].y1) == liquid::Area::Cover::All;
				std::vector<liquid::Piece> pieces;
				for (const auto& s : own)
				{
					const auto in = sea.In(s.x0, s.y0, s.x1, s.y1);
					pieces.insert(pieces.end(), in.begin(), in.end());
				}
				// as many as one mesh's indices reach
				if (pieces.size() > 16384)
					pieces.resize(16384);
				if (pieces.empty())
					return;
				std::shared_ptr<WaterPiece[]> kept(new WaterPiece[pieces.size()]);
				partition::Bounds bounds{{pieces[0][0][0], pieces[0][0][1], sea.surface}, {pieces[0][0][0], pieces[0][0][1], sea.surface}};
				for (std::size_t i = 0; i < pieces.size(); ++i)
				{
					for (std::size_t k = 0; k < 4; ++k)
					{
						const auto [x, y] = pieces[i][k];
						kept[i][k][0] = static_cast<float>(x - node.corner.x);
						kept[i][k][1] = static_cast<float>(y - node.corner.y);
						bounds.min = {std::min(bounds.min.x, x), std::min(bounds.min.y, y), sea.surface};
						bounds.max = {std::max(bounds.max.x, x), std::max(bounds.max.y, y), sea.surface};
					}
				}
				for (bool underside : {false, true})
				{
					auto materialIndex = underside ? sea.undersideMaterial : sea.surfaceMaterial;
					if (materialIndex == gmxmap::NoIndex)
						continue;
					auto* material = WorldMaterial(state, level.MaterialName(materialIndex));
					if (!material)
						continue;
					double textureWidth = std::max(1, Virtual<int (*)(void*)>(material, layout.mappingWidthSlot)(material));
					double textureHeight = std::max(1, Virtual<int (*)(void*)>(material, layout.mappingHeightSlot)(material));
					double originU = std::floor(corner.x / SeaTexelSize / textureWidth) * textureWidth;
					double originV = std::floor(-corner.y / SeaTexelSize / textureHeight) * textureHeight;
					std::vector<Vertex> vertices;
					std::vector<std::uint16_t> indices;
					for (const auto& piece : pieces)
					{
						auto first = static_cast<std::uint16_t>(vertices.size());
						for (const auto& [x, y] : piece)
						{
							Vertex vertex;
							vertex.position = (math::Vector3d{x, y, sea.surface} - node.corner).ToFloat();
							vertex.normal = {0.0f, 0.0f, underside ? -1.0f : 1.0f};
							vertex.base[0] = static_cast<float>(x / SeaTexelSize - originU);
							vertex.base[1] = static_cast<float>(-y / SeaTexelSize - originV);
							vertices.push_back(vertex);
						}
						// clockwise from the side it faces
						for (int k : underside ? std::array{0, 1, 2, 0, 2, 3} : std::array{0, 2, 1, 0, 3, 2})
							indices.push_back(static_cast<std::uint16_t>(first + k));
					}
					Tangents(vertices, indices);
					platform::DeviceMemoryTag tag("sea meshes");
					auto* mesh = MakeMesh(context, material, vertices, indices);
					if (!mesh)
						continue;
					Virtual<void (*)(void*)>(material, layout.materialAddRefSlot)(material);
					node.waters.push_back({mesh, material, sea.surface, sea.body, kept, static_cast<int>(pieces.size()), bounds, whole, underside});
				}
			});
		}

		/// Its surface as it stands now
		double SurfaceOf(const State& state, const WaterMesh& water)
		{
			return water.surface + (state.level ? state.level->RiseOf(water.body) : 0.0);
		}

		bool Gone(const State& state, const WaterMesh& water)
		{
			return state.level && state.level->Gone(water.body);
		}

		/// What the entity that moves a liquid says of how it looks. Null for nothing
		const liquid::Look* LookOf(const level::Level& level, std::uint32_t body)
		{
			return level.liquidMoves ? level.liquidMoves->LookOf(body) : nullptr;
		}

		/// Its surface's material, the one it's made with for a look without one
		std::string MaterialOf(const level::Level& level, std::uint32_t body, std::uint32_t made)
		{
			const auto* look = LookOf(level, body);
			return look && !look->material.empty() ? look->material : level.MaterialName(made);
		}

		void* MaterialOf(State& state, const WaterMesh& water)
		{
			const auto* look = state.level ? LookOf(*state.level, water.body) : nullptr;
			return look && !look->material.empty() ? WorldMaterial(state, look->material) : water.material;
		}

		/// As SeaSeenFrom has it: at the water's height it's in it
		bool UnderSurface(const State& state, const WaterMesh& water, const math::Vector3d& eye)
		{
			return eye.z <= SurfaceOf(state, water);
		}

		/// Which water's surface can be seen from below: what the eye's in, what's near it, and all of it from under the ground.
		/// The ground's in front of any other that's higher than the eye
		class SeenFromBelow
		{
		public:
			SeenFromBelow(const State& state, const math::Vector3d& eye) : state_(state), eye_(eye), all_(!state.level || state.level->UnderGround(eye))
			{
				if (all_)
					return;
				const auto& level = *state.level;
				level.liquidCells.Near(eye.x, eye.y, eye.x, eye.y, [&](std::uint32_t area) {
					const auto& sea = level.liquids[area];
					if (eye.z >= sea.bottom && eye.z <= level.SurfaceOf(sea) && sea.Inside(eye.x, eye.y))
						in_.push_back(sea.body);
				});
			}

			bool operator()(const WaterMesh& water) const
			{
				constexpr double Around = 8192.0;
				const double surface = SurfaceOf(state_, water);
				if (eye_.z > surface)
					return false;
				if (all_ || std::ranges::contains(in_, water.body))
					return true;
				auto bounds = water.bounds;
				bounds.min.z = bounds.max.z = surface;
				return partition::DistanceTo(bounds, eye_) < Around;
			}

		private:
			const State& state_;
			math::Vector3d eye_;
			bool all_;
			std::vector<std::uint32_t> in_;
		};

		/// How much higher a surface is drawn that's this far over the eye. The near plane would cut a hole into it
		double LiftOver(double over)
		{
			constexpr double Nearest = 16.0;
			return HostNow().ShaderApi() ? std::max(Nearest - over, 0.0) : 0.0;
		}

		/// Water's surface isn't cut at its own height while one is there
		class FromUnder
		{
		public:
			explicit FromUnder(bool on) : api_(on ? HostNow().ShaderApi() : nullptr)
			{
				if (api_)
					QueueOnRenderThread([api = api_] { api->SetWaterFromUnder(true); });
			}
			~FromUnder()
			{
				if (api_)
					QueueOnRenderThread([api = api_] { api->SetWaterFromUnder(false); });
			}
			FromUnder(const FromUnder&) = delete;
			FromUnder& operator=(const FromUnder&) = delete;

		private:
			IGmxShaderApi* api_;
		};

		/// Whether it's one DrawWater draws, for an eye over it
		bool LeftToWater(State& state, const WaterMesh& water, const math::Vector3d& eye)
		{
			return !state.graphics->orthographic && !water.underside && !UnderSurface(state, water, eye) && DrawsWater(MaterialOf(state, water));
		}

		/// The river an eye in the world is in
		std::optional<liquid::Place> RiverOver(const level::Level& level, const math::Vector3d& at)
		{
			liquid::Place place;
			if (level.rivers.Empty() || !level.RiverAt(at.x, at.y, at.z, place) || at.z > place.surface || at.z < place.surface - place.depth || level.UnderGround(at))
				return std::nullopt;
			return place;
		}

		/// The surfaces of the rivers round an eye that's in one, facing down, with their underside materials
		void DrawRiversFromUnder(State& state, void* c, const math::Vector3d& frame, const math::Vector3d& eye)
		{
			constexpr double Around = 8192.0;
			const auto river = state.level ? RiverOver(*state.level, eye) : std::nullopt;
			if (!river)
				return;
			const auto& level = *state.level;
			const double lift = LiftOver(river->surface - eye.z);
			const FromUnder uncut(true);
			level.rivers.Near({{eye.x - Around, eye.y - Around, eye.z - Around}, {eye.x + Around, eye.y + Around, eye.z + Around}}, [&](const liquid::Surface& surface) {
				auto& undersides = state.graphics->riverUndersides[&surface];
				const auto& corner = surface.Corner();
				const auto& made = surface.Made();
				if (undersides.empty() && made.corners.size() <= 65536)
				{
					std::map<std::uint32_t, std::vector<std::uint16_t>> indices;
					for (const auto& triangle : made.triangles)
					{
						const auto under = level.liquidBodies[triangle.body].under;
						if (under < 0)
							continue;
						// clockwise from under it
						auto& to = indices[triangle.body];
						for (const auto c_ : triangle.corners)
							to.push_back(static_cast<std::uint16_t>(c_));
					}
					for (const auto& [body, own] : indices)
					{
						auto* material = WorldMaterial(state, level.MaterialName(static_cast<std::uint32_t>(level.liquidBodies[body].under)));
						if (!material)
							continue;
						const double textureWidth = std::max(1, Virtual<int (*)(void*)>(material, layout.mappingWidthSlot)(material));
						const double textureHeight = std::max(1, Virtual<int (*)(void*)>(material, layout.mappingHeightSlot)(material));
						const double originU = std::floor(corner[0] / SeaTexelSize / textureWidth) * textureWidth, originV = std::floor(-corner[1] / SeaTexelSize / textureHeight) * textureHeight;
						std::vector<Vertex> vertices;
						for (const auto& at : made.corners)
						{
							Vertex vertex;
							vertex.position = {at.x, at.y, at.z};
							vertex.normal = {0.0f, 0.0f, -1.0f};
							vertex.base[0] = static_cast<float>((corner[0] + at.x) / SeaTexelSize - originU);
							vertex.base[1] = static_cast<float>(-(corner[1] + at.y) / SeaTexelSize - originV);
							vertices.push_back(vertex);
						}
						Tangents(vertices, own);
						platform::DeviceMemoryTag tag("river undersides");
						auto* mesh = MakeMesh(c, material, vertices, own);
						if (!mesh)
							continue;
						Virtual<void (*)(void*)>(material, layout.materialAddRefSlot)(material);
						undersides.push_back({mesh, material, body});
					}
				}
				const auto offset = math::Vector3d{corner[0], corner[1], corner[2]} - frame;
				for (const auto& underside : undersides)
				{
					if (level.Gone(underside.body))
						continue;
					Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, underside.material, nullptr);
					Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
					Virtual<void (*)(void*, float, float, float)>(c, layout.translateSlot)(c, static_cast<float>(offset.x), static_cast<float>(offset.y), static_cast<float>(offset.z + level.RiseOf(underside.body) + lift));
					Virtual<void (*)(void*, int, int)>(underside.mesh, DrawSlot)(underside.mesh, -1, 0);
					Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
				}
			});
		}

		/// Leaves what it can of the water over the nodes drawn in this view to DrawWater. False when there's more
		bool LeaveWaters(State& state, const math::Vector3d& frame, const math::Vector3d& eye, const std::function<bool(const partition::Bounds&)>& visible)
		{
			ProfileTimer timer(ProfilePart::Water);
			std::vector<WaterLevel> levels;
			bool all = !state.level || !RiverOver(*state.level, eye);
			const SeenFromBelow fromBelow(state, eye);
			const auto& ground = state.graphics->ground;
			for (auto n : ground.watered)
			{
				const auto& node = ground.nodes[static_cast<std::size_t>(n)];
				for (const auto& water : node.waters)
				{
					if (Gone(state, water))
						continue;
					if (!LeftToWater(state, water, eye))
					{
						all = all && !(water.underside ? fromBelow(water) : !UnderSurface(state, water, eye));
						continue;
					}
					const auto* look = state.level ? LookOf(*state.level, water.body) : nullptr;
					const double surface = SurfaceOf(state, water);
					auto bounds = water.bounds;
					bounds.min.z = surface - 1.0;
					bounds.max.z = surface + 1.0;
					if (visible(bounds))
						levels.push_back({MaterialOf(state, water), water.pieces, water.pieceCount, {node.corner.x, node.corner.y, surface}, look ? look->color : std::nullopt});
				}
			}
			std::vector<WaterRun> runs;
			if (state.graphics->rivers && state.level && !state.graphics->orthographic)
			{
				std::map<void*, bool> drawn;
				state.graphics->rivers->Pick(eye, frame, visible, [&](std::uint32_t index, std::uint32_t body) {
					auto* material = WorldMaterial(state, MaterialOf(*state.level, body, index));
					const auto [at, added] = drawn.try_emplace(material);
					if (added)
						at->second = DrawsWater(material);
					return at->second ? material : nullptr;
				}, runs);
			}
			timer.count = static_cast<long long>(levels.size() + runs.size());
			KeepWater(std::move(levels), std::move(runs), frame);
			return all;
		}

		/// The water over the nodes drawn in this view, the side the eye is on
		void DrawWaters(State& state, void* c, const math::Vector3d& frame, const math::Vector3d& eye)
		{
			auto& ground = state.graphics->ground;
			const SeenFromBelow fromBelow(state, eye);
			std::optional<FromUnder> uncut;
			for (auto n : ground.watered)
			{
				const auto& node = ground.nodes[static_cast<std::size_t>(n)];
				auto offset = node.corner - frame;
				for (const auto& water : node.waters)
				{
					if (Gone(state, water) || !(water.underside ? fromBelow(water) : !UnderSurface(state, water, eye)) || LeftToWater(state, water, eye))
						continue;
					if (!water.underside)
						uncut.reset();
					else if (!uncut)
						uncut.emplace(true);
					const double lift = water.underside ? LiftOver(SurfaceOf(state, water) - eye.z) : 0.0;
					Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, water.material, nullptr);
					Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
					Virtual<void (*)(void*, float, float, float)>(c, layout.translateSlot)(c, static_cast<float>(offset.x), static_cast<float>(offset.y),
						static_cast<float>(offset.z + SurfaceOf(state, water) - water.surface + lift));
					Virtual<void (*)(void*, int, int)>(water.mesh, DrawSlot)(water.mesh, -1, 0);
					Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
				}
			}
		}

		/// The most ViewZoom gets: past it a view along the ground has more in it than it had zoomed out
		constexpr double MostZoom = 8.0;

		/// How many times bigger things are in the view being drawn than at the game's usual field of view: what's drawn by
		/// distance goes by that much less of it. 1 when they're no bigger
		double ViewZoom()
		{
			auto toClip = CurrentViewProjection();
			if (!toClip)
				return 1.0;
			const auto& m = *toClip;
			auto length = [&](std::size_t row) { return std::sqrt(double(m[row]) * m[row] + double(m[row + 1]) * m[row + 1] + double(m[row + 2]) * m[row + 2]); };
			// one with no perspective has no w
			if (length(12) < 0.5)
				return 1.0;
			return std::clamp(length(4) / UsualHeightScale(), 1.0, MostZoom);
		}

		/// -gmx_lod_scale: how many times further than built for the LOD's nodes switch to their children. 1 by default
		double LodScale()
		{
			static const double scale = [] {
				auto value = platform::LaunchOptionValue("-gmx_lod_scale");
				double parsed = value ? std::atof(value->c_str()) : 0.0;
				return parsed > 0.0 ? parsed : 1.0;
			}();
			return scale;
		}

		/// Water's reflections and refractions switch to coarser nodes at this share of the distance
		constexpr double WaterLodScale = 0.25;
		/// The same for the depth past the split, which only hides the engine's entities out there
		constexpr double DepthLodScale = 0.25;
		/// Within this times its switch distance, what a node gives way to is asked for
		constexpr double LodAhead = 1.5;

		double BoxDistance(const math::Vector3d& point, const partition::Bounds& box)
		{
			double sum = 0.0;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				double outside = std::max({box.min[axis] - point[axis], 0.0, point[axis] - box.max[axis]});
				sum += outside * outside;
			}
			return std::sqrt(sum);
		}

		/// The world's opaque meshes by the LOD tree, from its root: a node as its own meshes once the eye is further than its
		/// switch distance times scale from it, else its children, and a level 1 node's tiles near the eye once they're made
		void DrawLod(const level::Level& level, const Graphics& graphics, const math::Vector3d& eye, double scale,
			const std::function<bool(const partition::Bounds&)>& visible, const std::function<void(const Drawn&)>& draw)
		{
			auto ready = [&](const std::vector<std::uint32_t>& list) {
				bool all = true;
				for (auto i : list)
					all = DrawnReady(graphics, graphics.drawn[i]) && all;
				return all;
			};
			std::vector<std::uint32_t> stack{0};
			while (!stack.empty())
			{
				auto n = stack.back();
				stack.pop_back();
				const auto& lod = graphics.lod[n];
				const auto& node = level.lodNodes[n];
				if (lod.bounds.min.x > lod.bounds.max.x || !visible(lod.bounds))
					continue;
				double distance = BoxDistance(eye, lod.bounds);
				if (!lod.own.empty() && distance > node.switchDistance * scale)
				{
					// what's drawn nearer, asked for ahead
					if (distance < node.switchDistance * scale * LodAhead)
					{
						if (node.level <= 1)
							ready(lod.detail);
						for (std::uint32_t c = 0; node.level > 1 && c < node.childCount; ++c)
							ready(graphics.lod[node.firstChild + c].own);
					}
					for (auto i : lod.own)
						draw(graphics.drawn[i]);
					continue;
				}
				if (node.level <= 1)
				{
					// its own meshes until its tiles' are all made
					bool tiles = ready(lod.detail) || lod.own.empty();
					for (auto i : tiles ? lod.detail : lod.own)
						draw(graphics.drawn[i]);
					continue;
				}
				for (std::uint32_t c = 0; c < node.childCount; ++c)
					stack.push_back(node.firstChild + c);
			}
		}

		/// Tiles a side of the squares whose meshes are drawn together, a static mesh for each material and lightmap page
		constexpr std::int64_t MergeTiles = 16;

		struct MergeKey
		{
			std::int64_t x = 0;
			std::int64_t y = 0;
			std::int64_t z = 0;
			void* material = nullptr;
			int page = NoPage;
			std::uint32_t node = NoNode;
			bool lod = false;

			auto operator<=>(const MergeKey&) const = default;
		};

		bool IsOpaque(void* material, const world::Vmt& vmt)
		{
			return !vmt.Flag("$vertexalpha") && !vmt.Flag("$additive") && !Virtual<bool (*)(void*)>(material, layout.isTranslucentSlot)(material) &&
				!Virtual<bool (*)(void*)>(material, layout.isAlphaTestedSlot)(material);
		}

		/// How a material glows, kept in looks. Null for one that doesn't
		const GlowLook* HoldGlow(State& state, GlowLooks& looks, void* material, const std::string& name, const world::Vmt& vmt)
		{
			auto* api = HostNow().ShaderApi();
			auto keys = api && vmt.shader == "lightmappedgeneric" ? world::ReadGlow(vmt) : std::nullopt;
			if (!keys)
				return nullptr;
			const auto file = ReadGameFile("materials/" + keys->mask + ".vtf");
			const auto mask = file ? world::MeasureGlowMask(*file) : std::unexpected(std::string("it isn't there"));
			auto* texture = !mask ? nullptr :
									Virtual<void* (*)(void*, const char*, const char*, bool, int)>(state.materials, layout.findTextureSlot)(state.materials,
										keys->mask.c_str(), "World textures", true, 0);
			auto* device = texture && !Virtual<bool (*)(void*)>(texture, layout.textureIsErrorSlot)(texture) ?
				static_cast<IDirect3DTexture9*>(api->TextureNamed(keys->mask.c_str())) :
				nullptr;
			if (!device)
			{
				Log::Warning("{} doesn't glow, {}: {}", name, keys->mask, mask ? "the material system can't load it" : mask.error());
				return nullptr;
			}
			Virtual<void (*)(void*)>(texture, layout.textureAddRefSlot)(texture);
			auto look = std::make_unique<GlowLook>();
			look->material = material;
			look->proxies = vmt.proxies;
			look->keys = std::move(*keys);
			look->mask = *mask;
			look->texture = texture;
			look->device = device;
			look->numbered = IsOpaque(material, vmt);
			looks.push_back(std::move(look));
			return looks.back().get();
		}

		/// How many of a material's windows are lit, as it says this moment
		float GlowAmount(const GlowLook& look)
		{
			bool found = false;
			auto* var = Virtual<void* (*)(void*, const char*, bool*, bool)>(look.material, layout.findVarSlot)(look.material, "$gmx_glowamount", &found, false);
			const float amount = found && var ? Virtual<float (*)(void*)>(var, layout.varFloatSlot)(var) : 1.0f;
			return std::clamp(amount, 0.0f, 1.0f) * HostNow().GlowAmount();
		}

		GmxGlowConstants GlowConstants(const GlowLook& look)
		{
			GmxGlowConstants out{};
			for (std::size_t i = 0; i < 3; ++i)
				out.colour[i] = look.keys.tint[i] * look.keys.brightness;
			out.colour[3] = GlowAmount(look);
			out.windows[0] = look.mask.windows[0];
			out.windows[1] = look.mask.windows[1];
			out.windows[2] = look.numbered ? 1.0f : 0.0f;
			out.windows[3] = look.keys.light > 0.0f ? HostNow().GlowLight() : 0.0f;
			static_assert(world::GlowSquares == sizeof(out.alphas));
			out.squares[0] = static_cast<float>(look.mask.squares[0]);
			out.squares[1] = static_cast<float>(look.mask.squares[1]);
			std::ranges::copy(look.mask.alphas, out.alphas);
			return out;
		}

		/// For FlatMaterial: what each of the materials glows like from too far off to see its windows
		GmxGlowConstants FarGlowConstants(const std::vector<const GlowLook*>& looks)
		{
			static_assert(world::FarGlows == GMX_FAR_GLOWS);
			GmxGlowConstants out{};
			for (std::size_t k = 1; k < looks.size(); ++k)
			{
				const auto& keys = looks[k]->keys;
				const float bright = keys.brightness * keys.farShare * GlowAmount(*looks[k]);
				for (std::size_t i = 0; i < 3; ++i)
					out.farGlow[k][i] = looks[k]->mask.mean[i] * keys.tint[i] * bright;
				out.farGlow[k][3] = keys.light > 0.0f ? HostNow().GlowLight() : 0.0f;
			}
			return out;
		}

		/// What's drawn while it's there glows
		class Glowing
		{
		public:
			/// amount: how many of its windows are lit, in place of its material's and gmx_glow_amount
			explicit Glowing(const GlowLook* look, std::optional<float> amount = std::nullopt)
			{
				if (!look || !look->device)
					return;
				auto constants = GlowConstants(*look);
				constants.colour[3] = amount.value_or(constants.colour[3]);
				Set(constants, look->device);
			}
			Glowing(const Graphics& graphics, const SweepMaterial& material) : Glowing(material.glow)
			{
				if (material.flat && !graphics.farGlows.empty())
					Set(FarGlowConstants(graphics.farGlows), nullptr);
			}
			~Glowing()
			{
				if (set_)
					QueueOnRenderThread([] { HostNow().ShaderApi()->SetGlow(nullptr, nullptr); });
			}
			Glowing(const Glowing&) = delete;
			Glowing& operator=(const Glowing&) = delete;

		private:
			void Set(const GmxGlowConstants& constants, IDirect3DTexture9* mask)
			{
				set_ = QueueOnRenderThread([constants, mask] { HostNow().ShaderApi()->SetGlow(&constants, mask); });
			}

			bool set_ = false;
		};

		/// Fewer draws of what's see-through, by material and page and then by place: a fence is little to draw and is seen from
		/// everywhere, there's no LOD for it. Those in a square stay in the order they were in
		void SortAndJoin(Graphics& graphics)
		{
			constexpr double Wide = 262144.0;
			// as many as are quickly made into a mesh
			constexpr std::uint32_t MostVertices = 16384;
			using Square = std::pair<double, double>;
			auto square = [](const Drawn& drawn) {
				const auto middle = (drawn.bounds.min + drawn.bounds.max) * 0.5;
				return drawn.translucent ? Square(std::floor(middle.x / Wide), std::floor(middle.y / Wide)) : Square();
			};
			auto move = [](Drawn& drawn, const math::Vector3d& corner) {
				for (auto& piece : drawn.pieces)
					piece.offset = (drawn.corner + math::Vector3d(piece.offset) - corner).ToFloat();
				drawn.corner = corner;
			};
			auto& all = graphics.drawn;
			std::ranges::stable_sort(all, {}, [&](const Drawn& drawn) { return std::tuple(drawn.material, drawn.page, square(drawn)); });
			std::vector<Drawn> joined;
			Square last;
			for (auto& drawn : all)
			{
				const auto its = square(drawn);
				auto* into = joined.empty() ? nullptr : &joined.back();
				if (!into || !drawn.translucent || !into->translucent || drawn.lod || into->lod || drawn.material != into->material || drawn.page != into->page ||
					its != last || into->vertices + drawn.vertices > MostVertices)
				{
					joined.push_back(std::move(drawn));
					last = its;
					continue;
				}
				// from the middle, where the furthest is half as far
				const math::Vector3d corner{(its.first + 0.5) * Wide, (its.second + 0.5) * Wide, into->corner.z};
				if (into->corner != corner)
					move(*into, corner);
				move(drawn, corner);
				into->pieces.insert(into->pieces.end(), drawn.pieces.begin(), drawn.pieces.end());
				into->triangles += drawn.triangles;
				into->vertices += drawn.vertices;
				Grow(into->bounds, drawn.bounds.min);
				Grow(into->bounds, drawn.bounds.max);
				Virtual<void (*)(void*)>(drawn.material, layout.materialReleaseSlot)(drawn.material);
			}
			all = std::move(joined);
			for (std::uint32_t i = 0; i < all.size(); ++i)
			{
				if (all[i].translucent)
					graphics.seeThrough.push_back(i);
			}
		}

		/// A mesh, from corner, into the batch of its key (but its material and page) from keyCorner. A batch that would pass
		/// 16 bit indices is added first
		void Merge(State& state, const level::Level& level, Graphics& graphics, std::map<MergeKey, Planned>& batches, MergeKey key,
			const math::Vector3d& keyCorner, const math::Vector3d& corner, DrawnPiece piece, int page)
		{
			const auto& mesh = MeshOf(level, piece);
			auto* material = WorldMaterial(state, level.MaterialName(mesh.material));
			if (!material || mesh.vertexCount == 0 || mesh.indexCount == 0 || mesh.vertexCount > MeshVertexLimit)
				return;
			// the mapping size precaches the material, which its vertex format needs
			Virtual<int (*)(void*)>(material, layout.mappingWidthSlot)(material);
			if (auto [glow, first] = graphics.glowOf.try_emplace(material); first)
			{
				const auto& name = level.MaterialName(mesh.material);
				const auto vmt = LoadVmt("materials/" + name + ".vmt");
				glow->second = vmt ? HoldGlow(state, graphics.glows, material, name, *vmt) : nullptr;
			}
			key.material = material;
			key.page = page;
			auto [found, added] = batches.try_emplace(key);
			auto& batch = found->second;
			if (added)
				batch.corner = keyCorner;
			if (batch.vertices + mesh.vertexCount > MeshVertexLimit)
				Add(graphics, material, batch, page, key.node, key.lod);
			piece.offset = (corner - batch.corner).ToFloat();
			const auto& bounds = piece.lod ? level.lodMeshBounds[piece.mesh] : level.meshBounds[piece.mesh];
			auto offset = batch.corner + math::Vector3d(piece.offset);
			Grow(batch.bounds, bounds.min + offset);
			Grow(batch.bounds, bounds.max + offset);
			batch.vertices += mesh.vertexCount;
			batch.indices += mesh.indexCount;
			batch.pieces.push_back(piece);
		}

		/// Referenced. Its carrier only when the shader API can draw world meshes with it
		SweepMaterial HoldMaterial(void* material)
		{
			if (!material)
				return {};
			Virtual<void (*)(void*)>(material, layout.materialAddRefSlot)(material);
			// the mapping size precaches the material, which its vertex format needs
			Virtual<int (*)(void*)>(material, layout.mappingWidthSlot)(material);
			SweepMaterial held{material, (Virtual<std::uint64_t (*)(void*)>(material, layout.vertexFormatSlot)(material) & VertexTangents) != 0};
			held.width = static_cast<float>(std::max(1, Virtual<int (*)(void*)>(material, layout.mappingWidthSlot)(material)));
			held.height = static_cast<float>(std::max(1, Virtual<int (*)(void*)>(material, layout.mappingHeightSlot)(material)));
			held.alphaTested = Virtual<bool (*)(void*)>(material, layout.isAlphaTestedSlot)(material);
			return held;
		}

		SweepMaterial HoldMaterial(State& state, void* context, GlowLooks& glows, const std::string& name)
		{
			auto held = HoldMaterial(WorldMaterial(state, name));
			if (!held.material)
				return held;
			// LightmappedGeneric's vertex shader takes a world mesh's place, others' don't
			auto vmt = LoadVmt("materials/" + name + ".vmt");
			if (vmt && vmt->shader == "lightmappedgeneric")
				held.carrier = MakeMesh(context, held.material, std::vector<Vertex>(3), {0, 1, 2});
			held.flat = name == FlatMaterial;
			if (vmt)
			{
				held.opaque = IsOpaque(held.material, *vmt);
				held.glow = HoldGlow(state, glows, held.material, name, *vmt);
			}
			return held;
		}

		GroundSlot GroundSlotOf(State& state, const std::string& name)
		{
			GroundSlot slot;
			if (auto vmt = LoadVmt("materials/" + Normalized(name) + ".vmt"))
				slot.look = world::ReadGroundLook(*vmt);
			if (auto* material = WorldMaterial(state, name))
			{
				slot.width = std::max(1, Virtual<int (*)(void*)>(material, layout.mappingWidthSlot)(material));
				slot.height = std::max(1, Virtual<int (*)(void*)>(material, layout.mappingHeightSlot)(material));
			}
			return slot;
		}

		void Build(State& state, const level::Level& level)
		{
			auto started = std::chrono::steady_clock::now();
			state.resets = HostNow().DeviceResets();
			RenderContext context(state.materials);
			if (!context)
				return;
			auto graphics = std::make_unique<Graphics>();
			const auto& light = level.light;
			int hdrType = HdrType(state);
			// each page made as soon as it's filled, so only the one being filled is held as floats
			Pages packed;
			if (hdrType == 0 && DxtPages())
				packed.align = 4;
			bool pagesMade = true;
			packed.filled = [&](Page& page) {
				int format = Rgba8888;
				auto bits = PageBits(page, hdrType, format);
				page.texels = std::vector<math::Vector3f>();
				if (format == Bgra8888 && DxtPages() && page.width % 4 == 0 && page.height % 4 == 0)
				{
					bits = Dxt1Of(bits, page.width, page.height);
					format = Dxt1;
				}
				auto* texture = pagesMade ? MakePage(state, page, bits, format, hdrType) : nullptr;
				if (!texture)
				{
					pagesMade = false;
					return;
				}
				graphics->pages.push_back(texture);
				graphics->pageSizes.emplace_back(page.width, page.height);
				graphics->light.pageSizes.emplace_back(page.width, page.height);
			};

			std::vector<Page> meshLight(light.Baked() ? level.meshes.size() + level.lodMeshes.size() : 0);
			// held here while the pages are made, each let go of as it's converted
			auto meshLightmaps = light.Baked() ? light.TakeMeshLightmaps() : std::vector<gmxmap::Lightmap>{};
			if (meshLightmaps.size() != level.meshes.size() + level.lodMeshes.size())
				meshLight.clear();
			std::map<MergeKey, Planned> batches;
			// with a LOD tree, tiles' meshes are batched by their level 1 node, which a node further up can be drawn instead of
			bool tree = level.lodNodes.size() > 1;
			std::vector<std::uint32_t> parent(level.lodNodes.size(), NoNode);
			for (std::uint32_t n = 0; n < level.lodNodes.size(); ++n)
			{
				for (std::uint32_t c = 0; c < level.lodNodes[n].childCount; ++c)
					parent[level.lodNodes[n].firstChild + c] = n;
			}
			auto nodeCorner = [&](std::uint32_t n) {
				const auto& node = level.lodNodes[n];
				double width = std::ldexp(level.TileSize(), static_cast<int>(node.level));
				return math::Vector3d{node.index[0] * width, node.index[1] * width, node.index[2] * width};
			};
			auto tileKey = [&](const gmxmap::Tile& tile, math::Vector3d& corner) {
				if (tree && tile.lodNode < parent.size() && parent[tile.lodNode] != NoNode)
				{
					auto node = parent[tile.lodNode];
					corner = nodeCorner(node);
					return MergeKey{.node = node};
				}
				MergeKey key{FloorDivide(tile.index[0], MergeTiles), FloorDivide(tile.index[1], MergeTiles), FloorDivide(tile.index[2], MergeTiles)};
				corner = math::Vector3d{static_cast<double>(key.x), static_cast<double>(key.y), static_cast<double>(key.z)} *
					(static_cast<double>(MergeTiles) * level.TileSize());
				return key;
			};
			// a mesh's piece, its light where place put it
			auto pieceOf = [&](std::uint32_t mesh, bool lod, const std::optional<Pages::Place>& place, int mapWidth) {
				DrawnPiece piece{mesh, lod, place.has_value()};
				if (place)
				{
					piece.lightX = place->x;
					piece.lightY = place->y;
					piece.mapWidth = mapWidth;
				}
				return piece;
			};
			graphics->light.meshes.assign(level.meshes.size(), {});
			// a square's tiles together, so its meshes' light shares pages
			std::vector<const gmxmap::Tile*> tiles;
			for (const auto& tile : level.tiles)
				tiles.push_back(&tile);
			auto square = [](const gmxmap::Tile* tile) {
				return std::tuple(FloorDivide(tile->index[2], MergeTiles), FloorDivide(tile->index[1], MergeTiles), FloorDivide(tile->index[0], MergeTiles));
			};
			std::ranges::stable_sort(tiles, {}, square);
			// the meshes' light a batch at a time, ahead of the meshes being placed
			std::vector<std::uint32_t> lightOrder;
			for (const auto* tile : tiles)
			{
				for (std::uint32_t m = 0; m < tile->meshCount; ++m)
					lightOrder.push_back(tile->meshFirst + m);
			}
			// then the LOD nodes' meshes, after the tiles' in LIGHTMAPS
			for (std::uint32_t n = 0; tree && n < level.lodNodes.size(); ++n)
			{
				for (std::uint32_t m = level.lodNodes[n].meshFirst; m < level.lodNodes[n].meshFirst + level.lodNodes[n].meshCount; ++m)
					lightOrder.push_back(static_cast<std::uint32_t>(level.meshes.size() + m));
			}
			std::size_t lightNext = 0;
			constexpr std::size_t LightBatch = 256;
			auto lightAhead = [&] {
				auto end = std::min(lightNext + LightBatch, meshLight.empty() ? std::size_t{0} : lightOrder.size());
				std::for_each(std::execution::par, lightOrder.begin() + lightNext, lightOrder.begin() + end, [&](std::uint32_t m) {
					if (!meshLightmaps[m].luxels.empty())
					{
						meshLight[m] = BlockOf(meshLightmaps[m]);
						std::vector<gmxmap::ColorRGBExp32>().swap(meshLightmaps[m].luxels);
					}
				});
				lightNext = end;
			};
			std::size_t placed = 0;
			for (const auto* tilePointer : tiles)
			{
				const auto& tile = *tilePointer;
				for (std::uint32_t m = 0; m < tile.meshCount; ++m)
				{
					auto meshIndex = tile.meshFirst + m;
					if (placed++ == lightNext)
						lightAhead();
					// its chart's lightmap, placed on a page
					std::optional<Pages::Place> place;
					int mapWidth = 0;
					if (!meshLight.empty() && !meshLight[meshIndex].texels.empty())
					{
						const auto& lightmap = meshLightmaps[meshIndex];
						place = packed.Add(meshLight[meshIndex], lightmap.MapCount());
						meshLight[meshIndex] = {};
						mapWidth = lightmap.bumped ? place->mapWidth : 0;
						graphics->light.meshes[meshIndex] = {static_cast<int>(place->page), static_cast<double>(place->x),
							static_cast<double>(place->y), mapWidth};
					}
					math::Vector3d keyCorner;
					auto key = tileKey(tile, keyCorner);
					auto corner = level.Corner(tile);
					Merge(state, level, *graphics, batches, key, keyCorner, corner, pieceOf(meshIndex, false, place, mapWidth),
						place ? static_cast<int>(place->page) : NoPage);
				}
			}
			// the LOD nodes' own meshes, each node's batched together
			for (std::uint32_t n = 0; tree && n < level.lodNodes.size(); ++n)
			{
				const auto& node = level.lodNodes[n];
				auto corner = nodeCorner(n);
				for (std::uint32_t m = node.meshFirst; m < node.meshFirst + node.meshCount; ++m)
				{
					std::optional<Pages::Place> place;
					int mapWidth = 0;
					auto lightIndex = level.meshes.size() + m;
					if (placed++ == lightNext)
						lightAhead();
					if (!meshLight.empty() && !meshLight[lightIndex].texels.empty())
					{
						const auto& lightmap = meshLightmaps[lightIndex];
						place = packed.Add(meshLight[lightIndex], lightmap.MapCount());
						meshLight[lightIndex] = {};
						mapWidth = lightmap.bumped ? place->mapWidth : 0;
					}
					Merge(state, level, *graphics, batches, MergeKey{.node = n, .lod = true}, corner, corner, pieceOf(m, true, place, mapWidth),
						place ? static_cast<int>(place->page) : NoPage);
				}
			}
			for (auto& [key, batch] : batches)
				Add(*graphics, key.material, batch, key.page, key.node, key.lod);
			batches.clear();
			SortAndJoin(*graphics);
			if (tree)
			{
				graphics->lod.assign(level.lodNodes.size(), LodDraw{{}, {}, Empty});
				for (std::uint32_t i = 0; i < graphics->drawn.size(); ++i)
				{
					const auto& drawn = graphics->drawn[i];
					if (drawn.node == NoNode || drawn.translucent)
						continue;
					auto& draw = graphics->lod[drawn.node];
					(drawn.lod ? draw.own : draw.detail).push_back(i);
					Grow(draw.bounds, drawn.bounds.min);
					Grow(draw.bounds, drawn.bounds.max);
				}
				// children come after their parents
				for (auto n = level.lodNodes.size(); n-- > 1;)
				{
					if (parent[n] != NoNode && graphics->lod[n].bounds.min.x <= graphics->lod[n].bounds.max.x)
					{
						Grow(graphics->lod[parent[n]].bounds, graphics->lod[n].bounds.min);
						Grow(graphics->lod[parent[n]].bounds, graphics->lod[n].bounds.max);
					}
				}
			}

			// each heightmap's quadtree over its chunks
			for (const auto& heightmap : level.heightmaps)
			{
				if (GroundVertices(heightmap.record.chunkCells) > MeshVertexLimit)
					Log::Error("map {}: a heightmap's chunks have {} cells a side, more than a mesh holds, so it isn't drawn", level.name,
						heightmap.record.chunkCells);
			}
			for (const auto& heightmap : level.heightmaps)
			{
				auto& slots = graphics->ground.slots.emplace_back();
				for (auto name : heightmap.slots)
					slots.push_back(GroundSlotOf(state, level.MaterialName(name)));
			}
			BuildGround(level, packed, graphics->ground);
			// the chunks are the leaves
			graphics->light.chunks.assign(level.chunks.size(), {});
			for (const auto& node : graphics->ground.nodes)
			{
				if (node.level != 0)
					continue;
				const auto& r = level.heightmaps[node.heightmap].record;
				auto c = r.chunkFirst + static_cast<std::size_t>(node.y) * r.chunksX + static_cast<std::size_t>(node.x);
				graphics->light.chunks[c] = {node.lightPage, node.lightX, node.lightY, node.mapWidth, node.lightPerCell};
			}

			packed.Finish();
			if (!pagesMade)
			{
				Log::Error("map {}: a lightmap page wasn't made, its world isn't drawn", level.name);
				state.graphics = std::move(graphics);
				Release(state);
				return;
			}

			// the coarsest levels, made up front and kept
			auto& ground = graphics->ground;
			int top = 0;
			for (auto root : ground.roots)
				top = std::max(top, ground.nodes[static_cast<std::size_t>(root)].level);
			for (auto& node : ground.nodes)
			{
				if (node.level < top - GroundLevelsKept)
					continue;
				MakeGroundMesh(state, *context, level, *graphics, node);
				MakeSeaMeshes(state, *context, level, node);
				node.kept = true;
				ground.meshes += node.mesh ? 1 : 0;
				ground.keptMeshes += node.mesh ? 1 : 0;
			}

			// the instances, a set of static props per tile at its corner, lit by the baked ambient light or live, or fullbright as the
			// engine draws models on an unlit map
			// each model loaded first, then the tiles' props made on all threads
			std::vector<bool> used(level.models.size());
			for (const auto& instance : level.instances)
			{
				if (instance.model < used.size())
					used[instance.model] = true;
			}
			for (std::size_t m = 0; m < level.models.size(); ++m)
			{
				if (used[m] && level.models[m].kind == gmxmap::StudioModel)
					LoadPropModel(level.String(level.models[m].name));
			}
			std::vector<const gmxmap::Tile*> propTiles;
			for (const auto& tile : level.tiles)
			{
				if (tile.instanceCount)
					propTiles.push_back(&tile);
			}
			std::vector<std::shared_ptr<const StaticProps>> tileProps(propTiles.size());
			std::vector<std::size_t> propOrder(propTiles.size());
			std::iota(propOrder.begin(), propOrder.end(), std::size_t{0});
			std::for_each(std::execution::par, propOrder.begin(), propOrder.end(), [&](std::size_t t) {
				const auto& tile = *propTiles[t];
				auto corner = level.Corner(tile);
				std::vector<world::Prop> props;
				for (std::uint32_t i = 0; i < tile.instanceCount; ++i)
				{
					const auto& instance = level.instances[tile.instanceFirst + i];
					const auto& model = level.models[instance.model];
					if (model.kind != gmxmap::StudioModel)
						continue;
					world::Prop prop;
					prop.model = level.String(model.name);
					prop.origin = math::Vector3d{instance.origin[0], instance.origin[1], instance.origin[2]} - corner;
					prop.angles = level::InstanceAngles(instance);
					prop.scale = instance.scale;
					prop.skin = static_cast<int>(instance.skin);
					prop.fadeMin = instance.fadeMax > 0.0f ? instance.fadeMin : -1.0f;
					prop.fadeMax = instance.fadeMax;
					auto index = static_cast<std::size_t>(tile.instanceFirst + i);
					if (index < light.instances.size())
					{
						for (const auto& c : light.instances[index])
						{
							float scale = std::ldexp(1.0f / 255.0f, c.exponent);
							prop.vertexLight.push_back({c.r * scale, c.g * scale, c.b * scale});
						}
					}
					props.push_back(std::move(prop));
				}
				auto ambientAt = [&](const math::Vector3d& point) {
					world::LightCube cube;
					cube.faces.fill({1.0f, 1.0f, 1.0f});
					// the shaders add a live map's
					if (light.Lit() && !light.Baked())
						cube.faces.fill({});
					else if (auto baked = light.Baked() ? level.AmbientAt(point + corner) : std::nullopt)
						std::copy(baked->begin(), baked->end(), cube.faces.begin());
					return cube;
				};
				tileProps[t] = StaticPropsOf(props, ambientAt);
			});
			for (std::size_t t = 0; t < propTiles.size(); ++t)
			{
				if (tileProps[t])
				{
					graphics->props.push_back({tileProps[t], level.Corner(*propTiles[t]), 0});
				}
			}

			graphics->field = PropFieldOf(graphics->props, level.TileSize());

			// the materials the sweeps are drawn with. Their cells' meshes are made as the eye comes near
			MakeSweepFar(level, *graphics);
			graphics->sweeps.resize(graphics->sweepFar.size() * 3);
			graphics->sweepMaterials.resize(level.materials.size());
			auto sweepMaterial = [&](std::uint32_t index) {
				auto& held = graphics->sweepMaterials[index];
				if (held.material)
					return;
				held = HoldMaterial(state, *context, graphics->glows, level.MaterialName(index));
				if (!held.material)
					return;
				if (!held.carrier && graphics->worldMeshes)
					Log::Info("map {}: its sweeps are drawn as the material system's meshes, {} can't be otherwise", level.name, level.MaterialName(index));
				graphics->worldMeshes = graphics->worldMeshes && held.carrier;
			};
			if (state.level)
			{
				graphics->plants = Plants::Of(state.level);
				if (!level.lights.empty() && level.light.live)
					graphics->switches = std::make_unique<LightSwitches>(level);
				const auto lamps = std::make_shared<const LightAbove::Lamps>(graphics->switches ? LampsOf(level, *graphics->switches) : LightAbove::Lamps());
				if (!lamps->lamps.empty())
				{
					graphics->lightAbove = std::make_unique<LightAbove>();
					graphics->lightAbove->SetLamps(lamps);
					graphics->lampHeads = std::make_unique<LampHeads>(lamps);
					graphics->lampShadows = std::make_unique<LampShadows>(lamps);
				}
			}
			graphics->rivers = Rivers::Of(state.level);
			if (graphics->plants)
			{
				for (const auto& [name, lights] : graphics->plants->Materials())
				{
					auto& held = graphics->plantMaterials.emplace_back();
					held.material = WorldMaterial(state, name);
					if (!held.material)
						continue;
					Virtual<void (*)(void*)>(held.material, layout.materialAddRefSlot)(held.material);
					Virtual<int (*)(void*)>(held.material, layout.mappingWidthSlot)(held.material);
					held.carrier = MakeMesh(*context, held.material, std::vector<Vertex>(3), {0, 1, 2});
					// a lamp's glass
					if (const auto vmt = LoadVmt("materials/" + name + ".vmt"))
					{
						held.glow = HoldGlow(state, graphics->glows, held.material, name, *vmt);
						held.alphaTested = vmt->Flag("$alphatest");
					}
				}
			}
			graphics->worldMeshes = HostNow().ShaderApi() && graphics->pages.empty();
			for (const auto& sweep : level.sweeps.Data().sweeps)
			{
				sweepMaterial(sweep.material);
				const auto& profile = level.sweeps.Data().profiles[sweep.profile];
				for (auto k = profile.sectionFirst; k < profile.sectionFirst + profile.sectionCount; ++k)
				{
					if (level.sweeps.Data().sections[k].material != gmxmap::NoIndex)
						sweepMaterial(level.sweeps.Data().sections[k].material);
				}
			}
			for (auto& material : graphics->sweepMaterials)
				material.street = material.material != nullptr;
			for (auto material : level.sweeps.recipes.Materials())
				sweepMaterial(material);
			for (const auto& material : graphics->sweepMaterials)
			{
				if (!material.glow)
					continue;
				if (graphics->farGlows.empty())
					graphics->farGlows.push_back(nullptr);
				if (graphics->farGlows.size() == world::FarGlows)
				{
					Log::Warning("map {}: only {} of its materials glow from far off", level.name, world::FarGlows - 1);
					break;
				}
				const auto look = std::ranges::find(graphics->glows, material.glow, &std::unique_ptr<GlowLook>::get);
				(*look)->farGlow = static_cast<int>(graphics->farGlows.size());
				graphics->farGlows.push_back(material.glow);
				graphics->glowReach = std::max(graphics->glowReach, material.glow->keys.light);
			}
			if (graphics->glowReach > 0.0f && graphics->worldMeshes)
			{
				for (const auto& material : graphics->sweepMaterials)
				{
					graphics->glowSurfaces.push_back({material.glow && material.glow->keys.light > 0.0f ? material.glow->farGlow : 0, material.width, material.height,
						material.glow && material.glow->numbered, material.flat});
				}
				if (!graphics->lightAbove)
					graphics->lightAbove = std::make_unique<LightAbove>();
			}

			Log::Info("map {}: {} meshes, {} ground nodes ({} drawn from the start), {} sweep cells, {} lightmap pages and {} prop sets made in {:.0f} ms",
				level.name, graphics->drawn.size(), ground.nodes.size(), ground.meshes, graphics->sweeps.size(), graphics->pages.size(),
				graphics->props.size(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
			HostNow().LogDeviceMemory();
			graphics->worker = std::make_unique<Worker<PreparedDrawn>>(
				[level = state.level, &made = *graphics](std::uint32_t index) { return Prepare(*level, made, index); });
			if (!level.sweeps.Empty())
			{
				graphics->sweepWorker = std::make_unique<Worker<PreparedSweeps>>(
					[level = state.level, &made = *graphics](std::uint32_t cell) { return PrepareSweeps(*level, made, cell); },
					std::clamp<std::size_t>(std::thread::hardware_concurrency() / 4, 1, 4));
			}
			state.graphics = std::move(graphics);
		}

		/// The light a map load reads: the one the material system draws with
		level::LightRange LightRangeNow()
		{
			auto& state = Current();
			if (!state.hardware)
				state.hardware = HostNow().HardwareConfig();
			if (!state.hardware)
				return level::LightRange::None;
			return HdrType(state) != 0 ? level::LightRange::Hdr : level::LightRange::Ldr;
		}

		/// Binds a draw's lightmap: its page, or the engine's white one
		void BindLight(const State& state, void* c, void* material, int page)
		{
			if (page != NoPage)
				Virtual<void (*)(void*, void*)>(c, layout.bindLightmapTextureSlot)(c, state.graphics->pages[static_cast<std::size_t>(page)]);
			else
				Virtual<void (*)(void*, int)>(c, layout.bindLightmapPageSlot)(c, WhitePageOf(material));
		}

		/// The least and most a plane gives over a box, a view's depth for DepthSplitView::depth
		std::pair<double, double> DepthRange(const std::array<double, 4>& plane, const math::Vector3d& mins, const math::Vector3d& maxs)
		{
			double middle = plane[3], spread = 0.0;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				middle += plane[axis] * (mins[axis] + maxs[axis]) * 0.5;
				spread += std::abs(plane[axis]) * (maxs[axis] - mins[axis]) * 0.5;
			}
			return {middle - spread, middle + spread};
		}

		/// Whether any of the box is inside every plane
		bool InView(const math::Frustum& frustum, const math::Vector3d& mins, const math::Vector3d& maxs)
		{
			for (const auto& plane : frustum)
			{
				math::Vector3d corner{plane.normal.x >= 0.0f ? maxs.x : mins.x, plane.normal.y >= 0.0f ? maxs.y : mins.y,
					plane.normal.z >= 0.0f ? maxs.z : mins.z};
				if (math::Dot(math::Vector3d(plane.normal), corner) < plane.distance)
					return false;
			}
			return true;
		}

		/// A material of a piece of ground, its number in the heightmap and what grows on it
		struct LaidSlot
		{
			const GroundSlot* slot = nullptr;
			int number = 0;
			std::optional<Growth> growth;
		};

		/// What the shader draws ground with, in the frame. corner is the heightmap's first point at height 0, the axes its x
		/// and y
		GmxGroundConstants GroundConstants(const math::Vector3d& axisX, const math::Vector3d& axisY, const math::Vector3d& corner, std::span<const LaidSlot> slots, const math::Vector3d& frame)
		{
			GmxGroundConstants out{};
			const auto x = axisX.ToFloat(), y = axisY.ToFloat();
			const float rows[2][3] = {{x.x, x.y, x.z}, {y.x, y.y, y.z}};
			std::copy_n(rows[0], 3, out.axisX);
			std::copy_n(rows[1], 3, out.axisY);
			out.axisX[3] = 1.0f;
			out.axisY[3] = static_cast<float>(slots.size());
			// the frame's place from the heightmap's corner, along its axes
			const double fx = math::Dot(frame, axisX) - math::Dot(corner, axisX);
			const double fy = math::Dot(frame, axisY) - math::Dot(corner, axisY);
			for (std::size_t k = 0; k < slots.size(); ++k)
			{
				const auto& slot = *slots[k].slot;
				const auto& look = slot.look;
				const double wide = slot.width * look.scale, high = -slot.height * look.scale;
				auto put = [](float(&to)[4], double a, double b, double c, double d) {
					to[0] = static_cast<float>(a);
					to[1] = static_cast<float>(b);
					to[2] = static_cast<float>(c);
					to[3] = static_cast<float>(d);
				};
				put(out.texture[k], 1.0 / wide, 1.0 / high, fx / wide - std::floor(fx / wide), fy / high - std::floor(fy / high));
				if (look.breakup)
				{
					// a place holds for about one of the texture's repeats
					const double size = wide * 2.5;
					put(out.breakup[k], 1.0 / size, 1.0 / size, world::GroundNoisePlace(fx, size), world::GroundNoisePlace(fy, size));
				}
				put(out.patches[k], 1.0 / look.patchSize, look.patches, world::GroundNoisePlace(fx, look.patchSize), world::GroundNoisePlace(fy, look.patchSize));
				put(out.tints[k], 1.0 / look.tintSize, look.relief, world::GroundNoisePlace(fx, look.tintSize), world::GroundNoisePlace(fy, look.tintSize));
				put(out.tint1[k], look.tints[0][0], look.tints[0][1], look.tints[0][2], static_cast<double>(slots[k].number));
				put(out.tint2[k], look.tints[1][0], look.tints[1][1], look.tints[1][2], 0.0);
				if (const auto& growth = slots[k].growth)
					put(out.growth[k], growth->colour[0], growth->colour[1], growth->colour[2], growth->cover);
			}
			out.growthFade[0] = static_cast<float>(DetailFullDensity * 0.25);
			out.growthFade[1] = static_cast<float>(DetailFullDensity * 3.0);
			return out;
		}

		GmxGroundConstants GroundConstants(const State& state, const GroundNode& node, const math::Vector3d& frame)
		{
			const auto& heightmap = state.level->heightmaps[node.heightmap];
			std::array<LaidSlot, gmxmap::BlendSlots> slots;
			for (std::size_t k = 0; k < static_cast<std::size_t>(node.slotCount); ++k)
			{
				const auto s = static_cast<std::size_t>(node.slots[k]);
				slots[k] = {&state.graphics->ground.slots[node.heightmap][s], node.slots[k], DetailGrowth(heightmap.slots[s])};
			}
			return GroundConstants(heightmap.axes[0], heightmap.axes[1], heightmap.Point(0.0, 0.0, 0.0), std::span(slots).first(static_cast<std::size_t>(node.slotCount)), frame);
		}

		GmxGroundConstants GroundConstants(const LiveGroundPart& ground, const math::Matrix3x4d& matrix, const math::Vector3d& frame)
		{
			std::vector<LaidSlot> slots;
			for (const auto& [number, slot] : ground.slots)
				slots.push_back({slot, number, std::nullopt});
			return GroundConstants(math::Normalized(matrix.Column(0)), math::Normalized(matrix.Column(1)), math::VectorTransform(ground.start, matrix), slots, frame);
		}

		enum class ChunksShown
		{
			None,
			Some,
			All,
		};
		/// Whether an editor draws some of a node's chunks itself
		ChunksShown ShownOf(const State& state, const GroundNode& node)
		{
			const auto found = state.live.shownChunks.find(node.heightmap);
			if (found == state.live.shownChunks.end())
				return ChunksShown::All;
			const auto& r = state.level->heightmaps[node.heightmap].record;
			const auto across = static_cast<int>(r.chunksX), down = static_cast<int>(r.chunksY);
			const int x0 = std::min(node.x << node.level, across), y0 = std::min(node.y << node.level, down);
			const int x1 = std::min((node.x + 1) << node.level, across), y1 = std::min((node.y + 1) << node.level, down);
			auto before = [&](int x, int y) { return found->second[static_cast<std::size_t>(y * (across + 1) + x)]; };
			const int count = before(x1, y1) - before(x0, y1) - before(x1, y0) + before(x0, y0);
			return count == 0 ? ChunksShown::None : count == (x1 - x0) * (y1 - y0) ? ChunksShown::All : ChunksShown::Some;
		}

		/// The nodes to draw from the eye: a node near enough gives way to its children once they all have meshes. Those
		/// without one are asked for
		/// looks: with their materials' own looks, for a view that's seen. reflection: for water's
		/// hides: the view gets GMX's water over it, so what's too deep in that to be seen isn't drawn
		void DrawGround(State& state, void* c, const math::Vector3d& frame, const math::Vector3d& eye,
			const std::function<bool(const partition::Bounds&)>& visible, bool looks, bool reflection, bool hides)
		{
			const auto sunk = [&](const GroundNode& node) {
				return std::ranges::any_of(node.waters, [&](const WaterMesh& water) {
					if (!water.whole || Gone(state, water) || !LeftToWater(state, water, eye))
						return false;
					const auto* look = LookOf(*state.level, water.body);
					return node.top < SurfaceOf(state, water) - SeenDown(MaterialOf(state, water), look ? look->color : std::nullopt);
				});
			};
			auto* api = looks ? HostNow().ShaderApi() : nullptr;
			void* lookedMaterial = nullptr;
			ProfileGpuTimer gpu(ProfilePart::GpuGround);
			bool profiling = Profiling();
			auto& ground = state.graphics->ground;
			auto ask = [&](std::int32_t n) {
				auto& node = ground.nodes[static_cast<std::size_t>(n)];
				if (!node.mesh && node.wanted != ground.frame)
				{
					node.wanted = ground.frame;
					ground.requests.push_back(n);
				}
			};
			ground.watered.clear();
			const double splitAt = GroundSplit * state.graphics->zoom * state.graphics->detail;
			const auto bend = reflection ? std::nullopt : CurrentLandBend();
			std::vector<std::int32_t> stack(ground.roots.begin(), ground.roots.end());
			// the nearest first: what's behind it is hidden before it's drawn
			const auto nearestLast = [&](std::size_t from) {
				std::ranges::sort(stack.begin() + static_cast<std::ptrdiff_t>(from), stack.end(), std::ranges::greater{},
					[&](std::int32_t each) { return partition::DistanceTo(ground.nodes[static_cast<std::size_t>(each)].bounds, eye); });
			};
			nearestLast(0);
			while (!stack.empty())
			{
				auto n = stack.back();
				stack.pop_back();
				auto& node = ground.nodes[static_cast<std::size_t>(n)];
				if (!visible(node.bounds))
					continue;
				math::Vector3d nearest{std::clamp(eye.x, node.bounds.min.x, node.bounds.max.x), std::clamp(eye.y, node.bounds.min.y, node.bounds.max.y),
					std::clamp(eye.z, node.bounds.min.z, node.bounds.max.z)};
				bool split = node.level > 0 && (bend ? partition::DistanceTo(bend->Of(node.bounds), eye) : math::Length(nearest - eye)) < splitAt * node.size;
				if (!state.live.shownChunks.empty())
				{
					const auto shown = ShownOf(state, node);
					if (shown == ChunksShown::None)
						continue;
					split = split || shown == ChunksShown::Some;
				}
				if (split)
				{
					bool ready = true;
					for (auto child : node.children)
					{
						if (child < 0)
							continue;
						auto& made = ground.nodes[static_cast<std::size_t>(child)];
						if (!made.mesh)
						{
							ask(child);
							ready = false;
						}
						else
						{
							// held while its siblings are made
							made.used = ground.frame;
						}
					}
					if (ready || !node.mesh)
					{
						const auto from = stack.size();
						for (auto child : node.children)
						{
							if (child >= 0)
								stack.push_back(child);
						}
						nearestLast(from);
						continue;
					}
				}
				if (!node.mesh)
				{
					ask(n);
					continue;
				}
				node.used = ground.frame;
				if (!node.waters.empty())
					ground.watered.push_back(n);
				if (hides && sunk(node))
					continue;
				if (profiling)
				{
					long long cells = state.level->heightmaps[node.heightmap].record.chunkCells;
					ProfileAdd(ProfilePart::GroundNodes, 0.0, 1);
					ProfileAdd(ProfilePart::GroundTriangles, 0.0, cells * cells * 2);
				}
				if (api && node.drawnMaterial != lookedMaterial &&
					QueueOnRenderThread([api, constants = GroundConstants(state, node, frame)] { api->SetGround(&constants); }))
					lookedMaterial = node.drawnMaterial;
				Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, node.drawnMaterial, nullptr);
				BindLight(state, c, node.drawnMaterial, node.lightPage);
				auto offset = node.corner - frame;
				Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
				Virtual<void (*)(void*, float, float, float)>(c, layout.translateSlot)(c, static_cast<float>(offset.x), static_cast<float>(offset.y),
					static_cast<float>(offset.z));
				// a reflection's eye is under the ground, where only the skirts would show
				if (reflection && node.topIndices > 0)
					Virtual<void (*)(void*, int, int)>(node.mesh, DrawSlot)(node.mesh, 0, node.topIndices);
				else
					Virtual<void (*)(void*, int, int)>(node.mesh, DrawSlot)(node.mesh, -1, 0);
				Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
			}
			if (lookedMaterial)
				QueueOnRenderThread([api] { api->SetGround(nullptr); });
		}

		/// How far past the view's edges SeaNearView looks, as the sine of the angle
		const double SeaSightMargin = std::sin(15.0 * std::numbers::pi / 180.0);

		/// The surfaces of the seas over the ground nodes DrawGround would draw that are in the view, widened by
		/// SeaSightMargin, as squares. Past SeaAreasKept they're merged into squares of a grid over them all
		std::vector<SeaArea> SeaNearView(const State& state, const math::Frustum& frustum, const math::Vector3d& frame,
			const math::Vector3d& eye)
		{
			const auto& ground = state.graphics->ground;
			const auto& level = *state.level;
			auto inView = [&](const math::Vector3d& low, const math::Vector3d& high) {
				math::Vector3d farthest{std::max(std::abs(low.x - eye.x), std::abs(high.x - eye.x)), std::max(std::abs(low.y - eye.y), std::abs(high.y - eye.y)),
					std::max(std::abs(low.z - eye.z), std::abs(high.z - eye.z))};
				double slack = SeaSightMargin * math::Length(farthest);
				for (const auto& plane : frustum)
				{
					math::Vector3d corner{plane.normal.x >= 0.0f ? high.x : low.x, plane.normal.y >= 0.0f ? high.y : low.y, plane.normal.z >= 0.0f ? high.z : low.z};
					if (math::Dot(math::Vector3d(plane.normal), corner - frame) < plane.distance - slack)
						return false;
				}
				return true;
			};
			std::vector<SeaArea> areas;
			areas.reserve(512);
			const double splitAt = GroundSplit * state.graphics->zoom * state.graphics->detail;
			std::vector<std::int32_t> stack(ground.roots.begin(), ground.roots.end());
			while (!stack.empty())
			{
				const auto& node = ground.nodes[static_cast<std::size_t>(stack.back())];
				stack.pop_back();
				const auto& box = node.bounds;
				math::Vector3d nearest{std::clamp(eye.x, box.min.x, box.max.x), std::clamp(eye.y, box.min.y, box.max.y), std::clamp(eye.z, box.min.z, box.max.z)};
				bool split = node.level > 0 && math::Length(nearest - eye) < splitAt * node.size;
				bool seen = false;
				for (const auto index : node.seas)
				{
					const auto& sea = level.liquids[index];
					const double surface = level.SurfaceOf(sea);
					if (!(box.min.z < surface) || level.Gone(sea.body))
						continue;
					SeaArea area{std::max(box.min.x, sea.areaMin[0]), std::max(box.min.y, sea.areaMin[1]), std::min(box.max.x, sea.areaMax[0]),
						std::min(box.max.y, sea.areaMax[1]), surface};
					if (!inView({area.x0, area.y0, area.surface}, {area.x1, area.y1, area.surface}))
						continue;
					seen = true;
					if (!split)
						areas.push_back(area);
				}
				if (!seen || !split)
					continue;
				for (auto child : node.children)
				{
					if (child >= 0)
						stack.push_back(child);
				}
			}
			if (areas.size() <= SeaAreasKept)
				return areas;
			// a grid of SeaAreasKept squares over them, by surface height
			std::ranges::stable_sort(areas, {}, &SeaArea::surface);
			std::vector<std::span<const SeaArea>> bySurface;
			for (std::size_t i = 0, first = 0; i < areas.size(); ++i)
			{
				if (i + 1 < areas.size() && areas[i + 1].surface == areas[i].surface)
					continue;
				bySurface.emplace_back(areas.data() + first, i + 1 - first);
				first = i + 1;
			}
			std::vector<SeaArea> merged;
			const int cells = static_cast<int>(std::sqrt(static_cast<double>(SeaAreasKept) / static_cast<double>(bySurface.size())));
			for (const auto list : bySurface)
			{
				const double surface = list.front().surface;
				SeaArea all{1e300, 1e300, -1e300, -1e300, surface};
				for (const auto& area : list)
					all = {std::min(all.x0, area.x0), std::min(all.y0, area.y0), std::max(all.x1, area.x1), std::max(all.y1, area.y1), surface};
				if (cells < 2)
				{
					merged.push_back(all);
					continue;
				}
				double w = (all.x1 - all.x0) / cells, h = (all.y1 - all.y0) / cells;
				std::vector<SeaArea> grid(static_cast<std::size_t>(cells * cells), SeaArea{1e300, 1e300, -1e300, -1e300, surface});
				for (const auto& area : list)
				{
					int cx0 = std::clamp(static_cast<int>((area.x0 - all.x0) / w), 0, cells - 1), cx1 = std::clamp(static_cast<int>((area.x1 - all.x0) / w), 0, cells - 1);
					int cy0 = std::clamp(static_cast<int>((area.y0 - all.y0) / h), 0, cells - 1), cy1 = std::clamp(static_cast<int>((area.y1 - all.y0) / h), 0, cells - 1);
					for (int cy = cy0; cy <= cy1; ++cy)
						for (int cx = cx0; cx <= cx1; ++cx)
						{
							auto& cell = grid[static_cast<std::size_t>(cy * cells + cx)];
							cell = {std::min(cell.x0, area.x0), std::min(cell.y0, area.y0), std::max(cell.x1, area.x1), std::max(cell.y1, area.y1), surface};
						}
				}
				for (const auto& cell : grid)
				{
					if (cell.x0 <= cell.x1)
						merged.push_back(cell);
				}
			}
			return merged;
		}

		/// Whether a box in the world can be seen from an eye through the sea areas: its reflection when the eye is under
		/// their surface (a reflection's eye is the view's mirrored), what's under them when it's over
		bool SeenThroughSeas(const std::vector<SeaArea>& areas, const math::Vector3d& eye, const partition::Bounds& bounds)
		{
			for (const auto& area : areas)
			{
				double h = area.surface;
				if (std::abs(eye.z - h) < 1.0)
					return true;
				bool under = eye.z < h;
				// the part of the box past the surface, seen from the eye's side of it
				double low = under ? std::max(bounds.min.z, h + 1.0) : bounds.min.z, high = under ? bounds.max.z : std::min(bounds.max.z, h - 1.0);
				if (low > high)
					continue;
				// where each corner's line from the eye crosses the surface: a box's are a convex shape the squares meet or don't
				double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
				for (int corner = 0; corner < 8; ++corner)
				{
					math::Vector3d p{corner & 1 ? bounds.max.x : bounds.min.x, corner & 2 ? bounds.max.y : bounds.min.y, corner & 4 ? high : low};
					double t = (h - eye.z) / (p.z - eye.z);
					double x = eye.x + (p.x - eye.x) * t, y = eye.y + (p.y - eye.y) * t;
					x0 = std::min(x0, x);
					y0 = std::min(y0, y);
					x1 = std::max(x1, x);
					y1 = std::max(y1, y);
				}
				if (x0 <= area.x1 && x1 >= area.x0 && y0 <= area.y1 && y1 >= area.y0)
					return true;
			}
			return false;
		}

		/// The asked for nodes' meshes, coarsest first, a few a frame. Past the budget the least recently drawn are let go
		void UpdateGround(State& state)
		{
			if (!state.graphics || !state.level)
				return;
			auto& ground = state.graphics->ground;
			++ground.frame;
			if (ground.requests.empty())
				return;
			RenderContext context(state.materials);
			if (!context)
				return;
			std::ranges::sort(ground.requests, [&](std::int32_t a, std::int32_t b) {
				return ground.nodes[static_cast<std::size_t>(a)].level > ground.nodes[static_cast<std::size_t>(b)].level;
			});
			ProfileTimer timer(ProfilePart::GroundMeshes);
			int made = 0;
			auto started = std::chrono::steady_clock::now();
			for (auto n : ground.requests)
			{
				auto& node = ground.nodes[static_cast<std::size_t>(n)];
				if (node.mesh)
					continue;
				if (made++ >= GroundMeshesPerFrame || (made > 1 && std::chrono::steady_clock::now() - started > GroundMeshTime))
					break;
				node.used = ground.frame;
				MakeGroundMesh(state, *context, *state.level, *state.graphics, node);
				MakeSeaMeshes(state, *context, *state.level, node);
				++timer.count;
				if (node.mesh)
					++ground.meshes;
					++ground.made;
			}
			ground.requests.clear();
			if (ground.meshes - ground.keptMeshes <= Kept(GroundMeshesKept))
				return;
			std::vector<std::int32_t> held;
			for (std::size_t n = 0; n < ground.nodes.size(); ++n)
			{
				if (ground.nodes[n].mesh && !ground.nodes[n].kept && ground.nodes[n].used + 2 < ground.frame)
					held.push_back(static_cast<std::int32_t>(n));
			}
			std::ranges::sort(held, [&](std::int32_t a, std::int32_t b) {
				return ground.nodes[static_cast<std::size_t>(a)].used < ground.nodes[static_cast<std::size_t>(b)].used;
			});
			for (auto n : held)
			{
				if (ground.meshes - ground.keptMeshes <= Kept(GroundMeshesKept) * 3 / 4)
					break;
				auto& node = ground.nodes[static_cast<std::size_t>(n)];
				Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, node.mesh);
				Virtual<void (*)(void*)>(node.drawnMaterial, layout.materialReleaseSlot)(node.drawnMaterial);
				ReleaseWaters(*context, node);
				node.mesh = nullptr;
				node.drawnMaterial = nullptr;
				--ground.meshes;
			}
		}

		/// The asked for Drawn's meshes, LOD ones and the nearest first, for a few ms a frame. Past the budget the least
		/// recently drawn are let go
		void UpdateDrawn(State& state)
		{
			auto& graphics = *state.graphics;
			auto frame = graphics.ground.frame;
			auto& requests = graphics.drawnRequests;
			std::erase_if(requests, [&](std::uint32_t i) { return graphics.drawn[i].mesh || graphics.drawn[i].preparing; });
			auto distance = [&](std::uint32_t i) { return BoxDistance(graphics.eye, graphics.drawn[i].bounds); };
			std::ranges::sort(requests, [&](std::uint32_t a, std::uint32_t b) {
				const auto &first = graphics.drawn[a], &second = graphics.drawn[b];
				return first.lod != second.lod ? first.lod : distance(a) < distance(b);
			});
			// the first frames make all they're asked for, on this thread
			if (graphics.drawnFrames++ < 2)
			{
				for (auto i : requests)
				{
					graphics.drawn[i].preparing = true;
					graphics.prepared.push_back(Prepare(*state.level, graphics, i));
				}
				requests.clear();
			}
			if (graphics.worker)
			{
				graphics.worker->Want(requests);
				for (auto& prepared : graphics.worker->Take())
				{
					graphics.drawn[prepared.index].preparing = true;
					graphics.prepared.push_back(std::move(prepared));
				}
			}
			requests.clear();
			if (!graphics.prepared.empty())
			{
				RenderContext context(state.materials);
				if (!context)
					return;
				ProfileTimer timer(ProfilePart::DrawnMeshes);
				auto started = std::chrono::steady_clock::now();
				bool all = graphics.drawnFrames <= 2;
				std::size_t made = 0;
				for (; made < graphics.prepared.size(); ++made)
				{
					if (!all && timer.count > 0 && std::chrono::steady_clock::now() - started > DrawnMeshTime)
						break;
					const auto& prepared = graphics.prepared[made];
					// one not wanted lately waits until it's asked for again
					if (graphics.drawn[prepared.index].wanted + 2 < frame)
						graphics.drawn[prepared.index].preparing = false;
					else
					{
						MakeDrawnMesh(graphics, *context, prepared);
						++timer.count;
					}
				}
				graphics.prepared.erase(graphics.prepared.begin(), graphics.prepared.begin() + static_cast<std::ptrdiff_t>(made));
			}
			if (graphics.drawnVertices <= Kept(DrawnVerticesKept))
				return;
			RenderContext context(state.materials);
			if (!context)
				return;
			std::vector<std::uint32_t> held;
			for (std::uint32_t i = 0; i < graphics.drawn.size(); ++i)
			{
				if (graphics.drawn[i].mesh && graphics.drawn[i].used + 2 < frame)
					held.push_back(i);
			}
			std::ranges::sort(held, [&](std::uint32_t a, std::uint32_t b) { return graphics.drawn[a].used < graphics.drawn[b].used; });
			for (auto i : held)
			{
				if (graphics.drawnVertices <= Kept(DrawnVerticesKept) * 3 / 4)
					break;
				auto& drawn = graphics.drawn[i];
				Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, drawn.mesh);
				drawn.mesh = nullptr;
				graphics.drawnVertices -= drawn.vertices;
			}
		}

		/// What a material's walls light the ground with
		GmxGlowLight GlowLightOf(const GlowLook& look)
		{
			GmxGlowLight light{};
			for (std::size_t i = 0; i < 3; ++i)
			{
				light.tint[i] = look.keys.tint[i] * look.keys.brightness;
				light.mean[i] = look.mask.mean[i];
			}
			// their light on what's in front is made again for each step
			light.amount = std::round(GlowAmount(look) * 64.0f) / 64.0f;
			light.reach = look.keys.light;
			light.across = static_cast<float>(look.mask.grid[0]);
			light.down = static_cast<float>(look.mask.grid[1]);
			static_assert(world::GlowWindows == std::size(decltype(light.windows){}));
			for (std::size_t k = 0; k < look.mask.cells.size(); ++k)
			{
				const auto& window = look.mask.cells[k];
				light.windows[k] = static_cast<unsigned>(window.alpha) << 24;
				for (std::size_t i = 0; i < 3; ++i)
					light.windows[k] |= static_cast<unsigned>(std::lround(std::sqrt(std::clamp(window.colour[i], 0.0f, 1.0f)) * 255.0f)) << (i * 8);
			}
			return light;
		}

		/// How many of the squares of the map of light are for what's nearer than any box. One more for each level of them
		constexpr int GlowSquares = 3;

		/// A material's proxies run when it's bound, and nothing binds that of houses which are only boxes far off
		void RunGlowProxies(State& state)
		{
			const auto& looks = state.graphics->farGlows;
			if (std::ranges::none_of(looks, [](const GlowLook* look) { return look && look->proxies; }))
				return;
			RenderContext context(state.materials);
			if (!context)
				return;
			for (const auto* look : looks)
			{
				if (look && look->proxies)
					Virtual<void (*)(void*, void*, void*)>(*context, layout.bindSlot)(*context, look->material, nullptr);
			}
		}

		void UpdateLights(State& state)
		{
			auto& graphics = *state.graphics;
			if (!graphics.switches)
				return;
			auto& host = HostNow();
			const auto now = host.Time();
			graphics.switches->Update(now ? *now : std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(), [&](unsigned style) { return host.LightStyle(style); });
			if (graphics.lightAbove)
				graphics.lightAbove->Switch(graphics.switches->Amounts());
		}

		/// The walls that light the ground: a far node's from as far as it's drawn, nearer its blocks' in full, or what of those there
		/// is until they're made
		void UpdateGlowWalls(State& state)
		{
			auto& graphics = *state.graphics;
			RunGlowProxies(state);
			if (graphics.glowSurfaces.empty())
				return;
			std::vector<GmxGlowLight> lights(graphics.farGlows.size());
			for (std::size_t k = 1; k < lights.size(); ++k)
				lights[k] = GlowLightOf(*graphics.farGlows[k]);
			// by day nothing does
			if (!LightAbove::Gives(lights) && !graphics.lightAbove->Glows())
				return;
			const auto nodeCount = static_cast<std::uint32_t>(graphics.sweepFar.size());
			using Shown = Graphics::GlowShown;
			std::vector<LightAbove::Walls> walls;
			std::vector<Shown> shown(nodeCount);
			auto take = [&](std::uint32_t index) {
				auto& draws = graphics.sweeps[index];
				if (!draws.made)
					return false;
				draws.used = std::max(draws.used, graphics.ground.frame);
				for (const auto& of : draws.glowWalls)
					walls.push_back(of.walls);
				return true;
			};
			// a block's in full are the same walls with its eaves and without
			auto takeWhole = [&](std::uint32_t n) {
				const bool plain = graphics.glowShown[n].plain;
				for (const bool as : {plain, !plain})
				{
					if (take(nodeCount * (as ? 2 : 1) + n))
					{
						shown[n] = {Shown::Full, as};
						return true;
					}
				}
				return false;
			};
			auto takeFar = [&](std::uint32_t n) {
				if (!take(n))
					return false;
				const auto level = static_cast<std::int8_t>(graphics.sweepFar[n].level);
				auto mark = [&](auto&& self, std::uint32_t at) -> void {
					shown[at] = {level};
					for (auto child : graphics.sweepFar[at].children)
					{
						if (child >= 0)
							self(self, static_cast<std::uint32_t>(child));
					}
				};
				mark(mark, n);
				return true;
			};
			// whether all of the node's is there
			auto cut = [&](auto&& self, std::uint32_t n) -> bool {
				const auto& node = graphics.sweepFar[n];
				const double distance = BoxDistance(graphics.eye, node.bounds) / graphics.detail;
				if (node.level == 0)
					return distance <= SweepReach ? takeWhole(n) || takeFar(n) : takeFar(n) || takeWhole(n);
				if (distance > SweepReach * static_cast<double>(1 << node.level) && takeFar(n))
					return true;
				const auto before = walls.size();
				bool all = true;
				for (auto child : node.children)
					all = (child < 0 || self(self, static_cast<std::uint32_t>(child))) && all;
				if (all)
					return true;
				if (graphics.sweeps[n].made)
				{
					walls.resize(before);
					return takeFar(n);
				}
				return false;
			};
			graphics.glowShown.resize(nodeCount);
			for (auto root : graphics.sweepFarRoots)
				cut(cut, static_cast<std::uint32_t>(root));
			std::vector<GmxLightChange> changes;
			for (std::uint32_t n = 0; n < nodeCount; ++n)
			{
				const auto was = graphics.glowShown[n].level, now = shown[n].level;
				if (graphics.sweepFar[n].level > 0 || was == now)
					continue;
				// boxes give as much light as what they stand for, only not quite where
				const int squares = was == Shown::None || now == Shown::None ? std::numeric_limits<int>::max() : GlowSquares + std::max(was, now);
				const auto& bounds = graphics.sweepFar[n].bounds;
				changes.push_back({{bounds.min.x - graphics.glowReach, bounds.min.y - graphics.glowReach}, {bounds.max.x + graphics.glowReach, bounds.max.y + graphics.glowReach},
					squares});
			}
			graphics.glowShown = std::move(shown);
			graphics.lightAbove->SetWalls(std::move(walls), std::move(lights), std::move(changes));
		}

		/// The asked for sweep cells' meshes, the nearest first, for a few ms a frame. Past the budget the least recently
		/// drawn are let go
		void UpdateSweeps(State& state)
		{
			auto& graphics = *state.graphics;
			if (!graphics.sweepWorker)
				return;
			auto frame = graphics.ground.frame;
			auto& requests = graphics.sweepRequests;
			std::erase_if(requests, [&](std::uint32_t cell) { return graphics.sweeps[cell].made || graphics.sweeps[cell].preparing; });
			std::ranges::sort(requests, {}, [&](std::uint32_t cell) { return BoxDistance(graphics.eye, SweepBounds(graphics, cell)); });
			graphics.sweepWorker->Want(requests);
			for (auto& prepared : graphics.sweepWorker->Take())
			{
				graphics.sweeps[prepared.index].preparing = true;
				graphics.preparedSweeps.push_back(std::move(prepared));
			}
			requests.clear();
			if (!graphics.preparedSweeps.empty())
			{
				RenderContext context(state.materials);
				if (!context)
					return;
				ProfileTimer timer(ProfilePart::SweepMeshes);
				auto started = std::chrono::steady_clock::now();
				std::size_t made = 0;
				for (; made < graphics.preparedSweeps.size(); ++made)
				{
					if (timer.count > 0 && std::chrono::steady_clock::now() - started > SweepMeshTime)
						break;
					auto& prepared = graphics.preparedSweeps[made];
					// one not wanted lately waits until it's asked for again
					if (graphics.sweeps[prepared.index].wanted + 2 < frame)
					{
						graphics.sweeps[prepared.index].preparing = false;
						FreeSweepMeshes(prepared.cells, prepared.glowWalls);
					}
					else
					{
						MakeSweepMeshes(graphics, *context, prepared);
						++timer.count;
					}
				}
				graphics.preparedSweeps.erase(graphics.preparedSweeps.begin(), graphics.preparedSweeps.begin() + static_cast<std::ptrdiff_t>(made));
			}
			// over the limit with nothing to let go of there's a lot to look through
			constexpr std::uint64_t LookEvery = 16;
			if (graphics.sweepVertices <= Kept(SweepVerticesKept) || frame % LookEvery != 0)
				return;
			RenderContext context(state.materials);
			if (!context)
				return;
			std::vector<std::uint32_t> held;
			for (std::uint32_t cell = 0; cell < graphics.sweeps.size(); ++cell)
			{
				if (graphics.sweeps[cell].made && graphics.sweeps[cell].used + 2 < frame)
					held.push_back(cell);
			}
			std::ranges::sort(held, {}, [&](std::uint32_t cell) { return graphics.sweeps[cell].used; });
			for (auto cell : held)
			{
				if (graphics.sweepVertices <= Kept(SweepVerticesKept) * 3 / 4)
					break;
				auto& draws = graphics.sweeps[cell];
				for (auto& drawn : draws.drawn)
					Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, drawn.mesh);
				FreeSweepMeshes(draws.cells, draws.glowWalls);
				graphics.sweepVertices -= draws.vertices;
				draws = {};
			}
		}

		/// What DrawSweeps draws for: a view, a view's depth, which goes without what's far off as what's behind it's nearer, or
		/// the sun's shadows
		enum class SweepPass
		{
			Seen,
			Depth,
			Shadow,
		};

		/// Calls draw with each Drawn of the sweeps that are visible: the far nodes from their roots, a node as its strips
		/// once the eye is as many times SweepReach from it as it has blocks a side, else its children, and a block within
		/// SweepReach as its cells in full. In a zoomed view what's seen counts as that much nearer. What's wanted without
		/// meshes is asked for, seen or not, and what it's to take over from is drawn until it's made
		template <class Draw, class DrawCell>
		void DrawSweeps(State& state, const math::Vector3d& eye, const std::function<bool(const partition::Bounds&)>& visible, Draw&& draw, DrawCell&& drawCell,
			SweepPass pass = SweepPass::Seen)
		{
			auto& graphics = *state.graphics;
			if (graphics.sweepFar.empty())
				return;
			auto frame = graphics.ground.frame;
			auto nodeCount = static_cast<std::uint32_t>(graphics.sweepFar.size());
			// whether it's made. Asked for if not, held if so
			auto have = [&](std::uint32_t index) {
				auto& draws = graphics.sweeps[index];
				if (draws.made)
				{
					draws.used = frame;
					return true;
				}
				if (draws.wanted != frame)
				{
					draws.wanted = frame;
					graphics.sweepRequests.push_back(index);
				}
				return false;
			};
			auto show = [&](std::uint32_t index) {
				graphics.sweeps[index].used = frame;
				if (pass == SweepPass::Seen)
					graphics.sweeps[index].viewed = frame;
				for (const auto& drawn : graphics.sweeps[index].drawn)
				{
					if (visible(drawn.bounds))
						draw(drawn);
				}
				for (const auto& cell : graphics.sweeps[index].cells)
				{
					if (visible(cell.bounds))
						drawCell(cell);
				}
			};
			std::vector<std::int32_t> stack(graphics.sweepFarRoots.begin(), graphics.sweepFarRoots.end());
			while (!stack.empty())
			{
				auto n = static_cast<std::uint32_t>(stack.back());
				stack.pop_back();
				const auto& node = graphics.sweepFar[n];
				double distance = BoxDistance(eye, node.bounds);
				double reach = SweepReach * static_cast<double>(1 << node.level);
				bool seen = visible(node.bounds);
				if (pass == SweepPass::Shadow)
				{
					if (distance > SweepShadowReach)
						continue;
					// as the view has it, or it would be in its own shadow
					if (node.level == 0)
					{
						const std::array<std::uint32_t, 3> versions = {nodeCount + n, nodeCount * 2 + n, n};
						const auto viewed = std::ranges::find_if(versions,
							[&](std::uint32_t index) { return graphics.sweeps[index].made && graphics.sweeps[index].viewed + 2 >= frame; });
						if (viewed != versions.end())
						{
							if (seen)
								show(*viewed);
							continue;
						}
					}
				}
				else if (seen)
					distance /= graphics.zoom;
				distance /= graphics.detail;
				if (node.level == 0 && distance <= SweepReach)
				{
					bool plain = graphics.worldMeshes && distance > SweepFullReach;
					auto wanted = nodeCount * (plain ? 2 : 1) + n, other = nodeCount * (plain ? 1 : 2) + n;
					if (have(wanted))
					{
						if (seen)
							show(wanted);
					}
					else if (seen)
					{
						for (auto instead : {other, n})
						{
							if (graphics.sweeps[instead].made)
							{
								show(instead);
								break;
							}
						}
					}
					continue;
				}
				if (distance > reach || node.level == 0)
				{
					// what's hidden behind it, or in its shadow, is nearer
					if (pass == SweepPass::Depth)
						continue;
					// its meshes are asked for a little before they're seen
					if ((seen || distance < reach * 2.0) && have(n) && seen)
						show(n);
					continue;
				}
				bool ready = true;
				for (auto child : node.children)
				{
					if (child >= 0)
						ready = have(static_cast<std::uint32_t>(child)) && ready;
				}
				if (ready || !graphics.sweeps[n].made)
				{
					for (auto child : node.children)
					{
						if (child >= 0)
							stack.push_back(child);
					}
					continue;
				}
				if (seen)
					show(n);
			}
		}

		/// A view's depth split: the projection that draws what's past DepthSplit (only in the view's first world lists),
		/// the view's own, and the plane nearer than the split, in the world for the material system and in clip space for
		/// the props
		struct DepthSplitView
		{
			std::optional<ViewMatrix> beyond;
			ViewMatrix projection{};
			std::array<float, 4> nearPlane{};
			std::array<float, 4> nearClip{};
			/// A point's depth in the view (its w), from where it is in the frame
			std::array<double, 4> depth{};
		};

		/// Nullopt for a view the split can't be made in: no perspective, or a far plane before the split
		std::optional<DepthSplitView> SplitDepth(State& state, void* c, const math::Vector3d& view)
		{
			DepthSplitView split;
			Virtual<void (*)(void*, int, ViewMatrix*)>(c, layout.getMatrixSlot)(c, MaterialProjection, &split.projection);
			const auto& p = split.projection.m;
			// m[2][2] = far / (near - far), m[2][3] = near * far / (near - far), m[3][2] = -1
			if (p[3][2] != -1.0f || p[2][2] == 0.0f)
				return std::nullopt;
			double nearZ = static_cast<double>(p[2][3]) / p[2][2];
			// m[2][2] is -1 for one too far to tell
			double farZ = p[2][2] == -1.0f ? 1e30 : static_cast<double>(p[2][3]) / (p[2][2] + 1.0);
			if (!(nearZ > 0.0) || !(farZ > DepthSplit * 2.0) || nearZ >= DepthSplit)
				return std::nullopt;
			auto viewProjection = CurrentViewProjection();
			if (!viewProjection)
				return std::nullopt;
			// the view's depth of a point is the view-projection's last row with it
			const auto& m = *viewProjection;
			double length = std::sqrt(double(m[12]) * m[12] + double(m[13]) * m[13] + double(m[14]) * m[14]);
			if (!(length > 0.0))
				return std::nullopt;
			split.depth = {m[12], m[13], m[14], m[15]};
			split.nearPlane = {static_cast<float>(-m[12] / length), static_cast<float>(-m[13] / length), static_cast<float>(-m[14] / length),
				static_cast<float>((m[15] - DepthSplit) / length)};
			// in clip space: z over w at the split's depth or less
			double zAtSplit = (static_cast<double>(p[2][2]) * -DepthSplit + p[2][3]) / DepthSplit;
			split.nearClip = {0.0f, 0.0f, -1.0f, static_cast<float>(zAtSplit)};
			auto frame = state.graphics->ground.frame;
			if (frame != state.splitFrame || view != state.splitEye || !(split.projection == state.splitProjection))
			{
				state.splitFrame = frame;
				state.splitEye = view;
				state.splitProjection = split.projection;
				// a little nearer than the split, which the nearer part is cut at
				double from = DepthSplit * 0.98;
				auto beyond = split.projection;
				beyond.m[2][2] = static_cast<float>(farZ / (from - farZ));
				beyond.m[2][3] = static_cast<float>(from * farZ / (from - farZ));
				split.beyond = beyond;
			}
			return split;
		}

		/// Inverts a 4x4 matrix by Gauss-Jordan. False when it's singular
		bool Invert(const std::array<double, 16>& in, std::array<double, 16>& out)
		{
			double m[4][8];
			for (int r = 0; r < 4; ++r)
			{
				for (int c = 0; c < 4; ++c)
				{
					m[r][c] = in[static_cast<std::size_t>(r * 4 + c)];
					m[r][c + 4] = r == c ? 1.0 : 0.0;
				}
			}
			for (int c = 0; c < 4; ++c)
			{
				int pivot = c;
				for (int r = c + 1; r < 4; ++r)
				{
					if (std::abs(m[r][c]) > std::abs(m[pivot][c]))
						pivot = r;
				}
				if (std::abs(m[pivot][c]) < 1e-12)
					return false;
				std::swap(m[c], m[pivot]);
				double scale = 1.0 / m[c][c];
				for (double& value : m[c])
					value *= scale;
				for (int r = 0; r < 4; ++r)
				{
					if (r == c)
						continue;
					double factor = m[r][c];
					for (int k = 0; k < 8; ++k)
						m[r][k] -= factor * m[c][k];
				}
			}
			for (int r = 0; r < 4; ++r)
				for (int c = 0; c < 4; ++c)
					out[static_cast<std::size_t>(r * 4 + c)] = m[r][c + 4];
			return true;
		}

		/// What a world to texture matrix in the frame projects onto its texture, 0 to 1 deep: a box in the world
		std::optional<partition::Bounds> ProjectedBounds(const std::array<float, 16>& worldToTexture, const math::Vector3d& frame)
		{
			std::array<double, 16> m{}, inverse{};
			for (std::size_t k = 0; k < 16; ++k)
				m[k] = worldToTexture[k];
			if (!Invert(m, inverse))
				return std::nullopt;
			partition::Bounds box{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
			for (int corner = 0; corner < 8; ++corner)
			{
				// the corner's texture coordinates times w: x / w and y / w 0 or 1, z / w 0 or 1, w 1
				double p[4] = {corner & 1 ? 1.0 : 0.0, corner & 2 ? 1.0 : 0.0, corner & 4 ? 1.0 : 0.0, 1.0};
				double world[4] = {};
				for (int r = 0; r < 4; ++r)
					for (int c = 0; c < 4; ++c)
						world[r] += inverse[static_cast<std::size_t>(r * 4 + c)] * p[c];
				if (std::abs(world[3]) < 1e-12)
					return std::nullopt;
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					double at = world[axis] / world[3] + frame[axis];
					box.min[axis] = std::min(box.min[axis], at);
					box.max[axis] = std::max(box.max[axis], at);
				}
			}
			return box;
		}

		/// GMod's FlashlightState_t: 0x98 bytes as CShadowMgr::UpdateFlashlightState copies it (engine.dll 0x180151977 in
		/// 2026.09.17). Up to the shadow quality it's the SDK's, at the offsets ProjectedTexture's setters write (8 into
		/// the object, as SetNearZ writes +0x24 at client.dll 0x18010a204). Past it are GMod's orthographic projection and
		/// scissor, off when zero
		struct FlashlightState
		{
			float origin[3];
			float orientation[4];
			float nearZ;
			float farZ;
			float horizontalFov;
			float verticalFov;
			float quadraticAtten;
			float linearAtten;
			float constantAtten;
			float color[4];
			void* texture;
			int textureFrame;
			bool enableShadows;
			bool drawShadowFrustum;
			float shadowMapResolution;
			float shadowFilterSize;
			float shadowSlopeScaleDepthBias;
			float shadowDepthBias;
			float shadowJitterSeed;
			float shadowAtten;
			int shadowQuality;
			std::byte gmod[0x98 - 0x74];
		};
		static_assert(sizeof(FlashlightState) == 0x98 && offsetof(FlashlightState, nearZ) == 0x1c && offsetof(FlashlightState, texture) == 0x48 &&
			offsetof(FlashlightState, shadowFilterSize) == 0x5c && offsetof(FlashlightState, shadowQuality) == 0x70);

		/// A dynamic light's cookie: white with a black edge, so a face lights nothing past its own quarter of the view
		constexpr int CookieSize = 32;
		/// Its face's field of view: 90 degrees across the white
		double CookieFov()
		{
			return 2.0 * std::atan(0.5 / (0.5 - 1.0 / CookieSize)) * 180.0 / std::numbers::pi;
		}

		/// MIN_LIGHTING_VALUE, the least minlight the engine gives a dynamic light on the world
		constexpr float LeastMinLight = 20.0f / 256.0f;

		void* LightCookie(State& state)
		{
			if (state.cookie)
				return state.cookie;
			std::vector<std::byte> bits(static_cast<std::size_t>(CookieSize) * CookieSize * 4, std::byte{0});
			for (int y = 1; y + 1 < CookieSize; ++y)
			{
				for (int x = 1; x + 1 < CookieSize; ++x)
				{
					auto* texel = bits.data() + (static_cast<std::size_t>(y) * CookieSize + x) * 4;
					std::fill(texel, texel + 4, std::byte{0xff});
				}
			}
			state.cookie = Virtual<void* (*)(void*, const char*, const char*, int, int, int, int, int, std::byte*, int)>(state.materials,
				layout.createTextureFromBitsSlot)(state.materials, "_rt_gmx_light_cookie", "Other textures", CookieSize, CookieSize, 1, Rgba8888,
				static_cast<int>(bits.size()), bits.data(), TextureFlags | SingleCopyFlag);
			return state.cookie;
		}

		/// A face of a point light, or a spotlight: the state and its world to texture matrix, in the frame
		std::pair<FlashlightState, ViewMatrix> LightFace(const WorldLight& light, const math::Vector3d& origin, const math::Vector3d& forward,
			double fov, void* cookie)
		{
			FlashlightState state{};
			state.origin[0] = static_cast<float>(origin.x);
			state.origin[1] = static_cast<float>(origin.y);
			state.origin[2] = static_cast<float>(origin.z);
			state.orientation[3] = 1.0f;
			state.nearZ = 1.0f;
			state.farZ = static_cast<float>(light.radius);
			state.horizontalFov = state.verticalFov = static_cast<float>(fov);
			float minLight = std::max(light.minLight, LeastMinLight);
			state.constantAtten = -minLight;
			state.quadraticAtten = static_cast<float>(minLight * light.radius * light.radius);
			state.color[0] = light.color.x;
			state.color[1] = light.color.y;
			state.color[2] = light.color.z;
			state.texture = cookie;
			state.shadowMapResolution = 1024.0f;
			state.shadowFilterSize = 3.0f;

			// rows left, up and forward from the light (CClientShadowMgr::BuildWorldToShadowMatrix), then
			// MatrixBuildPerspective's: x and y negated, then shifted and halved into 0 to 1
			math::Vector3d up = std::abs(forward.z) < 0.9 ? math::Vector3d{0.0, 0.0, 1.0} : math::Vector3d{1.0, 0.0, 0.0};
			auto left = math::Normalized(math::Cross(up, forward));
			up = math::Cross(forward, left);
			double k = 1.0 / std::tan(fov * std::numbers::pi / 360.0);
			double n = state.nearZ, f = state.farZ;
			const math::Vector3d* rows[3] = {&left, &up, &forward};
			double view[3][4];
			for (int r = 0; r < 3; ++r)
			{
				view[r][0] = rows[r]->x;
				view[r][1] = rows[r]->y;
				view[r][2] = rows[r]->z;
				view[r][3] = -math::Dot(*rows[r], origin);
			}
			ViewMatrix out{};
			for (int c = 0; c < 4; ++c)
			{
				out.m[0][c] = static_cast<float>(-0.5 * k * view[0][c] + 0.5 * view[2][c]);
				out.m[1][c] = static_cast<float>(-0.5 * k * view[1][c] + 0.5 * view[2][c]);
				out.m[2][c] = static_cast<float>(f / (f - n) * view[2][c] + (c == 3 ? n * f / (n - f) : 0.0));
				out.m[3][c] = static_cast<float>(view[2][c]);
			}
			return {state, out};
		}

		/// The view's pixels a box in the world can cover, as SetScissorRect takes them. Nullopt for all of them
		std::optional<std::array<int, 4>> ScreenRect(void* c, const partition::Bounds& box, const math::Vector3d& frame)
		{
			auto viewProjection = CurrentViewProjection();
			if (!viewProjection)
				return std::nullopt;
			int x = 0, y = 0, width = 0, height = 0;
			Virtual<void (*)(void*, int&, int&, int&, int&)>(c, layout.getViewportSlot)(c, x, y, width, height);
			if (width <= 0 || height <= 0)
				return std::nullopt;
			const auto& m = *viewProjection;
			double left = 1.0, right = -1.0, top = 1.0, bottom = -1.0;
			for (int corner = 0; corner < 8; ++corner)
			{
				math::Vector3d p{corner & 1 ? box.max.x : box.min.x, corner & 2 ? box.max.y : box.min.y, corner & 4 ? box.max.z : box.min.z};
				p -= frame;
				double clip[4];
				for (int r = 0; r < 4; ++r)
					clip[r] = m[static_cast<std::size_t>(r * 4)] * p.x + m[static_cast<std::size_t>(r * 4 + 1)] * p.y +
						m[static_cast<std::size_t>(r * 4 + 2)] * p.z + m[static_cast<std::size_t>(r * 4 + 3)];
				// behind the eye, it can reach any pixel
				if (clip[3] <= 1e-3)
					return std::nullopt;
				left = std::min(left, clip[0] / clip[3]);
				right = std::max(right, clip[0] / clip[3]);
				bottom = std::min(bottom, clip[1] / clip[3]);
				top = std::max(top, clip[1] / clip[3]);
			}
			auto pixelX = [&](double ndc) { return x + static_cast<int>(std::floor((std::clamp(ndc, -1.0, 1.0) + 1.0) * 0.5 * width)); };
			auto pixelY = [&](double ndc) { return y + static_cast<int>(std::floor((1.0 - std::clamp(ndc, -1.0, 1.0)) * 0.5 * height)); };
			return std::array{pixelX(left), pixelY(top), pixelX(right) + 1, pixelY(bottom) + 1};
		}

		/// The rows taking a place from the eye to the view's clip space x, y and w
		std::optional<std::array<float, 12>> ClipFrom(const math::Vector3d& eye, const math::Vector3d& frame)
		{
			auto toFrame = CurrentViewProjection();
			if (!toFrame)
				return std::nullopt;
			std::array<float, 12> toClip;
			auto offset = eye - frame;
			for (std::size_t k = 0; k < 3; ++k)
			{
				const float* row = toFrame->data() + (k == 2 ? 12 : k * 4);
				for (std::size_t c = 0; c < 3; ++c)
					toClip[k * 4 + c] = row[c];
				toClip[k * 4 + 3] = static_cast<float>(row[0] * offset.x + row[1] * offset.y + row[2] * offset.z + row[3]);
			}
			return toClip;
		}

		/// How high a unit is one away, over the view's height, from rows taking a place to clip space
		float PlantPixels(std::span<const float> toClip, bool orthographic)
		{
			if (orthographic)
				return static_cast<float>(0.5 * UsualHeightScale());
			return 0.5f * std::sqrt(toClip[4] * toClip[4] + toClip[5] * toClip[5] + toClip[6] * toClip[6]);
		}

		/// How far plants throw shadows from the eye: past the third cascade one is less than a texel
		constexpr double PlantShadowReach = 98304.0;

		/// The map's trees and bushes
		void DrawPlants(State& state, void* c, const math::Vector3d& eye, const math::Vector3d& frame, bool shadow, const std::function<bool(const partition::Bounds&)>& visible)
		{
			auto& graphics = *state.graphics;
			if (!graphics.plants)
				return;
			auto toClip = ClipFrom(eye, frame);
			if (!toClip)
				return;
			ProfileGpuTimer gpu(ProfilePart::GpuPlants);
			Plants::View view;
			view.eye = eye;
			view.inFrame = eye - frame;
			view.toClip = *toClip;
			if (!shadow)
				graphics.plantPixels = PlantPixels(*toClip, graphics.orthographic);
			view.pixels = static_cast<float>(graphics.plantPixels * graphics.detail);
			view.zoom = shadow ? 1.0 : graphics.zoom;
			view.shadow = shadow;
			view.hides = !shadow && !graphics.orthographic;
			if (shadow)
				view.reach = PlantShadowReach;
			if (!graphics.plants->Pick(view, visible))
				return;
			auto offset = eye - frame;
			Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
			Virtual<void (*)(void*, float, float, float)>(c, layout.translateSlot)(c, static_cast<float>(offset.x), static_cast<float>(offset.y),
				static_cast<float>(offset.z));
			// leaves go into a map of their own in a shadow, all after the rest
			for (std::size_t i = 0; i < graphics.plantMaterials.size() * (shadow ? 2 : 1); ++i)
			{
				const auto b = i % graphics.plantMaterials.size();
				const auto& held = graphics.plantMaterials[b];
				if (!held.material || !held.carrier || (shadow && held.alphaTested != (i != b)))
					continue;
				Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, held.material, nullptr);
				BindLight(state, c, held.material, NoPage);
				// a lamp's glass goes with its light
				const auto& lights = graphics.plants->Materials()[b].lights;
				const float all = HostNow().LampAmount();
				const bool lit = lights.empty() || !graphics.switches || std::ranges::any_of(lights, [&](std::uint32_t light) {
					const auto amount = graphics.switches->Amounts()[graphics.switches->Of(light)];
					return all * amount.lit * amount.bright > 0.0f;
				});
				const Glowing glowing(held.glow, lit ? 1.0f : 0.0f);
				if (QueueOnRenderThread([b] { HostNow().ShaderApi()->SetPlantDraws(static_cast<int>(b)); }))
				{
					Virtual<void (*)(void*, int, int)>(held.carrier, DrawSlot)(held.carrier, -1, 0);
					QueueOnRenderThread([] { HostNow().ShaderApi()->SetPlantDraws(-1); });
				}
			}
			Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
		}

		/// World cells to draw, by material, or all as one for their depth
		class WorldDraws
		{
		public:
			/// glows: not for a light's pass over what's drawn already
			WorldDraws(State& state, void* context, const math::Vector3d& frame, const math::Vector3d& eye, bool glows = true)
				: state_(state), context_(context), frame_(frame), eye_(eye), glows_(glows)
			{
			}

			void Add(const WorldCell& cell, bool depthOnly)
			{
				auto offset = (cell.corner - eye_).ToFloat();
				auto add = [&](std::vector<GmxWorldDraw>& draws, std::uint32_t first, std::uint32_t count) -> GmxWorldDraw& {
					return draws.emplace_back(GmxWorldDraw{cell.mesh.block, cell.mesh.vertexOffset, cell.mesh.firstIndex + first, count, cell.mesh.wide,
						cell.mesh.bump, {offset.x, offset.y, offset.z}, 0, 0, 0});
				};
				if (depthOnly && cell.solid)
					add(depth_, 0, cell.solid);
				for (const auto& part : cell.parts)
				{
					if (depthOnly && part.first < cell.solid)
						continue;
					if (part.material >= byMaterial_.size())
						byMaterial_.resize(part.material + 1);
					auto& list = byMaterial_[part.material];
					auto& lengths = state_.graphics->worldDrawCounts;
					if (list.capacity() == 0 && part.material < lengths.size())
						list.reserve(lengths[part.material]);
					auto& draw = add(list, part.first, part.count);
					if (cell.mesh.pieces)
					{
						draw.pieces = cell.mesh.pieces + part.firstPiece * sizeof(GmxWorldPiece);
						draw.pieceCount = part.pieces;
					}
					draw.batch = static_cast<int>(part.material);
				}
			}

			/// Draws them and what between draws, leaving out what's hidden behind either
			void FlushSeen(const std::function<void()>& between)
			{
				auto* api = HostNow().ShaderApi();
				auto fromEye = ClipFrom(eye_, frame_);
				if (!api || !api->CullsWorld() || !fromEye || !depth_.empty() || state_.graphics->orthographic)
				{
					Flush();
					between();
					return;
				}
				auto whole = std::make_shared<std::vector<GmxWorldDraw>>();
				struct Batch
				{
					std::size_t material, first, count;
				};
				std::vector<Batch> batches;
				// about as many the next time
				auto& lengths = state_.graphics->worldDrawCounts;
				lengths.resize(std::max(lengths.size(), byMaterial_.size()));
				for (std::size_t m = 0; m < byMaterial_.size(); ++m)
				{
					lengths[m] = byMaterial_[m].size() + byMaterial_[m].size() / 8;
					auto& list = byMaterial_[m];
					if (list.empty())
						continue;
					std::ranges::sort(list, {}, [](const GmxWorldDraw& draw) { return std::tuple(draw.block, draw.wide, draw.bump); });
					batches.push_back({m, whole->size(), list.size()});
					whole->insert(whole->end(), list.begin(), list.end());
				}
				byMaterial_.clear();
				auto toClip = *fromEye;
				auto drawAll = [&] {
					for (const auto& batch : batches)
					{
						const auto& material = state_.graphics->sweepMaterials[batch.material];
						Draw(material.material, material.carrier, whole, batch.first, batch.count, &material);
					}
				};
				bool culled;
				{
					ProfileGpuTimer gpu(ProfilePart::GpuCull);
					culled = QueueOnRenderThread([api, whole, toClip, bent = CurrentLandBend().has_value()] { api->CullWorld(whole->data(), static_cast<int>(whole->size()), toClip.data(), bent); });
				}
				{
					ProfileGpuTimer gpu(ProfilePart::GpuSeen);
					drawAll();
				}
				between();
				if (!culled)
					return;
				{
					ProfileGpuTimer gpu(ProfilePart::GpuCull);
					QueueOnRenderThread([api] { api->CullWorldAgain(); });
				}
				{
					ProfileGpuTimer gpu(ProfilePart::GpuNewlySeen);
					drawAll();
				}
				QueueOnRenderThread([api, whole] { api->CullWorld(nullptr, 0, nullptr, false); });
			}

			/// Draws them, from the eye: their places come out as near it as they are
			void Flush()
			{
				const auto& materials = state_.graphics->sweepMaterials;
				if (!depth_.empty())
				{
					auto carrier = std::ranges::find_if(materials, [](const SweepMaterial& material) { return material.carrier != nullptr; });
					if (carrier != materials.end() && state_.writeZ)
						Draw(state_.writeZ, carrier->carrier, std::move(depth_));
				}
				for (std::size_t m = 0; m < byMaterial_.size(); ++m)
				{
					if (byMaterial_[m].empty())
						continue;
					Draw(materials[m].material, materials[m].carrier, std::move(byMaterial_[m]), glows_ ? &materials[m] : nullptr);
				}
				depth_.clear();
				byMaterial_.clear();
			}

		private:
			/// glows: how it does, null for not at all
			void Draw(void* material, void* carrier, std::vector<GmxWorldDraw> list, const SweepMaterial* glows = nullptr)
			{
				std::ranges::sort(list, {}, [](const GmxWorldDraw& draw) { return std::tuple(draw.block, draw.wide, draw.bump); });
				auto count = list.size();
				Draw(material, carrier, std::make_shared<const std::vector<GmxWorldDraw>>(std::move(list)), 0, count, glows);
			}

			void Draw(void* material, void* carrier, std::shared_ptr<const std::vector<GmxWorldDraw>> draws, std::size_t first, std::size_t count, const SweepMaterial* glows)
			{
				auto* c = context_;
				Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, material, nullptr);
				if (material != state_.writeZ)
					BindLight(state_, c, material, NoPage);
				// its proxies have run
				std::optional<Glowing> glowing;
				if (glows)
					glowing.emplace(*state_.graphics, *glows);
				auto offset = eye_ - frame_;
				const bool street = glows && glows->street;
				Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
				Virtual<void (*)(void*, float, float, float)>(c, layout.translateSlot)(c, static_cast<float>(offset.x), static_cast<float>(offset.y),
					static_cast<float>(offset.z));
				if (QueueOnRenderThread([draws, first, count, street] {
						HostNow().ShaderApi()->SetStreet(street);
						HostNow().ShaderApi()->SetWorldDraws(draws->data() + first, static_cast<int>(count));
					}))
				{
					Virtual<void (*)(void*, int, int)>(carrier, DrawSlot)(carrier, -1, 0);
					QueueOnRenderThread([draws] {
						HostNow().ShaderApi()->SetWorldDraws(nullptr, 0);
						HostNow().ShaderApi()->SetStreet(false);
					});
				}
				Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
			}

			State& state_;
			void* context_;
			math::Vector3d frame_, eye_;
			bool glows_;
			std::vector<GmxWorldDraw> depth_;
			std::vector<std::vector<GmxWorldDraw>> byMaterial_;
		};

		partition::Bounds Moved(const partition::Bounds& bounds, const math::Vector3d& corner, const math::Matrix3x4d& matrix)
		{
			auto world = Empty;
			for (int i = 0; i < 8; ++i)
				Grow(world, math::VectorTransform(corner + math::Vector3d{i & 1 ? bounds.max.x : bounds.min.x, i & 2 ? bounds.max.y : bounds.min.y, i & 4 ? bounds.max.z : bounds.min.z}, matrix));
			return world;
		}

		ViewMatrix Rows(const math::Matrix3x4d& matrix)
		{
			ViewMatrix out{};
			for (int row = 0; row < 3; ++row)
			{
				for (int column = 0; column < 4; ++column)
					out.m[row][column] = static_cast<float>(matrix.m[row][column]);
			}
			out.m[3][3] = 1.0f;
			return out;
		}

		/// An editor's meshes, those that let light through on their own
		void DrawLive(State& state, void* c, const math::Vector3d& frame, const math::Vector3d& eye, const std::function<bool(const partition::Bounds&)>& visible,
			bool depthOnly, bool translucent)
		{
			auto& live = state.live;
			if (!live.shown || live.meshes.empty())
				return;
			/// By place and material
			std::map<std::pair<int, const std::string*>, std::vector<GmxWorldDraw>> world;
			std::map<int, std::vector<GmxWorldDraw>> depth;
			std::vector<LiveMesh*> own;
			std::unordered_map<int, math::Vector3d> eyes;
			for (auto& [id, mesh] : live.meshes)
			{
				const auto& material = live.materials.at(*mesh.material);
				if (Virtual<bool (*)(void*)>(material.material, layout.isTranslucentSlot)(material.material) != translucent)
					continue;
				const auto& place = live.places.at(mesh.place);
				if (mesh.version != place.version)
				{
					mesh.world = Moved(mesh.bounds, mesh.corner, place.matrix);
					mesh.version = place.version;
				}
				if (!visible(mesh.world))
					continue;
				if (mesh.own)
				{
					own.push_back(&mesh);
					continue;
				}
				auto [from, fresh] = eyes.try_emplace(mesh.place);
				if (fresh)
				{
					math::Matrix3x4d inverse;
					from->second = math::InvertAffine(place.matrix, inverse) ? math::VectorTransform(eye, inverse) : mesh.corner;
				}
				const auto offset = (mesh.corner - from->second).ToFloat();
				const GmxWorldDraw draw{mesh.mesh.block, mesh.mesh.vertexOffset, mesh.mesh.firstIndex, mesh.count, mesh.mesh.wide, mesh.mesh.bump, {offset.x, offset.y, offset.z}, 0, 0, 0};
				if (depthOnly && !material.alphaTested && state.writeZ)
					depth[mesh.place].push_back(draw);
				else
					world[{mesh.place, mesh.material}].push_back(draw);
			}
			auto drawWorld = [&](int placeId, void* material, void* carrier, std::vector<GmxWorldDraw>& list, const GlowLook* glow) {
				std::ranges::sort(list, {}, [](const GmxWorldDraw& draw) { return std::tuple(draw.block, draw.wide, draw.bump); });
				auto matrix = live.places.at(placeId).matrix;
				matrix.SetOrigin(eye - frame);
				Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, material, nullptr);
				if (material != state.writeZ)
					BindLight(state, c, material, NoPage);
				const Glowing glowing(glow);
				Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
				const auto rows = Rows(matrix);
				Virtual<void (*)(void*, const ViewMatrix*)>(c, layout.loadMatrixSlot)(c, &rows);
				auto draws = std::make_shared<const std::vector<GmxWorldDraw>>(std::move(list));
				// a run has one kind of vertex
				for (std::size_t first = 0; first < draws->size();)
				{
					auto end = first + 1;
					while (end < draws->size() && (*draws)[end].bump == (*draws)[first].bump)
						++end;
					if (QueueOnRenderThread([draws, first, end] { HostNow().ShaderApi()->SetWorldDraws(draws->data() + first, static_cast<int>(end - first)); }))
					{
						Virtual<void (*)(void*, int, int)>(carrier, DrawSlot)(carrier, -1, 0);
						QueueOnRenderThread([draws] { HostNow().ShaderApi()->SetWorldDraws(nullptr, 0); });
					}
					first = end;
				}
				Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
			};
			const auto carrier = std::ranges::find_if(live.materials, [](const auto& each) { return each.second.carrier != nullptr; });
			for (auto& [place, list] : depth)
				drawWorld(place, state.writeZ, carrier->second.carrier, list, nullptr);
			for (auto& [key, list] : world)
			{
				const auto& material = live.materials.at(*key.second);
				drawWorld(key.first, material.material, material.carrier, list, depthOnly ? nullptr : material.glow);
			}
			std::ranges::sort(own, {}, [](const LiveMesh* mesh) { return mesh->material; });
			for (const auto* mesh : own)
			{
				const auto& material = live.materials.at(*mesh->material);
				auto* drawn = depthOnly && !material.alphaTested && state.writeZ ? state.writeZ : material.material;
				Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, drawn, nullptr);
				if (drawn == material.material)
					BindLight(state, c, drawn, NoPage);
				auto matrix = live.places.at(mesh->place).matrix;
				auto* api = mesh->ground && !depthOnly ? HostNow().ShaderApi() : nullptr;
				if (api)
					QueueOnRenderThread([api, constants = GroundConstants(*mesh->ground, matrix, frame)] { api->SetGround(&constants); });
				matrix.SetOrigin(math::VectorTransform(mesh->corner, matrix) - frame);
				const auto rows = Rows(matrix);
				Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
				Virtual<void (*)(void*, const ViewMatrix*)>(c, layout.loadMatrixSlot)(c, &rows);
				const Glowing glowing(depthOnly ? nullptr : material.glow);
				Virtual<void (*)(void*, int, int)>(mesh->own, DrawSlot)(mesh->own, -1, 0);
				Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
				if (api)
					QueueOnRenderThread([api] { api->SetGround(nullptr); });
			}
		}

		/// What the flashlights and dynamic lights reach, drawn again in flashlight mode, each light's pass scissored to
		/// where it can be seen
		void DrawLights(State& state, void* c, const math::Vector3d& frame, const math::Vector3d& eye,
			const std::function<bool(const partition::Bounds&)>& visible)
		{
			// no clip plane for what's behind a light: it cuts the triangles up another way than when they were drawn, and
			// whole ones come out behind themselves. The shaders leave out what's behind it
			auto pass = [&](const partition::Bounds& reach, auto&& setState) {
				if (!visible(reach))
					return;
				auto within = [&](const partition::Bounds& bounds) { return partition::Overlaps(bounds, reach) && visible(bounds); };
				auto rect = ScreenRect(c, reach, frame);
				if (rect)
					Virtual<void (*)(void*, int, int, int, int, bool)>(c, layout.setScissorRectSlot)(c, (*rect)[0], (*rect)[1], (*rect)[2], (*rect)[3], true);
				// a hair nearer: another shader can round the same place another way
				auto* api = HostNow().ShaderApi();
				bool nearer = api && QueueOnRenderThread([api] { api->SetDepthNearer(LightPassNearer); });
				if (!nearer)
					Virtual<void (*)(void*, float, float)>(c, layout.depthRangeSlot)(c, 0.0f, LightPassDepth);
				Virtual<void (*)(void*, bool)>(c, layout.setFlashlightModeSlot)(c, true);
				setState();
				Virtual<void (*)(void*, int)>(c, layout.matrixModeSlot)(c, MaterialModel);
				auto draw = [&](const Drawn& drawn) {
					if (drawn.translucent || !within(drawn.bounds) || !DrawnReady(*state.graphics, drawn))
						return;
					Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, drawn.material, nullptr);
					BindLight(state, c, drawn.material, drawn.page);
					auto offset = drawn.corner - frame;
					Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
					Virtual<void (*)(void*, float, float, float)>(c, layout.translateSlot)(c, static_cast<float>(offset.x), static_cast<float>(offset.y),
						static_cast<float>(offset.z));
					Virtual<void (*)(void*, int, int)>(drawn.mesh, DrawSlot)(drawn.mesh, -1, 0);
					Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
				};
				// only the LOD nodes the view drew. The others sit a little off the surface, and lit patches of them show
				// through it
				if (!state.graphics->lod.empty())
					DrawLod(*state.level, *state.graphics, eye, LodScale() * state.graphics->zoom * state.graphics->detail, within, draw);
				else
				{
					for (const auto& drawn : state.graphics->drawn)
						draw(drawn);
				}
				WorldDraws world(state, c, frame, eye, false);
				DrawSweeps(state, eye, within, draw, [&](const WorldCell& cell) { world.Add(cell, false); });
				world.Flush();
				DrawGround(state, c, frame, eye, within, false, false, false);
				Virtual<void (*)(void*, bool)>(c, layout.setFlashlightModeSlot)(c, false);
				if (nearer)
					QueueOnRenderThread([api] { api->SetDepthNearer(0.0f); });
				else
					Virtual<void (*)(void*, float, float)>(c, layout.depthRangeSlot)(c, 0.0f, 1.0f);
				if (rect)
					Virtual<void (*)(void*, int, int, int, int, bool)>(c, layout.setScissorRectSlot)(c, 0, 0, 0, 0, false);
			};

			for (const auto& [handle, shadow] : HostNow().Shadows())
			{
				if (!shadow.flashlight || !shadow.enabled || !shadow.projections)
					continue;
				auto reach = ProjectedBounds(shadow.worldToTexture, shadow.frame);
				if (!reach)
					continue;
				pass(*reach, [&, handle] { HostNow().SetFlashlight(handle); });
			}

			auto lights = HostNow().Lights();
			if (lights.empty() || !LightCookie(state))
				return;
			for (const auto& light : lights)
			{
				auto origin = light.origin - frame;
				math::Vector3d extent{light.radius, light.radius, light.radius};
				partition::Bounds reach{light.origin - extent, light.origin + extent};
				auto face = [&](const math::Vector3d& forward, double fov) {
					auto [lightState, worldToTexture] = LightFace(light, origin, forward, fov, state.cookie);
					pass(reach, [&] {
						Virtual<void (*)(void*, const FlashlightState&, const ViewMatrix&, void*)>(c, layout.setFlashlightStateExSlot)(c, lightState,
							worldToTexture, nullptr);
					});
				};
				if (light.outerAngle > 0.0f)
				{
					face(math::Normalized(math::Vector3d(light.direction)), std::min(2.0 * light.outerAngle, 170.0));
					continue;
				}
				for (const auto& forward : {math::Vector3d{1, 0, 0}, math::Vector3d{-1, 0, 0}, math::Vector3d{0, 1, 0}, math::Vector3d{0, -1, 0},
						 math::Vector3d{0, 0, 1}, math::Vector3d{0, 0, -1}})
					face(forward, CookieFov());
			}
		}
	}

	double UsualHeightScale()
	{
		// fov_desired 75, across a 4:3 screen
		static const double usual = 4.0 / 3.0 / std::tan(75.0 * std::numbers::pi / 360.0);
		return usual;
	}

	void TakeViewDetail(bool orthographic)
	{
		auto& state = Current();
		auto toClip = CurrentViewProjection();
		if (!state.graphics || !toClip)
			return;
		state.graphics->zoom = ViewZoom();
		state.graphics->detail = HostNow().MeshDetail();
		state.graphics->orthographic = orthographic;
		state.graphics->plantPixels = PlantPixels(*toClip, orthographic);
	}

	void DrawLevel(unsigned long flags, const math::Vector3d& view, const math::Vector3d& frame, const std::optional<math::Frustum>& frustum,
		bool orthographic)
	{
		auto& state = Current();
		// the sun's shadow maps are GMX's own: a flashlight's shadow views leave the world out
		auto sunEye = (flags & ShadowDepthPass) ? SunShadowPassEye() : std::nullopt;
		if (((flags & ShadowDepthPass) && !sunEye) || !state.graphics || !state.materials)
			return;
		if (state.firstDraw)
		{
			state.firstDraw = false;
			HostNow().LitLevelDrawn();
		}
		RenderContext context(state.materials);
		if (!context)
			return;
		auto* c = *context;
		// a sun pass picks its detail by the main view's eye
		auto eye = (sunEye ? *sunEye : view) + frame;
		if (!sunEye)
		{
			state.graphics->zoom = ViewZoom();
			state.graphics->detail = HostNow().MeshDetail();
			state.graphics->orthographic = orthographic;
		}
		if (!(flags & (ReflectionPass | RefractionPass)) && !sunEye)
		{
			state.graphics->eye = eye;
			if (!state.seaSight || state.seaSight->frame != state.graphics->ground.frame || state.seaSight->eye != eye)
			{
				state.seaSight = State::SeaSight{eye, state.graphics->ground.frame, frustum.has_value(),
					frustum ? SeaNearView(state, *frustum, frame, eye) : std::vector<SeaArea>{}};
			}
		}
		// one side of the view's water, as the engine draws its own leaves
		std::optional<WaterSide> side;
		bool waterView = (flags & (ReflectionPass | RefractionPass)) != 0;
		const bool above = (flags & AboveWater) != 0;
		// from over a lake there's lower land beside it, and its water is drawn over what's in it
		if (above != ((flags & UnderWater) != 0) && (waterView || !above))
		{
			if (const auto water = SeaSeenFrom(view, frame))
				side = WaterSide{water->height, above};
		}
		auto* lightAbove = sunEye ? nullptr : state.graphics->lightAbove.get();
		const auto clip = lightAbove && !orthographic ? CurrentViewProjection() : std::nullopt;
		const float unit = clip ? PlantPixels(*clip, false) : 0.0f;
		if (lightAbove)
			lightAbove->Light(eye, frame, unit, state.graphics->ground.frame, waterView);
		// in the water's reflection and refraction, what shows through the seas the view saw. A reflection's eye is under
		// the surface
		const std::vector<SeaArea>* through = nullptr;
		if (waterView && side && state.seaSight && state.seaSight->known && state.seaSight->frame + 1 >= state.graphics->ground.frame)
		{
			const auto& sight = *state.seaSight;
			double surface = side->height + frame.z;
			double seenFrom = (flags & ReflectionPass) ? 2.0 * surface - eye.z : eye.z;
			bool eyeSide = (flags & ReflectionPass) == 0 || eye.z < surface;
			if (eyeSide && std::hypot(eye.x - sight.eye.x, eye.y - sight.eye.y) <= SeaSightMove && std::abs(seenFrom - sight.eye.z) <= SeaSightMove)
				through = &sight.areas;
		}
		// in a split view, the depths the section being drawn reaches
		double nearest = 0.0, farthest = std::numeric_limits<double>::infinity();
		std::optional<std::array<double, 4>> depth;
		const auto bend = sunEye || waterView ? std::nullopt : CurrentLandBend();
		std::function<bool(const partition::Bounds&)> visible = [&](const partition::Bounds& flat) {
			// bent, land far away is under the water's height
			if (side && (side->above ? flat.max.z - frame.z < side->height : flat.min.z - frame.z > side->height))
				return false;
			const auto bounds = bend ? bend->Of(flat) : flat;
			if (through && !SeenThroughSeas(*through, eye, bounds))
				return false;
			if (depth)
			{
				auto [from, to] = DepthRange(*depth, bounds.min - frame, bounds.max - frame);
				if (from > farthest || to < nearest)
					return false;
			}
			return !frustum || InView(*frustum, bounds.min - frame, bounds.max - frame);
		};
		Virtual<void (*)(void*, int)>(c, layout.matrixModeSlot)(c, MaterialModel);
		if (!state.writeZ)
		{
			state.writeZ = Virtual<void* (*)(void*, const char*, const char*, bool, const char*)>(state.materials, layout.findMaterialSlot)(state.materials,
				WriteZMaterial, "Other textures", true, nullptr);
			if (state.writeZ)
				Virtual<void (*)(void*)>(state.writeZ, layout.materialAddRefSlot)(state.writeZ);
		}
		void* bound = nullptr;
		auto draw = [&](const Drawn& drawn, bool depthOnly = false) {
			// depth only, a mesh needs its own material just for alpha testing
			auto* material = depthOnly && state.writeZ && !Virtual<bool (*)(void*)>(drawn.material, layout.isAlphaTestedSlot)(drawn.material) ? state.writeZ
																																		  : drawn.material;
			if (material != bound)
			{
				Virtual<void (*)(void*, void*, void*)>(c, layout.bindSlot)(c, material, nullptr);
				bound = material;
			}
			if (material == drawn.material)
				BindLight(state, c, drawn.material, drawn.page);
			auto offset = drawn.corner - frame;
			Virtual<void (*)(void*)>(c, layout.pushMatrixSlot)(c);
			Virtual<void (*)(void*, float, float, float)>(c, layout.translateSlot)(c, static_cast<float>(offset.x), static_cast<float>(offset.y),
				static_cast<float>(offset.z));
			const Glowing glowing(depthOnly ? nullptr : drawn.glow);
			Virtual<void (*)(void*, int, int)>(drawn.mesh, DrawSlot)(drawn.mesh, -1, 0);
			Virtual<void (*)(void*)>(c, layout.popMatrixSlot)(c);
		};
		bool meshes = !ProfileSkips(ProfilePart::Meshes);
		auto drawOpaque = [&](std::optional<std::array<float, 4>> propClip, bool depthOnly) {
			auto drawGround = [&] {
				ProfileTimer timer(ProfilePart::Ground);
				if (!ProfileSkips(ProfilePart::Ground))
					DrawGround(state, c, frame, eye, visible, !depthOnly, (flags & ReflectionPass) != 0, !depthOnly && !waterView && (flags & WaterSurfacePass) != 0);
				bound = nullptr;
			};
			bool grounded = false;
			{
				ProfileTimer timer(ProfilePart::Meshes);
				ProfileGpuTimer gpu(ProfilePart::GpuMeshes);
				auto drawSeen = [&](const Drawn& drawn) {
					if (visible(drawn.bounds) && DrawnReady(*state.graphics, drawn))
					{
						draw(drawn, depthOnly);
						++timer.count;
						if (Profiling())
							ProfileAdd(drawn.lod ? ProfilePart::LodTriangles : ProfilePart::TileTriangles, 0.0, drawn.triangles);
					}
				};
				if (meshes && !state.graphics->lod.empty())
					DrawLod(*state.level, *state.graphics, eye, LodScale() * state.graphics->zoom * state.graphics->detail * (waterView ? WaterLodScale : depthOnly ? DepthLodScale : 1.0), visible,
							drawSeen);
				else if (meshes)
				{
					for (const auto& drawn : state.graphics->drawn)
					{
						if (!drawn.translucent)
							drawSeen(drawn);
					}
				}
				if (meshes)
				{
					WorldDraws world(state, c, frame, eye);
					DrawSweeps(
						state, eye, visible,
						[&](const Drawn& drawn) {
							draw(drawn, depthOnly);
							++timer.count;
							if (Profiling())
								ProfileAdd(ProfilePart::SweepTriangles, 0.0, drawn.triangles);
						},
						[&](const WorldCell& cell) {
							world.Add(cell, depthOnly);
							++timer.count;
							if (Profiling())
								ProfileAdd(ProfilePart::SweepTriangles, 0.0, cell.triangles);
						},
						sunEye ? SweepPass::Shadow : depthOnly ? SweepPass::Depth : SweepPass::Seen);
					// a view that isn't the player's own would only get in the way of what was seen the last time
					if (depthOnly || waterView || !HostNow().ShaderApi())
						world.Flush();
					else
					{
						world.FlushSeen(drawGround);
						grounded = true;
					}
					DrawLive(state, c, frame, eye, visible, depthOnly, false);
					bound = nullptr;
				}
			}
			if (!grounded)
				drawGround();
			if (!waterView && (sunEye || !depthOnly) && !ProfileSkips(ProfilePart::Props))
			{
				DrawPlants(state, c, eye, frame, sunEye.has_value(), visible);
				bound = nullptr;
			}
			{
				ProfileTimer timer(ProfilePart::Props);
				ProfileGpuTimer gpu(ProfilePart::GpuProps);
				if (!ProfileSkips(ProfilePart::Props))
					DrawPropField(state.graphics->field, frame, (flags & ReflectionPass) != 0, waterView, side, propClip, farthest, nearest, depthOnly);
			}
		};
		if (sunEye)
		{
			drawOpaque(std::nullopt, true);
			return;
		}
		auto drawWorld = [&](bool waters, std::optional<std::array<float, 4>> propClip) {
			drawOpaque(propClip, false);
			{
				ProfileTimer timer(ProfilePart::Meshes);
				for (auto i : state.graphics->seeThrough)
				{
					const auto& drawn = state.graphics->drawn[i];
					if (meshes && visible(drawn.bounds) && DrawnReady(*state.graphics, drawn))
					{
						draw(drawn);
						++timer.count;
					}
				}
				DrawLive(state, c, frame, eye, visible, false, true);
				bound = nullptr;
			}
			if (waters && !LeaveWaters(state, frame, eye, visible))
			{
				auto* api = sunEye ? nullptr : HostNow().ShaderApi();
				const bool counts = api && QueueOnRenderThread([api] { api->CountSeen(false); });
				DrawWaters(state, c, frame, eye);
				DrawRiversFromUnder(state, c, frame, eye);
				if (counts)
					QueueOnRenderThread([api] { api->CountSeen(true); });
			}
		};
		// water's surface, not into its own reflection or refraction
		bool waters = (flags & WaterSurfacePass) && !waterView;
		// decals, shadows and lights, not in the water's views
		auto drawOver = [&] {
			// water mirrors them too
			if (state.graphics->lampHeads && !(flags & RefractionPass))
				state.graphics->lampHeads->Draw(eye, frame, unit, state.graphics->switches->Amounts(), visible);
			if (waterView)
				return;
			{
				ProfileTimer timer(ProfilePart::Overlays);
				DrawWorldOverlays(c, frame, visible);
			}
			{
				ProfileTimer timer(ProfilePart::Details);
				DrawDetailObjects(frame, eye, visible);
			}
			ProfileTimer timer(ProfilePart::Lights);
			DrawLights(state, c, frame, eye, visible);
		};
		auto split = waterView || HostNow().ShaderApi() ? std::nullopt : SplitDepth(state, c, view);
		if (!split)
		{
			drawWorld(waters, std::nullopt);
			drawOver();
			return;
		}
		depth = split->depth;
		if (split->beyond)
		{
			// what's past the split, the sea's surface with it, then the depth buffer for what's nearer
			Virtual<void (*)(void*, int)>(c, layout.matrixModeSlot)(c, MaterialProjection);
			Virtual<void (*)(void*, const ViewMatrix*)>(c, layout.loadMatrixSlot)(c, &*split->beyond);
			Virtual<void (*)(void*, int)>(c, layout.matrixModeSlot)(c, MaterialModel);
			nearest = DepthSplit * 0.98;
			drawWorld(true, std::nullopt);
			nearest = 0.0;
			Virtual<void (*)(void*, int)>(c, layout.matrixModeSlot)(c, MaterialProjection);
			Virtual<void (*)(void*, const ViewMatrix*)>(c, layout.loadMatrixSlot)(c, &split->projection);
			Virtual<void (*)(void*, int)>(c, layout.matrixModeSlot)(c, MaterialModel);
			Virtual<void (*)(void*, bool, bool, bool)>(c, layout.clearBuffersSlot)(c, false, true, false);
		}
		bool clipping = Virtual<bool (*)(void*, bool)>(c, layout.enableClippingSlot)(c, true);
		Virtual<void (*)(void*, const float*)>(c, layout.pushCustomClipPlaneSlot)(c, split->nearPlane.data());
		farthest = DepthSplit;
		drawWorld(waters, split->nearClip);
		drawOver();
		Virtual<void (*)(void*)>(c, layout.popCustomClipPlaneSlot)(c);
		Virtual<bool (*)(void*, bool)>(c, layout.enableClippingSlot)(c, clipping);
		if (split->beyond)
		{
			Virtual<void (*)(void*, bool, bool)>(c, layout.overrideColorWriteSlot)(c, true, false);
			Virtual<void (*)(void*, bool, bool)>(c, layout.overrideAlphaWriteSlot)(c, true, false);
			nearest = DepthSplit * 0.98;
			farthest = std::numeric_limits<double>::infinity();
			drawOpaque(std::nullopt, true);
			Virtual<void (*)(void*, bool, bool)>(c, layout.overrideAlphaWriteSlot)(c, false, true);
			Virtual<void (*)(void*, bool, bool)>(c, layout.overrideColorWriteSlot)(c, false, true);
		}
	}

	std::expected<void, std::string> StartLevelRenderer()
	{
		if (auto taken = TakeLayout(); !taken)
			return taken;
		level::SetLightRangeSource(&LightRangeNow);
		return {};
	}

	bool LevelStillComing()
	{
		const auto& graphics = Current().graphics;
		return graphics && (!graphics->ground.requests.empty() || !graphics->drawnRequests.empty() || !graphics->sweepRequests.empty());
	}

	void UpdateLevelRenderer()
	{
		ProfileFrame();
		auto& state = Current();
		std::erase_if(state.releasedPages, [](void* page) {
			if (*reinterpret_cast<const int*>(static_cast<const std::byte*>(page) + layout.textureCountOffset) > 0)
				return false;
			Virtual<void (*)(void*)>(page, layout.textureDeleteIfUnreferencedSlot)(page);
			return true;
		});
		if (state.graphics)
			UpdateMasks(state.graphics->glows);
		UpdateMasks(state.live.glows);
		auto level = HostNow().Level();
		// the lightmap pages' render targets come back empty
		if (state.graphics && state.resets != HostNow().DeviceResets())
		{
			Log::Info("map {}: the device was reset, its graphics are made again", state.level ? state.level->name : "");
			Release(state);
			state.level = nullptr;
		}
		if (level == state.level)
		{
			UpdateGround(state);
			if (state.graphics && state.level)
			{
				UpdateDrawn(state);
				UpdateSweeps(state);
				UpdateLights(state);
				UpdateGlowWalls(state);
			}
			return;
		}
		TakeMaterials(state);
		if (!state.materials)
			return;
		Release(state);
		ForgetStaticPropFiles();
		ReleaseDetailObjects();
		state.seaSight.reset();
		state.level = level;
		state.live.shownChunks.clear();
		if (level)
			Build(state, *level);
		if (state.graphics)
			UpdateLights(state);
		state.firstDraw = state.graphics && level->light.Lit();
	}

	const level::LightLayout* CurrentLightLayout()
	{
		const auto& state = Current();
		return state.graphics ? &state.graphics->light : nullptr;
	}

	void BindLightPage(void* context, void* material, int page)
	{
		const auto& state = Current();
		if (state.graphics && page >= 0 && static_cast<std::size_t>(page) < state.graphics->pages.size())
			BindLight(state, context, material, page);
		else
			BindLight(state, context, material, NoPage);
	}

	int CurrentHdrType()
	{
		auto& state = Current();
		if (!state.hardware)
			state.hardware = HostNow().HardwareConfig();
		return HdrType(state);
	}

	std::optional<SeenWater> SeaSeenFrom(const math::Vector3d& eye, const math::Vector3d& frame)
	{
		auto& state = Current();
		if (!state.level)
			return std::nullopt;
		const auto& level = *state.level;
		auto at = eye + frame;
		std::optional<SeenWater> best;
		if (const auto river = RiverOver(level, at); river && level.liquidBodies[river->body].material >= 0)
		{
			state.riverOver = river->surface;
			const auto* look = LookOf(level, river->body);
			return SeenWater{SeaWaterIds + static_cast<int>(level.liquids.size() + river->body), true, 0.0, river->surface - frame.z,
				MaterialOf(level, river->body, static_cast<std::uint32_t>(level.liquidBodies[river->body].material)), look ? look->color : std::nullopt};
		}
		for (std::size_t i = 0; i < level.liquids.size(); ++i)
		{
			const auto& sea = level.liquids[i];
			if (level.Gone(sea.body))
				continue;
			const double surface = level.SurfaceOf(sea);
			bool inside = at.z >= sea.bottom && at.z <= surface && sea.Inside(at.x, at.y) && !level.UnderGround(at);
			double dx = std::max({sea.areaMin[0] - at.x, 0.0, at.x - sea.areaMax[0]});
			double dy = std::max({sea.areaMin[1] - at.y, 0.0, at.y - sea.areaMax[1]});
			double dz = at.z - surface;
			double distance = inside ? 0.0 : std::sqrt(dx * dx + dy * dy + dz * dz);
			if (best && (best->eyeIn > inside || (best->eyeIn == inside && best->distance <= distance)))
				continue;
			const auto* look = LookOf(level, sea.body);
			best = SeenWater{SeaWaterIds + static_cast<int>(i), inside, distance, surface - frame.z, MaterialOf(level, sea.body, sea.surfaceMaterial), look ? look->color : std::nullopt};
		}
		return best;
	}

	void DrawLampShadows(const SunView& view, const LampPass& pass)
	{
		auto& state = Current();
		if (state.graphics && state.graphics->lampShadows)
		{
			auto& graphics = *state.graphics;
			graphics.lampShadows->Draw(view, GroundMeshesMade() + LiveMeshChanges() + graphics.nearSweeps, graphics.lightAbove->Amounts(), pass);
		}
	}

	std::optional<double> LightNamed(std::string_view name)
	{
		const auto& state = Current();
		return state.graphics && state.graphics->switches ? state.graphics->switches->Named(name) : std::nullopt;
	}

	std::uint64_t GroundMeshesMade()
	{
		const auto& state = Current();
		return state.graphics ? state.graphics->ground.made : 0;
	}

	bool SeaMaybeInView(const math::Vector3d& eye, const math::Vector3d& frame)
	{
		const auto& state = Current();
		if (!state.seaSight || !state.graphics)
			return true;
		const auto& sight = *state.seaSight;
		auto at = eye + frame;
		if (sight.frame + 1 < state.graphics->ground.frame || math::Length(at - sight.eye) > SeaSightMove)
			return true;
		return !sight.known || !sight.areas.empty();
	}

	double SeaMirrorsSky(const math::Vector3d& eye, const math::Vector3d& frame)
	{
		auto over = [](double from, double to, double at) {
			const double t = std::clamp((at - from) / (to - from), 0.0, 1.0);
			return t * t * (3.0 - 2.0 * t);
		};
		const auto water = SeaSeenFrom(eye, frame);
		if (!water || water->eyeIn)
			return 0.0;
		// behind hills, or under the land
		if (auto* api = HostNow().ShaderApi(); api && api->Seen() == 0)
			return 1.0;
		const auto at = eye + frame;
		const double high = over(SeaMirrorHigh * 0.5, SeaMirrorHigh, eye.z - water->height);
		const auto& state = Current();
		if (!state.seaSight || !state.graphics || !state.seaSight->known || state.seaSight->areas.empty() ||
			state.seaSight->frame + 1 < state.graphics->ground.frame || math::Length(at - state.seaSight->eye) > SeaSightMove)
			return high;
		double nearest = std::numeric_limits<double>::infinity();
		for (const auto& area : state.seaSight->areas)
		{
			const double dx = std::max({area.x0 - at.x, 0.0, at.x - area.x1}), dy = std::max({area.y0 - at.y, 0.0, at.y - area.y1});
			nearest = std::min(nearest, std::hypot(dx, dy, eye.z - water->height));
		}
		return std::max(high, over(SeaMirrorFar * 0.5, SeaMirrorFar, nearest));
	}

	std::optional<SeenWater> SeaById(int id, const math::Vector3d& frame)
	{
		const auto& state = Current();
		auto index = static_cast<std::size_t>(id - SeaWaterIds);
		if (!state.level || id < SeaWaterIds || index >= state.level->liquids.size() + state.level->liquidBodies.size())
			return std::nullopt;
		if (index >= state.level->liquids.size())
		{
			const auto body = static_cast<std::uint32_t>(index - state.level->liquids.size());
			const auto material = state.level->liquidBodies[body].material;
			const auto* look = LookOf(*state.level, body);
			return SeenWater{id, false, 0.0, state.riverOver - frame.z, MaterialOf(*state.level, body, material < 0 ? gmxmap::NoIndex : static_cast<std::uint32_t>(material)), look ? look->color : std::nullopt};
		}
		const auto& sea = state.level->liquids[index];
		const auto* look = LookOf(*state.level, sea.body);
		return SeenWater{id, false, 0.0, state.level->SurfaceOf(sea) - frame.z, MaterialOf(*state.level, sea.body, sea.surfaceMaterial), look ? look->color : std::nullopt};
	}

	bool BoxInSea(int id, const math::Vector3d& mins, const math::Vector3d& maxs, const math::Vector3d& frame)
	{
		const auto& state = Current();
		auto index = static_cast<std::size_t>(id - SeaWaterIds);
		auto lo = mins + frame, hi = maxs + frame;
		if (!state.level || id < SeaWaterIds || index >= state.level->liquids.size() + state.level->liquidBodies.size())
			return false;
		if (index >= state.level->liquids.size())
		{
			liquid::Place place;
			return state.level->RiverAt((lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5, hi.z, place) && lo.z <= place.surface && hi.z >= place.surface - place.depth;
		}
		const auto& sea = state.level->liquids[index];
		return lo.z <= state.level->SurfaceOf(sea) && !state.level->Gone(sea.body) && hi.z >= sea.bottom && (sea.Over(lo.x, lo.y, hi.x, hi.y) != liquid::Area::Cover::None || sea.Inside((lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5));
	}

	int MakeLivePlace(const math::Matrix3x4d& matrix)
	{
		auto& live = Current().live;
		live.places[++live.last] = {matrix, ++live.changes};
		return live.last;
	}

	void SetLivePlace(int place, const math::Matrix3x4d& matrix)
	{
		auto& live = Current().live;
		if (const auto found = live.places.find(place); found != live.places.end() && !(found->second.matrix == matrix))
			found->second = {matrix, ++live.changes};
	}

	void FreeLivePlace(int place)
	{
		Current().live.places.erase(place);
	}

	namespace
	{
		int MakeLive(int place, const math::Vector3d& corner, const std::string& material, const LiveGround* ground, std::span<const LiveVertex> vertices, std::span<const std::uint32_t> indices)
		{
			auto& state = Current();
			auto& live = state.live;
			TakeMaterials(state);
			if (!state.materials || vertices.empty() || indices.empty() || vertices.size() > 65536 || !live.places.contains(place))
				return 0;
			RenderContext context(state.materials);
			if (!context)
				return 0;
			auto held = live.materials.find(material);
			if (held == live.materials.end())
			{
				held = live.materials.emplace(material, ground ? HoldMaterial(ground->blend) : HoldMaterial(state, *context, live.glows, material)).first;
				if (!HostNow().ShaderApi() && held->second.carrier)
				{
					Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, held->second.carrier);
					held->second.carrier = nullptr;
				}
			}
			const auto& look = held->second;
			if (!look.material)
				return 0;
			LiveMesh made{place, corner, &held->first};
			made.count = static_cast<std::uint32_t>(indices.size());
			made.bounds = Empty;
			std::vector<Vertex> whole;
			if (!look.carrier || look.tangents)
			{
				whole.resize(vertices.size());
				for (std::size_t v = 0; v < whole.size(); ++v)
				{
					const auto& in = vertices[v];
					whole[v].position = in.position;
					whole[v].normal = in.normal;
					whole[v].base[0] = in.texel[0];
					whole[v].base[1] = in.texel[1];
					whole[v].color = in.color;
					whole[v].specular = in.blend;
				}
				if (look.tangents)
					Tangents(whole, std::vector<std::uint32_t>(indices.begin(), indices.end()));
			}
			for (const auto& vertex : vertices)
				Grow(made.bounds, {vertex.position.x, vertex.position.y, vertex.position.z});
			if (look.carrier)
			{
				auto bytes = [](signed char (&out)[4], const math::Vector3f& from) {
					const float parts[] = {from.x, from.y, from.z};
					for (int k = 0; k < 3; ++k)
						out[k] = static_cast<signed char>(std::lround(std::clamp(parts[k], -1.0f, 1.0f) * 127.0f));
					out[3] = 0;
				};
				auto put = [&](GmxWorldVertex& out, const LiveVertex& in) {
					out.position[0] = in.position.x;
					out.position[1] = in.position.y;
					out.position[2] = in.position.z;
					bytes(out.normal, in.normal);
					out.uv[0] = in.texel[0] / look.width;
					out.uv[1] = in.texel[1] / look.height;
					out.color = ColourOf(look, in.color);
				};
				std::vector<GmxWorldVertex> plain;
				std::vector<GmxWorldBumpVertex> bumped;
				if (look.tangents)
				{
					bumped.resize(vertices.size());
					for (std::size_t v = 0; v < vertices.size(); ++v)
					{
						put(bumped[v].vertex, vertices[v]);
						bytes(bumped[v].tangentS, whole[v].tangentS);
						bytes(bumped[v].tangentT, whole[v].tangentT);
					}
				}
				else
				{
					plain.resize(vertices.size());
					for (std::size_t v = 0; v < vertices.size(); ++v)
						put(plain[v], vertices[v]);
				}
				if (!HostNow().ShaderApi()->MakeWorldMesh(look.tangents ? static_cast<const void*>(bumped.data()) : plain.data(), static_cast<int>(vertices.size()), look.tangents, indices.data(),
						static_cast<int>(indices.size()), nullptr, 0, made.mesh))
					return 0;
			}
			else
			{
				made.own = MakeMesh(*context, look.material, whole, std::vector<std::uint16_t>(indices.begin(), indices.end()));
				if (!made.own)
					return 0;
			}
			if (ground)
			{
				auto& part = made.ground.emplace();
				part.start = ground->start;
				for (std::size_t k = 0; k < ground->materials.size(); ++k)
				{
					auto slot = live.grounds.find(ground->materials[k]);
					if (slot == live.grounds.end())
						slot = live.grounds.emplace(ground->materials[k], GroundSlotOf(state, ground->materials[k])).first;
					part.slots.emplace_back(ground->slots[k], &slot->second);
				}
			}
			++live.changes;
			live.meshes.emplace(++live.last, std::move(made));
			return live.last;
		}
	}

	int MakeLiveMesh(int place, const math::Vector3d& corner, const std::string& material, std::span<const LiveVertex> vertices, std::span<const std::uint32_t> indices)
	{
		return MakeLive(place, corner, material, nullptr, vertices, indices);
	}

	int MakeLiveGround(int place, const math::Vector3d& corner, const LiveGround& ground, std::span<const LiveVertex> vertices, std::span<const std::uint32_t> indices)
	{
		if (!ground.blend || ground.materials.empty() || ground.materials.size() > gmxmap::BlendSlots || ground.slots.size() != ground.materials.size())
			return 0;
		return MakeLive(place, corner, std::format("ground {}", ground.blend), &ground, vertices, indices);
	}

	void FreeLiveMesh(int mesh)
	{
		auto& state = Current();
		const auto found = state.live.meshes.find(mesh);
		if (found == state.live.meshes.end())
			return;
		if (found->second.own)
		{
			RenderContext context(state.materials);
			if (context)
				Virtual<void (*)(void*, void*)>(*context, layout.destroyStaticMeshSlot)(*context, found->second.own);
		}
		else
		{
			auto free = [mesh = found->second.mesh] { HostNow().ShaderApi()->FreeWorldMesh(mesh); };
			if (!QueueOnRenderThread(free))
				free();
		}
		state.live.meshes.erase(found);
		++state.live.changes;
	}

	namespace
	{
		std::optional<std::uint32_t> HeightmapAt(const State& state, const LevelGround& ground)
		{
			for (std::uint32_t h = 0; state.level && h < state.level->heightmaps.size(); ++h)
			{
				const auto& heightmap = state.level->heightmaps[h];
				if (static_cast<int>(heightmap.record.pointsX) == ground.pointsX && static_cast<int>(heightmap.record.pointsY) == ground.pointsY &&
					math::Distance(heightmap.origin, ground.start) < 1.0 / 64.0)
					return h;
			}
			return std::nullopt;
		}
	}

	std::vector<std::uint8_t> LevelGroundChunks(const LevelGround& ground)
	{
		const auto& state = Current();
		const auto h = HeightmapAt(state, ground);
		if (!h)
			return {};
		const auto& r = state.level->heightmaps[*h].record;
		std::vector<std::uint8_t> has(static_cast<std::size_t>(r.chunksX) * r.chunksY);
		for (std::size_t c = 0; c < has.size(); ++c)
			has[c] = !(state.level->chunks[r.chunkFirst + c].record.flags & gmxmap::ChunkEmpty);
		return has;
	}

	std::vector<float> LevelGroundHeights(const LevelGround& ground, int chunk)
	{
		const auto& state = Current();
		const auto h = HeightmapAt(state, ground);
		if (!h)
			return {};
		const auto& r = state.level->heightmaps[*h].record;
		if (chunk < 0 || static_cast<std::uint64_t>(chunk) >= static_cast<std::uint64_t>(r.chunksX) * r.chunksY)
			return {};
		const auto& from = state.level->chunks[r.chunkFirst + static_cast<std::size_t>(chunk)];
		if (from.record.flags & gmxmap::ChunkEmpty)
			return {};
		std::vector<float> heights;
		heights.reserve((static_cast<std::size_t>(r.chunkCells) + 1) * (r.chunkCells + 1));
		for (std::uint32_t j = 0; j <= r.chunkCells; ++j)
		{
			for (std::uint32_t i = 0; i <= r.chunkCells; ++i)
				heights.push_back(static_cast<float>(HeightAt(*state.level, {&from, i, j}, 0)));
		}
		return heights;
	}

	void ShowLevelGround(const LevelGround& ground, std::span<const std::uint8_t> chunks)
	{
		auto& state = Current();
		const auto h = HeightmapAt(state, ground);
		if (!h)
			return;
		const auto& r = state.level->heightmaps[*h].record;
		const std::size_t across = r.chunksX, down = r.chunksY;
		auto& counts = state.live.shownChunks[*h];
		counts.assign((across + 1) * (down + 1), 0);
		for (std::size_t y = 0; y < down && chunks.size() == across * down; ++y)
		{
			for (std::size_t x = 0; x < across; ++x)
				counts[(y + 1) * (across + 1) + x + 1] = counts[y * (across + 1) + x + 1] + counts[(y + 1) * (across + 1) + x] - counts[y * (across + 1) + x] + (chunks[y * across + x] != 0);
		}
		++state.live.changes;
	}

	void ShowLiveMeshes(bool shown)
	{
		Current().live.shown = shown;
	}

	std::uint64_t LiveMeshChanges()
	{
		return Current().live.changes;
	}

	int MakeLiveMarks(int place, const math::Vector3d& corner, LiveMarkKind kind, int layer, std::span<const LiveMark> marks)
	{
		auto& live = Current().live;
		auto* api = HostNow().ShaderApi();
		if (!api || marks.empty() || !live.places.contains(place))
			return 0;
		static_assert(sizeof(LiveMark) == sizeof(GmxMark) && offsetof(LiveMark, color) == offsetof(GmxMark, color));
		LiveMarks made{place, corner, kind, layer};
		if (!api->MakeMarks(reinterpret_cast<const GmxMark*>(marks.data()), static_cast<int>(marks.size()), made.marks))
			return 0;
		made.bounds = Empty;
		for (const auto& mark : marks)
			Grow(made.bounds, {mark.position.x, mark.position.y, mark.position.z});
		live.marks.emplace(++live.last, made);
		return live.last;
	}

	void FreeLiveMarks(int marks)
	{
		auto& live = Current().live;
		const auto found = live.marks.find(marks);
		if (found == live.marks.end())
			return;
		auto free = [marks = found->second.marks] { HostNow().ShaderApi()->FreeMarks(marks); };
		if (!QueueOnRenderThread(free))
			free();
		live.marks.erase(found);
	}

	void DrawLiveMarks(const LevelSpace& space, const LiveMarkLook& look)
	{
		const auto& live = Current().live;
		std::vector<std::pair<const LiveMarks*, math::Matrix3x4d>> seen;
		for (const auto& [id, marks] : live.marks)
		{
			if (!(look.layers >> marks.layer & 1))
				continue;
			auto matrix = live.places.at(marks.place).matrix;
			const auto world = Moved(marks.bounds, marks.corner, matrix);
			if (!InView(space.frustum, world.min - space.frame, world.max - space.frame))
				continue;
			matrix.SetOrigin(math::VectorTransform(marks.corner, matrix) - space.frame);
			seen.emplace_back(&marks, matrix);
		}
		if (seen.empty())
			return;
		std::ranges::sort(seen, {}, [](const auto& each) { return std::tuple(each.first->kind, each.first->marks.block); });
		const bool orthographic = space.projection[15] != 0.0;
		// the depth's row turned round: near is 1 and far 0
		auto toClip = space.projection;
		for (std::size_t column = 0; column < 4; ++column)
			toClip[8 + column] = toClip[12 + column] - toClip[8 + column];
		LevelMatrix viewed{};
		for (std::size_t row = 0; row < 4; ++row)
			for (std::size_t column = 0; column < 4; ++column)
				for (std::size_t k = 0; k < 4; ++k)
					viewed[row * 4 + column] += toClip[row * 4 + k] * space.view[k * 4 + column];
		auto draws = std::make_shared<std::vector<GmxMarkDraw>>();
		for (const auto& [marks, matrix] : seen)
		{
			auto& draw = draws->emplace_back();
			draw.block = marks->marks.block;
			draw.first = marks->marks.first;
			draw.count = marks->marks.count;
			draw.kind = static_cast<GmxMarkKind>(marks->kind);
			for (int row = 0; row < 4; ++row)
			{
				for (int column = 0; column < 4; ++column)
				{
					double sum = column == 3 ? viewed[static_cast<std::size_t>(row * 4 + 3)] : 0.0;
					for (int k = 0; k < 3; ++k)
						sum += viewed[static_cast<std::size_t>(row * 4 + k)] * matrix.m[k][column];
					draw.toClip[row * 4 + column] = static_cast<float>(sum);
				}
			}
			draw.size = look.size;
			draw.nearer = orthographic ? 0.0f : look.nearer * 0.001f;
			// as far as that is across the picture's height
			draw.push = orthographic ? static_cast<float>(-look.nearer * 0.002 * space.projection[10] / space.projection[5]) : 0.0f;
			draw.fade = look.fade;
			draw.over = look.over;
		}
		QueueOnRenderThread([draws] { HostNow().ShaderApi()->DrawMarks(draws->data(), static_cast<int>(draws->size())); });
	}
}
