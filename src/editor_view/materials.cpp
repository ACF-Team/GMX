#include "materials.h"

#include "appframework/IAppSystem.h"
#include "filesystem.h"
#include "GarrysMod/IAddonSystem.h"
#include "icvar.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imaterialsystemhardwareconfig.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/imesh.h"
#include "materialsystem/itexture.h"
#include "materialsystem/materialsystem_config.h"
#include "mathlib/vmatrix.h"
#include "tier0/dbg.h"
#include "tier0/icommandline.h"
#include "tier1/convar.h"
#include "tier1/interface.h"
#include "tier1/KeyValues.h"
#include "vtf/vtf.h"

#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>

#undef CreateMaterial

namespace gmx::editor_view
{
	namespace
	{
		FILE* logFile = nullptr;
		std::vector<CreateInterfaceFn> factories;
		IMaterialSystem* materials = nullptr;
		IFileSystem* files = nullptr;
		/// By ColorPass
		IMaterial* colored[3] = {};

		SpewRetval_t Spew(SpewType_t, const char* message)
		{
			WriteLog(message);
			// an error in here isn't one for the editor
			return SPEW_CONTINUE;
		}

		void* Factory(const char* name, int* result)
		{
			void* found = nullptr;
			for (std::size_t i = 0; i < factories.size() && !found; ++i)
				found = factories[i](name, nullptr);
			// the hardware config comes through the material system alone
			if (!found && materials)
				found = materials->QueryInterface(name);
			if (result)
				*result = found ? IFACE_OK : IFACE_FAILED;
			return found;
		}

		bool AddModule(const char* name)
		{
			const auto module = LoadLibraryA(name);
			const auto create = module ? reinterpret_cast<CreateInterfaceFn>(GetProcAddress(module, CREATEINTERFACE_PROCNAME)) : nullptr;
			if (create)
				factories.push_back(create);
			return create != nullptr;
		}

		bool IsThere(const std::string& path)
		{
			return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
		}

		void AddFolder(const std::string& folder)
		{
			WIN32_FIND_DATAA found;
			const auto search = FindFirstFileA((folder + "/*_dir.vpk").c_str(), &found);
			if (search != INVALID_HANDLE_VALUE)
			{
				do
				{
					// a pack is named without its _dir
					const std::string name = found.cFileName;
					if (name != "fallbacks_dir.vpk")
						AddFiles(folder + "/" + name.substr(0, name.size() - 8) + ".vpk");
				} while (FindNextFileA(search, &found));
				FindClose(search);
			}
			AddFiles(folder);
		}

		/// garrysmod's own first, then addons', then the engine's and the mounted games'
		void AddGameFiles(const std::string& game)
		{
			AddFolder(game + "/garrysmod");
			WIN32_FIND_DATAA found;
			const auto search = FindFirstFileA((game + "/garrysmod/addons/*").c_str(), &found);
			if (search != INVALID_HANDLE_VALUE)
			{
				do
				{
					if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != '.')
						AddFiles(game + "/garrysmod/addons/" + found.cFileName);
				} while (FindNextFileA(search, &found));
				FindClose(search);
			}
			AddFolder(game + "/sourceengine");
			AddFolder(game + "/platform");
			auto* mounts = new KeyValues("mountcfg");
			if (mounts->LoadFromFile(files, "cfg/mount.cfg", "GAME"))
			{
				for (auto* each = mounts->GetFirstValue(); each; each = each->GetNextValue())
				{
					if (IsThere(each->GetString()))
						AddFolder(each->GetString());
				}
			}
			mounts->deleteThis();
			struct Depot
			{
				const char* name;
				const char* folder;
			};
			const Depot depots[] = {{"cstrike", "Counter-Strike Source/cstrike"}, {"dod", "Day of Defeat Source/dod"}, {"ep2", "Half-Life 2/ep2"}, {"episodic", "Half-Life 2/episodic"},
				{"hl2", "Half-Life 2/hl2"}, {"hl2mp", "Half-Life 2 Deathmatch/hl2mp"}, {"lostcoast", "Half-Life 2/lostcoast"}, {"portal", "Portal/portal"},
				{"tf", "Team Fortress 2/tf"}};
			auto* mounted = new KeyValues("gamedepotsystem");
			if (mounted->LoadFromFile(files, "cfg/mountdepots.txt", "GAME"))
			{
				for (const auto& depot : depots)
				{
					const auto folder = game + "/../" + depot.folder;
					if (mounted->GetInt(depot.name) && IsThere(folder))
						AddFolder(folder);
				}
			}
			mounted->deleteThis();
			// stands in for what no mounted game has
			AddFiles(game + "/garrysmod/fallbacks.vpk");
		}

