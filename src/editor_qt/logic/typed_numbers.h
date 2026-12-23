#pragma once

#include "editor_qt/logic/keys.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>

namespace gmx::editor
{
	/// Numbers typed while an operation runs, as in Blender: digits and a point, - turns the sign round, Tab goes to the
	/// next one, Backspace takes back
	class TypedNumbers
	{
	public:
		explicit TypedNumbers(std::size_t count) : count_(count) {}

		/// False for a key that isn't for them
		bool Take(const Key& key);
		bool Any() const;
		/// None for one that wasn't typed
		std::optional<double> operator[](std::size_t i) const;
		/// With a | where typing goes on. Empty for one that wasn't typed
		std::string Text(std::size_t i) const;
		void SetCount(std::size_t count);
		void Clear() { *this = TypedNumbers(count_); }

	private:
		struct One
		{
			std::string text;
			bool negative = false;
		};
		std::array<One, 4> numbers_;
		std::size_t count_ = 1;
		std::size_t at_ = 0;
	};
}
