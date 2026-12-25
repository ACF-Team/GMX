#include "vkrefresh.h"

#include <windows.h>

#include "tier0/dbg.h"
#include "tier0/icommandline.h"
#include "tier1/utlvector.h"

#include "tier0/memdbgon.h"

// one try each time the game's come back to: the driver may not have it
static DWORD s_nTriedFrom, s_nTriedTo;

static void CALLBACK CheckRefreshRate( HWND hWnd, UINT, UINT_PTR, DWORD )
{
	if ( GetForegroundWindow() != hWnd || IsIconic( hWnd ) )
	{
		s_nTriedFrom = s_nTriedTo = 0;
		return;
	}
	MONITORINFOEXA monitor;
	monitor.cbSize = sizeof( monitor );
	DEVMODEA now = {}, desktop = {};
	now.dmSize = desktop.dmSize = sizeof( DEVMODEA );
	if ( !GetMonitorInfoA( MonitorFromWindow( hWnd, MONITOR_DEFAULTTOPRIMARY ), &monitor ) ||
		 !EnumDisplaySettingsA( monitor.szDevice, ENUM_CURRENT_SETTINGS, &now ) ||
		 !EnumDisplaySettingsA( monitor.szDevice, ENUM_REGISTRY_SETTINGS, &desktop ) )
		return;

	int nAsked = CommandLine()->ParmValue( "-freq", 0 );
	nAsked = CommandLine()->ParmValue( "-refresh", nAsked );
	nAsked = MAX( CommandLine()->ParmValue( "-refreshrate", nAsked ), 0 );
	// it's as it should be nearly always
	if ( !nAsked && now.dmDisplayFrequency >= desktop.dmDisplayFrequency )
		return;

	CUtlVector<ScreenMode_t> modes;
	DEVMODEA mode = {};
	mode.dmSize = sizeof( mode );
	for ( DWORD i = 0; EnumDisplaySettingsA( monitor.szDevice, i, &mode ); i++ )
	{
		if ( mode.dmBitsPerPel == now.dmBitsPerPel )
			modes.AddToTail( { (unsigned)mode.dmPelsWidth, (unsigned)mode.dmPelsHeight, (unsigned)mode.dmDisplayFrequency } );
	}
	const DWORD nBest = BestRefreshRate( modes.Base(), modes.Count(), { (unsigned)now.dmPelsWidth, (unsigned)now.dmPelsHeight, (unsigned)now.dmDisplayFrequency },
		desktop.dmDisplayFrequency, (unsigned)nAsked );
	if ( !nBest || ( s_nTriedFrom == now.dmDisplayFrequency && s_nTriedTo == nBest ) )
		return;
	s_nTriedFrom = now.dmDisplayFrequency;
	s_nTriedTo = nBest;
	DEVMODEA wanted = now;
	wanted.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
	wanted.dmDisplayFrequency = nBest;
	const LONG nResult = ChangeDisplaySettingsExA( monitor.szDevice, &wanted, nullptr, CDS_FULLSCREEN, nullptr );
	Msg( "vulkan: the screen was at %u Hz, %s %u Hz\n", now.dmDisplayFrequency, nResult == DISP_CHANGE_SUCCESSFUL ? "now at" : "it won't go to", nBest );
}

void KeepRefreshRate( void *pWindow, bool bFullScreen )
{
	const HWND hWnd = (HWND)pWindow;
	// a timer: it runs on the window's own thread, the one that changes the mode
	constexpr UINT_PTR Timer = 0x474d58;
	constexpr UINT EveryMs = 250;
	if ( bFullScreen )
	{
		SetTimer( hWnd, Timer, EveryMs, &CheckRefreshRate );
		// it doesn't run while the game loads
		if ( GetWindowThreadProcessId( hWnd, nullptr ) == GetCurrentThreadId() )
			CheckRefreshRate( hWnd, 0, 0, 0 );
	}
	else
		KillTimer( hWnd, Timer );
}
