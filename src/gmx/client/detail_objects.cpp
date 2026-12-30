#include "gmx/client/detail_objects.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/frame_profile.h"
#include "gmx/client/game_files.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/sun_light_hlsl.h"
#include "gmx/client/sun_shadows.h"
#include "gmx/client/render_space.h"
#include "gmx/client/static_props.h"
#include "gmx/level/level.h"
#include "gmx/level/level_trace.h"
#include "gmx/log.h"
#include "gmx/platform/device_memory.h"
#include "gmx/world/ground_look.h"
#include "gmx/world/keyvalue_text.h"
#include "gmx/world/vtf.h"

#include <windows.h>
#include <d3d9.h>
#include <d3dcommon.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gmx::client
{
	namespace
	{
		/// The first band's cells
		constexpr double CellSize = 1024.0;
		constexpr int MostBands = 8;
		/// A rank is drawn a little past where its share ends, the square root of the shader's RankFade
		constexpr double FadePast = 1.1576;
		/// How much bigger a far sprite gets at most, standing in for the ones left out around it
		constexpr float MostGrowth = 3.0f;
		/// Cells being made at once
		constexpr int CellsInFlight = 8;
		/// Spots tried in a cell at most
		constexpr int MostSpots = 65536;
		/// How far over a spot the map's meshes are looked for
		constexpr double CoverHeight = 96.0;
		constexpr std::uint32_t SolidMask = 0x1;

		/// A "sprite" of a detail.vbsp group, as vbsp reads it
		struct Sprite
		{
			/// Its corner and far corner on the sheet, 0 to 1
			float uv[4] = {};
			/// From the spot: left, right, bottom and top, in world units
			float extent[4] = {};
			float scaleDeviation = 0.0f;
			/// Up to and with this one, of the group
			float amount = 0.0f;
			/// detailOrientation: 0 a card at a random yaw, 1 and 2 turned to the eye about the up axis
			int orientation = 0;
			float minCos = -1.0f;
			float maxCos = -1.0f;
		};

		struct Group
		{
			float alpha = 1.0f;
			std::vector<Sprite> sprites;
		};

		struct DetailType
		{
			double density = 0.0;
			std::vector<Group> groups;
			Growth growth;
		};

		/// A square of a band's cells
		struct CellKey
		{
			int band = 0;
			std::int64_t x = 0;
			std::int64_t y = 0;
			auto operator<=>(const CellKey&) const = default;

			double Size() const { return std::ldexp(CellSize, band); }
		};

		/// A sprite as the vertex shader takes it
		struct Instance
		{
			/// From the cell's corner, and its rank
			float place[4];
			float extent[4];
			float uv[4];
			float colour[4];
			/// The card's yaw as cos and sin, and its orientation
			float turn[4];
			/// Packed: the ground's colour and the tint, a quarter of it. How much it has of the ground's, and one over how
			/// light the type's sprites are
			float ground[4];
		};
		static_assert(sizeof(Instance) == 96);

		struct Cell
		{
			~Cell();

			CellKey key;
			partition::Bounds bounds{};
			std::vector<Instance> instances;
			/// Render thread
			IDirect3DVertexBuffer9* gpu = nullptr;
			bool gpuTried = false;
			/// When it was first there to draw
			std::chrono::steady_clock::time_point since;
		};

		/// A heightmap material's detail type, -1 for none
		struct GroundDetails
		{
			int type = -1;
			world::GroundLook look;
			/// Its texture's mean, linear
			std::array<float, 3> colour{};
		};

		struct Gpu
		{
			bool tried = false;
			bool failed = false;
			IDirect3DVertexShader9* vs = nullptr;
			IDirect3DPixelShader9* ps = nullptr;
			IDirect3DVertexDeclaration9* declaration = nullptr;
			IDirect3DVertexBuffer9* quad = nullptr;
			IDirect3DIndexBuffer9* indices = nullptr;
			IDirect3DTexture9* sheet = nullptr;
		};

		/// The cells around a view's eye
		struct ViewCells
		{
			std::map<CellKey, std::shared_ptr<Cell>> cells;
			std::map<CellKey, std::future<std::shared_ptr<Cell>>> making;
		};

		struct State
		{
			const level::Level* level = nullptr;
			std::shared_ptr<const level::Level> held;
			std::vector<DetailType> types;
			std::unordered_map<std::uint32_t, GroundDetails> grounds;
			double mostDensity = 0.0;
			std::shared_ptr<world::Texture> sheet;
			/// By SetDetailView's view
			std::map<int, ViewCells> views;
			int view = 0;
			/// Where they start fading and are gone, before the player's gmx_detail_distance
			double fadeStart = DetailReach * 0.75;
			double reach = DetailReach;
			int resets = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		/// Render thread: the device's objects of cells let go
		std::mutex retiredMutex;
		std::vector<IUnknown*> retired;

		Gpu& GpuNow()
		{
			static Gpu gpu;
			return gpu;
		}

		void Retire(IUnknown* object)
		{
			if (!object)
				return;
			std::scoped_lock lock(retiredMutex);
			retired.push_back(object);
		}

		void ReleaseRetired()
		{
			std::vector<IUnknown*> letGo;
			{
				std::scoped_lock lock(retiredMutex);
				letGo.swap(retired);
			}
			for (auto* object : letGo)
				object->Release();
		}

		/// Its buffer goes back on the render thread, whichever thread lets the cell go last
		Cell::~Cell()
		{
			Retire(gpu);
		}

		void RetireCells(ViewCells& view)
		{
			view.cells.clear();
			for (auto& [key, future] : view.making)
				future.wait();
			view.making.clear();
		}

		void RetireCells(State& state)
		{
			for (auto& [id, view] : state.views)
				RetireCells(view);
		}

		std::string Lower(std::string_view text)
		{
			std::string out(text);
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return out;
		}

		using Node = world::KeyValueNode;

		/// vbsp's ParseDetailGroup for sprites
		Group ReadGroup(const Node& node)
		{
			Group group;
			group.alpha = static_cast<float>(node.Number("alpha").value_or(1.0));
			float total = 0.0f;
			for (const auto& model : node.children)
			{
				if (!model.block)
					continue;
				const auto* sprite = model.Child("sprite");
				if (!sprite)
				{
					// a model detail takes its share and isn't drawn
					total += static_cast<float>(model.Number("amount").value_or(1.0));
					continue;
				}
				auto numbers = world::NumbersIn(sprite->value);
				if (numbers.size() < 5 || numbers[4] == 0.0)
					continue;
				Sprite out;
				double size = numbers[4];
				out.uv[0] = static_cast<float>((numbers[0] + 0.5) / size);
				out.uv[1] = static_cast<float>((numbers[1] + 0.5) / size);
				out.uv[2] = static_cast<float>((numbers[0] + numbers[2] - 0.5) / size);
				out.uv[3] = static_cast<float>((numbers[1] + numbers[3] - 0.5) / size);
				out.extent[0] = -10.0f;
				out.extent[1] = 10.0f;
				out.extent[2] = 0.0f;
				out.extent[3] = 20.0f;
				if (const auto* spriteSize = model.Child("spritesize"))
				{
					auto s = world::NumbersIn(spriteSize->value);
					if (s.size() >= 4)
					{
						float ox = static_cast<float>(s[2] * s[0]), oy = static_cast<float>(s[3] * s[1]);
						out.extent[0] = -ox;
						out.extent[1] = static_cast<float>(s[2]) - ox;
						out.extent[2] = -oy;
						out.extent[3] = static_cast<float>(s[3]) - oy;
					}
				}
				out.scaleDeviation = static_cast<float>(model.Number("spriterandomscale").value_or(0.0));
				out.orientation = static_cast<int>(model.Number("detailorientation").value_or(0.0));
				double minAngle = model.Number("minangle").value_or(180.0), maxAngle = model.Number("maxangle").value_or(180.0);
				out.minCos = static_cast<float>(std::cos(minAngle * std::numbers::pi / 180.0));
				out.maxCos = static_cast<float>(std::cos(maxAngle * std::numbers::pi / 180.0));
				out.minCos = std::max(out.minCos, out.maxCos);
				total += static_cast<float>(model.Number("amount").value_or(1.0));
				out.amount = total;
				group.sprites.push_back(out);
			}
			// renormalized past a total of 1, as vbsp does
			if (total > 1.0f)
			{
				for (auto& sprite : group.sprites)
					sprite.amount /= total;
			}
			return group;
		}

		float Lightness(const std::array<float, 3>& colour)
		{
			return colour[0] * 0.2125f + colour[1] * 0.7154f + colour[2] * 0.0721f;
		}

		/// A colour as a byte each of its square roots, for the vertex shader's Unpacked
		float Packed(const std::array<float, 3>& colour)
		{
			float out = 0.0f;
			for (float channel : colour)
				out = out * 256.0f + std::round(std::sqrt(std::clamp(channel, 0.0f, 1.0f)) * 255.0f);
			return out;
		}

		/// What a type's sprites come to from far off on a ground
		std::array<float, 3> FarColour(const Growth& growth, const GroundDetails& ground)
		{
			std::array<float, 3> out;
			for (std::size_t channel = 0; channel < 3; ++channel)
				out[channel] = std::lerp(growth.colour[channel] * ground.look.detailTint[channel], ground.colour[channel], ground.look.detailGround);
			return out;
		}

		/// Splitmix64
		struct Random
		{
			std::uint64_t state;

			std::uint64_t Next()
			{
				std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
				z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
				z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
				return z ^ (z >> 31);
			}
			double Unit() { return static_cast<double>(Next() >> 11) * (1.0 / 9007199254740992.0); }
			double Gaussian(double mean, double deviation)
			{
				double u = std::max(Unit(), 1e-12), v = Unit();
				return mean + deviation * std::sqrt(-2.0 * std::log(u)) * std::cos(2.0 * std::numbers::pi * v);
			}
		};

		/// vbsp's SelectGroup
		const Group* SelectGroup(const DetailType& type, float alpha, Random& random)
		{
			if (type.groups.empty())
				return nullptr;
			std::size_t start = 0;
			for (; start + 1 < type.groups.size(); ++start)
			{
				if (alpha < type.groups[start + 1].alpha)
					break;
			}
			auto end = std::min(start + 1, type.groups.size() - 1);
			if (start == end)
				return &type.groups[start];
			float span = type.groups[end].alpha - type.groups[start].alpha;
			float along = span != 0.0f ? (alpha - type.groups[start].alpha) / span : 0.0f;
			return random.Unit() > along ? &type.groups[start] : &type.groups[end];
		}

		/// The ground's light at (u, v) cells into a chunk, its lightmap read between its luxels, its styles added up
		std::array<float, 3> GroundLight(const level::Level& level, const level::Chunk& chunk, double u, double v)
		{
			std::array<float, 3> white{1.0f, 1.0f, 1.0f};
			auto index = static_cast<std::size_t>(&chunk - level.chunks.data());
			if (!level.light.Baked() || index >= level.light.lightmaps.chunks.size())
				return white;
			const auto& lightmap = level.light.lightmaps.chunks[index];
			if (lightmap.luxels.empty() || lightmap.width < 2 || lightmap.height < 2)
				return white;
			const double cells = level.HeightmapOf(chunk).record.chunkCells;
			u = std::clamp(u * (lightmap.width - 1) / cells, 0.0, lightmap.width - 1.0);
			v = std::clamp(v * (lightmap.height - 1) / cells, 0.0, lightmap.height - 1.0);
			int i = std::min(static_cast<int>(u), std::max(lightmap.width - 2, 0));
			int j = std::min(static_cast<int>(v), std::max(lightmap.height - 2, 0));
			double fu = std::clamp(u - i, 0.0, 1.0), fv = std::clamp(v - j, 0.0, 1.0);
			std::size_t luxels = static_cast<std::size_t>(lightmap.width) * lightmap.height;
			std::array<float, 3> out{};
			for (int style = 0; style < lightmap.StyleCount(); ++style)
			{
				// the first map, a bumped lightmap's flat one
				const auto* map = lightmap.luxels.data() + static_cast<std::size_t>(style) * lightmap.MapCount() * luxels;
				auto at = [&](int a, int b, int channel) {
					const auto& c = map[static_cast<std::size_t>(std::min(b, lightmap.height - 1)) * lightmap.width +
						static_cast<std::size_t>(std::min(a, lightmap.width - 1))];
					std::uint8_t value = channel == 0 ? c.r : channel == 1 ? c.g : c.b;
					return value * std::ldexp(1.0 / 255.0, c.exponent);
				};
				for (int channel = 0; channel < 3; ++channel)
				{
					double bottom = at(i, j, channel) * (1.0 - fu) + at(i + 1, j, channel) * fu;
					double top = at(i, j + 1, channel) * (1.0 - fu) + at(i + 1, j + 1, channel) * fu;
					out[static_cast<std::size_t>(channel)] += static_cast<float>(bottom * (1.0 - fv) + top * fv);
				}
			}
			return out;
		}

		/// How much of a chunk's slot k there is at (u, v) cells into it, 0 to 1, between its points
		float SlotAmount(const level::Level& level, const level::Chunk& chunk, int k, double u, double v)
		{
			const auto& points = chunk.view.levels[0];
			const auto last = level.ChunkSide(chunk) - 1;
			u = std::clamp(u, 0.0, static_cast<double>(last));
			v = std::clamp(v, 0.0, static_cast<double>(last));
			auto i = std::min(static_cast<std::uint32_t>(u), last - 1);
			auto j = std::min(static_cast<std::uint32_t>(v), last - 1);
			double fu = u - i, fv = v - j;
			auto at = [&](std::uint32_t a, std::uint32_t b) { return points.Amount(k, a, b) / 255.0; };
			return static_cast<float>((at(i, j) * (1.0 - fu) + at(i + 1, j) * fu) * (1.0 - fv) + (at(i, j + 1) * (1.0 - fu) + at(i + 1, j + 1) * fu) * fv);
		}

		bool UnderLiquid(const level::Level& level, double x, double y, double z)
		{
			bool under = false;
			level.liquidCells.Near(x, y, x, y, [&](std::uint32_t index) {
				const auto& liquid = level.liquids[index];
				under = under || (z < liquid.surface && liquid.Inside(x, y));
			});
			liquid::Place place;
			return under || (!level.rivers.Empty() && level.rivers.At(x, y, z, place) && z < place.surface);
		}

		/// A cell's sprites. Worker thread: everything it reads stays as it is while the level is held
		std::shared_ptr<Cell> MakeCell(std::shared_ptr<const level::Level> level, const std::vector<DetailType>& types,
			const std::unordered_map<std::uint32_t, GroundDetails>& grounds, double mostDensity, CellKey key)
		{
			auto cell = std::make_shared<Cell>();
			cell->key = key;
			const double size = key.Size();
			double x0 = static_cast<double>(key.x) * size, y0 = static_cast<double>(key.y) * size;
			cell->bounds = {{x0, y0, 1e300}, {x0 + size, y0 + size, -1e300}};
			// ranks from a quarter of the band's most up, all the way down for the last
			const double topRank = std::ldexp(1.0, -2 * key.band), lowRank = key.band + 1 < MostBands ? topRank * 0.25 : 0.0;
			Random random{static_cast<std::uint64_t>(key.x) * 0x9E3779B97F4A7C15ull ^ static_cast<std::uint64_t>(key.y) * 0xC2B2AE3D27D4EB4Full ^
				static_cast<std::uint64_t>(key.band) * 0x165667B19E3779F9ull ^ 0x5bd1e995u};
			auto spots = static_cast<int>(std::min<double>(MostSpots, mostDensity * size * size * (topRank - lowRank) * 0.000001));
			double step = 0.0;
			for (int s = 0; s < spots; ++s)
			{
				double x = x0 + random.Unit() * size, y = y0 + random.Unit() * size;
				double pick = random.Unit(), keep = random.Unit(), rank = std::lerp(lowRank, topRank, random.Unit()), yaw = random.Unit() * 2.0 * std::numbers::pi;
				// a sprite on each heightmap there
				for (const auto* chunk : level->ChunksAt(x, y))
				{
					auto height = level->ChunkHeight(*chunk, x, y);
					if (!height)
						continue;
					const auto& heightmap = level->HeightmapOf(*chunk);
					const double cells = heightmap.record.chunkCells;
					auto local = heightmap.Local({x, y, *height});
					double u = local.x - chunk->record.x * cells, v = local.y - chunk->record.y * cells;
					step = std::min(heightmap.record.spacing[0], heightmap.record.spacing[1]) * 0.5;
					// each slot over those before it, as the shader lays them, and the one picked by how much of each shows
					std::array<float, 16> shares{};
					const int slotCount = std::min(chunk->view.slotCount, static_cast<int>(shares.size()));
					float below = 0.0f;
					for (int k = 0; k < slotCount; ++k)
					{
						auto amount = SlotAmount(*level, *chunk, k, u, v);
						below += amount;
						float weight = below > 0.0f ? amount / below : 0.0f;
						const auto slotAt = static_cast<std::uint32_t>(chunk->view.slots[k]);
						auto look = grounds.find(heightmap.slots[slotAt]);
						if (k > 0 && look != grounds.end() && look->second.look.patches > 0.0f && weight > 0.0f && weight < 1.0f)
						{
							const auto& patches = look->second.look;
							const double px = local.x * heightmap.record.spacing[0], py = local.y * heightmap.record.spacing[1];
							weight = world::GroundPatch(weight, world::GroundNoise(px / patches.patchSize, py / patches.patchSize, 23 + slotAt), patches.patches);
						}
						for (int under = 0; under < k; ++under)
							shares[static_cast<std::size_t>(under)] *= 1.0f - weight;
						shares[static_cast<std::size_t>(k)] = weight;
					}
					int slot = 0;
					float shown = 0.0f;
					for (float sum = 0.0f; slot < slotCount; ++slot)
					{
						shown = shares[static_cast<std::size_t>(slot)];
						sum += shown;
						if (pick <= sum)
							break;
					}
					if (slot >= slotCount)
						continue;
					auto found = grounds.find(heightmap.slots[chunk->view.slots[slot]]);
					if (found == grounds.end() || found->second.type < 0)
						continue;
					const auto& type = types[static_cast<std::size_t>(found->second.type)];
					if (keep * mostDensity > type.density)
						continue;
					const auto* group = SelectGroup(type, shown, random);
					if (!group || group->sprites.empty())
						continue;
					double choice = random.Unit();
					const Sprite* sprite = nullptr;
					for (const auto& candidate : group->sprites)
					{
						if (choice < candidate.amount)
						{
							sprite = &candidate;
							break;
						}
					}
					if (!sprite)
						continue;
					// vbsp's angle test: always below minAngle, never past maxAngle, a falling chance between
					auto east = level->GroundHeightNear(x + step, y, *height), north = level->GroundHeightNear(x, y + step, *height);
					double cosAngle = 1.0;
					if (east && north)
						cosAngle = 1.0 / std::sqrt(1.0 + std::pow((*east - *height) / step, 2.0) + std::pow((*north - *height) / step, 2.0));
					if (cosAngle < sprite->maxCos)
						continue;
					if (cosAngle < sprite->minCos && random.Unit() > (cosAngle - sprite->maxCos) / (sprite->minCos - sprite->maxCos))
						continue;
					double z = *height;
					if (UnderLiquid(*level, x, y, z))
						continue;
					auto cover = level::Trace(*level, {x, y, z + CoverHeight}, {0.0, 0.0, -CoverHeight + 0.5}, {}, SolidMask);
					if (cover.fraction < 1.0 || cover.startSolid)
						continue;
					float scale = sprite->scaleDeviation != 0.0f ? static_cast<float>(std::abs(random.Gaussian(1.0, sprite->scaleDeviation))) : 1.0f;
					auto light = GroundLight(*level, *chunk, u, v);
					Instance instance{};
					instance.place[0] = static_cast<float>(x - x0);
					instance.place[1] = static_cast<float>(y - y0);
					instance.place[2] = static_cast<float>(z);
					instance.place[3] = static_cast<float>(rank);
					for (int k = 0; k < 4; ++k)
					{
						instance.extent[k] = sprite->extent[k] * scale * found->second.look.detailSize;
						instance.uv[k] = sprite->uv[k];
					}
					// with the ground's tint there
					const auto& look = found->second.look;
					float along = world::GroundNoise(local.x * heightmap.record.spacing[0] / look.tintSize, local.y * heightmap.record.spacing[1] / look.tintSize, 17);
					along = std::clamp((along - 0.25f) * 2.0f, 0.0f, 1.0f);
					along = along * along * (3.0f - 2.0f * along);
					for (std::size_t channel = 0; channel < 3; ++channel)
						instance.colour[channel] = light[channel] * std::lerp(look.tints[0][channel], look.tints[1][channel], along);
					instance.colour[3] = Packed(FarColour(type.growth, found->second));
					instance.ground[0] = Packed(found->second.colour);
					instance.ground[1] = Packed({look.detailTint[0] * 0.25f, look.detailTint[1] * 0.25f, look.detailTint[2] * 0.25f});
					instance.ground[2] = look.detailGround;
					instance.ground[3] = 1.0f / std::max(Lightness(type.growth.colour), 0.001f);
					instance.turn[0] = static_cast<float>(std::cos(yaw));
					instance.turn[1] = static_cast<float>(std::sin(yaw));
					instance.turn[2] = static_cast<float>(sprite->orientation);
					cell->instances.push_back(instance);
					cell->bounds.min.z = std::min(cell->bounds.min.z, z + instance.extent[2] * MostGrowth);
					cell->bounds.max.z = std::max(cell->bounds.max.z, z + instance.extent[3] * MostGrowth);
				}
			}
			// as wide as a grown sprite reaches past the cell
			double reach = 0.0;
			for (const auto& instance : cell->instances)
				reach = std::max({reach, static_cast<double>(std::abs(instance.extent[0])), static_cast<double>(std::abs(instance.extent[1]))});
			reach *= MostGrowth;
			// from afar only the first ones are drawn
			std::ranges::sort(cell->instances, {}, [](const Instance& instance) { return instance.place[3]; });
			cell->bounds.min.x -= reach;
			cell->bounds.min.y -= reach;
			cell->bounds.max.x += reach;
			cell->bounds.max.y += reach;
			return cell;
		}

		/// worldspawn's key, from the stub's entities
		std::optional<std::string> WorldspawnKey(const level::Level& level, std::string_view key)
		{
			for (const auto& block : world::ParseKeyValueBlocks(level.entities))
			{
				if (block.Get("classname") == std::optional<std::string_view>("worldspawn"))
				{
					if (auto value = block.Get(key))
						return std::string(*value);
					return std::nullopt;
				}
			}
			return std::nullopt;
		}

		/// What a type's sprites come to from far off, by the area each has
		Growth GrowthOf(const DetailType& type, const world::Texture& sheet)
		{
			Growth out;
			double cover = 0.0;
			std::array<double, 3> colour{};
			for (const auto& group : type.groups)
			{
				float before = 0.0f;
				for (const auto& sprite : group.sprites)
				{
					auto mean = world::MeanColour(sheet, sprite.uv[0], sprite.uv[1], sprite.uv[2], sprite.uv[3]);
					double area = (sprite.amount - before) * (sprite.extent[1] - sprite.extent[0]) * (sprite.extent[3] - sprite.extent[2]) * mean[3] /
						static_cast<double>(type.groups.size());
					before = sprite.amount;
					cover += area;
					for (std::size_t channel = 0; channel < 3; ++channel)
						colour[channel] += mean[channel] * area;
				}
			}
			if (cover <= 0.0)
				return out;
			// darker down among the rest, as the shader has it
			for (std::size_t channel = 0; channel < 3; ++channel)
				out.colour[channel] = static_cast<float>(colour[channel] / cover * 0.9);
			out.cover = static_cast<float>(1.0 - std::exp(-cover * type.density * 0.000001));
			return out;
		}

		/// The detail types the ground's materials name, the sprite sheet, and the cells let go
		void Setup(State& state, std::shared_ptr<const level::Level> level)
		{
			RetireCells(state);
			state.types.clear();
			state.grounds.clear();
			state.mostDensity = 0.0;
			state.sheet.reset();
			state.level = level.get();
			state.held = level;
			if (!level || level->chunks.empty())
				return;

			state.fadeStart = DetailReach * 0.75;
			state.reach = DetailReach;
			for (const auto& block : world::ParseKeyValueBlocks(level->entities))
			{
				if (block.Get("classname") != std::optional<std::string_view>("env_detail_controller"))
					continue;
				auto distance = [&](std::string_view key, double fallback) {
					auto numbers = world::NumbersIn(block.Get(key).value_or(""));
					return numbers.empty() ? fallback : std::max(numbers[0], 0.0);
				};
				state.reach = distance("fademaxdist", 1200.0);
				state.fadeStart = std::min(distance("fademindist", 400.0), state.reach);
			}

			auto file = WorldspawnKey(*level, "detailvbsp").value_or("detail.vbsp");
			auto bytes = ReadGameFile(file);
			if (!bytes)
			{
				Log::Warning("map {}: its detailvbsp {} isn't there, no grass", level->name, file);
				return;
			}
			auto root = world::ParseKeyValueTree(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
			const Node* details = root.children.empty() ? nullptr : &root.children.front();
			if (!details)
				return;

			std::map<std::string, int> typeIndex;
			auto typeNamed = [&](std::string_view name) -> int {
				auto key = Lower(name);
				if (auto found = typeIndex.find(key); found != typeIndex.end())
					return found->second;
				const Node* node = nullptr;
				for (const auto& child : details->children)
				{
					if (child.block && Lower(child.key) == key)
						node = &child;
				}
				int index = -1;
				if (node)
				{
					DetailType type;
					type.density = node->Number("density").value_or(0.0);
					for (const auto& group : node->children)
					{
						if (group.block)
							type.groups.push_back(ReadGroup(group));
					}
					std::ranges::stable_sort(type.groups, {}, &Group::alpha);
					bool sprites = std::ranges::any_of(type.groups, [](const Group& g) { return !g.sprites.empty(); });
					if (type.density > 0.0 && sprites)
					{
						index = static_cast<int>(state.types.size());
						state.mostDensity = std::max(state.mostDensity, type.density);
						state.types.push_back(std::move(type));
					}
				}
				else
					Log::Warning("detail objects: no detail type \"{}\" in {}", name, file);
				typeIndex.emplace(key, index);
				return index;
			};

			for (const auto& heightmap : level->heightmaps)
			{
				for (auto material : heightmap.slots)
				{
					if (state.grounds.contains(material))
						continue;
					GroundDetails ground;
					if (auto vmt = LoadVmt("materials/" + level->MaterialName(material) + ".vmt"))
					{
						ground.look = world::ReadGroundLook(*vmt);
						if (auto base = vmt->Get("$basetexture"); base && ground.look.detailGround > 0.0f)
						{
							auto vtf = ReadGameFile("materials/" + Normalized(*base) + ".vtf");
							if (auto image = vtf ? world::ParseVtf(*vtf) : std::unexpected(std::string()); image)
							{
								auto mean = world::MeanColour(*image, 0.0f, 0.0f, 1.0f, 1.0f);
								ground.colour = {mean[0], mean[1], mean[2]};
							}
							else
								ground.look.detailGround = 0.0f;
						}
						if (auto name = vmt->Get("%detailtype"))
							ground.type = typeNamed(*name);
					}
					state.grounds.emplace(material, ground);
				}
			}
			if (state.types.empty())
				return;

			auto sheetMaterial = WorldspawnKey(*level, "detailmaterial").value_or("detail/detailsprites");
			if (auto vmt = LoadVmt("materials/" + Normalized(sheetMaterial) + ".vmt"))
			{
				if (auto base = vmt->Get("$basetexture"))
				{
					auto vtf = ReadGameFile("materials/" + Normalized(*base) + ".vtf");
					auto image = vtf ? world::ParseVtf(*vtf) : std::unexpected(std::string("not found"));
					if (image)
						state.sheet = std::make_shared<world::Texture>(std::move(*image));
					else
						Log::Warning("detail objects: sprite sheet {}: {}", *base, image.error());
				}
			}
			if (state.sheet)
			{
				for (auto& type : state.types)
					type.growth = GrowthOf(type, *state.sheet);
			}
			Log::Info("map {}: {} detail types from {}, drawn to {:.0f} units", level->name, state.types.size(), file, state.reach);
		}

		constexpr const char* ShaderSource = R"(
#define RankFade 1.34
#define SUN_ONE_TAP
#define SUN_BY_VERTEX
float4 viewProjection[4] : register(c0);
// the cell's corner, in the view's frame, and how much of it there is yet
float4 cellCorner : register(c4);
// the eye, in the view's frame, and 1 when it's high over the ground
float4 eye : register(c5);
// x the distance all are drawn to, y the reach, z the most a sprite grows, w where they start fading
float4 lod : register(c8);
// the light on open ground now, on a map that's lit live. Where the sun's shadows aren't known
float4 liveLight : register(c9);
)" GMX_SUN_LIGHT_HLSL R"(

struct VsIn
{
	float2 corner : POSITION;
	float4 place : TEXCOORD0;
	float4 extent : TEXCOORD1;
	float4 uv : TEXCOORD2;
	float4 colour : TEXCOORD3;
	float4 turn : TEXCOORD4;
	float4 ground : TEXCOORD5;
};

struct VsOut
{
	float4 position : POSITION;
	float4 uvFog : TEXCOORD0;
	float4 colourFade : TEXCOORD1;
	// all the type's sprites' mean colour, and how much of that it has
	float4 mean : TEXCOORD2;
	// the ground's colour for a sprite as light as they mostly are, and how much of it this has
	float4 ground : TEXCOORD3;
	float3 tint : TEXCOORD4;
};

// a byte each, square roots
float3 Unpacked(float packed)
{
	float3 root = fmod(floor(packed / float3(65536.0, 256.0, 1.0)), 256.0) / 255.0;
	return root * root;
}

VsOut Vs(VsIn v)
{
	VsOut o;
	float3 base = cellCorner.xyz + v.place.xyz;
	float3 toEye = eye.xyz - base;
	float distance = length(toEye);
	float share = saturate(lod.x * lod.x / max(distance * distance, 1.0)) * saturate((lod.y - distance) / max(lod.y - lod.w, 1.0));
	// from above they're upright cards seen by their edges: far off the ground's own colour does better
	float above = eye.w * smoothstep(0.08, 0.3, toEye.z / max(distance, 1.0)) * smoothstep(900.0, 2600.0, distance);
	share *= (1.0 - above) * cellCorner.w;
	// all of it up to its share, then gone over a third as much again
	float fade = saturate((share * RankFade - v.place.w) * 3.0 / max(share, 0.0001));
	float grow = min(max(distance / lod.x, 1.0), lerp(lod.z, 1.0, above));
	float2 flat = toEye.xy / max(length(toEye.xy), 0.001);
	float3 right = v.turn.z > 0.5 ? float3(-flat.y, flat.x, 0) : float3(v.turn.x, v.turn.y, 0);
	// far ones grow wider more than taller
	float2 local = float2(lerp(v.extent.x, v.extent.y, v.corner.x) * grow, lerp(v.extent.z, v.extent.w, v.corner.y) * sqrt(grow));
	float4 world = float4(base + right * local.x + float3(0, 0, local.y), 1);
	o.position = float4(dot(viewProjection[0], world), dot(viewProjection[1], world), dot(viewProjection[2], world), dot(viewProjection[3], world));
	// past its share: behind the near plane, clipped away
	float3 light = 0;
	[branch] if (fade <= 0)
		o.position = float4(0, 0, -1, 1);
	else
	{
		// as the ground it's on is, all of it by its middle. The corners turn with the eye, and on a slope they're in the ground
		const float3 up = float3(0, 0, 1);
		light = sunTerms.z > 0.5 ? SkyLight(up) + SunLight(base + up * (v.extent.w * 0.5), up) : liveLight.rgb + liveLight.w;
		light += LampLight(base + up * (v.extent.w * 0.5), up);
	}
	o.uvFog = float4(lerp(v.uv.x, v.uv.z, v.corner.x), lerp(v.uv.w, v.uv.y, v.corner.y), o.position.z, world.z);
	// darker down among the rest
	float3 colour = v.colour.rgb * lerp(lerp(0.55, 0.85, saturate(distance / 3072.0)), 1.0, sqrt(v.corner.y));
	o.colourFade = float4(colour * light, fade);
	o.mean = float4(Unpacked(v.colour.w), 0.85 * smoothstep(500.0, 2800.0, distance));
	o.ground = float4(Unpacked(v.ground.x) * v.ground.w, v.ground.z * lerp(1.0, 0.7, v.corner.y));
	o.tint = Unpacked(v.ground.y) * 4.0;
	return o;
}

sampler2D sheet : register(s0);
float4 fogParams : register(c2);
float4 fogColour : register(c3);
// x the eye's height, y the tone mapping scale
float4 eyeAndScale : register(c4);

// common_ps_fxc.h's CalcPixelFogFactor and BlendPixelFog
float3 Fogged(float3 colour, float4 uvFog)
{
	float projectedZ = uvFog.z;
	float height = uvFog.w;
	if (fogColour.w > 0)
	{
		float underWater = saturate((fogParams.y - height) / (eyeAndScale.x - height));
		return lerp(colour, fogColour.rgb, saturate(underWater * projectedZ * fogParams.w));
	}
	float fog = saturate(min(fogParams.z, projectedZ * fogParams.w - fogParams.x));
	return lerp(colour, fogColour.rgb, fog * fog);
}

float Dither(float2 pixel)
{
	float2 fine = fmod(floor(pixel), 2.0);
	float2 coarse = fmod(floor(pixel * 0.5), 2.0);
	float rank = 4.0 * fmod(2.0 * fine.x + 3.0 * fine.y, 4.0) + fmod(2.0 * coarse.x + 3.0 * coarse.y, 4.0);
	return (rank + 0.5) / 16.0;
}

float4 Ps(VsOut i, float2 pixel : VPOS) : COLOR
{
	clip(i.colourFade.w - Dither(pixel));
	float4 albedo = tex2D(sheet, i.uvFog.xy);
	clip(albedo.a - 0.5);
	// its own light and dark on the ground's colour
	float3 grounded = i.ground.rgb * clamp(dot(albedo.rgb, float3(0.2125, 0.7154, 0.0721)), 0.0, 0.5);
	albedo.rgb = lerp(albedo.rgb * i.tint, grounded, i.ground.w);
	// one like another far off, as the ground under them is there
	albedo.rgb = lerp(albedo.rgb, i.mean.rgb, i.mean.w);
	return float4(Fogged(albedo.rgb * i.colourFade.rgb * eyeAndScale.y, i.uvFog), 1.0);
}
)";

		using D3DCompileFn = HRESULT(WINAPI*)(const void*, SIZE_T, const char*, const D3D_SHADER_MACRO*, void*, const char*, const char*, UINT, UINT,
			ID3DBlob**, ID3DBlob**);

		/// Shaders, the quad and the sheet. Render thread
		bool MakeShared(Gpu& gpu, IDirect3DDevice9& device, const world::Texture& sheet)
		{
			if (gpu.tried)
				return !gpu.failed;
			gpu.tried = true;
			gpu.failed = true;
			platform::DeviceMemoryTag tag("detail sprites");
			auto* compiler = LoadLibraryA("d3dcompiler_47.dll");
			auto compile = compiler ? reinterpret_cast<D3DCompileFn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
			if (!compile)
			{
				Log::Error("detail objects: no d3dcompiler_47.dll, they aren't drawn");
				return false;
			}
			auto shader = [&](const char* entry, const char* profile) -> ID3DBlob* {
				ID3DBlob* code = nullptr;
				ID3DBlob* errors = nullptr;
				HRESULT made = compile(ShaderSource, std::strlen(ShaderSource), "detail_objects", nullptr, nullptr, entry, profile, 0, 0, &code, &errors);
				if (FAILED(made))
					Log::Error("detail objects: {} didn't compile: {}", entry,
						errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : "");
				if (errors)
					errors->Release();
				return SUCCEEDED(made) ? code : nullptr;
			};
			auto* vs = shader("Vs", "vs_3_0");
			auto* ps = shader("Ps", "ps_3_0");
			bool made = vs && ps && SUCCEEDED(device.CreateVertexShader(static_cast<const DWORD*>(vs->GetBufferPointer()), &gpu.vs)) &&
				SUCCEEDED(device.CreatePixelShader(static_cast<const DWORD*>(ps->GetBufferPointer()), &gpu.ps));
			if (vs)
				vs->Release();
			if (ps)
				ps->Release();
			if (!made)
				return false;

			const D3DVERTEXELEMENT9 elements[] = {
				{0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
				{1, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
				{1, 16, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1},
				{1, 32, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 2},
				{1, 48, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 3},
				{1, 64, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 4},
				{1, 80, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 5},
				D3DDECL_END(),
			};
			if (FAILED(device.CreateVertexDeclaration(elements, &gpu.declaration)))
				return false;

			const float corners[8] = {0, 0, 1, 0, 1, 1, 0, 1};
			const std::uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
			void* at = nullptr;
			if (FAILED(device.CreateVertexBuffer(sizeof(corners), D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &gpu.quad, nullptr)) ||
				FAILED(gpu.quad->Lock(0, 0, &at, 0)))
				return false;
			std::memcpy(at, corners, sizeof(corners));
			gpu.quad->Unlock();
			if (FAILED(device.CreateIndexBuffer(sizeof(indices), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &gpu.indices, nullptr)) ||
				FAILED(gpu.indices->Lock(0, 0, &at, 0)))
				return false;
			std::memcpy(at, indices, sizeof(indices));
			gpu.indices->Unlock();

			// through a system memory copy, which UpdateTexture moves over
			D3DFORMAT format = D3DFMT_A8R8G8B8;
			switch (sheet.format)
			{
			case world::TexelFormat::Dxt1: format = D3DFMT_DXT1; break;
			case world::TexelFormat::Dxt3: format = D3DFMT_DXT3; break;
			case world::TexelFormat::Dxt5: format = D3DFMT_DXT5; break;
			case world::TexelFormat::Bgra8: break;
			}
			auto levels = static_cast<UINT>(sheet.mips.size());
			IDirect3DTexture9* staging = nullptr;
			if (FAILED(device.CreateTexture(static_cast<UINT>(sheet.width), static_cast<UINT>(sheet.height), levels, 0, format, D3DPOOL_SYSTEMMEM,
					&staging, nullptr)))
				return false;
			for (UINT level = 0; level < levels; ++level)
			{
				D3DLOCKED_RECT rect{};
				if (FAILED(staging->LockRect(level, &rect, nullptr, 0)))
				{
					staging->Release();
					return false;
				}
				int height = std::max(1, sheet.height >> level);
				int rows = sheet.format == world::TexelFormat::Bgra8 ? height : std::max(1, (height + 3) / 4);
				const auto& bytes = sheet.mips[level];
				auto rowBytes = bytes.size() / static_cast<std::size_t>(rows);
				for (int r = 0; r < rows; ++r)
					std::memcpy(static_cast<std::uint8_t*>(rect.pBits) + static_cast<std::size_t>(r) * static_cast<std::size_t>(rect.Pitch),
						bytes.data() + static_cast<std::size_t>(r) * rowBytes, rowBytes);
				staging->UnlockRect(level);
			}
			bool uploaded = SUCCEEDED(device.CreateTexture(static_cast<UINT>(sheet.width), static_cast<UINT>(sheet.height), levels, 0, format,
								D3DPOOL_DEFAULT, &gpu.sheet, nullptr)) &&
				SUCCEEDED(device.UpdateTexture(staging, gpu.sheet));
			staging->Release();
			if (!uploaded)
				return false;
			gpu.failed = false;
			return true;
		}

		void ReleaseShared(Gpu& gpu)
		{
			for (IUnknown* object : std::initializer_list<IUnknown*>{gpu.vs, gpu.ps, gpu.declaration, gpu.quad, gpu.indices, gpu.sheet})
			{
				if (object)
					object->Release();
			}
			gpu = Gpu{};
		}

		/// The cells near the eye there and being made, those far away let go
		void UpdateCells(State& state, const math::Vector3d& eye, double reach)
		{
			auto& view = state.views[state.view];
			// how far a band's lowest rank is drawn
			auto bandReach = [reach](int band) { return band + 1 < MostBands ? std::min(reach, std::ldexp(DetailFullDensity * FadePast, band + 1)) : reach; };
			for (auto it = view.making.begin(); it != view.making.end();)
			{
				if (it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
				{
					++it;
					continue;
				}
				auto& cell = view.cells[it->first] = it->second.get();
				cell->since = std::chrono::steady_clock::now();
				it = view.making.erase(it);
			}
			auto away = [&](const CellKey& key) {
				const double size = key.Size();
				double x = std::clamp(eye.x, static_cast<double>(key.x) * size, static_cast<double>(key.x + 1) * size);
				double y = std::clamp(eye.y, static_cast<double>(key.y) * size, static_cast<double>(key.y + 1) * size);
				return std::hypot(x - eye.x, y - eye.y);
			};
			std::erase_if(view.cells, [&](const auto& entry) { return away(entry.first) > bandReach(entry.first.band) + entry.first.Size(); });
			// nearest first
			std::vector<std::pair<double, CellKey>> wanted;
			for (int band = 0; band < MostBands && (band == 0 || bandReach(band - 1) < reach); ++band)
			{
				const double size = std::ldexp(CellSize, band), bandFar = bandReach(band);
				auto cellAt = [size](double v) { return static_cast<std::int64_t>(std::floor(v / size)); };
				for (auto y = cellAt(eye.y - bandFar); y <= cellAt(eye.y + bandFar); ++y)
				{
					for (auto x = cellAt(eye.x - bandFar); x <= cellAt(eye.x + bandFar); ++x)
					{
						CellKey key{band, x, y};
						if (double distance = away(key); distance <= bandFar && !view.cells.contains(key) && !view.making.contains(key))
							wanted.push_back({distance / bandFar, key});
					}
				}
			}
			std::ranges::sort(wanted);
			for (const auto& [distance, key] : wanted)
			{
				if (static_cast<int>(view.making.size()) >= CellsInFlight)
					break;
				view.making.emplace(key, std::async(std::launch::async, MakeCell, state.held, std::cref(state.types), std::cref(state.grounds),
					state.mostDensity, key));
			}
		}
	}

	std::optional<Growth> DetailGrowth(std::uint32_t material)
	{
		const auto& state = Current();
		auto found = state.grounds.find(material);
		if (found == state.grounds.end() || found->second.type < 0)
			return std::nullopt;
		auto growth = state.types[static_cast<std::size_t>(found->second.type)].growth;
		growth.colour = FarColour(growth, found->second);
		const float size = found->second.look.detailSize;
		growth.cover = 1.0f - std::pow(1.0f - std::min(growth.cover, 0.999f), size * size);
		return growth;
	}

	void SetDetailView(int id)
	{
		Current().view = id;
	}

	void ForgetDetailView(int id)
	{
		auto& state = Current();
		if (auto found = state.views.find(id); found != state.views.end())
		{
			RetireCells(found->second);
			state.views.erase(found);
		}
	}

	void ReleaseDetailObjects()
	{
		auto& state = Current();
		if (!state.held)
			return;
		Setup(state, nullptr);
		// the sheet is the map's too
		OnRenderThread([](IDirect3DDevice9&) {
			ReleaseRetired();
			ReleaseShared(GpuNow());
		});
	}

	void DrawDetailObjects(const math::Vector3d& frame, const math::Vector3d& eye, const std::function<bool(const partition::Bounds&)>& visible)
	{
		auto& state = Current();
		auto level = HostNow().Level();
		if (level.get() != state.level)
			Setup(state, level);
		if (!level || state.types.empty() || !state.sheet)
			return;
		if (int resets = HostNow().DeviceResets(); resets != state.resets)
		{
			state.resets = resets;
			RetireCells(state);
			OnRenderThread([](IDirect3DDevice9&) { ReleaseShared(GpuNow()); });
		}
		const double playerShare = HostNow().DetailDistance();
		const double reach = state.reach * playerShare, fadeStart = state.fadeStart * playerShare;
		if (reach <= 0.0)
			return;
		UpdateCells(state, eye, reach);

		struct Drawn
		{
			double distance;
			std::shared_ptr<Cell> cell;
			UINT count;
		};
		std::vector<Drawn> drawn;
		for (const auto& [key, cell] : state.views[state.view].cells)
		{
			if (cell->instances.empty() || !visible(cell->bounds))
				continue;
			const auto& box = cell->bounds;
			const double distance =
				math::Length(eye - math::Vector3d{std::clamp(eye.x, box.min.x, box.max.x), std::clamp(eye.y, box.min.y, box.max.y), std::clamp(eye.z, box.min.z, box.max.z)});
			// the shader's share for the nearest one there could be
			const double share = std::min(DetailFullDensity * DetailFullDensity / std::max(distance * distance, 1.0), 1.0) *
				std::clamp((reach - distance) / std::max(reach - fadeStart, 1.0), 0.0, 1.0);
			const auto end = std::ranges::lower_bound(cell->instances, static_cast<float>(share * FadePast * FadePast * 1.001), {},
				[](const Instance& instance) { return instance.place[3]; });
			if (end != cell->instances.begin())
				drawn.push_back({distance, cell, static_cast<UINT>(end - cell->instances.begin())});
		}
		if (drawn.empty())
			return;
		// the nearest hide the ones behind them
		std::ranges::sort(drawn, {}, &Drawn::distance);
		if (Profiling())
		{
			for (const auto& each : drawn)
				ProfileAdd(ProfilePart::Details, 0.0, each.count);
		}
		auto viewProjection = CurrentViewProjection();
		if (!viewProjection)
			return;
		auto fog = ViewFogConstants();
		auto eyeInFrame = (eye - frame).ToFloat();
		const double over = eye.z - level->GroundHeightNear(eye.x, eye.y, eye.z).value_or(eye.z);
		const float high = static_cast<float>(std::clamp((over - 400.0) / 1600.0, 0.0, 1.0));
		auto groundLight = LiveGroundLight();
		// baked light is in the sprites' colours, live light isn't
		std::array<float, 4> live{groundLight.x, groundLight.y, groundLight.z, level->light.Baked() ? 1.0f : 0.0f};
		OnRenderThread([drawn = std::move(drawn), live, viewProjection = *viewProjection, fog, eyeInFrame, frame, reach, fadeStart, high, now = std::chrono::steady_clock::now(), sheet = state.sheet](IDirect3DDevice9& device) {
			ReleaseRetired();
			auto& gpu = GpuNow();
			if (!MakeShared(gpu, device, *sheet))
				return;
			device.SetVertexShader(gpu.vs);
			device.SetPixelShader(gpu.ps);
			device.SetVertexDeclaration(gpu.declaration);
			device.SetStreamSource(0, gpu.quad, 0, sizeof(float) * 2);
			device.SetIndices(gpu.indices);
			device.SetTexture(0, gpu.sheet);
			device.SetVertexShaderConstantF(0, viewProjection.data(), 4);
			const float eyeAt[4] = {eyeInFrame.x, eyeInFrame.y, eyeInFrame.z, high};
			device.SetVertexShaderConstantF(5, eyeAt, 1);
			const float lod[4] = {static_cast<float>(DetailFullDensity), static_cast<float>(reach), MostGrowth, static_cast<float>(fadeStart)};
			device.SetVertexShaderConstantF(8, lod, 1);
			device.SetPixelShaderConstantF(2, fog.data(), 3);
			device.SetVertexShaderConstantF(9, live.data(), 1);
			{
				float constants[SunRegisterCount][4]{};
				GmxSunConstants sun{};
				if (auto* api = HostNow().ShaderApi())
				{
					bool cascades = api->SunForShaders(sun, SunFirstVertexSampler);
					SunRegisters(sun, cascades, constants);
					device.SetTexture(LampVertexSampler, nullptr);
					api->LampsForShaders(LampVertexSampler);
				}
				device.SetVertexShaderConstantF(SunFirstRegister, constants[0], SunRegisterCount);
			}
			device.SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
			device.SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
			device.SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
			device.SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
			device.SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
			device.SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
			device.SetRenderState(D3DRS_STENCILENABLE, FALSE);
			device.SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
			device.SetRenderState(D3DRS_FOGENABLE, FALSE);
			device.SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
			device.SetRenderState(D3DRS_DEPTHBIAS, 0);
			device.SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0);
			device.SetRenderState(D3DRS_SRGBWRITEENABLE, TRUE);
			device.SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
			device.SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
			device.SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
			device.SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
			device.SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
			device.SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
			device.SetSamplerState(0, D3DSAMP_SRGBTEXTURE, TRUE);
			if (auto* api = HostNow().ShaderApi())
				api->SetHazeByVertex(true);
			for (const auto& [distance, cell, count] : drawn)
			{
				if (!cell->gpu && !cell->gpuTried)
				{
					cell->gpuTried = true;
					platform::DeviceMemoryTag tag("detail sprites");
					auto bytes = static_cast<UINT>(cell->instances.size() * sizeof(Instance));
					void* at = nullptr;
					if (SUCCEEDED(device.CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &cell->gpu, nullptr)) &&
						SUCCEEDED(cell->gpu->Lock(0, 0, &at, 0)))
					{
						std::memcpy(at, cell->instances.data(), bytes);
						cell->gpu->Unlock();
					}
				}
				if (!cell->gpu)
					continue;
				const float corner[4] = {static_cast<float>(static_cast<double>(cell->key.x) * cell->key.Size() - frame.x),
					static_cast<float>(static_cast<double>(cell->key.y) * cell->key.Size() - frame.y), static_cast<float>(-frame.z), std::clamp(std::chrono::duration<float>(now - cell->since).count() / 0.8f, 0.0f, 1.0f)};
				device.SetVertexShaderConstantF(4, corner, 1);
				device.SetStreamSource(1, cell->gpu, 0, sizeof(Instance));
				device.SetStreamSourceFreq(0, D3DSTREAMSOURCE_INDEXEDDATA | count);
				device.SetStreamSourceFreq(1, D3DSTREAMSOURCE_INSTANCEDATA | 1u);
				device.DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2);
			}
			if (auto* api = HostNow().ShaderApi())
			{
				api->SetHazeByVertex(false);
				api->LampsForShaders(-1);
			}
			device.SetStreamSourceFreq(0, 1);
			device.SetStreamSourceFreq(1, 1);
			device.SetStreamSource(1, nullptr, 0, 0);
		});
	}
}
