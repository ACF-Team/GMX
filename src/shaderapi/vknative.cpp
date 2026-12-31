// Native shaders from gmx_stdshader.dll, looked up by the .vcs name they stand in for

#include "vkdevice.h"
#include "inativeshaders.h"
#include "spirvkills.h"

#include <string>
#include <unordered_map>

#include "tier0/dbg.h"
#include "tier0/icommandline.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "materialsystem/ishadersystem_declarations.h"

#include "tier0/memdbgon.h"

static std::unordered_map<std::string, const NativeShader_t *> s_NativeShaders;
static bool s_bNativeLoaded;

// stays loaded for good, the shaders point into it
static void LoadNativeShaders()
{
	s_bNativeLoaded = true;
	if ( CommandLine()->FindParm( "-vknonative" ) )
		return;

	HMODULE hSelf = NULL;
	GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&LoadNativeShaders, &hSelf );
	char path[MAX_PATH];
	GetModuleFileNameA( hSelf, path, sizeof( path ) );
	V_StripFilename( path );
	V_AppendSlash( path, sizeof( path ) );
	V_strncat( path, "gmx_stdshader.dll", sizeof( path ) );

	HMODULE hLib = LoadLibraryA( path );
	if ( !hLib )
	{
		DevMsg( "vk13: no gmx_stdshader.dll, every shader goes through the translator\n" );
		return;
	}
	CreateInterfaceFn fn = (CreateInterfaceFn)GetProcAddress( hLib, CREATEINTERFACE_PROCNAME );
	INativeShaders *pShaders = fn ? (INativeShaders *)fn( NATIVE_SHADERS_INTERFACE_VERSION, NULL ) : NULL;
	if ( !pShaders )
	{
		Warning( "vk13: gmx_stdshader.dll doesn't have %s\n", NATIVE_SHADERS_INTERFACE_VERSION );
		FreeLibrary( hLib );
		return;
	}
	for ( int i = 0; i < pShaders->GetShaderCount(); i++ )
	{
		const NativeShader_t *pShader = pShaders->GetShader( i );
		if ( pShader->nVariants && pShader->variants[0].code[NATIVE_TARGET_SPIRV].data )
			s_NativeShaders[pShader->name] = pShader;
	}
	DevMsg( "vk13: %d native shaders from gmx_stdshader.dll\n", (int)s_NativeShaders.size() );
}

const NativeShader_t *VkFindNativeShader( const char *pName )
{
	if ( !s_bNativeLoaded )
		LoadNativeShaders();
	auto it = s_NativeShaders.find( pName );
	return it == s_NativeShaders.end() ? nullptr : it->second;
}

//-----------------------------------------------------------------------------
// One combo of a native shader
//-----------------------------------------------------------------------------
CVkShader::CVkShader( CVkDevice *pDevice, const NativeShader_t *pNative, int nCombo ) : m_pDevice( pDevice ), m_bPixel( pNative->bPixel )
{
	extern uint64_t VkNextShaderId();
	m_nMade = pDevice->m_Shaders.AddToTail( this );
	m_nId = VkNextShaderId();
	m_pNative = pNative;
	m_bValid = true;

	// the combo index split back into its values, a constant each
	m_SpecValues.SetCount( pNative->nCombos );
	for ( int i = 0; i < pNative->nCombos; i++ )
	{
		const NativeShaderCombo_t &c = pNative->combos[i];
		m_SpecValues[i] = c.lo + ( nCombo / c.scale ) % ( c.hi - c.lo + 1 );
	}

	// VARIANT combos pick the compile
	int nVariant = 0;
	for ( int k = pNative->nVariantCombos - 1; k >= 0; k-- )
	{
		const NativeShaderCombo_t &c = pNative->combos[pNative->variantCombos[k]];
		nVariant = nVariant * ( c.hi - c.lo + 1 ) + ( m_SpecValues[pNative->variantCombos[k]] - c.lo );
	}
	// a ps with a depth sampler has its depth compile right after
	if ( pNative->depthSamplers )
		nVariant *= 2;
	m_pNativeVariant = &pNative->variants[nVariant < pNative->nVariants ? nVariant : 0];

	const NativeShaderVariant_t *v = m_pNativeVariant;
	m_Info.bPixel = pNative->bPixel;
	if ( pNative->bPixel )
	{
		// ps_2_x has no more
		m_nConstants = V_strstr( pNative->name, "_ps20" ) ? 32 : 224;
	}
	else
	{
		m_nConstants = 256;
		// one that isn't skinning reads the first bone, and the rest are after it
		for ( int i = 0; i < pNative->nCombos; i++ )
		{
			if ( !V_strcmp( pNative->combos[i].name, "SKINNING" ) && !m_SpecValues[i] )
				m_nConstants = VERTEX_SHADER_MODEL + 3;
		}
	}
	m_Info.major = 3;
	m_bGlows = pNative->bPixel && !V_strncmp( pNative->name, "lightmappedgeneric_ps", 21 );
	m_bLamps = pNative->bLamps;
	for ( int i = 0; i < v->nInputs; i++ )
		m_Info.inputs.push_back( { v->inputs[i].usage, v->inputs[i].usageIndex, v->inputs[i].location } );
	for ( int i = 0; i < v->nSamplers; i++ )
	{
		const NativeShaderSampler_t &smp = v->samplers[i];
		// the glow's isn't one the game binds
		if ( smp.reg >= 0 && smp.reg < 16 && !( m_bGlows && smp.reg == GMX_GLOW_SAMPLER ) )
		{
			m_Info.samplers[smp.reg] = (DxsoSamplerType_t)smp.type;
			m_nSamplers |= smp.type != DXSO_SAMPLER_NONE ? 1u << smp.reg : 0;
		}
	}
	if ( !pNative->bPixel )
		m_Info.vsOutputs = v->varyings;
}

