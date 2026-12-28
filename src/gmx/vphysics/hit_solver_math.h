#pragma once

#include <immintrin.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Where two moving objects are at a time, and how far apart two of their pieces are then: what IVP works out over and over
// to see when they hit. Every answer has the bits vphysics.dll's own have: the same sums in the same order, a point's x,
// y and z side by side. Without fused multiply-adds, but in the sine, which the DLL does with them too.
// GCC was let put some sums in another order for vphysics_srv.so, so those are in here twice

namespace gmx::vphysics::hit_solver
{
#if defined(_WIN32)
	inline constexpr bool Gcc = false;
#else
	inline constexpr bool Gcc = true;
#define __forceinline inline __attribute__((always_inline))
#endif

	template <class T>
	T Read(const void* base, std::ptrdiff_t offset)
	{
		T value;
		std::memcpy(&value, static_cast<const std::byte*>(base) + offset, sizeof value);
		return value;
	}

	/// IVP_Time, a class of one double: MSVC passes it as an integer
#if defined(_WIN32)
	using Time = std::uint64_t;
#else
	using Time = double;
#endif

	/// The DLL's own
	struct Dll
	{
		double (*sine)(double) = nullptr;
		double (*arcCosine)(double) = nullptr;
		/// IVP_Real_Object::calc_at_matrix
		void (*matrixAt)(const std::byte* object, Time time, double* matrix) = nullptr;
		/// Sines has the bits sine has
		bool sinesMatch = false;
	};
	extern Dll dll;

	/// A matrix in columns: where x, y and z go, and the place
	struct Pose
	{
		__m256d x, y, z, at;

		/// From and to IVP_U_Matrix, which has rows and the place after them
		static __forceinline Pose FromRows(const double* m)
		{
			const auto a = _mm256_loadu_pd(m), b = _mm256_loadu_pd(m + 4), c = _mm256_loadu_pd(m + 8);
			const auto low = _mm256_unpacklo_pd(a, b), high = _mm256_unpackhi_pd(a, b);
			const auto lowC = _mm256_unpacklo_pd(c, c), highC = _mm256_unpackhi_pd(c, c);
			return {_mm256_permute2f128_pd(low, lowC, 0x20), _mm256_permute2f128_pd(high, highC, 0x20), _mm256_permute2f128_pd(low, lowC, 0x31),
				_mm256_loadu_pd(m + 12)};
		}
		__forceinline void ToRows(double* m) const
		{
			const auto low = _mm256_unpacklo_pd(x, y), high = _mm256_unpackhi_pd(x, y);
			const auto lowZ = _mm256_unpacklo_pd(z, z), highZ = _mm256_unpackhi_pd(z, z);
			_mm256_storeu_pd(m, _mm256_permute2f128_pd(low, lowZ, 0x20));
			_mm256_storeu_pd(m + 4, _mm256_permute2f128_pd(high, highZ, 0x20));
			_mm256_storeu_pd(m + 8, _mm256_permute2f128_pd(low, lowZ, 0x31));
			_mm256_storeu_pd(m + 12, at);
		}
	};

	__forceinline double AsFloat(double value)
	{
		return static_cast<double>(static_cast<float>(value));
	}

