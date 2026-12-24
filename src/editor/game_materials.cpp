#include "editor/game_materials.h"

#include "gmx/world/keyvalue_text.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	namespace
	{
		/// Patches of patches
		constexpr int Deepest = 8;
		/// Of a VMT. Real ones are a few hundred bytes
		constexpr std::size_t LongestVmt = std::size_t(1) << 20;

		std::string_view AsText(const std::vector<std::uint8_t>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

		std::string NameOf(std::string_view text, std::string_view end)
		{
			auto name = world::Normalized(text);
			name.erase(0, name.find_first_not_of('/'));
			const auto twice = std::ranges::unique(name, [](char a, char b) { return a == '/' && b == '/'; });
			name.erase(twice.begin(), twice.end());
			if (!name.starts_with("materials/"))
				name.insert(0, "materials/");
			if (!name.ends_with(end))
				name += end;
			return name;
		}

		std::optional<world::Vmt> Read(const GameFiles& files, const std::string& name, std::vector<std::string>& from, int depth)
		{
			from.push_back(name);
			const auto bytes = files.Read(name, LongestVmt);
			auto vmt = bytes ? world::ParseVmt(AsText(*bytes)) : std::unexpected(std::string());
			if (!vmt)
				return std::nullopt;
			if (vmt->include.empty() || depth >= Deepest)
				return std::move(*vmt);
			const auto of = Read(files, NameOf(vmt->include, ".vmt"), from, depth + 1);
			return of ? world::Patched(*of, *vmt) : std::move(*vmt);
		}

		/// Averaged over what each pixel covers
		std::vector<std::uint8_t> Shrunk(const std::vector<std::uint8_t>& from, int width, int height, int toWidth, int toHeight)
		{
			std::vector<std::uint8_t> to(static_cast<std::size_t>(toWidth) * static_cast<std::size_t>(toHeight) * 4);
			for (int y = 0; y < toHeight; ++y)
			{
				const int top = y * height / toHeight, bottom = std::max(top + 1, (y + 1) * height / toHeight);
				for (int x = 0; x < toWidth; ++x)
				{
					const int left = x * width / toWidth, right = std::max(left + 1, (x + 1) * width / toWidth);
					unsigned sum[4] = {};
					for (int v = top; v < bottom; ++v)
					{
						for (int u = left; u < right; ++u)
						{
							const auto* texel = &from[(static_cast<std::size_t>(v) * static_cast<std::size_t>(width) + static_cast<std::size_t>(u)) * 4];
							for (int k = 0; k < 4; ++k)
								sum[k] += texel[k];
						}
					}
					const auto count = static_cast<unsigned>((bottom - top) * (right - left));
					for (std::size_t k = 0; k < 4; ++k)
						to[(static_cast<std::size_t>(y) * static_cast<std::size_t>(toWidth) + static_cast<std::size_t>(x)) * 4 + k] = static_cast<std::uint8_t>(sum[k] / count);
				}
			}
			return to;
		}

		/// A piece of another material's texture, as decals on a sheet are
		struct Piece
		{
			std::string of;
			int x = 0, y = 0, width = 0, height = 0;
		};
		std::optional<Piece> PieceOf(const world::Vmt& vmt)
		{
			const auto of = vmt.Get("$material"), size = vmt.Get("$size"), pos = vmt.Get("$pos");
			const auto sizes = size ? world::NumbersIn(*size) : std::vector<double>(), places = pos ? world::NumbersIn(*pos) : std::vector<double>();
			constexpr double most = 16384.0;
			const auto right = [&](double number) { return number >= 0.0 && number <= most; };
			if (vmt.shader != "subrect" || !of || sizes.size() != 2 || places.size() != 2 || !std::ranges::all_of(sizes, right) || !std::ranges::all_of(places, right))
				return std::nullopt;
			return Piece{std::string(*of), static_cast<int>(places[0]), static_cast<int>(places[1]), static_cast<int>(sizes[0]), static_cast<int>(sizes[1])};
		}

		/// The texture with only the piece in it, if that's in it
		world::Texture Cut(const world::Texture& texture, const Piece& piece)
		{
			world::Texture out;
			if (piece.width < 1 || piece.height < 1 || piece.x + piece.width > texture.width || piece.y + piece.height > texture.height)
				return out;
			const auto from = world::Decoded(texture);
			out.width = piece.width;
			out.height = piece.height;
			auto& to = out.mips.emplace_back();
			for (int y = piece.y; y < piece.y + piece.height; ++y)
			{
				const auto start = from.begin() + (static_cast<std::ptrdiff_t>(y) * texture.width + piece.x) * 4;
				to.insert(to.end(), start, start + static_cast<std::ptrdiff_t>(piece.width) * 4);
			}
			return out;
		}

		std::pair<int, int> Within(int width, int height, int size)
		{
			const int longest = std::max(width, height);
			if (longest <= size)
				return {width, height};
			return {std::max(1, width * size / longest), std::max(1, height * size / longest)};
		}
	}

	std::string GameMaterial::Texture(std::string_view parameter) const
	{
		const auto value = vmt.Get(parameter);
		return value && !value->empty() ? NameOf(*value, ".vtf") : std::string();
	}

	std::optional<GameMaterial> ReadMaterial(const GameFiles& files, std::string_view name)
	{
		GameMaterial material;
		auto vmt = Read(files, NameOf(name, ".vmt"), material.files, 0);
		if (!vmt)
			return std::nullopt;
		material.vmt = std::move(*vmt);
		return material;
	}

	std::pair<int, int> MaterialSize(const GameFiles& files, std::string_view name)
	{
		const auto material = ReadMaterial(files, name);
		if (const auto piece = material ? PieceOf(material->vmt) : std::nullopt)
			return {piece->width, piece->height};
		for (const char* parameter : {"$basetexture", "$envmapmask", "$bumpmap", "$dudvmap", "$normalmap"})
		{
			const auto texture = material ? material->Texture(parameter) : std::string();
			if (texture.empty())
				continue;
			constexpr std::size_t header = 64;
			const auto bytes = files.Read(texture, header);
			const auto [width, height] = bytes ? world::VtfSize(*bytes) : std::array<int, 2>();
			return {width, height};
		}
		return {0, 0};
	}

	SmallTexture SmallTextureOf(const GameFiles& files, std::string_view name, int size)
	{
		SmallTexture small;
		auto material = ReadMaterial(files, name);
		const auto piece = material ? PieceOf(material->vmt) : std::nullopt;
		if (piece)
		{
			auto of = ReadMaterial(files, piece->of);
			if (of)
				of->files.insert(of->files.begin(), material->files.begin(), material->files.end());
			material = std::move(of);
		}
		if (!material)
		{
			small.files = {NameOf(name, ".vmt")};
			small.missing = true;
			return small;
		}
		small.files = material->files;
		// tools' are only to know them by
		small.clear = (material->vmt.Flag("$translucent") || material->vmt.Flag("$alphatest")) && !material->files[0].starts_with("materials/tools/");
		for (const char* parameter : {"%tooltexture", "$basetexture", "$hdrcompressedtexture", "$hdrbasetexture", "$iris", "$normalmap", "$bumpmap", "$envmapmask", "$dudvmap"})
		{
			const auto texture = material->Texture(parameter);
			if (texture.empty())
				continue;
			small.files.push_back(texture);
			const auto file = files.Find(texture);
			if (!file)
				continue;
			// the small mips are at its start
			const auto all = files.SizeOf(*file);
			for (std::size_t most = std::size_t(1) << 15;; most *= 8)
			{
				const auto bytes = files.Read(*file, most);
				auto read = bytes ? world::ParseVtf(*bytes, piece ? 0 : size) : std::unexpected(std::string());
				if (read)
				{
					small.texture = std::move(*read);
					break;
				}
				if (!bytes || most >= all)
					break;
			}
			if (small.texture.mips.empty())
				continue;
			small.texture.mips.resize(1);
			if (piece)
				small.texture = Cut(small.texture, *piece);
			if (small.texture.mips.empty())
				break;
			const int width = small.texture.width, height = small.texture.height;
			if (std::max(width, height) >= 2 * size)
			{
				const auto [toWidth, toHeight] = Within(width, height, size);
				small.texture.mips[0] = Shrunk(world::Decoded(small.texture), width, height, toWidth, toHeight);
				small.texture.format = world::TexelFormat::Bgra8;
				small.texture.width = toWidth;
				small.texture.height = toHeight;
			}
			break;
		}
		small.missing = small.texture.mips.empty() && small.files.size() > material->files.size();
		return small;
	}

	std::uint64_t StampOf(const GameFiles& files, std::span<const std::string> names)
	{
		std::uint64_t stamp = names.size();
		for (const auto& name : names)
		{
			const auto file = files.Find(name);
			stamp = (stamp ^ (file ? files.StampOf(*file) : 1)) * 0x9e3779b97f4a7c15u;
			stamp ^= stamp >> 31;
		}
		return stamp;
	}

	Picture PictureOf(const SmallTexture& small, int size)
	{
		const auto& texture = small.texture;
		Picture picture;
		picture.missing = small.missing;
		if (texture.mips.empty())
			return picture;
		picture.pixels = world::Decoded(texture);
		const auto [width, height] = Within(texture.width, texture.height, size);
		if (width != texture.width || height != texture.height)
			picture.pixels = Shrunk(picture.pixels, texture.width, texture.height, width, height);
		picture.width = width;
		picture.height = height;
		for (std::size_t i = 0; i < picture.pixels.size(); i += 4)
		{
			auto* pixel = &picture.pixels[i];
			// what isn't to see through has other things in its alpha
			if (!small.clear)
				pixel[3] = 255;
			const unsigned alpha = pixel[3];
			for (int k = 0; alpha < 255 && k < 3; ++k)
				pixel[k] = static_cast<std::uint8_t>(pixel[k] * alpha / 255);
			picture.clear = picture.clear || alpha < 255;
		}
		return picture;
	}
}
