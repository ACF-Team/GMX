#include "editor_qt/logic/camera.h"

#include "editor_qt/logic/numbers.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <numbers>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr double ToRadians = std::numbers::pi / 180.0;
		constexpr double MinDistance = 1.0;
		constexpr double MaxDistance = 1.0e8;

		struct SideAngles
		{
			Viewpoint side;
			const char* name;
			double pitch;
			double yaw;
		};
		constexpr std::array Sides{
			SideAngles{Viewpoint::Front, "Front", 0.0, 90.0},
			SideAngles{Viewpoint::Back, "Back", 0.0, -90.0},
			SideAngles{Viewpoint::Right, "Right", 0.0, 180.0},
			SideAngles{Viewpoint::Left, "Left", 0.0, 0.0},
			SideAngles{Viewpoint::Top, "Top", 90.0, 90.0},
			SideAngles{Viewpoint::Bottom, "Bottom", -90.0, 90.0},
		};

		double Wrapped(double degrees)
		{
			degrees = std::remainder(degrees, 360.0);
			return degrees == -180.0 ? 180.0 : degrees;
		}

		// quarter turns come out whole
		double Sin(double degrees)
		{
			degrees = Wrapped(degrees);
			if (degrees == 0.0 || degrees == 180.0)
				return 0.0;
			return degrees == 90.0 ? 1.0 : degrees == -90.0 ? -1.0 : std::sin(degrees * ToRadians);
		}

		double Cos(double degrees)
		{
			return Sin(degrees + 90.0);
		}
	}

	Vector3d Camera::Forward() const
	{
		return {Cos(pitch) * Cos(yaw), Cos(pitch) * Sin(yaw), -Sin(pitch)};
	}

	Vector3d Camera::Right() const
	{
		return {Sin(yaw), -Cos(yaw), 0.0};
	}

	Vector3d Camera::Up() const
	{
		return {Sin(pitch) * Cos(yaw), Sin(pitch) * Sin(yaw), Cos(pitch)};
	}

	double Camera::UnitsPerPixel(int height) const
	{
		return 2.0 * distance * std::tan(fov * 0.5 * ToRadians) / std::max(height, 1);
	}

	Camera::Seen Camera::See(const Vector3d& point, int height) const
	{
		const auto from = point - Position();
		const double depth = Dot(from, Forward());
		const double units = UnitsPerPixel(height) * (orthographic ? 1.0 : depth / distance);
		return {Dot(from, Right()) / units, -Dot(from, Up()) / units, depth};
	}

	Ray Camera::RayAt(double x, double y, int height) const
	{
		const double units = UnitsPerPixel(height);
		const auto across = Right() * (x * units) - Up() * (y * units);
		if (orthographic)
			return {cut ? target + across + Forward() * *cut : Position() + across - Forward() * MaxDistance, Forward()};
		auto along = Forward() * distance + across;
		return {Position(), along / Length(along)};
	}

	Region Camera::Sees(int width, int height) const
	{
		const double x = width * 0.5, y = height * 0.5;
		return Region(std::array{RayAt(-x, -y, height), RayAt(x, -y, height), RayAt(x, y, height), RayAt(-x, y, height)});
	}

	void Camera::Turn(double x, double y)
	{
		constexpr double degreesPerPixel = 0.4;
		yaw = Wrapped(yaw - x * degreesPerPixel);
		pitch = std::clamp(pitch + y * degreesPerPixel, -90.0, 90.0);
	}

	namespace
	{
		/// Not past where a map can go
		Vector3d Inside(Vector3d at)
		{
			constexpr double farthest = 16777216.0;
			for (std::size_t axis = 0; axis < 3; ++axis)
				at[axis] = std::clamp(at[axis], -farthest, farthest);
			return at;
		}
	}

	void Camera::Pan(double x, double y, int height)
	{
		const double units = UnitsPerPixel(height);
		target = Inside(target + Up() * (y * units) - Right() * (x * units));
	}

	void Camera::Zoom(double factor, double x, double y, int height)
	{
		const double units = UnitsPerPixel(height);
		const double least = orthographic ? MinDistance : std::clamp(distance, MinDistance, Nearest);
		const double to = std::clamp(distance * factor, least, MaxDistance);
		factor = to / distance;
		target = Inside(target + (Right() * (x * units) - Up() * (y * units)) * (1.0 - factor));
		distance = to;
	}

	void Camera::Reach(double depth)
	{
		if (!orthographic)
			depth = std::clamp(depth, MinDistance, MaxDistance);
		const double by = depth - distance;
		target += Forward() * by;
		if (!orthographic)
			distance = depth;
		else if (cut)
			*cut -= by;
	}

	void Camera::MoveThrough(int steps, double grid, double low, double high, int height)
	{
		if (!orthographic || grid <= 0.0 || !(high > low))
			return;
		const double all = high - low;
		const double want = std::clamp(UnitsPerPixel(height) * height / 16.0, all / 64.0, all / 16.0);
		double step = grid;
		while (step < want)
			step *= 2.0;
		while (step > all / 4.0)
			step /= 2.0;
		// along the view's axis from the middle, whole steps for a view from a side
		const double at = Dot(target, Forward());
		const double start = std::floor(low / step) * step, last = std::ceil(high / step) * step - step;
		const double now = cut ? std::clamp(std::round((at + *cut) / step) * step, start, last) : start;
		const double next = std::min(now + steps * step, last);
		if (next <= start)
			cut.reset();
		else
			cut = next - at;
	}

	void Camera::Frame(const Box& box, int width, int height)
	{
		if (box.Empty())
			return;
		const double radius = std::max(Length(box.Size()) * 0.5, 16.0);
		const double narrow = width < height ? double(std::max(width, 1)) / height : 1.0;
		const double half = std::atan(std::tan(fov * 0.5 * ToRadians) * narrow);
		target = box.Centre();
		distance = std::clamp(radius / (orthographic ? std::tan(half) : std::sin(half)), MinDistance, MaxDistance);
		cut.reset();
	}

	void Camera::LookFrom(Viewpoint side)
	{
		for (const auto& angles : Sides)
		{
			if (angles.side != side)
				continue;
			if (pitch != angles.pitch || yaw != angles.yaw)
				cut.reset();
			pitch = angles.pitch;
			yaw = angles.yaw;
			orthographic = true;
		}
	}

	std::optional<Viewpoint> Camera::LooksFrom() const
	{
		for (const auto& angles : Sides)
		{
			if (pitch == angles.pitch && yaw == angles.yaw)
				return angles.side;
		}
		return std::nullopt;
	}

	std::string Camera::Name() const
	{
		std::string name = "User";
		if (auto side = LooksFrom())
			name = std::ranges::find(Sides, *side, &SideAngles::side)->name;
		return name + (orthographic ? " Orthographic" : " Perspective");
	}

	std::string Camera::CutName() const
	{
		if (!orthographic || !cut)
			return {};
		const auto forward = Forward();
		const auto at = target + forward * *cut;
		for (std::size_t i = 0; i < 3; ++i)
		{
			if (std::abs(forward[i]) == 1.0)
				return std::string(1, "XYZ"[i]) + " " + NumberText(at[i]);
		}
		return "Clip Start " + NumberText(*cut, 1);
	}

	std::string Camera::Text() const
	{
		std::string text;
		for (double value : {target.x, target.y, target.z, distance, pitch, yaw, orthographic ? 1.0 : 0.0, fov})
		{
			char number[64];
			text.append(number, std::to_chars(number, number + sizeof(number), value).ptr);
			text += ' ';
		}
		text.pop_back();
		if (cut)
		{
			char number[64];
			text += ' ';
			text.append(number, std::to_chars(number, number + sizeof(number), *cut).ptr);
		}
		return text;
	}

	std::optional<Camera> Camera::Parse(std::string_view text)
	{
		double values[9]{};
		std::size_t count = 0;
		while (!text.empty())
		{
			auto word = text.substr(0, text.find(' '));
			auto value = ParseNumber(word);
			if (!value || count == std::size(values))
				return std::nullopt;
			values[count++] = *value;
			text.remove_prefix(std::min(text.size(), word.size() + 1));
		}
		if (count < 8 || values[3] < MinDistance || values[3] > MaxDistance || std::abs(values[4]) > 90.0 || values[7] < 1.0 || values[7] > 170.0)
			return std::nullopt;
		Camera camera{{values[0], values[1], values[2]}, values[3], values[4], Wrapped(values[5]), values[6] != 0.0, values[7], {}};
		if (count == 9)
			camera.cut = values[8];
		return camera;
	}

	std::string TextOf(const std::vector<Camera>& cameras)
	{
		std::string text;
		for (const auto& camera : cameras)
			text += camera.Text() + '\n';
		return text;
	}

	std::vector<Camera> ParseCameras(std::string_view text)
	{
		std::vector<Camera> cameras;
		while (!text.empty())
		{
			const auto line = text.substr(0, text.find('\n'));
			text.remove_prefix(std::min(text.size(), line.size() + 1));
			if (auto camera = Camera::Parse(line))
				cameras.push_back(*camera);
		}
		return cameras;
	}

	Camera Between(const Camera& from, const Camera& to, double part)
	{
		if (part >= 1.0)
			return to;
		// a turn stays around what it's around
		auto start = from;
		if (const double depth = Dot(to.target - from.Position(), from.Forward()); depth > Camera::Nearest)
			start.Reach(depth);
		auto camera = to;
		camera.target = start.target + (to.target - start.target) * part;
		camera.distance = start.distance * std::pow(to.distance / start.distance, part);
		camera.pitch = from.pitch + (to.pitch - from.pitch) * part;
		camera.yaw = Wrapped(from.yaw + Wrapped(to.yaw - from.yaw) * part);
		return camera;
	}
}