		IMaterial* MakeColored(const char* name, ColorPass pass)
		{
			auto* values = new KeyValues("UnlitGeneric");
			values->SetString("$basetexture", "vgui/white");
			values->SetInt("$vertexcolor", 1);
			values->SetInt("$nocull", 1);
			values->SetInt("$nofog", 1);
			if (pass != ColorPass::Solid)
			{
				values->SetInt("$vertexalpha", 1);
				values->SetInt("$translucent", 1);
			}
			if (pass == ColorPass::Over)
				values->SetInt("$ignorez", 1);
			auto* made = materials->CreateMaterial(name, values);
			made->IncrementReferenceCount();
			return made;
		}

		void LoadMatrix(IMatRenderContext& context, MaterialMatrixMode_t mode, const double (&from)[16])
		{
			VMatrix matrix;
			for (int i = 0; i < 16; ++i)
				matrix[i / 4][i % 4] = static_cast<float>(from[i]);
			context.MatrixMode(mode);
			context.PushMatrix();
			context.LoadMatrix(matrix);
		}

		constexpr double Identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

		/// What a view's names and axes are drawn in
		class Overlay : public ITextureRegenerator
		{
		public:
			void Draw(const std::uint32_t* pixels, int width, int height, unsigned version)
			{
				// made bigger than it has to be, a window's size changes a lot
				if (!texture_ || width > texture_->GetActualWidth() || height > texture_->GetActualHeight())
				{
					Drop();
					static int made = 0;
					const auto name = "__gmx_editor_overlay" + std::to_string(++made);
					texture_ = materials->CreateProceduralTexture(name.c_str(), TEXTURE_GROUP_OTHER, (width + 255) & ~255, (height + 255) & ~255, IMAGE_FORMAT_BGRA8888,
						TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD | TEXTUREFLAGS_POINTSAMPLE | TEXTUREFLAGS_PROCEDURAL | TEXTUREFLAGS_SINGLECOPY);
					texture_->SetTextureRegenerator(this);
					auto* values = new KeyValues("UnlitGeneric");
					values->SetString("$basetexture", name.c_str());
					values->SetInt("$translucent", 1);
					values->SetInt("$ignorez", 1);
					values->SetInt("$nofog", 1);
					values->SetInt("$nocull", 1);
					material_ = materials->CreateMaterial((name + "_material").c_str(), values);
					material_->IncrementReferenceCount();
					version_ = version + 1;
				}
				if (version_ != version || width != width_ || height != height_)
				{
					pixels_ = pixels;
					version_ = version;
					width_ = width;
					height_ = height;
					texture_->Download();
				}
				CMatRenderContextPtr context(materials);
				const double flat[16] = {2.0 / width, 0, 0, -1, 0, -2.0 / height, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1};
				PushSpace(Identity, flat);
				context->Bind(material_);
				auto* mesh = context->GetDynamicMesh();
				CMeshBuilder builder;
				builder.Begin(mesh, MATERIAL_QUADS, 1);
				const float across = static_cast<float>(width) / texture_->GetActualWidth(), down = static_cast<float>(height) / texture_->GetActualHeight();
				const float corners[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
				for (const auto& corner : corners)
				{
					builder.Position3f(corner[0] * width, corner[1] * height, 0.5f);
					builder.Color4ub(255, 255, 255, 255);
					builder.TexCoord2f(0, corner[0] * across, corner[1] * down);
					builder.AdvanceVertex();
				}
				builder.End();
				mesh->Draw();
				PopSpace();
			}

			void Drop()
			{
				if (material_)
					material_->DecrementReferenceCount();
				if (texture_)
				{
					texture_->SetTextureRegenerator(nullptr);
					texture_->DecrementReferenceCount();
					texture_->DeleteIfUnreferenced();
				}
				material_ = nullptr;
				texture_ = nullptr;
			}

			void RegenerateTextureBits(ITexture*, IVTFTexture* bits, Rect_t*) override
			{
				if (!pixels_)
					return;
				for (int y = 0; y < bits->Height(); ++y)
				{
					auto* out = bits->ImageData(0, 0, 0) + y * bits->RowSizeInBytes(0);
					std::memset(out, 0, static_cast<std::size_t>(bits->RowSizeInBytes(0)));
					if (y >= height_)
						continue;
					const auto* in = pixels_ + static_cast<std::ptrdiff_t>(y) * width_;
					for (int x = 0; x < width_; ++x)
					{
						// the material multiplies by alpha itself
						const auto alpha = in[x] >> 24;
						if (!alpha)
							continue;
						for (int i = 0; i < 3; ++i)
							out[x * 4 + i] = static_cast<unsigned char>(std::min(255u, ((in[x] >> (i * 8)) & 255u) * 255u / alpha));
						out[x * 4 + 3] = static_cast<unsigned char>(alpha);
					}
				}
			}
			void Release() override {}

		private:
			ITexture* texture_ = nullptr;
			IMaterial* material_ = nullptr;
			const std::uint32_t* pixels_ = nullptr;
			unsigned version_ = 0;
			int width_ = 0;
			int height_ = 0;
		};
		std::map<void*, Overlay> overlays;

