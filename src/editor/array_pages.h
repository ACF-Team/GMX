#pragma once

#include "hammer/hammermesh.h"

#include <cstddef>
#include <vector>

namespace gmx::editor
{
	/// An array's pages, for getting at its values faster. Of no use once the array was written to
	template <class T>
	class ArrayPages
	{
	public:
		static constexpr std::size_t Bits = hammermesh::Array<T>::PageBits;
		static constexpr std::size_t Mask = hammermesh::Array<T>::PageSize - 1;

		ArrayPages() = default;
		explicit ArrayPages(const hammermesh::Array<T>& array)
		{
			std::size_t count;
			pages_.reserve(array.PageCount());
			for (std::size_t p = 0; p < array.PageCount(); ++p)
				pages_.push_back(array.Page(p, count));
		}

		const T& operator[](std::size_t i) const { return pages_[i >> Bits][i & Mask]; }
		const T* Page(std::size_t page) const { return pages_[page]; }
		void SetPage(std::size_t page, const T* values) { pages_[page] = values; }
		std::size_t Count() const { return pages_.size(); }
		bool Empty() const { return pages_.empty(); }

	private:
		std::vector<const T*> pages_;
	};
}
