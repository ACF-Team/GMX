#include "gmx/world/map_water.h"

#include "gmx/world/vtf.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>

namespace gmx::world
{
	namespace
	{
		using math::Vector3d;

		// dheader_t's lumps, 16 bytes each from byte 8: offset, length, version, and its size when it's compressed
		constexpr int Entities = 0;
		constexpr int Planes = 1;
		constexpr int TexData = 2;
		constexpr int Vertices = 3;
		constexpr int Visibility = 4;
		constexpr int TexInfo = 6;
		constexpr int Faces = 7;
		constexpr int Leaves = 10;
		constexpr int Edges = 12;
		constexpr int SurfEdges = 13;
		constexpr int Models = 14;
		constexpr int LeafFaces = 16;
		constexpr int TexDataStrings = 43;
		constexpr int TexDataStringTable = 44;
		constexpr int FacesHdr = 58;
		constexpr std::size_t HeaderSize = 8 + 64 * 16;

		constexpr std::size_t FaceSize = 56;
		constexpr std::size_t TexInfoSize = 72;
		constexpr std::size_t TexDataSize = 32;
		constexpr std::size_t ModelSize = 48;
		/// Version 0's has the leaf's ambient light in it
		constexpr std::size_t LeafSizeWithLight = 56;
		constexpr std::size_t LeafSize = 32;

		/// The most pieces kept as they are. Water cut in more goes in squares from this many units up
		constexpr std::size_t MostPieces = 128;
		constexpr double SmallestSquare = 512.0;
		constexpr double BiggestSquare = 16384.0;

		/// Only a normal map's first frame is read, the others can be a bit stronger
		constexpr double FrameSlack = 1.5;
		/// On top of the ripples, for the reflection's filtering
		constexpr double Slack = 0.01;
		constexpr double Nearest = 0.1;

		template <class T>
		T At(const std::vector<std::uint8_t>& bytes, std::size_t offset)
		{
			T value{};
			if (offset + sizeof(T) <= bytes.size())
				std::memcpy(&value, bytes.data() + offset, sizeof(T));
			return value;
		}

		Vector3d VectorAt(const std::vector<std::uint8_t>& bytes, std::size_t offset)
		{
			return {At<float>(bytes, offset), At<float>(bytes, offset + 4), At<float>(bytes, offset + 8)};
		}

		class MapFile
		{
		public:
			explicit MapFile(const MapWaterFiles& files) : files_(files) {}

			std::expected<void, std::string> Open()
			{
				auto header = files_.readMap(0, HeaderSize);
				if (!header || std::memcmp(header->data(), "VBSP", 4) != 0)
					return std::unexpected("not a map");
				header_ = std::move(*header);
				return {};
			}

			std::expected<std::vector<std::uint8_t>, std::string> Lump(int index) const
			{
				const auto at = 8 + static_cast<std::size_t>(index) * 16;
				const auto offset = At<std::uint32_t>(header_, at);
				const auto size = At<std::uint32_t>(header_, at + 4);
				if (At<std::uint32_t>(header_, at + 12) != 0)
					return std::unexpected("its lumps are compressed");
				if (size == 0)
					return std::vector<std::uint8_t>{};
				auto bytes = files_.readMap(offset, size);
				if (!bytes)
					return std::unexpected("it's cut short");
				return std::move(*bytes);
			}

			int Version(int index) const { return At<std::int32_t>(header_, 8 + static_cast<std::size_t>(index) * 16 + 8); }

		private:
			const MapWaterFiles& files_;
			std::vector<std::uint8_t> header_;
		};

		/// How far a normal map's normals lean at most, times their alpha, as the water shaders use them
		double Strength(const MapWaterFiles& files, const Vmt& material)
		{
			auto name = material.Get("$normalmap");
			auto file = name ? files.file("materials/" + Normalized(*name) + ".vtf") : std::nullopt;
			auto texture = file ? ParseVtf(*file) : std::unexpected(std::string{});
			if (!texture)
				return 1.0;
			auto pixels = Decoded(*texture);
			double most = 0.0;
			for (std::size_t i = 0; i + 3 < pixels.size(); i += 4)
			{
				const double y = pixels[i + 1] / 127.5 - 1.0;
				const double x = pixels[i + 2] / 127.5 - 1.0;
				most = std::max(most, std::hypot(x, y) * pixels[i + 3] / 255.0);
			}
			return std::min(most * FrameSlack, 1.0);
		}

		/// Its $reflectamount times that. Nullopt for a material without a reflection
		std::optional<double> Ripple(const MapWaterFiles& files, const std::string& name)
		{
			auto material = files.material("materials/" + name + ".vmt");
			if (!material || !material->Get("$reflecttexture"))
				return std::nullopt;
			const double amount = std::abs(material->Number("$reflectamount").value_or(1.0));
			return amount > 0.0 ? amount * Strength(files, *material) : 0.0;
		}