		/// Null for one that isn't there. The last sky's stay loaded
		IMaterial* SkySide(const std::string& name, int side)
		{
			// in the engine's order, R_InitSky's
			constexpr const char* Sides[6] = {"rt", "lf", "bk", "ft", "up", "dn"};
			static std::string shown;
			static IMaterial* sides[6] = {};
			if (shown != name)
			{
				shown = name;
				for (int i = 0; i < 6; ++i)
				{
					auto* found = materials->FindMaterial(("skybox/" + name + Sides[i]).c_str(), TEXTURE_GROUP_SKYBOX, false);
					if (found && found->IsErrorMaterial())
						found = nullptr;
					if (found)
						found->IncrementReferenceCount();
					if (sides[i])
						sides[i]->DecrementReferenceCount();
					sides[i] = found;
				}
			}
			return sides[side];
		}
	}

	void WriteLog(const std::string& line)
	{
		if (!logFile)
			return;
		std::fputs(line.c_str(), logFile);
		if (line.empty() || line.back() != '\n')
			std::fputc('\n', logFile);
		std::fflush(logFile);
	}

	std::string StartMaterials(void* window, const std::string& game, const std::string& log)
	{
		logFile = std::fopen(log.c_str(), "w");
		SpewOutputFunc(Spew);
		CommandLine()->CreateCmdLine("gmx_editor -game garrysmod");
		if (!AddModule("vstdlib.dll") || !AddModule("filesystem_stdio.dll") || !AddModule("materialsystem.dll"))
			return "materialsystem.dll doesn't load";
		if (auto* cvars = static_cast<ICvar*>(Factory(CVAR_INTERFACE_VERSION, nullptr)))
		{
			cvars->Connect(Factory);
			cvars->Init();
		}
		files = static_cast<IFileSystem*>(Factory(FILESYSTEM_INTERFACE_VERSION, nullptr));
		materials = static_cast<IMaterialSystem*>(Factory(MATERIAL_SYSTEM_INTERFACE_VERSION, nullptr));
		if (!files || !materials)
			return "Garry's Mod has another material system";
		files->Connect(Factory);
		files->Init();
		const auto started = GetTickCount64();
		AddGameFiles(game);
		WriteLog("files of " + game + " in " + std::to_string(GetTickCount64() - started) + " ms");
		materials->SetShaderAPI("gmx_shaderapi.dll");
		materials->SetAdapter(0, 0);
		if (!materials->Connect(Factory) || materials->Init() != INIT_OK)
			return "the material system doesn't start";
		auto config = materials->GetCurrentConfigForVideoCard();
		config.m_VideoMode.m_Width = 1280;
		config.m_VideoMode.m_Height = 720;
		config.m_VideoMode.m_Format = IMAGE_FORMAT_BGRX8888;
		config.m_VideoMode.m_RefreshRate = 0;
		config.SetFlag(MATSYS_VIDCFG_FLAGS_WINDOWED, true);
		config.SetFlag(MATSYS_VIDCFG_FLAGS_RESIZING, true);
		config.SetFlag(MATSYS_VIDCFG_FLAGS_USING_MULTIPLE_WINDOWS, true);
		config.SetFlag(MATSYS_VIDCFG_FLAGS_NO_WAIT_FOR_VSYNC, false);
		config.SetFlag(MATSYS_VIDCFG_FLAGS_ENABLE_HDR, true);
		config.m_nAASamples = 4;
		// a view over all screens
		config.m_WindowedSizeLimitWidth = static_cast<unsigned>(GetSystemMetrics(SM_CXVIRTUALSCREEN));
		config.m_WindowedSizeLimitHeight = static_cast<unsigned>(GetSystemMetrics(SM_CYVIRTUALSCREEN));
		config.dxSupportLevel = 95;
		config.m_nForceAnisotropicLevel = 16;
		// what the lightmap pages' gamma comes from, SetMode fills the white one with it
		materials->OverrideConfig(config, false);
		if (!materials->SetMode(window, config))
			return "the graphics card doesn't take the video mode";
		materials->ModInit();
		materials->OverrideConfig(config, false);
		materials->BeginRenderTargetAllocation();
		auto* frame = materials->CreateNamedRenderTargetTextureEx("_rt_FullFrameFB", 1, 1, RT_SIZE_FULL_FRAME_BUFFER, materials->GetBackBufferFormat(), MATERIAL_RT_DEPTH_SHARED,
			TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT, CREATERENDERTARGETFLAGS_HDR);
		materials->EndRenderTargetAllocation();
		{
			CMatRenderContextPtr context(materials);
			context->SetFrameBufferCopyTexture(frame);
		}
		materials->BeginLightmapAllocation();
		materials->EndLightmapAllocation();
		colored[0] = MakeColored("__gmx_editor_solid", ColorPass::Solid);
		colored[1] = MakeColored("__gmx_editor_lines", ColorPass::Lines);
		colored[2] = MakeColored("__gmx_editor_over", ColorPass::Over);
		return {};
	}

