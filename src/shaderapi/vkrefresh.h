#pragma once

// The engine asks Windows for a resolution when the game's come back to, and gets whatever rate Windows has for it. d3d9
// picks the rate again after it, Vulkan leaves it as it is

// While the game's in front, the window's monitor goes at the rate it has on the desktop, or at the highest under it
// that the resolution has. -freq, -refresh and -refreshrate go first, as they do for the engine
void KeepRefreshRate( void *hWnd, bool bFullScreen );

struct ScreenMode_t
{
	unsigned width, height, hz;
};

// The rate to go at, or 0 to stay at now's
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