	/// The DLL's sine for four angles whose size is from 2^-13 to pi / 4. False when one isn't
	__forceinline bool Sines(__m256d x, __m256d& sines)
	{
		const auto bits = [](std::uint64_t value) { return _mm256_set1_pd(std::bit_cast<double>(value)); };
		const auto size = _mm256_andnot_pd(_mm256_set1_pd(-0.0), x);
		const auto fits = _mm256_and_pd(_mm256_cmp_pd(size, _mm256_set1_pd(0.0001220703125), _CMP_GE_OQ), _mm256_cmp_pd(size, bits(0x3FE921FB54442D18), _CMP_LT_OQ));
		if (_mm256_movemask_pd(fits) != 0b1111)
			return false;
		const auto square = _mm256_mul_pd(x, x);
		auto sum = _mm256_fmadd_pd(bits(0x3DE5E0B2F9A43BB8), square, bits(0xBE5AE600B42FDFA7));
		sum = _mm256_fmadd_pd(sum, square, bits(0x3EC71DE3796CDE01));
		sum = _mm256_fmadd_pd(sum, square, bits(0xBF2A01A019E83E5C));
		sum = _mm256_fmadd_pd(sum, square, bits(0x3F81111111110BB3));
		sum = _mm256_fmadd_pd(sum, square, bits(0xBFC5555555555555));
		sines = _mm256_fmadd_pd(_mm256_mul_pd(x, square), sum, x);
		return true;
	}

	/// An IVP_Real_Object's course through a step, as calc_at_matrix has it: straight, turning from one rotation to another.
	/// What doesn't depend on the time is worked out once
	class Mover
	{
	public:
		Mover() = default;
		explicit Mover(const std::byte* object);

		Pose At(double time) const
		{
			if (turned_)
				return FromDll(time);
			const float passed = static_cast<float>(time - since_);
			const double part = PartOf(passed);
			if (spinning_)
				return Spun(dll.sine((1.0 - part) * angle_) * over_, dll.sine(angle_ * part) * over_, passed);
			// a small turn goes straight, then back to length 1
			const auto q = _mm256_add_pd(_mm256_mul_pd(by_, _mm256_set1_pd(part)), from_);
			const auto square = _mm256_mul_pd(q, q);
			const auto low = _mm256_castpd256_pd128(square), high = _mm256_extractf128_pd(square, 1);
			const auto half = _mm_set_sd(0.5);
			const auto halfLength = _mm_mul_sd(_mm_add_sd(_mm_hadd_pd(high, high), _mm_hadd_pd(low, low)), half);
			auto by = _mm_sub_sd(_mm_set_sd(1.5), halfLength);
			if constexpr (Gcc)
			{
				const auto more = _mm_sub_sd(_mm_sub_sd(_mm_set_sd(2.0), halfLength), _mm_mul_sd(_mm_mul_sd(by, by), halfLength));
				by = _mm_sub_sd(_mm_add_sd(more, half), _mm_mul_sd(halfLength, _mm_mul_sd(more, more)));
				return Placed(Turned(_mm256_mul_pd(q, _mm256_broadcastsd_pd(by))), passed);
			}
			by = _mm_add_sd(by, _mm_sub_sd(half, _mm_mul_sd(_mm_mul_sd(by, by), halfLength)));
			by = _mm_add_sd(by, _mm_sub_sd(half, _mm_mul_sd(_mm_mul_sd(by, by), halfLength)));
			return Placed(Turned(_mm256_mul_pd(q, _mm256_broadcastsd_pd(by))), passed);
		}

		/// Where two are at the same time
		static __forceinline void Both(const Mover& a, const Mover& b, double time, Pose& poseA, Pose& poseB)
		{
			if (a.spinning_ && b.spinning_ && !a.turned_ && !b.turned_ && dll.sinesMatch)
			{
				const float passedA = static_cast<float>(time - a.since_), passedB = static_cast<float>(time - b.since_);
				const double partA = a.PartOf(passedA), partB = b.PartOf(passedB);
				__m256d sines;
				if (Sines(_mm256_mul_pd(_mm256_setr_pd(1.0 - partA, partA, 1.0 - partB, partB), _mm256_setr_pd(a.angle_, a.angle_, b.angle_, b.angle_)), sines))
				{
					alignas(32) double by[4];
					_mm256_store_pd(by, _mm256_mul_pd(sines, _mm256_setr_pd(a.over_, a.over_, b.over_, b.over_)));
					poseA = a.Spun(by[0], by[1], passedA);
					poseB = b.Spun(by[2], by[3], passedB);
					return;
				}
			}
			poseA = a.At(time);
			poseB = b.At(time);
		}

