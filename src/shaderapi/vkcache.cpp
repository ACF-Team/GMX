#include "vkcache.h"

#include <windows.h>
#include <stdio.h>

#include "tier0/icommandline.h"

bool VkCacheEnabled()
{
	static int s_nEnabled = -1;
	if ( s_nEnabled < 0 )
		s_nEnabled = CommandLine()->FindParm( "-vknocache" ) ? 0 : 1;
	return s_nEnabled != 0;
}

std::string VkCacheDir()
{
	static std::string s_Dir;
	if ( s_Dir.empty() )
	{
		char path[MAX_PATH];
		GetModuleFileNameA( nullptr, path, MAX_PATH );
		char *pSlash = strrchr( path, '\\' );
		if ( pSlash )
			*pSlash = 0;
		s_Dir = std::string( path ) + "\\vk13cache";
		CreateDirectoryA( s_Dir.c_str(), nullptr );
	}
	return s_Dir;
}

bool VkCacheLoad( const std::string &name, std::vector<uint8_t> &data )
{
	if ( !VkCacheEnabled() )
		return false;
	FILE *f = fopen( ( VkCacheDir() + "\\" + name ).c_str(), "rb" );
	if ( !f )
		return false;
	fseek( f, 0, SEEK_END );
	long size = ftell( f );
	fseek( f, 0, SEEK_SET );
	data.resize( size > 0 ? size : 0 );
	bool ok = size > 0 && fread( data.data(), 1, size, f ) == (size_t)size;
	fclose( f );
	return ok;
}

void VkCacheSave( const std::string &name, const void *pData, size_t size )
{
	if ( !VkCacheEnabled() )
		return;

	// written aside then moved, so a crash never leaves half a file
	std::string path = VkCacheDir() + "\\" + name;
	std::string tmp = path + ".tmp";
	FILE *f = fopen( tmp.c_str(), "wb" );
	if ( !f )
		return;
	bool ok = fwrite( pData, 1, size, f ) == size;
	fclose( f );
	if ( ok )
		MoveFileExA( tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING );
	else
		DeleteFileA( tmp.c_str() );
}

uint64_t VkCacheHash( const void *pData, size_t size )
{
	uint64_t h = 0xcbf29ce484222325ull;
	const uint8_t *p = (const uint8_t *)pData;
	for ( size_t i = 0; i < size; i++ )
		h = ( h ^ p[i] ) * 0x100000001b3ull;
	return h;
}
