#pragma once

// The engine asks Windows for its resolution at 60 Hz every time the game's come back to. d3d9 picks the rate again after
// it, Vulkan leaves it as it is

// What the engine asks for goes to Windows at the rate the monitor has on the desktop, or at the highest under it that the
// resolution has, and not at all when the monitor's in that mode. -freq, -refresh and -refreshrate go first, as they do for
// the engine
// bFix: false before this module goes
void FixRefreshRate( bool bFix );

struct ScreenMode_t
{
	unsigned width, height, hz;
};

// The rate to go at, or 0 to stay at the one it's asked at. now.hz: that one, or AnyRate
constexpr unsigned AnyRate = 2;

inline unsigned BestRefreshRate( const ScreenMode_t *pModes, int nModes, const ScreenMode_t &now, unsigned nDesktopHz, unsigned nAsked )
{
	const unsigned nMost = nAsked ? nAsked : nDesktopHz;
	// 0 and 1 are the hardware's own
	if ( nMost <= 1 || now.hz <= 1 )
		return 0;
	unsigned nBest = 0;
	for ( int i = 0; i < nModes; i++ )
	{
		// 59.94 is 59 in one list and 60 in another
		const ScreenMode_t &mode = pModes[i];
		if ( mode.width == now.width && mode.height == now.height && mode.hz <= nMost + 1 && mode.hz > nBest )
			nBest = mode.hz;
	}
	const unsigned nOff = nBest > now.hz ? nBest - now.hz : now.hz - nBest;
	if ( !nBest || nOff <= 1 )
		return 0;
	// a faster one than the desktop's was chosen by someone
	return nBest > now.hz || nAsked ? nBest : 0;
}
