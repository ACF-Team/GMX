#include "gmx/vphysics/weld_math.h"

#include <cstring>
#include <immintrin.h>

namespace gmx::vphysics::weld
{
	namespace
	{
		/// A weld holds 3 directions and 3 turns
		constexpr int WeldRows = 6;
		constexpr int RowFloats = 12;

		// hk_Rigid_Body_Core is IVP's own core
		constexpr std::size_t Flags = 0x0;
		constexpr unsigned char Unmovable = 0x12;
		constexpr std::size_t InverseInertia = 0x40;
		constexpr std::size_t InverseMass = 0x4C;
		constexpr std::size_t Spin = 0x130;
		constexpr std::size_t Speed = 0x140;

		template <class T>
		T& At(std::byte* base, std::size_t offset)
		{
			return *reinterpret_cast<T*>(base + offset);
		}
		template <class T>
		const T& At(const std::byte* base, std::size_t offset)
		{
			return *reinterpret_cast<const T*>(base + offset);
		}

		inline __m256 Add(__m256 a, __m256 b) { return _mm256_add_ps(a, b); }
		inline __m256 Multiply(__m256 a, __m256 b) { return _mm256_mul_ps(a, b); }
		/// Visual C++ leaves a 0 it can see out of a sum, and -0 + 0 is 0
		inline __m256 Zero()
		{
			static const volatile float zero = 0.0f;
			return _mm256_set1_ps(zero);
		}
		inline __m256 Sum3(__m256 a, __m256 b, __m256 c) { return Add(Add(a, b), c); }

		/// The first count of eight
		inline __m256i First(int count)
		{
			alignas(32) static constexpr int Masks[16] = {-1, -1, -1, -1, -1, -1, -1, -1, 0, 0, 0, 0, 0, 0, 0, 0};
			return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(Masks + 8 - count));
		}

		bool IsWeld(const Rows& rows)
		{
			if (rows.count != WeldRows)
				return false;
			for (int i = 0; i < WeldRows; ++i)
			{
				int row;
				std::memcpy(&row, rows.rows + i * RowFloats + 8, sizeof(row));
				if (row != i)
					return false;
			}
			return true;
		}

		/// All six rows, a vector for each axis
		struct Axes
		{
			__m256 x, y, z;

