// GLSL to SPIR-V through shaderc_shared.dll. Loaded at runtime through its C API,
// so its CRT never meets ours.

#pragma once

#include <stdint.h>
#include <string>
#include <vector>

bool ShadercAvailable();
bool ShadercCompile( const std::string &glsl, bool bPixel, const char *pName, std::vector<uint32_t> &spirv, std::string &error );

// A pixel shader in HLSL. These two don't keep the ones above waiting, but each other
bool ShadercPreprocess( const std::string &hlsl, const char *pName, std::string &out, std::string &error );
bool ShadercCompileHLSL( const std::string &hlsl, const char *pName, std::vector<uint32_t> &spirv, std::string &error );