	void AddWorkshopFiles(const std::string& game)
	{
		auto* addons = files->Addons();
		if (!addons)
			return;
		addons->Load();
		const auto workshop = game + "/../../workshop/content/4000/";
		WIN32_FIND_DATAA found;
		const auto search = FindFirstFileA((workshop + "*").c_str(), &found);
		if (search == INVALID_HANDLE_VALUE)
			return;
		int count = 0;
		do
		{
			const auto id = std::strtoull(found.cFileName, nullptr, 10);
			if (!id || !addons->ShouldMount(id))
				continue;
			const auto folder = workshop + found.cFileName + "/";
			WIN32_FIND_DATAA file;
			const auto inside = FindFirstFileA((folder + "*.gma").c_str(), &file);
			if (inside == INVALID_HANDLE_VALUE)
				continue;
			count += addons->MountFile(folder + file.cFileName, nullptr, id, id, 0);
			FindClose(inside);
		} while (FindNextFileA(search, &found));
		FindClose(search);
		WriteLog(std::to_string(count) + " workshop addons");
	}

	void* MaterialSystem()
	{
		return materials;
	}

	void* HardwareConfig()
	{
		static void* const found = Factory(MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION, nullptr);
		return found;
	}

	void* ShaderApi()
	{
		const auto module = GetModuleHandleA("gmx_shaderapi.dll");
		const auto create = module ? reinterpret_cast<CreateInterfaceFn>(GetProcAddress(module, CREATEINTERFACE_PROCNAME)) : nullptr;
		return create ? create("GmxShaderApi001", nullptr) : nullptr;
	}

	void* BlendMaterial(const std::vector<std::string>& names)
	{
		static std::map<std::vector<std::string>, IMaterial*> made;
		auto [place, fresh] = made.try_emplace(names, nullptr);
		if (!fresh)
			return place->second;
		auto* values = new KeyValues("Lightmapped_4WayBlend");
		int firstWidth = 1, firstHeight = 1;
		for (std::size_t i = 0; i < names.size(); ++i)
		{
			const auto number = i ? std::to_string(i + 1) : std::string();
			auto* material = materials->FindMaterial(names[i].c_str(), TEXTURE_GROUP_WORLD, false);
			// loads it
			const int width = std::max(material->GetMappingWidth(), 1), height = std::max(material->GetMappingHeight(), 1);
			bool found = false;
			auto* base = material->FindVar("$basetexture", &found, false);
			const char* texture = !found ? "" : base->GetType() == MATERIAL_VAR_TYPE_TEXTURE ? base->GetTextureValue()->GetName() : base->GetStringValue();
			values->SetString(("$basetexture" + number).c_str(), texture);
			if (!i)
			{
				firstWidth = width;
				firstHeight = height;
				continue;
			}
			// the vertices have the first one's texels
			values->SetString(("$texture" + number + "_uvscale").c_str(), ("[" + std::to_string(static_cast<double>(firstWidth) / width) + " " + std::to_string(static_cast<double>(firstHeight) / height) + "]").c_str());
			values->SetString(("$texture" + number + "_blendstart").c_str(), "0");
			values->SetString(("$texture" + number + "_blendend").c_str(), "1");
		}
		auto* blend = materials->CreateMaterial(("__gmx_editor_ground" + std::to_string(made.size())).c_str(), values);
		blend->IncrementReferenceCount();
		return place->second = blend;
	}