		/// Where a brush model is, when it stays there
		std::optional<Vector3d> StaysAt(const std::string& entities, int model)
		{
			const auto key = "\"model\" \"*" + std::to_string(model) + "\"";
			const auto at = entities.find(key);
			if (at == std::string::npos)
				return std::nullopt;
			const auto begin = entities.rfind('{', at);
			const auto end = entities.find('}', at);
			if (begin == std::string::npos || end == std::string::npos)
				return std::nullopt;
			const auto block = entities.substr(begin, end - begin);
			auto value = [&](const std::string& name) -> std::string {
				const auto start = block.find("\"" + name + "\" \"");
				if (start == std::string::npos)
					return {};
				const auto from = start + name.size() + 4;
				return block.substr(from, block.find('"', from) - from);
			};
			const auto kind = value("classname");
			if (kind != "func_reflective_glass" && kind != "func_brush" && kind != "func_wall" && kind != "func_illusionary")
				return std::nullopt;
			if (!value("parentname").empty())
				return std::nullopt;
			auto numbers = [&](const std::string& name) {
				Vector3d read;
				std::istringstream(value(name)) >> read.x >> read.y >> read.z;
				return read;
			};
			const auto angles = numbers("angles");
			if (angles.x != 0.0 || angles.y != 0.0 || angles.z != 0.0)
				return std::nullopt;
			return numbers("origin");
		}

		/// Level pieces near each other as one square around them
		std::vector<WaterPiece> InSquares(std::vector<WaterPiece> pieces, double size)
		{
			struct Square
			{
				Vector3d min;
				Vector3d max;
				std::set<int> clusters;
			};
			std::map<std::tuple<double, double, int, int>, Square> squares;
			std::vector<WaterPiece> out;
			for (auto& piece : pieces)
			{
				auto low = piece.points.front();
				auto high = low;
				for (const auto& point : piece.points)
				{
					low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
					high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
				}
				if (low.z != high.z || piece.clusters.empty())
				{
					out.push_back(std::move(piece));
					continue;
				}
				const auto key = std::tuple(low.z, piece.ripple, static_cast<int>(std::floor((low.x + high.x) * 0.5 / size)),
					static_cast<int>(std::floor((low.y + high.y) * 0.5 / size)));
				auto [at, fresh] = squares.try_emplace(key, Square{low, high, {}});
				auto& square = at->second;
				square.min = {std::min(square.min.x, low.x), std::min(square.min.y, low.y), low.z};
				square.max = {std::max(square.max.x, high.x), std::max(square.max.y, high.y), low.z};
				square.clusters.insert(piece.clusters.begin(), piece.clusters.end());
			}
			for (const auto& [key, square] : squares)
			{
				const auto& [min, max, clusters] = square;
				out.push_back({{min, {max.x, min.y, min.z}, max, {min.x, max.y, min.z}}, std::get<1>(key), {clusters.begin(), clusters.end()}});
			}
			return out;
		}
	}

	std::vector<std::uint8_t> MapWater::SeenFrom(int leaf) const
	{
		const int cluster = leaf >= 0 && leaf < static_cast<int>(leafClusters.size()) ? leafClusters[leaf] : -1;
		if (cluster < 0 || cluster >= clusters)
			return {};
		std::size_t at = At<std::uint32_t>(vis, 4 + static_cast<std::size_t>(cluster) * 8);
		std::vector<std::uint8_t> seen;
		const auto size = static_cast<std::size_t>(clusters + 7) / 8;
		seen.reserve(size);
		while (seen.size() < size && at < vis.size())
		{
			// zeros are written as a zero and how many
			if (vis[at])
				seen.push_back(vis[at++]);
			else
			{
				const std::size_t zeros = at + 1 < vis.size() ? vis[at + 1] : 0;
				if (zeros == 0)
					return {};
				seen.resize(std::min(seen.size() + zeros, size));
				at += 2;
			}
		}
		return seen.size() == size ? seen : std::vector<std::uint8_t>{};
	}

