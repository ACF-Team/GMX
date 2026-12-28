#include "gmx/vphysics/hit_solver_math.h"

namespace gmx::vphysics::hit_solver
{
	Dll dll;

	Mover::Mover(const std::byte* object) : object_(object)
	{
		const auto* core = Read<const std::byte*>(object, 0xE8);
		from_ = Read<__m256d>(core, 0x180);
		to_ = Read<__m256d>(core, 0x1A0);
		const auto products = _mm256_mul_pd(from_, to_);
		const auto low = _mm256_castpd256_pd128(products), high = _mm256_extractf128_pd(products, 1);
		double cosine = _mm_cvtsd_f64(_mm_add_sd(_mm_hadd_pd(high, high), _mm_hadd_pd(low, low)));
		if (!(cosine > 0.0))
		{
			cosine = -cosine;
			to_ = _mm256_xor_pd(to_, _mm256_set1_pd(-0.0));
		}
		spinning_ = !(cosine >= (Gcc ? 0.9990000128746033 : 0.9989999999525025));
		if (spinning_)
		{
			angle_ = dll.arcCosine(cosine);
			over_ = 1.0 / Root(1.0 - cosine * cosine);
		}
		by_ = _mm256_sub_pd(to_, from_);
		place_ = Read<__m256d>(core, 0x150);
		speed_ = _mm256_cvtps_pd(Read<__m128>(core, 0x170));
		since_ = Read<double>(core, 0x1D0);
		scale_ = Read<float>(core, 0x1D8);
		shifted_ = !(Read<std::uint32_t>(object, 0x78) & 0x800);
		shiftX_ = _mm256_set1_pd(Read<float>(object, 0x60));
		shiftY_ = _mm256_set1_pd(Read<float>(object, 0x64));
		shiftZ_ = _mm256_set1_pd(Read<float>(object, 0x68));
		turned_ = Read<const void*>(object, 0x58) != nullptr;
	}

	Pose Mover::FromDll(double time) const
	{
		double matrix[16]{};
		dll.matrixAt(object_, std::bit_cast<Time>(time), matrix);
		return Pose::FromRows(matrix);
	}

	double Measure(Kind kind, const double* solver, const Pose& a, const Pose& b)
	{
		switch (kind)
		{
		case Kind::CornerFace:
			return CornerFace(solver)(a, b);
		case Kind::Directions:
			return Directions(solver)(a, b);
		case Kind::Corners:
			return Corners(solver)(a, b);
		case Kind::CornerAlongEdge:
			return CornerAlongEdge(solver)(a, b);
		case Kind::EdgeBesideCorner:
			return EdgeBesideCorner(solver)(a, b);
		case Kind::CornerEdge:
			return CornerEdge(solver)(a, b);
		case Kind::EdgeFace:
			return EdgeFace(solver)(a, b);
		case Kind::Edges:
			return Edges(solver)(a, b);
		case Kind::EdgesParallel:
			return EdgesParallel(solver)(a, b);
		case Kind::Count:
			break;
		}
		return 0.0;
	}
}
