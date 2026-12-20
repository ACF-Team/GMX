// Stands in for the sdk's togl/rendermechanism.h in the vk13 build. The shared shaderapi code
// only needs the D3D9 types and enums, not d3d9.h's device or d3dx.

#ifndef RENDERMECHANISM_H
#define RENDERMECHANISM_H
#pragma once

#include "vkdevice.h"
#include "d3dxmath.h"

typedef HWND VD3DHWND;

#define GLMPRINTF( args )
#define GLMPRINTSTR( args )
#define GLMPRINTTEXT( args )

#endif // RENDERMECHANISM_H
