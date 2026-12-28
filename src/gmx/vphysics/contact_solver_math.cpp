#include "gmx/vphysics/contact_solver_math.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <immintrin.h>

namespace gmx::vphysics::contact_solver
{
	namespace
	{
		/// Below this the zeros cost less than leaving them out
		constexpr int SmallestSparse = 16;
		/// The most of the matrix that can be filled, one in this many
		constexpr int SparseShare = 4;

		/// Four rows' columns [column, column + 4), turned so each vector is a column
		struct Turned
		{
			__m256d columns[4];
		};

		inline Turned Turn(const double* const* rows, int column)
		{
			__m256d a = _mm256_loadu_pd(rows[0] + column);
			__m256d b = _mm256_loadu_pd(rows[1] + column);
			__m256d c = _mm256_loadu_pd(rows[2] + column);
			__m256d d = _mm256_loadu_pd(rows[3] + column);
			__m256d abLow = _mm256_unpacklo_pd(a, b), abHigh = _mm256_unpackhi_pd(a, b);
			__m256d cdLow = _mm256_unpacklo_pd(c, d), cdHigh = _mm256_unpackhi_pd(c, d);
			return {{_mm256_permute2f128_pd(abLow, cdLow, 0x20), _mm256_permute2f128_pd(abHigh, cdHigh, 0x20),
				_mm256_permute2f128_pd(abLow, cdLow, 0x31), _mm256_permute2f128_pd(abHigh, cdHigh, 0x31)}};
		}

		inline __m256d OneColumn(const double* const* rows, int column)
		{
			return _mm256_set_pd(rows[3][column], rows[2][column], rows[1][column], rows[0][column]);
		}

		inline __m256d Add(__m256d sum, __m256d column, const double* x)
		{
			return _mm256_add_pd(sum, _mm256_mul_pd(column, _mm256_broadcast_sd(x)));
		}

		/// Groups * 4 rows times x over [begin, end), from the last column to the first
		template <int Groups>
		inline void DotFromLast(const double* const* rows, const double* x, int begin, int end, double* out)
		{
			__m256d sums[Groups];
			for (auto& sum : sums)
				sum = _mm256_setzero_pd();
			int column = end;
			for (; column - 4 >= begin; column -= 4)
			{
				for (int g = 0; g < Groups; ++g)
				{
					Turned turned = Turn(rows + g * 4, column - 4);
					for (int k = 3; k >= 0; --k)
						sums[g] = Add(sums[g], turned.columns[k], x + column - 4 + k);
				}
			}
			for (--column; column >= begin; --column)
			{
				for (int g = 0; g < Groups; ++g)
					sums[g] = Add(sums[g], OneColumn(rows + g * 4, column), x + column);
			}
			for (int g = 0; g < Groups; ++g)
				_mm256_storeu_pd(out + g * 4, sums[g]);
		}

		inline double DotFromLast(const double* row, const double* x, int begin, int end)
		{
			double sum = 0.0;
			for (int column = end - 1; column >= begin; --column)
				sum += row[column] * x[column];
			return sum;
		}
	}

	void AddMultipleRow(double* target, const double* row, double factor, int count)
	{
		__m256d factors = _mm256_set1_pd(factor);
		int i = 0;
		for (; i + 8 <= count; i += 8)
		{
			__m256d a = _mm256_add_pd(_mm256_mul_pd(factors, _mm256_loadu_pd(row + i)), _mm256_loadu_pd(target + i));
			__m256d b = _mm256_add_pd(_mm256_mul_pd(factors, _mm256_loadu_pd(row + i + 4)), _mm256_loadu_pd(target + i + 4));
			_mm256_storeu_pd(target + i, a);
			_mm256_storeu_pd(target + i + 4, b);
		}
		for (; i < count; ++i)
			target[i] = factor * row[i] + target[i];
	}

