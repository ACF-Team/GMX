#include "gmx/platform/device_memory.h"

namespace gmx::platform
{
	namespace
	{
		thread_local const char* memoryTag = nullptr;
	}

	DeviceMemoryTag::DeviceMemoryTag(const char* name) : outer_(memoryTag)
	{
		memoryTag = name;
	}

	DeviceMemoryTag::~DeviceMemoryTag()
	{
		memoryTag = outer_;
	}

	const char* DeviceMemoryTag::Current()
	{
		return memoryTag;
	}
}
