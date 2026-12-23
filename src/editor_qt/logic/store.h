#pragma once

#include <map>
#include <string>
#include <string_view>

namespace gmx::editor
{
	/// Names and values kept between runs, a line each
	class Store
	{
	public:
		std::string Get(std::string_view name, std::string_view fallback = {}) const;
		double Number(std::string_view name, double fallback) const;
		bool Is(std::string_view name, bool fallback) const;
		void Set(std::string_view name, std::string_view value);
		void Set(std::string_view name, double value);
		void Remove(std::string_view name);

		std::string Text() const;
		static Store Parse(std::string_view text);

	private:
		std::map<std::string, std::string, std::less<>> values_;
	};
}
