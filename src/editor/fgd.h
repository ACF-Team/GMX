#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Entity classes from FGD files, read as Hammer reads them. What Hammer drops a class for is let through where it can be

namespace gmx::editor
{
	enum class FgdType : std::uint8_t
	{
		String,
		Integer,
		Float,
		Choices,
		Flags,
		/// "255 255 255", some with a brightness after it
		Color255,
		/// From 0 to 1
		Color1,
		Vector,
		Angle,
		/// A pitch that's up when it's positive
		AngleNegativePitch,
		Origin,
		Axis,
		/// A point of a line from the entity
		VecLine,
		Side,
		SideList,
		TargetSource,
		TargetDestination,
		TargetNameOrClass,
		NpcClass,
		FilterClass,
		PointEntityClass,
		NodeDest,
		Sound,
		Studio,
		Sprite,
		Decal,
		Material,
		Scene,
		Script,
		ScriptList,
		ParticleSystem,
		InstanceFile,
		InstanceVariable,
		InstanceParm,
	};
	/// As FGDs have it. An unknown one is a string
	std::string_view TextOf(FgdType type);

	struct FgdItem
	{
		std::string value;
		std::string text;
		/// Of a flag
		bool on = false;
	};

	struct FgdKey
	{
		std::string name;
		FgdType type = FgdType::String;
		/// Its name when it has none
		std::string text;
		std::string fallback;
		std::string description;
		bool report = false;
		bool readOnly = false;
		/// Of choices and flags
		std::vector<FgdItem> items;
	};

	/// An input or output
	struct FgdPort
	{
		std::string name;
		/// Of its parameter: void, integer, float, bool, string, vector, target_destination, color255 or script
		std::string type;
		std::string description;
	};

	/// iconsprite("editor/obsolete.vmt"), studio(), line(255 255 255, targetname, target)
	struct FgdHelper
	{
		std::string name;
		std::vector<std::string> parameters;
	};

	struct FgdClass
	{
		enum class Kind : std::uint8_t
		{
			/// Only for others to be based on
			Base,
			Point,
			Solid,
			Npc,
			Filter,
			Move,
			KeyFrame,
		};

		std::string name;
		Kind kind = Kind::Point;
		std::string description;
		std::vector<std::string> bases;
		/// Its corners from the origin
		std::optional<std::array<std::array<double, 3>, 2>> size;
		std::optional<std::array<std::uint8_t, 3>> color;
		bool halfGridSnap = false;
		/// Only its own
		std::vector<FgdHelper> helpers;

		// with those of its bases

		std::vector<FgdKey> keys;
		std::vector<FgdPort> inputs;
		std::vector<FgdPort> outputs;

		const FgdHelper* Helper(std::string_view helper) const;
	};

	class Fgd
	{
	public:
		/// A file another one includes, by its name there. None when it isn't found
		using Include = std::function<std::optional<std::string>(std::string_view name)>;

		/// Adds a file's classes, over those of the same name. file is only for the log
		void Read(std::string_view file, std::string_view text, const Include& include = nullptr);

		/// In the order they came
		const std::vector<FgdClass>& Classes() const { return classes_; }
		const FgdClass* Find(std::string_view name) const;
		/// What was wrong, a line each: "base.fgd 12: what"
		const std::vector<std::string>& Log() const { return log_; }

	private:
		class Reader;

		std::vector<FgdClass> classes_;
		std::unordered_map<std::string, std::size_t> byName_;
		std::vector<std::string> log_;
		/// By the last Read, each file once
		std::set<std::string> read_;
		std::size_t bytes_ = 0;
	};
}