			Axes(const float* rows, int at)
			{
				auto two = [&](int low, int high) {
					return _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(rows + low * RowFloats + at)), _mm_loadu_ps(rows + high * RowFloats + at), 1);
				};
				const __m256 a = two(0, 4), b = two(1, 5);
				const __m256 c = _mm256_zextps128_ps256(_mm_loadu_ps(rows + 2 * RowFloats + at)), d = _mm256_zextps128_ps256(_mm_loadu_ps(rows + 3 * RowFloats + at));
				const __m256d abLow = _mm256_castps_pd(_mm256_unpacklo_ps(a, b)), abHigh = _mm256_castps_pd(_mm256_unpackhi_ps(a, b));
				const __m256d cdLow = _mm256_castps_pd(_mm256_unpacklo_ps(c, d)), cdHigh = _mm256_castps_pd(_mm256_unpackhi_ps(c, d));
				x = _mm256_castpd_ps(_mm256_unpacklo_pd(abLow, cdLow));
				y = _mm256_castpd_ps(_mm256_unpackhi_pd(abLow, cdLow));
				z = _mm256_castpd_ps(_mm256_unpacklo_pd(abHigh, cdHigh));
			}
		};

		/// sum + how fast the object moves along each row
		inline __m256 AddSpeeds(const Axes& along, const Axes& around, const std::byte* core, __m256 sum)
		{
			auto of = [&](std::size_t place, int axis) { return _mm256_broadcast_ss(&At<float>(core, place + static_cast<std::size_t>(axis) * 4)); };
			const __m256 alongX = Multiply(along.x, of(Speed, 0)), alongY = Multiply(along.y, of(Speed, 1)), alongZ = Multiply(along.z, of(Speed, 2));
			const __m256 aroundX = Multiply(around.x, of(Spin, 0)), aroundY = Multiply(around.y, of(Spin, 1)), aroundZ = Multiply(around.z, of(Spin, 2));
#if defined(_WIN32)
			return Add(Add(Add(alongY, alongX), Add(alongZ, sum)), Sum3(aroundX, aroundZ, aroundY));
#else
			return Add(Add(Add(aroundX, aroundY), Add(aroundZ, alongX)), Sum3(alongY, alongZ, sum));
#endif
		}

		/// Neither 0 nor NaN, as the DLL's test comes out
		inline bool Counts(float value)
		{
			return value < 0.0f || value > 0.0f;
		}

		/// target -= row * factor, where mask is
		inline void Subtract(float* target, __m256i mask, __m256 row, __m256 factor)
		{
			_mm256_maskstore_ps(target, mask, _mm256_sub_ps(_mm256_maskload_ps(target, mask), Multiply(row, factor)));
		}

		/// hk_Rigid_Body_Core::apply_impulses
		void Push(std::byte* core, const Rows& rows, const float* impulses)
		{
			if (At<unsigned char>(core, Flags) & Unmovable)
				return;
			// ragdoll joints store them as two halves, and a load over both would wait for those
			const __m128 spinBefore = _mm_loadu_ps(&At<float>(core, Spin)), speedBefore = _mm_loadu_ps(&At<float>(core, Speed));
			__m128 spin = spinBefore, speed = speedBefore;
			const float inverseMass = At<float>(core, InverseMass);
			// what's in the fourth can be anything
			const __m128 three = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0));
			for (int i = 0; i < WeldRows; ++i)
			{
				const __m128 turned = _mm_and_ps(_mm_loadu_ps(rows.turned + i * 4), three), row = _mm_and_ps(_mm_loadu_ps(rows.rows + i * RowFloats), three);
				spin = _mm_add_ps(spin, _mm_mul_ps(_mm_set1_ps(impulses[i]), turned));
				speed = _mm_add_ps(speed, _mm_mul_ps(_mm_set1_ps(impulses[i] * inverseMass), row));
			}
			_mm_storeu_ps(&At<float>(core, Spin), _mm_blend_ps(spin, spinBefore, 8));
			_mm_storeu_ps(&At<float>(core, Speed), _mm_blend_ps(speed, speedBefore, 8));
		}
	}

	bool Step(const std::byte* constraint, std::byte* work, float strength, float damping)
	{
		constexpr std::size_t Objects = 0x8, Damping = 0x70, ObjectCore = 0xE8;
		constexpr std::size_t Errors = 0x10, Speeds = 0x30, Inverse = 0x350, FirstRows = 0x430, SecondRows = 0x448;
		const auto& inverse = At<Matrix>(work, Inverse);
		const auto& first = At<Rows>(work, FirstRows);
		const auto& second = At<Rows>(work, SecondRows);
		if (inverse.columns != WeldRows || inverse.rows != WeldRows || !IsWeld(first) || !IsWeld(second))
			return false;
		auto* firstCore = At<std::byte*>(At<std::byte*>(constraint, Objects), ObjectCore);
		auto* secondCore = At<std::byte*>(At<std::byte*>(constraint, Objects + 8), ObjectCore);

		__m256 speeds = AddSpeeds(Axes(first.rows, 0), Axes(first.rows, 4), firstCore, Zero());
		speeds = AddSpeeds(Axes(second.rows, 0), Axes(second.rows, 4), secondCore, speeds);
		speeds = _mm256_blend_ps(speeds, _mm256_setzero_ps(), 0xC0);
		_mm256_storeu_ps(&At<float>(work, Speeds), speeds);

		const __m256i six = First(WeldRows);
		const __m256 wanted = Add(Multiply(_mm256_set1_ps(strength), _mm256_maskload_ps(&At<float>(work, Errors), six)),
			Multiply(_mm256_set1_ps(-(damping * At<float>(constraint, Damping))), speeds));
		alignas(32) float each[8], impulses[8];
		_mm256_store_ps(each, wanted);
		__m256 sum = Zero();
		for (int i = 0; i < WeldRows; ++i)
			sum = Add(Multiply(_mm256_maskload_ps(inverse.values + static_cast<std::ptrdiff_t>(i) * inverse.stride, six), _mm256_broadcast_ss(each + i)), sum);
		_mm256_store_ps(impulses, sum);
		Push(firstCore, first, impulses);
		Push(secondCore, second, impulses);
		return true;
	}

	bool AddToMassMatrix(std::byte* core, const Rows& rows, const Matrix& matrix, float* speeds)
	{
		if (At<unsigned char>(core, Flags) & Unmovable)
			return true;
		if (!IsWeld(rows))
			return false;
		const __m256i six = First(WeldRows);
		const Axes along(rows.rows, 0), around(rows.rows, 4);
		{
			auto of = [&](std::size_t place, int axis) { return _mm256_broadcast_ss(&At<float>(core, place + static_cast<std::size_t>(axis) * 4)); };
			const __m256 alongX = Multiply(along.x, of(Speed, 0)), alongY = Multiply(along.y, of(Speed, 1)), alongZ = Multiply(along.z, of(Speed, 2));
			const __m256 aroundX = Multiply(around.x, of(Spin, 0)), aroundY = Multiply(around.y, of(Spin, 1)), aroundZ = Multiply(around.z, of(Spin, 2));
			const __m256 before = _mm256_maskload_ps(speeds, six);
#if defined(_WIN32)
			const __m256 sum = Add(Add(Add(alongZ, aroundY), Add(aroundX, aroundZ)), Sum3(alongY, alongX, before));
#else
			const __m256 sum = Add(Sum3(alongZ, alongY, before), Add(Add(aroundX, aroundY), Add(alongX, aroundZ)));
#endif
			_mm256_maskstore_ps(speeds, six, sum);
		}

		const float inverseMass = At<float>(core, InverseMass);
		const float* inertia = &At<float>(core, InverseInertia);
		auto cell = [&](int row, int column) -> float& { return matrix.values[static_cast<std::ptrdiff_t>(row) * matrix.stride + column]; };
		for (int i = 0; i < WeldRows; ++i)
		{
			const float* row = rows.rows + i * RowFloats;
			const float x = row[4] * inertia[0], y = row[5] * inertia[1], z = row[6] * inertia[2];
			float* turned = rows.turned + i * 4;
			turned[0] = x;
			turned[1] = y;
			turned[2] = z;
			if (i > 0)
			{
				// with every row before it, both ways round
				const __m256 moved = Multiply(Sum3(Multiply(along.y, _mm256_set1_ps(row[1])), Multiply(along.x, _mm256_set1_ps(row[0])), Multiply(along.z, _mm256_set1_ps(row[2]))),
					_mm256_set1_ps(inverseMass));
				const __m256 aroundXY = Add(Multiply(around.x, _mm256_set1_ps(x)), Multiply(around.y, _mm256_set1_ps(y))), aroundZ = Multiply(around.z, _mm256_set1_ps(z));
#if defined(_WIN32)
				const __m256 sum = Add(moved, Add(aroundXY, aroundZ));
#else
				const __m256 sum = Add(Add(moved, aroundZ), aroundXY);
#endif
				alignas(32) float sums[8];
				_mm256_store_ps(sums, sum);
				for (int j = 0; j < i; ++j)
				{
					cell(j, i) = sums[j] + cell(j, i);
					cell(i, j) = sums[j] + cell(i, j);
				}
			}
			const float moved = ((row[1] * row[1] + row[0] * row[0]) + row[2] * row[2]) * inverseMass;
#if defined(_WIN32)
			cell(i, i) = (moved + row[5] * y) + ((z * row[6] + cell(i, i)) + row[4] * x);
#else
			cell(i, i) = ((moved + z * row[6]) + (x * row[4] + y * row[5])) + cell(i, i);
#endif
		}
		return true;
	}

	void Invert(float* matrix, std::ptrdiff_t stride, int size, float* inverse)
	{
		std::memset(inverse, 0, static_cast<std::size_t>(stride * size) * sizeof(float));
		for (int i = 0; i < size; ++i)
			inverse[i * (stride + 1)] = 1.0f;
		const __m256i all = First(size);
		// down, only where either isn't 0 yet
		for (int column = 0; column < size; ++column)
		{
			const __m256i left = First(column + 1), right = _mm256_andnot_si256(First(column), all);
			float* pivot = matrix + column * stride;
			float* pivotOut = inverse + column * stride;
			const __m256 scale = _mm256_set1_ps(1.0f / pivot[column]);
			const __m256 row = Multiply(_mm256_maskload_ps(pivot, right), scale), rowOut = Multiply(_mm256_maskload_ps(pivotOut, left), scale);
			_mm256_maskstore_ps(pivot, right, row);
			_mm256_maskstore_ps(pivotOut, left, rowOut);
			for (int i = column + 1; i < size; ++i)
			{
				const float value = matrix[i * stride + column];
				if (!Counts(value))
					continue;
				Subtract(inverse + i * stride, left, rowOut, _mm256_set1_ps(value));
				Subtract(matrix + i * stride, right, row, _mm256_set1_ps(value));
			}
		}
		// and back up
		for (int column = size - 1; column > 0; --column)
		{
			const __m256i right = _mm256_andnot_si256(First(column), all);
			const __m256 row = _mm256_maskload_ps(matrix + column * stride, right), rowOut = _mm256_maskload_ps(inverse + column * stride, all);
			for (int i = column - 1; i >= 0; --i)
			{
				const float value = matrix[i * stride + column];
				if (!Counts(value))
					continue;
				Subtract(inverse + i * stride, all, rowOut, _mm256_set1_ps(value));
				Subtract(matrix + i * stride, right, row, _mm256_set1_ps(value));
			}
		}
	}
}