	std::expected<MapWater, std::string> ReadMapWater(const MapWaterFiles& files)
	{
		MapFile map(files);
		if (auto open = map.Open(); !open)
			return std::unexpected(open.error());
		std::string error;
		auto lump = [&](int index) {
			auto bytes = map.Lump(index);
			if (bytes)
				return std::move(*bytes);
			error = bytes.error();
			return std::vector<std::uint8_t>{};
		};

		MapWater water;
		const auto models = lump(Models);
		if (!error.empty())
			return std::unexpected(error);
		water.min = VectorAt(models, 0);
		water.max = VectorAt(models, 12);

		// most maps have none, and need no more than this
		const auto texData = lump(TexData);
		const auto strings = lump(TexDataStrings);
		const auto table = lump(TexDataStringTable);
		if (!error.empty())
			return std::unexpected(error);
		std::unordered_map<int, double> ripples;
		for (std::size_t i = 0; (i + 1) * TexDataSize <= texData.size(); ++i)
		{
			const auto name = At<std::int32_t>(table, static_cast<std::size_t>(At<std::int32_t>(texData, i * TexDataSize + 12)) * 4);
			if (name < 0 || static_cast<std::size_t>(name) >= strings.size())
				continue;
			const auto* begin = reinterpret_cast<const char*>(strings.data()) + name;
			if (auto ripple = Ripple(files, Normalized(std::string(begin, strnlen(begin, strings.size() - name)))))
				ripples.emplace(static_cast<int>(i), *ripple);
		}
		if (ripples.empty())
			return water;

		const auto texInfo = lump(TexInfo);
		auto faces = lump(Faces);
		if (faces.empty())
			faces = lump(FacesHdr);
		const auto vertices = lump(Vertices);
		const auto edges = lump(Edges);
		const auto surfEdges = lump(SurfEdges);
		const auto leaves = lump(Leaves);
		const auto leafFaces = lump(LeafFaces);
		const auto entityBytes = lump(Entities);
		water.vis = lump(Visibility);
		if (!error.empty())
			return std::unexpected(error);
		const std::string entities(entityBytes.begin(), entityBytes.end());
		water.clusters = At<std::int32_t>(water.vis, 0);

		std::unordered_map<int, std::vector<int>> faceClusters;
		const auto leafSize = map.Version(Leaves) == 0 ? LeafSizeWithLight : LeafSize;
		for (std::size_t i = 0; (i + 1) * leafSize <= leaves.size(); ++i)
		{
			const int cluster = At<std::int16_t>(leaves, i * leafSize + 4);
			water.leafClusters.push_back(cluster);
			const auto first = At<std::uint16_t>(leaves, i * leafSize + 20);
			const auto count = At<std::uint16_t>(leaves, i * leafSize + 22);
			for (int k = 0; k < count; ++k)
			{
				const int face = At<std::uint16_t>(leafFaces, (static_cast<std::size_t>(first) + k) * 2);
				const int info = At<std::int16_t>(faces, face * FaceSize + 10);
				if (info >= 0 && ripples.contains(At<std::int32_t>(texInfo, info * TexInfoSize + 68)))
					faceClusters[face].push_back(cluster);
			}
		}

		for (std::size_t m = 0; (m + 1) * ModelSize <= models.size(); ++m)
		{
			const int first = At<std::int32_t>(models, m * ModelSize + 40);
			const int count = At<std::int32_t>(models, m * ModelSize + 44);
			std::optional<Vector3d> origin;
			for (int face = first; face < first + count; ++face)
			{
				const auto at = static_cast<std::size_t>(face) * FaceSize;
				const int info = At<std::int16_t>(faces, at + 10);
				if (info < 0 || at + FaceSize > faces.size())
					continue;
				const auto ripple = ripples.find(At<std::int32_t>(texInfo, info * TexInfoSize + 68));
				if (ripple == ripples.end())
					continue;
				if (!origin)
					origin = m == 0 ? Vector3d{} : StaysAt(entities, static_cast<int>(m));
				// a displacement isn't where its face is
				if (!origin || At<std::int16_t>(faces, at + 12) >= 0)
				{
					water.moves = true;
					break;
				}
				WaterPiece piece;
				piece.ripple = ripple->second;
				const int firstEdge = At<std::int32_t>(faces, at + 4);
				const int edgeCount = At<std::int16_t>(faces, at + 8);
				for (int e = 0; e < edgeCount; ++e)
				{
					const int edge = At<std::int32_t>(surfEdges, (static_cast<std::size_t>(firstEdge) + e) * 4);
					const auto vertex = At<std::uint16_t>(edges, static_cast<std::size_t>(std::abs(edge)) * 4 + (edge < 0 ? 2 : 0));
					piece.points.push_back(VectorAt(vertices, vertex * std::size_t{12}) + *origin);
				}
				if (piece.points.size() < 3)
					continue;
				if (auto in = faceClusters.find(face); m == 0 && in != faceClusters.end())
				{
					piece.clusters = in->second;
					std::ranges::sort(piece.clusters);
					piece.clusters.erase(std::ranges::unique(piece.clusters).begin(), piece.clusters.end());
				}
				water.pieces.push_back(std::move(piece));
			}
		}
		for (double size = SmallestSquare; water.pieces.size() > MostPieces && size <= BiggestSquare; size *= 2.0)
			water.pieces = InSquares(std::move(water.pieces), size);
		return water;
	}

