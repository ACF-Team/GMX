#include "gmx/memory/image_search.h"
#include "gmx/platform/module.h"
#include "gmx/platform/rtti.h"

#include <gtest/gtest.h>

#include <dlfcn.h>
#include <optional>

namespace
{
	class ElfImage : public testing::Test
	{
	protected:
		void SetUp() override
		{
			handle_ = dlopen(GMX_TEST_HOLES_MODULE_PATH, RTLD_NOW | RTLD_LOCAL);
			ASSERT_TRUE(handle_) << dlerror();
			image_ = gmx::platform::FindLoadedModule("gmx_test_holes_module.dll");
			ASSERT_TRUE(image_);
		}

		void TearDown() override
		{
			if (handle_)
				dlclose(handle_);
		}

		const void* Probe() const
		{
			return reinterpret_cast<const void* (*)()>(dlsym(handle_, "GmxHolesProbeInstance"))();
		}

		void* handle_ = nullptr;
		std::optional<gmx::ModuleImage> image_;
	};
}

TEST_F(ElfImage, LeavesTheHolesOutOfWhatsReadable)
{
	ASSERT_GE(image_->readable.size(), 2u);
	auto* end = image_->image.data();
	for (auto part : image_->readable)
	{
		EXPECT_GE(part.data(), end);
		end = part.data() + part.size();
	}
	EXPECT_LE(end, image_->image.data() + image_->image.size());

	auto hole = reinterpret_cast<std::uintptr_t>(image_->readable[0].data() + image_->readable[0].size());
	EXPECT_TRUE(gmx::IsReadable(*image_, hole - 8, 8));
	EXPECT_FALSE(gmx::IsReadable(*image_, hole - 8, 9));
	EXPECT_FALSE(gmx::IsReadable(*image_, hole, 1));
	EXPECT_FALSE(gmx::IsReadable(*image_, image_->base - 1, 1));
}

TEST_F(ElfImage, SearchesPastAHole)
{
	auto names = gmx::FindStrings(*image_, "13GmxHolesProbe");
	ASSERT_EQ(names.size(), 1u);
	auto vtable = gmx::platform::FindVTable(*image_, "GmxHolesProbe");
	ASSERT_TRUE(vtable) << vtable.error();
	EXPECT_EQ(*vtable, *static_cast<const std::uintptr_t* const*>(Probe()));
	EXPECT_FALSE(gmx::platform::FindVTable(*image_, "GmxNoSuchClass"));
}

TEST_F(ElfImage, CodeIsReadable)
{
	EXPECT_TRUE(gmx::IsReadable(*image_, reinterpret_cast<std::uintptr_t>(image_->code.data()), image_->code.size()));
}
