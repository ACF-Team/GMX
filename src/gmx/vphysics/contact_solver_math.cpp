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

		/// The columns the DLL adds up in turns, a sum for each turn. What's left over goes on their total one by one.
		/// Visual C++ and GCC made different ones
#if defined(_WIN32)
		constexpr int TurnsFromLast = 1;
		constexpr int TurnsFromFirst = 4;
#else
		constexpr int TurnsFromLast = 2;
		constexpr int TurnsFromFirst = 2;
#endif

		/// Groups * 4 rows times x, from the last column to the first, four columns at a time. sums: each row's turns.
		/// Returns where it stopped, less than four from begin
		template <int Groups>
		inline int SumFromLast(const double* const* rows, const double* x, int begin, int end, double (*sums)[TurnsFromLast])
		{
			__m256d turns[Groups][TurnsFromLast];
			for (auto& group : turns)
				for (auto& turn : group)
					turn = _mm256_setzero_pd();
			int column = end;
			for (; column - 4 >= begin; column -= 4)
			{
				for (int g = 0; g < Groups; ++g)
				{
					Turned turned = Turn(rows + g * 4, column - 4);
					for (int k = 3; k >= 0; --k)
						turns[g][(3 - k) % TurnsFromLast] = Add(turns[g][(3 - k) % TurnsFromLast], turned.columns[k], x + column - 4 + k);
				}
			}
			for (int g = 0; g < Groups; ++g)
			{
				for (int turn = 0; turn < TurnsFromLast; ++turn)
				{
					alignas(32) double four[4];
					_mm256_store_pd(four, turns[g][turn]);
					for (int k = 0; k < 4; ++k)
						sums[g * 4 + k][turn] = four[k];
				}
			}
			return column;
		}

		/// The rest of a row over [begin, end), from next down
		inline double FinishFromLast(const double* row, const double* x, int begin, int next, int end, double (&sums)[TurnsFromLast])
		{
			const int leftOver = begin + (end - begin) % TurnsFromLast;
			int column = next - 1;
			for (; column >= leftOver; --column)
				sums[(end - 1 - column) % TurnsFromLast] += row[column] * x[column];
			double sum = sums[0];
			for (int turn = 1; turn < TurnsFromLast; ++turn)
				sum += sums[turn];
			for (; column >= begin; --column)
				sum += row[column] * x[column];
			return sum;
		}

		inline double DotFromLast(const double* row, const double* x, int begin, int end)
		{
			double sums[TurnsFromLast]{};
			return FinishFromLast(row, x, begin, end, end, sums);
		}

		/// The turns' total, in the DLL's order
		inline double Total(const double* turns)
		{
#if defined(_WIN32)
			return (turns[0] + turns[2]) + (turns[1] + turns[3]);
#else
			return turns[0] + turns[1];
#endif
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
		double sums[8][TurnsFromLast];
		for (; row + 8 <= rows; row += 8)
		{
			for (int k = 0; k < 8; ++k)
				at[k] = matrix + (row + k) * stride;
			int next = SumFromLast<2>(at, x, 0, columns, sums);
			for (int k = 0; k < 8; ++k)
				out[row + k] = FinishFromLast(at[k], x, 0, next, columns, sums[k]);
		}
		for (; row + 4 <= rows; row += 4)
		{
			for (int k = 0; k < 4; ++k)
				at[k] = matrix + (row + k) * stride;
			int next = SumFromLast<1>(at, x, 0, columns, sums);
			for (int k = 0; k < 4; ++k)
				out[row + k] = FinishFromLast(at[k], x, 0, next, columns, sums[k]);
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
			double sums[4][TurnsFromLast];
			int next = SumFromLast<1>(at, x, row + 1, size, sums);
			for (int k = 0; k < 4; ++k)
			{
				x[row - k] = x[row - k] - FinishFromLast(at[k], x, row - k + 1, next, size, sums[k]);
				out[row - k] = x[row - k];
			}
		}
		for (; row >= 0; --row)
		{
			x[row] = x[row] - DotFromLast(matrix + row * stride, x, row + 1, size);
			out[row] = x[row];
		}
	}

	void MultiplyInTurns(const double* matrix, std::ptrdiff_t stride, int size, const double* x, double* out)
	{
		const int inTurns = size - size % TurnsFromFirst;
		for (int row = 0; row < size; ++row)
		{
			const double* at = matrix + row * stride;
			alignas(32) double turns[4]{};
#if defined(_WIN32)
			__m256d sums = _mm256_setzero_pd();
			for (int column = 0; column < inTurns; column += 4)
				sums = _mm256_add_pd(sums, _mm256_mul_pd(_mm256_loadu_pd(x + column), _mm256_loadu_pd(at + column)));
			_mm256_store_pd(turns, sums);
#else
			__m128d sums = _mm_setzero_pd();
			for (int column = 0; column < inTurns; column += 2)
				sums = _mm_add_pd(sums, _mm_mul_pd(_mm_loadu_pd(x + column), _mm_loadu_pd(at + column)));
			_mm_store_pd(turns, sums);
#endif
			double sum = Total(turns);
			for (int column = inTurns; column < size; ++column)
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

	template <int Turns, class TurnOf, class TotalOf>
	bool SparseMatrix::Multiply(const double* x, double* out, bool fromLast, TurnOf&& turnOf, TotalOf&& totalOf)
	{
		sums_.assign(static_cast<std::size_t>(size_) * Turns, 0.0);
		double* sums = sums_.data();
		const int inTurns = size_ - size_ % Turns;
		for (int i = 0; i < size_; ++i)
		{
			if (i == inTurns)
				totalOf(sums);
			const int column = fromLast ? size_ - 1 - i : i;
			const double factor = x[column];
			if (factor == 0.0)
				continue;
			if (!std::isfinite(factor))
				return false;
			const int turn = turnOf(i);
			for (int at = starts_[static_cast<std::size_t>(column)]; at < starts_[static_cast<std::size_t>(column) + 1]; ++at)
			{
				const auto& entry = entries_[static_cast<std::size_t>(at)];
				(i < inTurns ? sums[entry.row * Turns + turn] : out[entry.row]) += entry.value * factor;
			}
		}
		if (inTurns == size_)
			totalOf(sums);
		return true;
	}

	bool SparseMatrix::MultiplyFromLast(const double* x, double* out)
	{
		return Multiply<TurnsFromLast>(x, out, true, [](int i) { return i % TurnsFromLast; }, [&](const double* sums) {
			for (int row = 0; row < size_; ++row)
			{
				out[row] = sums[row * TurnsFromLast];
				for (int turn = 1; turn < TurnsFromLast; ++turn)
					out[row] += sums[row * TurnsFromLast + turn];
			}
		});
	}

	bool SparseMatrix::MultiplyInTurns(const double* x, double* out)
	{
		return Multiply<TurnsFromFirst>(x, out, false, [](int i) { return i % TurnsFromFirst; }, [&](const double* sums) {
			for (int row = 0; row < size_; ++row)
				out[row] = Total(sums + row * TurnsFromFirst);
		});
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
