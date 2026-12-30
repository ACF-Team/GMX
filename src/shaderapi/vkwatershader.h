// Artists' own looks for water, made on a thread of their own: a compile takes a tenth of a second, and the driver as much again

#pragma once

#include <functional>
#include <stdint.h>
#include <vector>

// Its number from 1 on, the same for the same text
int WaterShaderNumber( const char *pName, const char *pText );
// Null until it's made, for good when it can't be
const std::vector<uint32_t> *WaterShaderCode( int nShader, bool bSamples );
// Writes what was wrong with them to the console, which only takes it from some threads. The render thread's
void WaterShaderSay();
// Something else for that thread to do
void WaterShaderQueue( std::function<void()> work );
// Drops what's queued and waits for what it's at
void WaterShaderIdle();
