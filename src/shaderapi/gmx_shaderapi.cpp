#include "gmx_shaderapi.h"

#include "vkdevice.h"

#include "tier1/interface.h"
#include "tier1/strtools.h"

#include "tier0/memdbgon.h"

class CGmxShaderApi : public IGmxShaderApi
{
public:
	bool VulkanUsable( char *reason, int reasonSize ) override
	{
		CVkAdapters *pAdapters = new CVkAdapters;
		bool bUsable = pAdapters->Init();
		pAdapters->Shutdown();
		delete pAdapters;
		if ( !bUsable && reason && reasonSize > 0 )
			V_strncpy( reason, "no Vulkan 1.3 device drives a monitor", reasonSize );
		return bUsable;
	}
};

static CGmxShaderApi s_GmxShaderApi;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CGmxShaderApi, IGmxShaderApi, GMX_SHADERAPI_INTERFACE_VERSION, s_GmxShaderApi );