	std::optional<ViewAxes> AxesOf(const math::Frustum& frustum)
	{
		auto normal = [&](int plane) { return Vector3d(frustum[plane].normal); };
		auto unit = [](const Vector3d& v) { return v * (1.0 / std::max(std::sqrt(math::Dot(v, v)), 1e-9)); };
		ViewAxes axes;
		axes.forward = unit(normal(4));
		auto across = [&](const Vector3d& v) { return unit(v - axes.forward * math::Dot(v, axes.forward)); };
		axes.right = across(normal(1) - normal(0));
		axes.up = across(normal(3) - normal(2));
		auto side = [&](int plane, const Vector3d& axis) {
			const double along = math::Dot(normal(plane), axis);
			return std::abs(along) > 1e-6 ? -math::Dot(normal(plane), axes.forward) / along : 0.0;
		};
		axes.whole = {side(1, axes.right), side(0, axes.right), side(3, axes.up), side(2, axes.up)};
		if (!(axes.whole.right - axes.whole.left > 1e-4) || !(axes.whole.top - axes.whole.bottom > 1e-4))
			return std::nullopt;
		return axes;
	}

	std::optional<ViewPart> ReflectionShown(const MapWater& water, const ViewAxes& axes, const Vector3d& eye, const std::vector<std::uint8_t>& seen)
	{
		const auto& whole = axes.whole;
		const double width = whole.right - whole.left;
		const double height = whole.top - whole.bottom;
		std::optional<ViewPart> part;
		// right, up and forward of the eye
		std::vector<Vector3d> points;
		std::vector<Vector3d> kept;
		for (const auto& piece : water.pieces)
		{
			auto isSeen = [&](int cluster) { return cluster >= 0 && (seen[cluster / 8] >> (cluster % 8) & 1) != 0; };
			if (!seen.empty() && !piece.clusters.empty() && std::ranges::none_of(piece.clusters, isSeen))
				continue;
			points.clear();
			for (const auto& point : piece.points)
			{
				// what's at a place of the screen shows the reflection's place opposite, where the mirrored eye sees it
				auto way = point - eye;
				way.z = -way.z;
				points.push_back({math::Dot(way, axes.right), math::Dot(way, axes.up), math::Dot(way, axes.forward)});
			}
			auto cut = [&](const Vector3d& plane, double distance) {
				kept.clear();
				for (std::size_t i = 0; i < points.size(); ++i)
				{
					const auto& a = points[i];
					const auto& b = points[(i + 1) % points.size()];
					const double da = math::Dot(a, plane) - distance;
					const double db = math::Dot(b, plane) - distance;
					if (da >= 0.0)
						kept.push_back(a);
					if ((da >= 0.0) != (db >= 0.0))
						kept.push_back(a + (b - a) * (da / (da - db)));
				}
				points.swap(kept);
			};
			cut({0.0, 0.0, 1.0}, Nearest);
			cut({1.0, 0.0, -whole.left}, 0.0);
			cut({-1.0, 0.0, whole.right}, 0.0);
			cut({0.0, 1.0, -whole.bottom}, 0.0);
			cut({0.0, -1.0, whole.top}, 0.0);
			if (points.empty())
				continue;
			const double sideways = (piece.ripple + Slack) * width;
			const double upwards = (piece.ripple + Slack) * height;
			for (const auto& point : points)
			{
				const double x = point.x / point.z;
				const double y = point.y / point.z;
				if (!part)
					part = ViewPart{x, x, y, y};
				part->left = std::min(part->left, x - sideways);
				part->right = std::max(part->right, x + sideways);
				part->bottom = std::min(part->bottom, y - upwards);
				part->top = std::max(part->top, y + upwards);
			}
		}
		if (part)
		{
			part->left = std::max(part->left, whole.left);
			part->right = std::min(part->right, whole.right);
			part->bottom = std::max(part->bottom, whole.bottom);
			part->top = std::min(part->top, whole.top);
		}
		return part;
	}

	math::Frustum FrustumOf(const math::Frustum& whole, const ViewAxes& axes, const ViewPart& part, const Vector3d& eye)
	{
		auto frustum = whole;
		auto side = [&](int plane, const Vector3d& axis, double tangent, double inwards) {
			auto normal = (axis - axes.forward * tangent) * inwards;
			normal = normal * (1.0 / std::sqrt(math::Dot(normal, normal)));
			frustum[plane].normal = {static_cast<float>(normal.x), static_cast<float>(normal.y), static_cast<float>(normal.z)};
			frustum[plane].distance = static_cast<float>(math::Dot(normal, eye));
		};
		side(0, axes.right, part.right, -1.0);
		side(1, axes.right, part.left, 1.0);
		side(2, axes.up, part.top, -1.0);
		side(3, axes.up, part.bottom, 1.0);
		return frustum;
	}
}