	bool ReadGameFile(const std::string& name, std::vector<std::uint8_t>& out)
	{
		const auto file = files->Open(name.c_str(), "rb", "GAME");
		if (!file)
			return false;
		out.resize(files->Size(file));
		std::size_t at = 0;
		while (at < out.size())
		{
			const int got = files->Read(out.data() + at, static_cast<int>(std::min<std::size_t>(out.size() - at, 1 << 30)), file);
			if (got <= 0)
				break;
			at += static_cast<std::size_t>(got);
		}
		files->Close(file);
		return at == out.size();
	}

	void AddFiles(const std::string& path)
	{
		// the shaders are looked for under MOD
		files->AddSearchPath(path.c_str(), "GAME");
		files->AddSearchPath(path.c_str(), "MOD");
	}

	void RemoveFiles(const std::string& path)
	{
		files->RemoveSearchPath(path.c_str(), "GAME");
		files->RemoveSearchPath(path.c_str(), "MOD");
	}

	void AddWindow(void* window)
	{
		materials->AddView(window);
	}

	void RemoveWindow(void* window)
	{
		if (const auto found = overlays.find(window); found != overlays.end())
		{
			found->second.Drop();
			overlays.erase(found);
		}
		materials->RemoveView(window);
	}

	void BeginPicture(void* window, int width, int height, std::uint32_t back)
	{
		materials->SetView(window);
		materials->BeginFrame(0.016f);
		CMatRenderContextPtr context(materials);
		context->Viewport(0, 0, width, height);
		context->ClearColor3ub(static_cast<unsigned char>(back >> 16), static_cast<unsigned char>(back >> 8), static_cast<unsigned char>(back));
		context->ClearBuffers(true, true, true);
		context->SetToneMappingScaleLinear(Vector(1, 1, 1));
		context->FogMode(MATERIAL_FOG_NONE);
	}

	void DrawTriangles(const std::vector<Corner>& corners, ColorPass pass)
	{
		CMatRenderContextPtr context(materials);
		context->Bind(colored[static_cast<int>(pass)]);
		constexpr std::size_t Most = 3 * 5000;
		for (std::size_t first = 0; first < corners.size(); first += Most)
		{
			const auto count = std::min(Most, corners.size() - first);
			auto* mesh = context->GetDynamicMesh();
			CMeshBuilder builder;
			builder.Begin(mesh, MATERIAL_TRIANGLES, static_cast<int>(count / 3));
			for (std::size_t i = first; i < first + count; ++i)
			{
				const auto color = corners[i].color;
				builder.Position3fv(corners[i].place);
				builder.Color4ub(static_cast<unsigned char>(color >> 16), static_cast<unsigned char>(color >> 8), static_cast<unsigned char>(color), static_cast<unsigned char>(color >> 24));
				builder.TexCoord2f(0, 0.5f, 0.5f);
				builder.AdvanceVertex();
			}
			builder.End();
			mesh->Draw();
		}
	}

	void PushSpace(const double (&view)[16], const double (&projection)[16])
	{
		CMatRenderContextPtr context(materials);
		LoadMatrix(*context, MATERIAL_PROJECTION, projection);
		LoadMatrix(*context, MATERIAL_VIEW, view);
		LoadMatrix(*context, MATERIAL_MODEL, Identity);
	}

	void PopSpace()
	{
		CMatRenderContextPtr context(materials);
		for (const auto mode : {MATERIAL_MODEL, MATERIAL_VIEW, MATERIAL_PROJECTION})
		{
			context->MatrixMode(mode);
			context->PopMatrix();
		}
	}

	void MakeWaterCheap(const std::string& material)
	{
		auto* found = materials->FindMaterial(material.c_str(), TEXTURE_GROUP_WORLD, false);
		if (!found || found->IsErrorMaterial() || V_strnicmp(found->GetShaderName(), "Water", 5))
			return;
		for (const char* key : {"$reflecttexture", "$refracttexture"})
		{
			bool there = false;
			auto* var = found->FindVar(key, &there, false);
			if (there && var)
				var->SetUndefined();
		}
		bool there = false;
		if (auto* cheap = found->FindVar("$forcecheap", &there, false); there && cheap)
			cheap->SetIntValue(1);
		found->RecomputeStateSnapshots();
	}

