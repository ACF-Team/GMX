#pragma once

namespace gmx::platform
{
	/// Counts what the device makes on this thread while it's alive under name, a literal, in the memory tally
	/// (platform/d3d9_device_patch.h)
	class DeviceMemoryTag
	{
	public:
		explicit DeviceMemoryTag(const char* name);
		~DeviceMemoryTag();
		DeviceMemoryTag(const DeviceMemoryTag&) = delete;
		DeviceMemoryTag& operator=(const DeviceMemoryTag&) = delete;

		/// This thread's, null for none
		static const char* Current();

	private:
		const char* outer_;
	};
}
