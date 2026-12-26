#include "vkrefresh.h"

#include <windows.h>

#include <cstring>

#include "tier0/dbg.h"
#include "tier0/icommandline.h"
#include "tier1/utlvector.h"

#include "tier0/memdbgon.h"

static decltype( &ChangeDisplaySettingsA ) s_pChangeDisplaySettings;

static bool SameMode( const DEVMODEA &a, const DEVMODEA &b )
{
	const int nOff = (int)a.dmDisplayFrequency - (int)b.dmDisplayFrequency;
	return a.dmPelsWidth == b.dmPelsWidth && a.dmPelsHeight == b.dmPelsHeight && a.dmBitsPerPel == b.dmBitsPerPel && nOff >= -1 && nOff <= 1;
}

static LONG WINAPI ChangeDisplaySettingsHook( DEVMODEA *pMode, DWORD nFlags )
{
	DEVMODEA now = {}, desktop = {};
	now.dmSize = desktop.dmSize = sizeof( DEVMODEA );
	if ( !EnumDisplaySettingsA( nullptr, ENUM_CURRENT_SETTINGS, &now ) || !EnumDisplaySettingsA( nullptr, ENUM_REGISTRY_SETTINGS, &desktop ) )
		return s_pChangeDisplaySettings( pMode, nFlags );
	// back to the desktop's
	if ( !pMode )
		return nFlags == 0 && SameMode( now, desktop ) ? DISP_CHANGE_SUCCESSFUL : s_pChangeDisplaySettings( pMode, nFlags );
	constexpr DWORD Size = DM_PELSWIDTH | DM_PELSHEIGHT;
	if ( nFlags != CDS_FULLSCREEN || ( pMode->dmFields & Size ) != Size )
		return s_pChangeDisplaySettings( pMode, nFlags );

	int nAsked = CommandLine()->ParmValue( "-freq", 0 );
	nAsked = CommandLine()->ParmValue( "-refresh", nAsked );
	nAsked = MAX( CommandLine()->ParmValue( "-refreshrate", nAsked ), 0 );

	DEVMODEA wanted = *pMode;
	if ( !( wanted.dmFields & DM_BITSPERPEL ) )
		wanted.dmBitsPerPel = now.dmBitsPerPel;
	CUtlVector<ScreenMode_t> modes;
	DEVMODEA mode = {};
	mode.dmSize = sizeof( mode );
	for ( DWORD i = 0; EnumDisplaySettingsA( nullptr, i, &mode ); i++ )
	{
		if ( mode.dmBitsPerPel == wanted.dmBitsPerPel )
			modes.AddToTail( { (unsigned)mode.dmPelsWidth, (unsigned)mode.dmPelsHeight, (unsigned)mode.dmDisplayFrequency } );
	}
	const unsigned nHz = ( wanted.dmFields & DM_DISPLAYFREQUENCY ) && wanted.dmDisplayFrequency > 1 ? wanted.dmDisplayFrequency : AnyRate;
	const unsigned nBest = BestRefreshRate( modes.Base(), modes.Count(), { (unsigned)wanted.dmPelsWidth, (unsigned)wanted.dmPelsHeight, nHz }, desktop.dmDisplayFrequency, (unsigned)nAsked );
	if ( nBest )
	{
		wanted.dmFields |= DM_DISPLAYFREQUENCY;
		wanted.dmDisplayFrequency = nBest;
	}
	if ( ( wanted.dmFields & DM_DISPLAYFREQUENCY ) && SameMode( now, wanted ) )
		return DISP_CHANGE_SUCCESSFUL;
	const LONG nResult = s_pChangeDisplaySettings( &wanted, nFlags );
	Msg( "vulkan: the screen was at %ux%u %u Hz, %s %ux%u %u Hz\n", now.dmPelsWidth, now.dmPelsHeight, now.dmDisplayFrequency,
		nResult == DISP_CHANGE_SUCCESSFUL ? "now at" : "it won't go to", wanted.dmPelsWidth, wanted.dmPelsHeight, wanted.dmDisplayFrequency );
	return nResult == DISP_CHANGE_SUCCESSFUL || !nBest ? nResult : s_pChangeDisplaySettings( pMode, nFlags );
}

// engine.dll's import of ChangeDisplaySettingsA
static IMAGE_THUNK_DATA *FindImport()
{
	auto *pBase = (byte *)GetModuleHandleA( "engine.dll" );
	if ( !pBase )
		return nullptr;
	const auto *pHeaders = (const IMAGE_NT_HEADERS *)( pBase + ( (const IMAGE_DOS_HEADER *)pBase )->e_lfanew );
	const auto &imports = pHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if ( !imports.VirtualAddress )
		return nullptr;
	for ( auto *pModule = (const IMAGE_IMPORT_DESCRIPTOR *)( pBase + imports.VirtualAddress ); pModule->Name; pModule++ )
	{
		if ( !pModule->OriginalFirstThunk || _stricmp( (const char *)( pBase + pModule->Name ), "user32.dll" ) )
			continue;
		const auto *pName = (const IMAGE_THUNK_DATA *)( pBase + pModule->OriginalFirstThunk );
		auto *pFunction = (IMAGE_THUNK_DATA *)( pBase + pModule->FirstThunk );
		for ( ; pName->u1.AddressOfData; pName++, pFunction++ )
		{
			if ( !IMAGE_SNAP_BY_ORDINAL( pName->u1.Ordinal ) &&
				 !strcmp( ( (const IMAGE_IMPORT_BY_NAME *)( pBase + pName->u1.AddressOfData ) )->Name, "ChangeDisplaySettingsA" ) )
				return pFunction;
		}
	}
	return nullptr;
}

void FixRefreshRate( bool bFix )
{
	if ( bFix == ( s_pChangeDisplaySettings != nullptr ) )
		return;
	IMAGE_THUNK_DATA *pFunction = FindImport();
	DWORD nOld;
	if ( !pFunction || !VirtualProtect( pFunction, sizeof( *pFunction ), PAGE_READWRITE, &nOld ) )
	{
		if ( bFix )
			Warning( "vulkan: can't keep the monitor's refresh rate in fullscreen\n" );
		return;
	}
	if ( bFix )
	{
		s_pChangeDisplaySettings = (decltype( s_pChangeDisplaySettings ))pFunction->u1.Function;
		pFunction->u1.Function = (ULONGLONG)&ChangeDisplaySettingsHook;
	}
	else
	{
		pFunction->u1.Function = (ULONGLONG)s_pChangeDisplaySettings;
		s_pChangeDisplaySettings = nullptr;
	}
	VirtualProtect( pFunction, sizeof( *pFunction ), nOld, &nOld );
}
