#include "editormap.h"

#include "editor/import_map.h"
#include "editor/made.h"
#include "editor/map_file.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <utility>

namespace editormap
{
	using namespace gmx::editor;

	namespace
	{
		template <class Fn>
		std::string Try( Fn &&fn )
		{
			try
			{
				return fn();
			}
			catch ( const std::exception &error )
			{
				return error.what();
			}
		}
	}

	bool Is( const std::string &path )
	{
		return std::filesystem::path( path ).extension() == MapFile::Extension;
	}

	std::string Take( const std::string &map, const std::string &vmf )
	{
		return Try( [&]() -> std::string {
			auto opened = MapFile::Open( map );
			if ( !opened )
				return opened.error();
			if ( !opened->unsaved.empty() )
				return map + " has changes that aren't saved";
			const auto folder = std::filesystem::path( vmf ).parent_path();
			if ( !folder.empty() )
				std::filesystem::create_directories( folder );
			const auto written = WriteForPrograms( opened->objects, opened->settings, vmf );
			return written ? std::string() : written.error();
		} );
	}

	std::string Put( const std::string &vmf, const std::string &map, bool everything )
	{
		return Try( [&]() -> std::string {
			const bool is = std::filesystem::exists( map );
			std::expected<MapFile::Opened, std::string> opened;
			if ( is )
			{
				// first, so an editor that has it open stops this before the work
				opened = MapFile::Open( map, MapFile::For::Editing );
				if ( !opened )
					return opened.error();
				if ( !opened->unsaved.empty() )
					return map + " has changes that aren't saved";
			}
			auto made = ImportMap( std::filesystem::path( vmf ) );
			if ( !made )
				return made.error();
			for ( std::size_t i = 0; i < std::min<std::size_t>( made->warnings.size(), 10 ); i++ )
				printf( "           %s\n", made->warnings[i].c_str() );

			if ( !is )
			{
				MapFile file{ std::filesystem::path( map ) };
				if ( const auto saved = file.Save( made->objects, made->settings ); !saved )
					return saved.error();
				const auto record = MadeNow( made->objects, map, true ).Write( map );
				printf( "           %zu objects in a new map\n", made->objects.Size() );
				return record ? std::string() : record.error();
			}
			auto before = Made::Read( map );
			if ( before.objects.empty() )
				before = MadeNow( opened->objects, map, everything );
			auto merged = MergeMade( opened->objects, opened->settings, before, std::move( *made ), map );
			if ( const auto saved = opened->file->Save( merged.objects, merged.settings ); !saved )
				return saved.error();
			if ( const auto written = merged.made.Write( map ); !written )
				return written.error();
			printf( "           %zu new objects, %zu as they were, %zu gone. Left as they are: %zu changed by hand, %zu deleted\n", merged.put, merged.same, merged.gone, merged.changed, merged.deleted );
			return {};
		} );
	}

	std::string Record( const std::string &map, bool everything )
	{
		return Try( [&]() -> std::string {
			if ( !Made::Read( map ).objects.empty() )
				return map + " has one already";
			const auto opened = MapFile::Open( map );
			if ( !opened )
				return opened.error();
			const auto made = MadeNow( opened->objects, map, everything );
			printf( "           %zu of %zu objects were made\n", made.objects.size(), opened->objects.Size() );
			const auto written = made.Write( map );
			return written ? std::string() : written.error();
		} );
	}
}
