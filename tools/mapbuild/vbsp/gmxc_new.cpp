// gmxbsp's new and delete, on mimalloc: tier0's allocator is slow with many threads in it.
// malloc and free stay tier0's, which is what the engine's DLLs free with

#include <mimalloc.h>
#include <new>
#include "tier0/memalloc.h"

namespace
{
	void *Take( std::size_t size, std::size_t align = 0 )
	{
		void *p = align ? mi_malloc_aligned( size, align ) : mi_malloc( size );
		if ( !p )
			throw std::bad_alloc();
		return p;
	}

	void Give( void *p )
	{
		// a DLL can hand over what it made
		if ( !p || mi_is_in_heap_region( p ) )
			mi_free( p );
		else
			g_pMemAlloc->Free( p );
	}
}

void *operator new( std::size_t size ) { return Take( size ); }
void *operator new( std::size_t size, std::align_val_t align ) { return Take( size, (std::size_t)align ); }
void *operator new( std::size_t size, const std::nothrow_t & ) noexcept { return mi_malloc( size ); }
void *operator new( std::size_t size, std::align_val_t align, const std::nothrow_t & ) noexcept { return mi_malloc_aligned( size, (std::size_t)align ); }
void *operator new( std::size_t size, int, const char *, int ) { return Take( size ); }
void operator delete( void *p ) noexcept { Give( p ); }
void operator delete( void *p, std::size_t ) noexcept { Give( p ); }
void operator delete( void *p, std::align_val_t ) noexcept { Give( p ); }
void operator delete( void *p, std::size_t, std::align_val_t ) noexcept { Give( p ); }
void operator delete( void *p, const std::nothrow_t & ) noexcept { Give( p ); }
void operator delete( void *p, std::align_val_t, const std::nothrow_t & ) noexcept { Give( p ); }
void *operator new[]( std::size_t size ) { return Take( size ); }
void *operator new[]( std::size_t size, std::align_val_t align ) { return Take( size, (std::size_t)align ); }
void *operator new[]( std::size_t size, const std::nothrow_t & ) noexcept { return mi_malloc( size ); }
void *operator new[]( std::size_t size, std::align_val_t align, const std::nothrow_t & ) noexcept { return mi_malloc_aligned( size, (std::size_t)align ); }
void *operator new[]( std::size_t size, int, const char *, int ) { return Take( size ); }
void operator delete[]( void *p ) noexcept { Give( p ); }
void operator delete[]( void *p, std::size_t ) noexcept { Give( p ); }
void operator delete[]( void *p, std::align_val_t ) noexcept { Give( p ); }
void operator delete[]( void *p, std::size_t, std::align_val_t ) noexcept { Give( p ); }
void operator delete[]( void *p, const std::nothrow_t & ) noexcept { Give( p ); }
void operator delete[]( void *p, std::align_val_t, const std::nothrow_t & ) noexcept { Give( p ); }
