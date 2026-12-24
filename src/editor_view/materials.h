#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The game's material system outside the game. Plain types only: its headers don't go with GMX's own

namespace gmx::editor_view
{
	/// places are the folders and .vpk files the game has, the first one first. Empty, or why it couldn't
	std::string StartMaterials(void* window, const std::vector<std::string>& places, const std::string& log);
	void WriteLog(const std::string& line);
	/// The workshop's addons, but for those turned off in the game. Takes seconds, any thread
	void AddWorkshopFiles(const std::string& game);

	void* MaterialSystem();
	void* HardwareConfig();
	/// gmx_shaderapi's IGmxShaderApi
	void* ShaderApi();

	/// A file under the game's search paths
	bool ReadGameFile(const std::string& name, std::vector<std::uint8_t>& out);
	/// The game's look for more files in these: folders, .vpk and .bsp
	void AddFiles(const std::string& path);
	void RemoveFiles(const std::string& path);

	/// The IMaterial that lays up to four materials' textures over each other, as gmxbsp makes for a heightmap
	void* BlendMaterial(const std::vector<std::string>& materials);

	void AddWindow(void* window);
	void RemoveWindow(void* window);

	struct Corner
	{
		float place[3];
		/// Blue, green, red, alpha
		std::uint32_t color;
	};

	/// Clears the picture for a window
	void BeginPicture(void* window, int width, int height, std::uint32_t back);
	enum class ColorPass
	{
		Solid,
		/// Blended over what's behind them
		Lines,
		/// Lines nothing is in front of
		Over,
	};
	/// Three corners each, in the space of the last PushSpace
	void DrawTriangles(const std::vector<Corner>& corners, ColorPass pass);
	/// Rows, for column vectors
	void PushSpace(const double (&view)[16], const double (&projection)[16]);
	void PopSpace();

	/// What GMod's painted sky takes from env_skypaint
	struct SkyPaint
	{
		float top[3] = {0.2f, 0.5f, 1.0f};
		float bottom[3] = {0.8f, 1.0f, 1.0f};
		float dusk[3] = {1.0f, 0.2f, 0.0f};
		float sunNormal[3] = {0.4f, 0.0f, 0.01f};
		float sunColor[3] = {0.2f, 0.1f, 0.0f};
		float duskScale = 1.0f;
		float duskIntensity = 1.0f;
		float fadeBias = 1.0f;
		float hdrScale = 0.66f;
		float sunSize = 2.0f;
		bool stars = true;
		int starLayers = 1;
		float starScale = 0.5f;
		float starFade = 1.5f;
		std::string starTexture = "skybox/starfield";
	};
	/// Draws a water material without reflections, which only the game renders
	void MakeWaterCheap(const std::string& material);
	/// Around the eye, behind everything drawn after it
	void DrawSky(const std::string& name, const SkyPaint& paint, const double (&view)[16], const double (&projection)[16]);

	/// Of a material's texture, 0 0 for one that isn't there
	void MaterialSize(const char* name, int (&size)[2]);

	/// Over the whole picture. Its colours are multiplied by its alpha
	void DrawOverlay(void* window, const std::uint32_t* pixels, int width, int height, unsigned version);
	/// Shows the picture in the window, after it's copied to pixels when that isn't null
	void EndPicture(void* window, int width, int height, std::uint32_t* pixels);
}