	void MultiplyFromLast(const double* matrix, std::ptrdiff_t stride, int rows, int columns, const double* x, double* out)
	{
		int row = 0;
		const double* at[8];
		for (; row + 8 <= rows; row += 8)
		{
			for (int k = 0; k < 8; ++k)
				at[k] = matrix + (row + k) * stride;
			DotFromLast<2>(at, x, 0, columns, out + row);
		}
		for (; row + 4 <= rows; row += 4)
		{
			for (int k = 0; k < 4; ++k)
				at[k] = matrix + (row + k) * stride;
			DotFromLast<1>(at, x, 0, columns, out + row);
		}
		for (; row < rows; ++row)
			out[row] = DotFromLast(matrix + row * stride, x, 0, columns);
	}

	void SolveUpper(const double* matrix, std::ptrdiff_t stride, int size, double* x, double* out)
	{
		int row = size - 1;
		for (; row >= 3; row -= 4)
		{
			// what the four rows share, then the corner between them
			const double* at[4] = {matrix + row * stride, matrix + (row - 1) * stride, matrix + (row - 2) * stride, matrix + (row - 3) * stride};
			double sums[4];
			DotFromLast<1>(at, x, row + 1, size, sums);
			for (int k = 0; k < 4; ++k)
			{
				double sum = sums[k];
				for (int column = row; column > row - k; --column)
					sum += at[k][column] * x[column];
				x[row - k] = x[row - k] - sum;
				out[row - k] = x[row - k];
			}
		}
		for (; row >= 0; --row)
		{
			x[row] = x[row] - DotFromLast(matrix + row * stride, x, row + 1, size);
			out[row] = x[row];
		}
	}

	void MultiplyInLanes(const double* matrix, std::ptrdiff_t stride, int size, const double* x, double* out)
	{
		int inLanes = size & ~3;
		for (int row = 0; row < size; ++row)
		{
			const double* at = matrix + row * stride;
			__m256d lanes = _mm256_setzero_pd();
			for (int column = 0; column < inLanes; column += 4)
				lanes = _mm256_add_pd(lanes, _mm256_mul_pd(_mm256_loadu_pd(x + column), _mm256_loadu_pd(at + column)));
			__m128d pair = _mm_add_pd(_mm256_castpd256_pd128(lanes), _mm256_extractf128_pd(lanes, 1));
			double sum = _mm_cvtsd_f64(_mm_add_sd(pair, _mm_unpackhi_pd(pair, pair)));
			for (int column = inLanes; column < size; ++column)
				sum += x[column] * at[column];
			out[row] = sum;
		}
	}

	void MultiplyPicked(const double* matrix, std::ptrdiff_t stride, const int* rows, int rowCount, const int* columns, int columnCount,
		const double* x, double* out)
	{
		int i = 0;
		for (; i + 8 <= rowCount; i += 8)
		{
			const double* at[8];
			for (int k = 0; k < 8; ++k)
				at[k] = matrix + rows[i + k] * stride;
			__m256d first = _mm256_setzero_pd(), second = _mm256_setzero_pd();
			for (int j = 0; j < columnCount; ++j)
			{
				int column = columns[j];
				first = Add(first, OneColumn(at, column), x + column);
				second = Add(second, OneColumn(at + 4, column), x + column);
			}
			double sums[8];
			_mm256_storeu_pd(sums, first);
			_mm256_storeu_pd(sums + 4, second);
			for (int k = 0; k < 8; ++k)
				out[rows[i + k]] = sums[k];
		}
		for (; i < rowCount; ++i)
		{
			const double* at = matrix + rows[i] * stride;
			double sum = 0.0;
			for (int j = 0; j < columnCount; ++j)
				sum += x[columns[j]] * at[columns[j]];
			out[rows[i]] = sum;
		}
	}

