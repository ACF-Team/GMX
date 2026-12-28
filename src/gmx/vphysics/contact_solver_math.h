#pragma once

#include <cstddef>
#include <vector>

// The sums IVP's contact solver spends its time on, with AVX. Every one gives the bits vphysics.dll's own loops give:
// each row is added up in its order, several rows at a time. The order differs between the Windows and Linux builds.
// No fused multiply-adds, they round differently

namespace gmx::vphysics::contact_solver
{
	/// target += row * factor
	void AddMultipleRow(double* target, const double* row, double factor, int count);

	/// out = matrix * x, each row added up from its last column to its first
	void MultiplyFromLast(const double* matrix, std::ptrdiff_t stride, int rows, int columns, const double* x, double* out);

	/// Solves matrix * out = x for an upper triangle with 1 on its diagonal. x ends up the same as out
	void SolveUpper(const double* matrix, std::ptrdiff_t stride, int size, double* x, double* out);

	/// out = matrix * x, each row in sums that take turns, added together before the columns left over.
	/// The compiler made this out of a plain loop
	void MultiplyInTurns(const double* matrix, std::ptrdiff_t stride, int size, const double* x, double* out);

	/// out[row] = the row times x over columns, in columns' order, for each of rows
	void MultiplyPicked(const double* matrix, std::ptrdiff_t stride, const int* rows, int rowCount, const int* columns, int columnCount,
		const double* x, double* out);

	/// The contacts' matrix without its zeros, by column. Contacts that share no object have a zero between them.
	/// A sum from 0 stays the same without its zeros while everything in it is finite
	class SparseMatrix
	{
	public:
		/// False when it isn't worth it, or something in it isn't finite
		bool Build(const double* matrix, std::ptrdiff_t stride, int size);
		void Clear() { matrix_ = nullptr; }
		bool Holds(const double* matrix, std::ptrdiff_t stride, int size) const
		{
			return matrix_ && matrix_ == matrix && stride_ == stride && size_ == size;
		}

		/// The same as their namesakes. False, with out half written, when x isn't finite
		bool MultiplyFromLast(const double* x, double* out);
		bool MultiplyInTurns(const double* x, double* out);
		bool MultiplyPicked(const int* rows, int rowCount, const int* columns, int columnCount, const double* x, double* out);

	private:
		/// Column by column, each onto its turn's sums
		template <int Turns, class TurnOf, class TotalOf>
		bool Multiply(const double* x, double* out, bool fromLast, TurnOf&& turnOf, TotalOf&& totalOf);

		struct Entry
		{
			double value;
			int row;
		};

		const double* matrix_ = nullptr;
		std::ptrdiff_t stride_ = 0;
		int size_ = 0;
		/// Where each column starts in entries_, and the end
		std::vector<int> starts_;
		std::vector<Entry> entries_;
		struct Found
		{
			double value;
			int row;
			int column;
		};
		std::vector<Found> found_;
		std::vector<double> sums_;
	};
}
