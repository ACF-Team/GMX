#pragma once

#include <concepts>
#include <functional>
#include <string>
#include <string_view>

namespace gmx::editor
{
	/// Text that's kept once however often a map has it, and for good. As small as a pointer. Any thread
	class SharedText
	{
	public:
		SharedText() : text_(&None()) {}
		SharedText(std::string_view text) : text_(Find(text)) {}
		SharedText(const std::string& text) : SharedText(std::string_view(text)) {}
		SharedText(const char* text) : SharedText(std::string_view(text)) {}

		operator const std::string&() const { return *text_; }
		operator std::string_view() const { return *text_; }
		const std::string& Str() const { return *text_; }
		std::size_t size() const { return text_->size(); }
		bool empty() const { return text_->empty(); }

		bool operator==(const SharedText& other) const { return text_ == other.text_; }
		template <class T>
			requires(std::convertible_to<const T&, std::string_view> && !std::same_as<T, SharedText>)
		bool operator==(const T& other) const
		{
			return *text_ == std::string_view(other);
		}

	private:
		friend struct std::hash<SharedText>;

		static const std::string& None();
		static const std::string* Find(std::string_view text);

		const std::string* text_;
	};
}

template <>
struct std::hash<gmx::editor::SharedText>
{
	std::size_t operator()(const gmx::editor::SharedText& text) const noexcept { return std::hash<const void*>()(text.text_); }
};