		/// It needs the object itself every time
		bool NeedsObject() const { return turned_; }

	private:
		__forceinline double PartOf(float passed) const
		{
			return Gcc ? static_cast<double>(passed) * static_cast<double>(scale_) : static_cast<double>(passed * scale_);
		}
		static __forceinline Pose Turned(__m256d q)
		{
			const auto twice = _mm256_add_pd(q, q);
			// xy, xz, yz and wz, wy, wx
			const auto across = _mm256_mul_pd(_mm256_permute4x64_pd(q, 0b00'01'00'00), _mm256_permute4x64_pd(twice, 0b00'10'10'01));
			const auto along = _mm256_mul_pd(_mm256_permute4x64_pd(q, 0xFF), _mm256_permute4x64_pd(twice, 0b11'00'01'10));
			const auto squares = _mm256_mul_pd(q, twice);
			const auto diagonal = _mm256_sub_pd(_mm256_set1_pd(1.0),
				_mm256_add_pd(_mm256_permute4x64_pd(squares, 0b11'01'10'10), _mm256_permute4x64_pd(squares, 0b11'00'00'01)));
			const auto sum = _mm256_add_pd(across, along), difference = _mm256_sub_pd(across, along);
			Pose pose;
			pose.x = _mm256_blend_pd(_mm256_blend_pd(diagonal, _mm256_permute4x64_pd(sum, 0b11'10'00'00), 0b0010), _mm256_permute4x64_pd(difference, 0b11'01'00'00), 0b0100);
			pose.y = _mm256_blend_pd(_mm256_blend_pd(diagonal, difference, 0b0001), sum, 0b0100);
			pose.z = _mm256_blend_pd(_mm256_blend_pd(diagonal, _mm256_permute4x64_pd(sum, 0b11'10'01'01), 0b0001), _mm256_permute4x64_pd(difference, 0b11'10'10'10), 0b0010);
			return pose;
		}
		__forceinline Pose Spun(double byFrom, double byTo, float passed) const
		{
			return Placed(Turned(_mm256_add_pd(_mm256_mul_pd(to_, _mm256_set1_pd(byTo)), _mm256_mul_pd(_mm256_set1_pd(byFrom), from_))), passed);
		}
		__forceinline Pose Placed(Pose pose, float passed) const
		{
			pose.at = _mm256_add_pd(_mm256_mul_pd(speed_, _mm256_set1_pd(static_cast<double>(passed))), place_);
			if (shifted_)
			{
				const auto shift = _mm256_add_pd(_mm256_mul_pd(shiftX_, pose.x), _mm256_mul_pd(shiftY_, pose.y));
				const auto along = _mm256_mul_pd(shiftZ_, pose.z);
				pose.at = Gcc ? _mm256_add_pd(shift, _mm256_add_pd(along, pose.at)) : _mm256_add_pd(_mm256_add_pd(along, shift), pose.at);
			}
			return pose;
		}
		Pose FromDll(double time) const;

		__m256d from_, to_, by_, place_, speed_, shiftX_, shiftY_, shiftZ_;
		double since_ = 0.0, angle_ = 0.0, over_ = 0.0;
		const std::byte* object_ = nullptr;
		float scale_ = 0.0f;
		bool shifted_ = false, turned_ = false, spinning_ = false;
	};

	struct Point
	{
		__m256d x, y, z;

		explicit Point(const double* at) : x(_mm256_set1_pd(at[0])), y(_mm256_set1_pd(at[1])), z(_mm256_set1_pd(at[2])) {}
		static Point FromFloats(const double* at)
		{
			const double point[3] = {Read<float>(at, 0), Read<float>(at, 4), Read<float>(at, 8)};
			return Point(point);
		}
	};

	__forceinline __m256d Turn(const Pose& pose, const Point& point)
	{
		return _mm256_add_pd(_mm256_add_pd(_mm256_mul_pd(pose.x, point.x), _mm256_mul_pd(pose.y, point.y)), _mm256_mul_pd(pose.z, point.z));
	}
	__forceinline __m256d Place(const Pose& pose, const Point& point)
	{
		if constexpr (Gcc)
			return _mm256_add_pd(_mm256_add_pd(_mm256_mul_pd(pose.x, point.x), _mm256_mul_pd(pose.y, point.y)), _mm256_add_pd(_mm256_mul_pd(pose.z, point.z), pose.at));
		return _mm256_add_pd(Turn(pose, point), pose.at);
	}
	/// x + y, then z
	__forceinline double Sum(__m256d v)
	{
		const auto low = _mm256_castpd256_pd128(v);
		return _mm_cvtsd_f64(_mm_add_sd(_mm_hadd_pd(low, low), _mm256_extractf128_pd(v, 1)));
	}
	__forceinline __m256d Yzx(__m256d v) { return _mm256_permute4x64_pd(v, 0b11'00'10'01); }
	__forceinline __m256d Zxy(__m256d v) { return _mm256_permute4x64_pd(v, 0b11'01'00'10); }
	__forceinline __m256d Cross(__m256d a, __m256d b)
	{
		return _mm256_sub_pd(_mm256_mul_pd(Yzx(a), Zxy(b)), _mm256_mul_pd(Zxy(a), Yzx(b)));
	}
	__forceinline double Root(double value)
	{
		return _mm_cvtsd_f64(_mm_sqrt_pd(_mm_set1_pd(value)));
	}
	/// IVP's 1 / sqrt, from a guess made better a number of times
	template <int Times>
	__forceinline double InverseRoot(double value)
	{
		const auto top = static_cast<std::int32_t>(std::bit_cast<std::uint64_t>(value) >> 32);
		const auto guess = static_cast<std::uint32_t>(((0x7FF00000 - top) >> 1) + 0x1FF00000);
		double root = std::bit_cast<double>(std::uint64_t{guess} << 32);
		const double half = value * 0.5;
		for (int i = 0; i < Times; ++i)
			root = root * (Gcc ? 1.5 - root * root * half : (0.5 - root * root * half) + 1.0);
		return root;
	}

	// What IVP_3D_Solver's classes measure (get_value), each from the solver's own numbers. f is the whole solver: a vtable,
	// how fast the distance can change, 1 over that, two unused, then these. GCC starts most of them at a multiple of 16 bytes

	inline constexpr int First = Gcc ? 6 : 5;

	/// IVP_3D_Solver_PF_COLL: a corner over a face
	struct CornerFace
	{
		Point corner, normal, onFace;

		explicit CornerFace(const double* f) : corner(f + First), normal(f + First + 4), onFace(f + First + 8) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const
		{
			if constexpr (Gcc)
			{
				auto over = _mm256_sub_pd(_mm256_sub_pd(Place(a, corner), b.at), _mm256_add_pd(_mm256_mul_pd(b.x, onFace.x), _mm256_mul_pd(b.y, onFace.y)));
				over = _mm256_sub_pd(over, _mm256_mul_pd(b.z, onFace.z));
				return Sum(_mm256_mul_pd(over, Turn(b, normal)));
			}
			return Sum(_mm256_mul_pd(_mm256_sub_pd(Place(a, corner), Place(b, onFace)), Turn(b, normal)));
		}
	};

	/// IVP_3D_Solver_VEC_PARALLEL_AREA: two directions
	struct Directions
	{
		Point first, second;

		explicit Directions(const double* f) : first(f + First), second(f + First + 4) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const { return Sum(_mm256_mul_pd(Turn(a, first), Turn(b, second))); }
	};

	/// IVP_3D_Solver_DISTANCE_OF_TWO_POINTS
	struct Corners
	{
		Point first, second;
		__m256d towards;

		explicit Corners(const double* f) : first(f + First), second(f + First + 4), towards(_mm256_loadu_pd(f + First + 8)) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const
		{
			const auto between = _mm256_sub_pd(Place(b, second), Place(a, first));
			const double square = Sum(_mm256_mul_pd(between, between));
			const double along = Sum(_mm256_mul_pd(between, towards)) * 1.2000000476837158;
			const double size = std::bit_cast<double>(std::bit_cast<std::uint64_t>(along) & 0x7FFFFFFFFFFFFFFF);
			// with a NaN in it they go different ways
			return (Gcc ? square > size * along : !(size * along >= square)) ? along : Root(square);
		}
	};

	/// IVP_3D_Solver_S_VALS: how far along one of a corner's edges the other corner is
	struct CornerAlongEdge
	{
		Point corner, start, edge;

		explicit CornerAlongEdge(const double* f) : corner(f + First), start(f + First + 4), edge(f + First + 8) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const { return Rest(a, b, Shared(a, b)); }

		/// Has the same bits whatever the edge is
		__forceinline __m256d Shared(const Pose& a, const Pose& b) const { return _mm256_sub_pd(Place(b, start), Place(a, corner)); }
		__forceinline double Rest(const Pose&, const Pose& b, __m256d shared) const { return Sum(_mm256_mul_pd(shared, Turn(b, edge))); }
		/// What Shared goes by
		static void Key(const double* f, double* key)
		{
			std::memcpy(key, f + First, 24);
			std::memcpy(key + 3, f + First + 4, 24);
			std::memset(key + 6, 0, 24);
		}
	};

	/// IVP_3D_Solver_PK_KK: which side of one of a corner's edges another edge is on
	struct EdgeBesideCorner
	{
		Point corner, side, onEdge, edge;

		explicit EdgeBesideCorner(const double* f) : corner(f + First), side(f + First + 4), onEdge(f + First + 8), edge(f + First + 12) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const { return Rest(a, b, Shared(a, b)); }

		/// Has the same bits whatever the side is
		__forceinline __m256d Shared(const Pose& a, const Pose& b) const
		{
			const auto between = _mm256_sub_pd(Place(a, corner), Place(b, onEdge)), along = Turn(b, edge);
			const auto across = _mm256_sub_pd(_mm256_mul_pd(Zxy(between), Yzx(along)), _mm256_mul_pd(Yzx(between), Zxy(along)));
			auto away = _mm256_cvtps_pd(_mm256_cvtpd_ps(_mm256_sub_pd(_mm256_mul_pd(Yzx(across), Zxy(along)), _mm256_mul_pd(Zxy(across), Yzx(along)))));
			const double square = Sum(_mm256_mul_pd(away, away));
			if (Gcc ? !(1e-19 > square) : square >= 1e-19)
				away = _mm256_mul_pd(away, _mm256_set1_pd(InverseRoot<5>(square)));
			return away;
		}
		__forceinline double Rest(const Pose& a, const Pose&, __m256d shared) const { return Sum(_mm256_mul_pd(Turn(a, side), shared)); }
		static void Key(const double* f, double* key)
		{
			std::memcpy(key, f + First, 24);
			std::memcpy(key + 3, f + First + 8, 24);
			std::memcpy(key + 6, f + First + 12, 24);
		}
	};

	/// IVP_3D_Solver_PK_COLL: a corner and an edge
	struct CornerEdge
	{
		Point corner, onEdge, edge, away;
		double more;

		explicit CornerEdge(const double* f) : corner(Point::FromFloats(f + 6)), onEdge(Point::FromFloats(f + 8)), edge(f + 10), away(f + 14), more(f[5]) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const
		{
			const auto across = Cross(_mm256_sub_pd(Place(b, onEdge), Place(a, corner)), Turn(b, edge));
			const double length = Root(Sum(_mm256_mul_pd(across, across)));
			const auto parts = _mm256_mul_pd(across, Turn(b, away));
			if constexpr (Gcc)
			{
				const auto low = _mm256_castpd256_pd128(parts);
				const double along = (_mm_cvtsd_f64(_mm256_extractf128_pd(parts, 1)) + more) + _mm_cvtsd_f64(_mm_hadd_pd(low, low));
				return along < length ? along : length;
			}
			const double along = Sum(parts) + more;
			return !(along >= length) ? along : length;
		}
	};

	/// IVP_3D_Solver_PF_NPF: one of a corner's edges against a face
	struct EdgeFace
	{
		Point normal;
		__m256d edge;

		explicit EdgeFace(const double* f) : normal(f + First + 4), edge(_mm256_loadu_pd(f + First)) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const
		{
			const auto world = Turn(b, normal);
			const auto x = _mm256_mul_pd(a.x, world), y = _mm256_mul_pd(a.y, world), z = _mm256_mul_pd(a.z, world);
			const auto low = _mm256_unpacklo_pd(x, y), high = _mm256_unpackhi_pd(x, y), lowZ = _mm256_unpacklo_pd(z, z), highZ = _mm256_unpackhi_pd(z, z);
			const auto own = _mm256_add_pd(_mm256_add_pd(_mm256_permute2f128_pd(low, lowZ, 0x20), _mm256_permute2f128_pd(high, highZ, 0x20)),
				_mm256_permute2f128_pd(low, lowZ, 0x31));
			return Sum(_mm256_mul_pd(own, edge));
		}
	};

	/// IVP_3D_Solver_KK_COLL: two edges
	struct Edges
	{
		Point onFirst, first, onSecond, second;
		double sign;

		explicit Edges(const double* f) : onFirst(f + First), first(f + First + 4), onSecond(f + First + 8), second(f + First + 12), sign(f[First + 16]) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const
		{
			const auto across = Cross(Turn(a, first), Turn(b, second));
			if constexpr (Gcc)
			{
				const auto placeA = Place(a, onFirst), placeB = Place(b, onSecond);
				const auto partsA = _mm256_castpd256_pd128(_mm256_mul_pd(placeA, across)), partsB = _mm256_castpd256_pd128(_mm256_mul_pd(placeB, across));
				const double level = _mm_cvtsd_f64(_mm_sub_sd(_mm_hadd_pd(partsA, partsA), _mm_hadd_pd(partsB, partsB)));
				const double up = _mm_cvtsd_f64(_mm256_extractf128_pd(_mm256_mul_pd(_mm256_sub_pd(placeA, placeB), across), 1));
				return ((level + up) * sign) * AsFloat(InverseRoot<4>(AsFloat(Sum(_mm256_mul_pd(across, across)))));
			}
			const double apart = Sum(_mm256_mul_pd(across, Place(a, onFirst))) - Sum(_mm256_mul_pd(Place(b, onSecond), across));
			return AsFloat(InverseRoot<4>(AsFloat(Sum(_mm256_mul_pd(across, across))))) * apart * sign;
		}
	};

	/// IVP_3D_Solver_KK_PARALLEL: how far two edges are from parallel
	struct EdgesParallel
	{
		Point first, second;

		explicit EdgesParallel(const double* f) : first(f + First), second(f + First + 4) {}
		__forceinline double operator()(const Pose& a, const Pose& b) const
		{
			const auto across = Cross(Turn(a, first), Turn(b, second));
			return Sum(_mm256_mul_pd(across, across));
		}
	};

	enum class Kind
	{
		CornerFace,
		Directions,
		Corners,
		CornerAlongEdge,
		EdgeBesideCorner,
		CornerEdge,
		EdgeFace,
		Edges,
		EdgesParallel,
		Count,
	};

	/// How far apart by one of the above
	double Measure(Kind kind, const double* solver, const Pose& a, const Pose& b);
}