	void DrawSky(const std::string& name, const SkyPaint& paint, const double (&view)[16], const double (&projection)[16])
	{
		double around[16];
		std::copy(std::begin(view), std::end(view), around);
		around[3] = around[7] = around[11] = 0.0;
		PushSpace(around, projection);
		CMatRenderContextPtr context(materials);
		// engine's st_to_vec
		constexpr int Axes[6][3] = {{3, -1, 2}, {-3, 1, 2}, {1, 3, 2}, {-1, -3, 2}, {-2, -1, 3}, {2, -1, -3}};
		for (int side = 0; side < 6; ++side)
		{
			auto* material = SkySide(name, side);
			if (!material)
				continue;
			auto find = [&](const char* key) -> IMaterialVar* {
				bool found = false;
				auto* var = material->FindVar(key, &found, false);
				return found ? var : nullptr;
			};
			auto color = [&](const char* key, const float (&value)[3]) {
				if (auto* var = find(key))
					var->SetVecValue(value[0], value[1], value[2]);
			};
			auto number = [&](const char* key, float value) {
				if (auto* var = find(key))
					var->SetFloatValue(value);
			};
			// as the SkyPaint material proxy does in Lua
			color("$TOPCOLOR", paint.top);
			color("$BOTTOMCOLOR", paint.bottom);
			color("$DUSKCOLOR", paint.dusk);
			color("$SUNNORMAL", paint.sunNormal);
			color("$SUNCOLOR", paint.sunColor);
			number("$DUSKSCALE", paint.duskScale);
			number("$DUSKINTENSITY", paint.duskIntensity);
			number("$FADEBIAS", paint.fadeBias);
			number("$HDRSCALE", paint.hdrScale);
			number("$SUNSIZE", paint.sunSize);
			if (auto* var = find("$STARLAYERS"))
				var->SetIntValue(paint.stars ? paint.starLayers : 0);
			number("$STARSCALE", paint.starScale);
			number("$STARFADE", paint.starFade);
			if (auto* var = find("$STARTEXTURE"); var && paint.stars)
			{
				auto* texture = materials->FindTexture(paint.starTexture.c_str(), TEXTURE_GROUP_SKYBOX, false);
				if (texture && !texture->IsError())
					var->SetTextureValue(texture);
			}
			context->Bind(material);
			auto* mesh = context->GetDynamicMesh();
			CMeshBuilder builder;
			builder.Begin(mesh, MATERIAL_QUADS, 1);
			constexpr float Reach = 5000.0f, Edge = 1.0f / 512.0f;
			constexpr float Corners[4][2] = {{-1, -1}, {-1, 1}, {1, 1}, {1, -1}};
			for (const auto& corner : Corners)
			{
				const float from[3] = {corner[0] * Reach, corner[1] * Reach, Reach};
				float place[3];
				for (int i = 0; i < 3; ++i)
					place[i] = Axes[side][i] < 0 ? -from[-Axes[side][i] - 1] : from[Axes[side][i] - 1];
				builder.Position3fv(place);
				builder.Color4ub(255, 255, 255, 255);
				builder.TexCoord2f(0, std::clamp((corner[0] + 1.0f) * 0.5f, Edge, 1.0f - Edge), std::clamp(1.0f - (corner[1] + 1.0f) * 0.5f, Edge, 1.0f - Edge));
				builder.AdvanceVertex();
			}
			builder.End();
			mesh->Draw();
		}
		PopSpace();
		context->ClearBuffers(false, true, false);
	}

	void MaterialSize(const char* name, int (&size)[2])
	{
		size[0] = size[1] = 0;
		auto* found = materials->FindMaterial(name, TEXTURE_GROUP_WORLD, false);
		if (!found || found->IsErrorMaterial())
			return;
		size[0] = found->GetMappingWidth();
		size[1] = found->GetMappingHeight();
	}

	void DrawOverlay(void* window, const std::uint32_t* pixels, int width, int height, unsigned version)
	{
		overlays[window].Draw(pixels, width, height, version);
	}

	void EndPicture(void* window, int width, int height, std::uint32_t* pixels)
	{
		if (pixels)
		{
			CMatRenderContextPtr context(materials);
			context->ReadPixels(0, 0, width, height, reinterpret_cast<unsigned char*>(pixels), IMAGE_FORMAT_BGRA8888);
		}
		materials->EndFrame();
		materials->SwapBuffers();
		(void)window;
	}
}
