#include "gmx/client/water.h"

#include "gmx/client/air.h"
#include "gmx/client/draw_host.h"
#include "gmx/client/frame_profile.h"
#include "gmx/client/render_space.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/water_sites.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/world/keyvalue_text.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace gmx::client
{
	namespace
	{
		// MaterialVarType_t
		constexpr int VarString = 1;
		constexpr int VarTexture = 3;
		constexpr int VarUndefined = 6;

		/// How far a wave's length takes it in a second, by the square root of a texture's width with a few of them in it
		constexpr float WaveSpeed = 3.2f;

		template <class Fn>
		Fn Virtual(void* object, int slot)
		{
			return (*reinterpret_cast<Fn**>(object))[slot];
		}

		struct Slots
		{
			bool known = true;
			int findVar = 0;
			int findMaterial = 0;
			int mappingWidth = 0;
			int varFloat = 0;
			int varVector = 0;
			int varString = 0;
			int varTexture = 0;
			std::ptrdiff_t varType = 0;
			int findTexture = 0;
			int textureAddRef = 0;
			int textureIsError = 0;
			int textureHandle = 0;
		};

		const Slots& KnownSlots()
		{
			static const Slots slots = [] {
				Slots read;
				auto take = [&](auto& out, const auto& value) {
					if (auto got = value.Get())
						out = *got;
					else
					{
						Log::Warning("water: the game's own: {}", got.error());
						read.known = false;
					}
				};
				take(read.findVar, sites::FindVarSlot);
				take(read.findMaterial, sites::FindMaterialSlot);
				take(read.mappingWidth, sites::MappingWidthSlot);
				take(read.varFloat, sites::VarFloatSlot);
				take(read.varVector, sites::VarVectorSlot);
				take(read.varString, sites::VarStringSlot);
				take(read.varTexture, sites::VarTextureSlot);
				take(read.varType, sites::VarTypeOffset);
				take(read.findTexture, sites::FindTextureSlot);
				take(read.textureAddRef, sites::TextureAddRefSlot);
				take(read.textureIsError, sites::TextureIsErrorSlot);
				take(read.textureHandle, sites::TextureHandleSlot);
				return read;
			}();
			return slots;
		}

		/// An artist's own look: $gmx_liquidshader "x" is data_static/x.txt, a kind of file the game takes from a map and an
		/// addon
		struct Shader
		{
			std::string text;
			/// The shader API's number, 0 without one
			int number = 0;
			std::chrono::steady_clock::time_point looked;
		};
		/// How long until a shader's file is looked at again: what's saved in it shows
		constexpr auto ShaderLook = std::chrono::milliseconds(500);

		struct KeptWater
		{
			std::array<float, 16> view{};
			std::array<float, 16> projection{};
			std::vector<WaterLevel> levels;
			std::vector<WaterRun> runs;
			math::Vector3d frame;
		};
		/// Views in views at most
		constexpr std::size_t ViewsKept = 8;

		struct State
		{
			/// A view's, until it's drawn: another one can be drawn in the middle of it
			std::vector<KeptWater> kept;
			/// By name, ITextures a material names in a key the game's shader doesn't know. Null for one that isn't there
			std::map<std::string, void*, std::less<>> textures;
			std::map<std::string, Shader, std::less<>> shaders;
			/// SeenDown's by material and colour, and when it was worked out
			std::map<std::pair<void*, WaterColor>, std::pair<double, std::chrono::steady_clock::time_point>> seenDown;
			/// The map's sky's front, for the level it's of
			std::weak_ptr<const level::Level> skyLevel;
			void* sky = nullptr;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		/// A material's keys as they are now
		class Keys
		{
		public:
			explicit Keys(void* material) : material_(material) {}

			std::optional<float> Number(const char* key) const
			{
				auto* var = Find(key);
				return var ? std::optional(Virtual<float (*)(void*)>(var, KnownSlots().varFloat)(var)) : std::nullopt;
			}

			std::optional<std::array<float, 3>> Three(const char* key) const
			{
				auto* var = Find(key);
				if (!var)
					return std::nullopt;
				std::array<float, 3> value{};
				Virtual<void (*)(void*, float*, int)>(var, KnownSlots().varVector)(var, value.data(), 3);
				return value;
			}

			std::string Text(const char* key) const
			{
				auto* var = Find(key);
				const char* text = var && TypeOf(var) == VarString ? Virtual<const char* (*)(void*)>(var, KnownSlots().varString)(var) : nullptr;
				return text ? text : "";
			}

			/// The shader API's handle of the texture's frame, 0 for none
			long long Texture(const char* key, int frame = 0) const
			{
				auto* var = Find(key);
				if (!var)
					return 0;
				const auto& slots = KnownSlots();
				void* texture = nullptr;
				if (const int type = TypeOf(var); type == VarTexture)
					texture = Virtual<void* (*)(void*)>(var, slots.varTexture)(var);
				else if (type == VarString)
					texture = Named(Virtual<const char* (*)(void*)>(var, slots.varString)(var));
				return HandleOf(texture, frame);
			}

			static long long HandleOf(void* texture, int frame = 0)
			{
				const auto& slots = KnownSlots();
				if (!texture || Virtual<bool (*)(void*)>(texture, slots.textureIsError)(texture))
					return 0;
				return Virtual<long long (*)(void*, int, int)>(texture, slots.textureHandle)(texture, frame, 0);
			}

			static void* Named(const char* name)
			{
				auto& known = Current().textures;
				if (!name || !*name)
					return nullptr;
				if (const auto found = known.find(std::string_view(name)); found != known.end())
					return found->second;
				const auto& slots = KnownSlots();
				auto* materials = HostNow().Materials();
				auto* texture = Virtual<void* (*)(void*, const char*, const char*, bool, int)>(materials, slots.findTexture)(materials, name, "Other textures", true, 0);
				if (texture)
					Virtual<void (*)(void*)>(texture, slots.textureAddRef)(texture);
				return known.emplace(name, texture).first->second;
			}

		private:
			static int TypeOf(void* var) { return *(static_cast<const unsigned char*>(var) + KnownSlots().varType) & 15; }

			void* Find(const char* key) const
			{
				bool found = false;
				auto* var = Virtual<void* (*)(void*, const char*, bool*, bool)>(material_, KnownSlots().findVar)(material_, key, &found, false);
				return var && found && TypeOf(var) != VarUndefined ? var : nullptr;
			}

			void* material_;
		};

		int ShaderNamed(const std::string& name)
		{
			auto& shader = Current().shaders[name];
			const auto now = std::chrono::steady_clock::now();
			if (now - shader.looked < ShaderLook)
				return shader.number;
			const bool first = shader.looked == std::chrono::steady_clock::time_point{};
			shader.looked = now;
			const auto file = HostNow().ReadFile("data_static/" + name + ".txt");
			// one that's being saved can't be read, or is still empty
			if (!file || file->empty())
			{
				if (first)
					Log::Warning("water {}, the usual look instead: no data_static/{}.txt", name, name);
				return shader.number;
			}
			std::string text(file->begin(), file->end());
			if (first || text != shader.text)
			{
				shader.text = std::move(text);
				shader.number = HostNow().ShaderApi()->MakeWaterShader(name.c_str(), shader.text.c_str());
			}
			return shader.number;
		}

		float Linear(float shown) { return std::pow(std::max(shown, 0.0f), 2.2f); }

		GmxWaterLook LookOf(void* material, const WaterColor& its)
		{
			const Keys keys(material);
			GmxWaterLook look{};
			auto put = [](float (&to)[4], const std::array<float, 3>& from) { std::copy(from.begin(), from.end(), to); };
			auto linear = [](std::array<float, 3> color) {
				for (float& c : color)
					c = Linear(c);
				return color;
			};
			auto either = [&](const char* own, const char* games, const std::array<float, 3>& usual) {
				if (auto value = keys.Three(own))
					return *value;
				return keys.Three(games).value_or(usual);
			};
			constexpr std::array Usual{0.08f, 0.19f, 0.2f};
			auto color = either("$gmx_liquidcolor", "$fogcolor", Usual);
			// the game's shader puts red in for one that isn't there
			if (color == std::array{1.0f, 0.0f, 0.0f} && !keys.Three("$gmx_liquidcolor"))
				color = Usual;
			if (its)
				color = {(*its)[0] / 255.0f, (*its)[1] / 255.0f, (*its)[2] / 255.0f};
			put(look.color, linear(color));
			look.color[3] = keys.Number("$gmx_reflect").value_or(1.0f);
			if (auto clear = keys.Three("$gmx_liquidclear"))
				put(look.clear, *clear);
			else
			{
				// what light goes far in it is what it's the colour of
				const float end = keys.Number("$fogend").value_or(0.0f), sees = end > 1.0f ? end : 400.0f, most = std::max({color[0], color[1], color[2], 1e-3f});
				for (std::size_t i = 0; i < 3; ++i)
					look.clear[i] = 0.5f * sees * (0.3f + 0.7f * color[i] / most);
			}
			look.clear[3] = keys.Number("$gmx_liquidedge").value_or(6.0f);
			look.ripples[0] = keys.Number("$gmx_ripple").value_or(0.5f);
			look.ripples[1] = static_cast<float>(std::max(1, Virtual<int (*)(void*)>(material, KnownSlots().mappingWidth)(material))) * 0.25f * keys.Number("$gmx_ripplescale").value_or(1.0f);
			look.ripples[2] = WaveSpeed * keys.Number("$gmx_ripplespeed").value_or(1.0f);
			look.ripples[3] = keys.Number("$gmx_refract").value_or(1.0f);
			put(look.tint, linear(keys.Three("$reflecttint").value_or(std::array{1.0f, 1.0f, 1.0f})));
			look.tint[3] = keys.Number("$gmx_glint").value_or(1.0f);
			put(look.foam, linear(keys.Three("$gmx_foamcolor").value_or(std::array{0.9f, 0.95f, 1.0f})));
			look.foam[3] = keys.Number("$gmx_foam").value_or(1.0f);
			look.foamMore[0] = keys.Number("$gmx_foamdepth").value_or(32.0f);
			look.foamMore[1] = 128.0f * keys.Number("$gmx_foamscale").value_or(1.0f);
			std::fill(std::begin(look.textures), std::end(look.textures), 0ll);
			look.textures[GMX_WATER_NORMALS] = keys.Texture("$normalmap", static_cast<int>(keys.Number("$bumpframe").value_or(0.0f)));
			look.textures[GMX_WATER_MORE_NORMALS] = keys.Texture("$gmx_normalmap2");
			look.textures[GMX_WATER_FOAM] = keys.Texture("$gmx_foamtexture");
			if (const auto shader = keys.Text("$gmx_liquidshader"); !shader.empty() && HostNow().ShaderApi()->WaterShaders())
			{
				look.shader = ShaderNamed(shader);
				constexpr std::array Textures{"$basetexture", "$texture1", "$texture2", "$texture3"}, Read{"$linearread_basetexture", "$linearread_texture1", "$linearread_texture2", "$linearread_texture3"};
				for (std::size_t i = 0; i < Textures.size(); ++i)
				{
					look.textures[GMX_WATER_BASE + i] = keys.Texture(Textures[i]);
					// screenspace_general's own: 1 for one that's to be read as it is
					if (keys.Number(Read[i]).value_or(0.0f) != 0.0f)
						look.asTheyAre |= 1u << (GMX_WATER_BASE + i);
				}
				for (int c = 0; c < 4; ++c)
				{
					for (int k = 0; k < 4; ++k)
					{
						const char key[] = {'$', 'c', static_cast<char>('0' + c), '_', "xyzw"[k], '\0'};
						look.constants[c][k] = keys.Number(key).value_or(0.0f);
					}
				}
			}
			if (MirrorsExactly(material))
				look.textures[GMX_WATER_MIRROR] = Keys::HandleOf(Keys::Named("_rt_WaterReflection"));
			return look;
		}

		/// The sky of a map without an atmosphere, as it is now
		void PutSky(GmxWater& water)
		{
			auto& state = Current();
			const auto level = HostNow().Level();
			if (level != state.skyLevel.lock())
			{
				state.skyLevel = level;
				state.sky = nullptr;
				std::string name;
				for (const auto& entity : level ? world::ParseKeyValueBlocks(level->entities) : std::vector<world::KeyValues>{})
				{
					if (entity.Get("classname") == "worldspawn")
						name = std::string(entity.Get("skyname").value_or(""));
				}
				auto* materials = HostNow().Materials();
				if (materials && !name.empty())
					state.sky = Virtual<void* (*)(void*, const char*, const char*, bool, const char*)>(materials, KnownSlots().findMaterial)(materials, ("skybox/" + name + "ft").c_str(), "SkyBox textures", false, nullptr);
			}
			if (state.sky)
			{
				const Keys keys(state.sky);
				const auto top = keys.Three("$topcolor"), bottom = keys.Three("$bottomcolor"), dusk = keys.Three("$duskcolor"), toSun = keys.Three("$sunnormal"), sun = keys.Three("$suncolor");
				const std::array rows{top, bottom, dusk, toSun, sun};
				constexpr std::array Numbers{"$fadebias", "$hdrscale", "$duskscale", "$duskintensity", "$sunsize"};
				water.painted = top && bottom;
				for (std::size_t r = 0; r < rows.size() && water.painted; ++r)
				{
					const auto row = rows[r].value_or(std::array{0.0f, 0.0f, 0.0f});
					std::copy(row.begin(), row.end(), water.paint[r]);
					water.paint[r][3] = keys.Number(Numbers[r]).value_or(1.0f);
				}
			}
			if (!water.painted)
				water.skyCubemap = Keys::HandleOf(HostNow().SkyCubemap());
		}

		/// Water goes on moving in a picture that stands still
		double Now()
		{
			if (auto time = HostNow().Time())
				return *time;
			static const auto started = std::chrono::steady_clock::now();
			return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
		}
	}

	bool DrawsWater(void* material)
	{
		auto* api = HostNow().ShaderApi();
		return api && api->WaterQuality() > 0 && KnownSlots().known && material && Keys(material).Number("$gmx_oldliquid").value_or(0.0f) == 0.0f;
	}

	double SeenDown(void* material, const WaterColor& color)
	{
		const auto now = std::chrono::steady_clock::now();
		auto [at, added] = Current().seenDown.try_emplace({material, color});
		if (added || now - at->second.second > ShaderLook)
		{
			const auto look = LookOf(material, color);
			// water.hlsl's Usual lets a thousandth of what's there through
			constexpr double Thousandth = 6.9 / 1.6;
			const double clear = std::max({look.clear[0], look.clear[1], look.clear[2]}) * Thousandth;
			at->second = {look.shader ? std::numeric_limits<double>::infinity() : std::max({clear, double{look.clear[3]}, double{look.foamMore[0]}, 128.0}), now};
		}
		return at->second.first;
	}

	bool MirrorsExactly(void* material)
	{
		return Keys(material).Number("$gmx_mirror").value_or(0.0f) != 0.0f;
	}

	void KeepWater(std::vector<WaterLevel> levels, std::vector<WaterRun> runs, const math::Vector3d& frame)
	{
		auto& kept = Current().kept;
		const auto view = CurrentView(), projection = CurrentProjection();
		if (!view || !projection)
			return;
		std::erase_if(kept, [&](const KeptWater& other) { return other.view == *view && other.projection == *projection; });
		// what nobody came back for
		if (kept.size() >= ViewsKept)
			kept.erase(kept.begin());
		if (!levels.empty() || !runs.empty())
			kept.push_back({*view, *projection, std::move(levels), std::move(runs), frame});
	}

	bool DrawWater()
	{
		ProfileTimer timer(ProfilePart::Water);
		auto& kept = Current().kept;
		auto* api = HostNow().ShaderApi();
		const auto view = CurrentView(), projection = CurrentProjection();
		if (kept.empty() || !api || !view || !projection)
			return false;
		const auto found = std::ranges::find_if(kept, [&](const KeptWater& each) { return each.view == *view && each.projection == *projection; });
		if (found == kept.end())
			return false;
		const KeptWater water = std::move(*found);
		kept.erase(found);
		const auto& frame = water.frame;
		struct Drawn
		{
			std::vector<GmxWaterLook> looks;
			std::vector<GmxWaterLevel> levels;
			std::vector<GmxWaterDraw> draws;
			std::vector<std::shared_ptr<const WaterPiece[]>> held;
		} drawn;
		std::vector<std::pair<void*, WaterColor>> materials;
		const auto lookOf = [&](void* material, const WaterColor& color) {
			// mostly the last one's
			for (auto look = materials.size(); look-- > 0;)
			{
				if (materials[look].first == material && materials[look].second == color)
					return static_cast<int>(look);
			}
			materials.emplace_back(material, color);
			drawn.looks.push_back(LookOf(material, color));
			return static_cast<int>(materials.size()) - 1;
		};
		for (const auto& level : water.levels)
		{
			const auto from = level.corner - frame;
			drawn.levels.push_back({level.pieces.get(), level.count, {from.x, from.y, from.z}, lookOf(level.material, level.color)});
			drawn.held.push_back(level.pieces);
		}
		// the ones further down are behind the others
		std::ranges::stable_sort(drawn.levels, {}, [](const GmxWaterLevel& level) { return std::pair(level.from[2], level.look); });
		// in their order, then by what they look like. There are thousands of them in a few kinds
		struct Kind
		{
			int order, look;
			std::size_t count = 0, at = 0;
		};
		std::vector<Kind> kinds;
		std::vector<std::uint32_t> kindOf;
		kindOf.reserve(water.runs.size());
		for (const auto& run : water.runs)
		{
			const int look = lookOf(run.material, run.color);
			auto kind = kinds.size();
			while (kind > 0 && (kinds[kind - 1].order != run.order || kinds[kind - 1].look != look))
				--kind;
			if (kind == 0)
			{
				kinds.push_back({run.order, look});
				kind = kinds.size();
			}
			++kinds[kind - 1].count;
			kindOf.push_back(static_cast<std::uint32_t>(kind - 1));
		}
		std::vector<Kind*> inOrder;
		for (auto& kind : kinds)
			inOrder.push_back(&kind);
		std::ranges::sort(inOrder, {}, [](const Kind* kind) { return std::pair(kind->order, kind->look); });
		std::size_t next = 0;
		for (auto* kind : inOrder)
		{
			kind->at = next;
			next += kind->count;
		}
		drawn.draws.resize(water.runs.size());
		for (std::size_t i = 0; i < water.runs.size(); ++i)
		{
			auto& kind = kinds[kindOf[i]];
			auto& draw = drawn.draws[kind.at++];
			draw = water.runs[i].draw;
			draw.look = kind.look;
		}
		GmxWater all{};
		if (!HasAir())
			PutSky(all);
		return QueueOnRenderThread([api, all, drawn = std::move(drawn), frame, time = Now(), view = *view, projection = *projection, scale = ToneMappingScale()]() mutable {
			ProfileTimer timer(ProfilePart::WaterDrawn);
			all.looks = drawn.looks.data();
			all.lookCount = static_cast<int>(drawn.looks.size());
			all.levels = drawn.levels.data();
			all.levelCount = static_cast<int>(drawn.levels.size());
			all.draws = drawn.draws.data();
			all.drawCount = static_cast<int>(drawn.draws.size());
			for (std::size_t i = 0; i < 3; ++i)
				all.origin[i] = frame[i];
			all.time = time;
			all.mirrorsScreen = api->WaterQuality() > 1;
			all.shaders = api->WaterShaders();
			api->DrawWater(all, view.data(), projection.data(), scale);
		});
	}
}