const VkSpecializationInfo *CVkShader::SpecInfo( SpecData_t &data, bool bAir, int nGlow, int nLamps, bool bWhole ) const
{
	VK_LOCK();
	if ( !m_pNative && !bWhole )
		return nullptr;
	int n = 0;
	for ( int i = 0; i < m_SpecValues.Count() && n < 64; i++, n++ )
	{
		data.entries[n] = { (uint32_t)i, (uint32_t)( n * sizeof( int32_t ) ), sizeof( int32_t ) };
		data.values[n] = m_SpecValues[i];
	}
	if ( bAir )
	{
		data.entries[n] = { DXSO_CONSTANT_AIR, (uint32_t)( n * sizeof( int32_t ) ), sizeof( int32_t ) };
		data.values[n++] = 1;
	}
	if ( nGlow )
	{
		data.entries[n] = { DXSO_CONSTANT_GLOW, (uint32_t)( n * sizeof( int32_t ) ), sizeof( int32_t ) };
		data.values[n++] = nGlow;
	}
	if ( nLamps )
	{
		data.entries[n] = { DXSO_CONSTANT_LAMPS, (uint32_t)( n * sizeof( int32_t ) ), sizeof( int32_t ) };
		data.values[n++] = nLamps;
	}
	if ( bWhole )
	{
		data.entries[n] = { DXSO_CONSTANT_WHOLE, (uint32_t)( n * sizeof( int32_t ) ), sizeof( int32_t ) };
		data.values[n++] = 1;
	}
	data.info.mapEntryCount = n;
	data.info.pMapEntries = data.entries;
	data.info.dataSize = n * sizeof( int32_t );
	data.info.pData = data.values;
	return &data.info;
}

// the depth compile when a depth texture sits on the shader's depth sampler
const NativeShaderVariant_t *CVkShader::NativeVariant( uint32_t depthSamplers ) const
{
	VK_LOCK();
	return m_pNativeVariant + ( ( depthSamplers & m_pNative->depthSamplers ) ? 1 : 0 );
}

// varyings a native ps can't run without, d3d9 linking would read zeros there
uint32_t CVkShader::NativeReads() const
{
	VK_LOCK();
	return m_pNative && m_pNative->bPixel ? m_pNativeVariant->varyings : 0;
}

const char *CVkShader::NativeName() const
{
	VK_LOCK();
	return m_pNative ? m_pNative->name : "";
}

bool CVkShader::DiscardsWhole( const NativeShaderVariant_t *pVariant )
{
	int &discards = m_nDiscardsWhole[pVariant != m_pNativeVariant];
	if ( discards < 0 )
	{
		// what's decided per draw can be anything
		std::vector<std::pair<uint32_t, int32_t>> constants = { { DXSO_CONSTANT_WHOLE, 1 } };
		for ( int i = 0; i < m_SpecValues.Count(); i++ )
			constants.push_back( { (uint32_t)i, m_SpecValues[i] } );
		const auto &code = pVariant->code[NATIVE_TARGET_SPIRV];
		discards = SpirvDiscards( (const uint32_t *)code.data, code.size / sizeof( uint32_t ), constants );
	}
	return discards != 0;
}

VkShaderModule CVkDevice::NativeModule( const NativeShader_t *pNative, const NativeShaderVariant_t *pVariant, bool bWhole )
{
	VK_LOCK();
	for ( auto &m : m_NativeModules )
	{
		if ( m.pVariant == pVariant && m.bWhole == bWhole )
			return m.module;
	}
	std::vector<uint32_t> whole;
	if ( bWhole )
		whole = SpirvWithoutDiscards( (const uint32_t *)pVariant->code[NATIVE_TARGET_SPIRV].data, pVariant->code[NATIVE_TARGET_SPIRV].size / sizeof( uint32_t ) );
	VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	ci.codeSize = pVariant->code[NATIVE_TARGET_SPIRV].size;
	ci.pCode = whole.empty() ? (const uint32_t *)pVariant->code[NATIVE_TARGET_SPIRV].data : whole.data();
	VkShaderModule module = VK_NULL_HANDLE;
	if ( vkCreateShaderModule( m_Device, &ci, nullptr, &module ) != VK_SUCCESS )
		Warning( "vk13: native shader %s didn't load\n", pNative->name );
	m_NativeModules.AddToTail( { pVariant, bWhole, module } );
	return module;
}

HRESULT CVkDevice::CreateNativeShader( const NativeShader_t *pNative, int nCombo, CVkShader **ppShader )
{
	VK_LOCK();
	*ppShader = new CVkShader( this, pNative, nCombo );
	return D3D_OK;
}
