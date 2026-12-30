#pragma once

#include <array>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>

// A VMT material: its shader and parameters. Keys are lower case. Blocks inside it (proxies) are left out, except those
// for a DirectX the game runs as (">=dx90"). A patch material names the material it includes, and its insert and replace
// blocks are its parameters

namespace gmx::world
{
	/// Lower case with forward slashes
	std::string Normalized(std::string_view name);

	struct Vmt
	{
		/// Lower case, as "vertexlitgeneric"
		std::string shader;
		std::map<std::string, std::string, std::less<>> parameters;
		/// A patch's material, as written ("materials/x/y.vmt")
		std::string include;
		/// Something can change its parameters as it's drawn
		bool proxies = false;

		std::optional<std::string_view> Get(std::string_view key) const;
		std::optional<double> Number(std::string_view key) const;
		/// "[r g b]", or "{r g b}" from 0 to 255
		std::optional<std::array<float, 3>> Colour(std::string_view key) const;
		bool Flag(std::string_view key) const;
	};

	std::expected<Vmt, std::string> ParseVmt(std::string_view text);

	/// A patch's parameters over the material it includes
	Vmt Patched(const Vmt& included, const Vmt& patch);
}