	bool SparseMatrix::Build(const double* matrix, std::ptrdiff_t stride, int size)
	{
		Clear();
		if (size < SmallestSparse)
			return false;
		const auto most = static_cast<std::size_t>(size) * static_cast<std::size_t>(size) / SparseShare;
		found_.clear();
		starts_.assign(static_cast<std::size_t>(size) + 1, 0);
		for (int row = 0; row < size; ++row)
		{
			const double* at = matrix + row * stride;
			auto keep = [&](int column) {
				found_.push_back({at[column], row, column});
				++starts_[static_cast<std::size_t>(column) + 1];
			};
			int column = 0;
			for (; column + 4 <= size; column += 4)
			{
				auto filled = static_cast<unsigned>(_mm256_movemask_pd(_mm256_cmp_pd(_mm256_loadu_pd(at + column), _mm256_setzero_pd(), _CMP_NEQ_UQ)));
				for (; filled; filled &= filled - 1)
					keep(column + std::countr_zero(filled));
			}
			for (; column < size; ++column)
			{
				if (at[column] != 0.0)
					keep(column);
			}
			if (found_.size() > most)
				return false;
		}
		for (int column = 0; column < size; ++column)
			starts_[static_cast<std::size_t>(column) + 1] += starts_[static_cast<std::size_t>(column)];
		entries_.resize(found_.size());
		auto next = starts_;
		for (const auto& entry : found_)
		{
			if (!std::isfinite(entry.value))
				return false;
			entries_[static_cast<std::size_t>(next[static_cast<std::size_t>(entry.column)]++)] = {entry.value, entry.row};
		}
		matrix_ = matrix;
		stride_ = stride;
		size_ = size;
		return true;
	}

	bool SparseMatrix::MultiplyFromLast(const double* x, double* out) const
	{
		std::fill_n(out, size_, 0.0);
		for (int column = size_ - 1; column >= 0; --column)
		{
			double factor = x[column];
			if (factor == 0.0)
				continue;
			if (!std::isfinite(factor))
				return false;
			for (int i = starts_[static_cast<std::size_t>(column)]; i < starts_[static_cast<std::size_t>(column) + 1]; ++i)
				out[entries_[static_cast<std::size_t>(i)].row] += entries_[static_cast<std::size_t>(i)].value * factor;
		}
		return true;
	}

	bool SparseMatrix::MultiplyInLanes(const double* x, double* out)
	{
		int inLanes = size_ & ~3;
		sums_.assign(static_cast<std::size_t>(size_) * 4, 0.0);
		double* sums = sums_.data();
		auto add = [&](int column, auto&& to) {
			double factor = x[column];
			if (factor == 0.0)
				return true;
			if (!std::isfinite(factor))
				return false;
			for (int i = starts_[static_cast<std::size_t>(column)]; i < starts_[static_cast<std::size_t>(column) + 1]; ++i)
				to(entries_[static_cast<std::size_t>(i)].row) += entries_[static_cast<std::size_t>(i)].value * factor;
			return true;
		};
		for (int column = 0; column < inLanes; ++column)
		{
			if (!add(column, [&](int row) -> double& { return sums[row * 4 + (column & 3)]; }))
				return false;
		}
		for (int row = 0; row < size_; ++row)
			out[row] = (sums[row * 4] + sums[row * 4 + 2]) + (sums[row * 4 + 1] + sums[row * 4 + 3]);
		for (int column = inLanes; column < size_; ++column)
		{
			if (!add(column, [&](int row) -> double& { return out[row]; }))
				return false;
		}
		return true;
	}

	bool SparseMatrix::MultiplyPicked(const int* rows, int rowCount, const int* columns, int columnCount, const double* x, double* out)
	{
		sums_.assign(static_cast<std::size_t>(size_), 0.0);
		double* sums = sums_.data();
		for (int j = 0; j < columnCount; ++j)
		{
			int column = columns[j];
			double factor = x[column];
			if (factor == 0.0)
				continue;
			if (!std::isfinite(factor))
				return false;
			for (int i = starts_[static_cast<std::size_t>(column)]; i < starts_[static_cast<std::size_t>(column) + 1]; ++i)
				sums[entries_[static_cast<std::size_t>(i)].row] += entries_[static_cast<std::size_t>(i)].value * factor;
		}
		for (int i = 0; i < rowCount; ++i)
			out[rows[i]] = sums[rows[i]];
		return true;
	}
}
