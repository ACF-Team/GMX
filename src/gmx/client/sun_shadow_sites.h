#pragma once

#include "gmx/patching/site.h"

#include <cstddef>

// client.dll's sites for the sun's shadow maps (sun_shadows.h)

namespace gmx::client::sites
{
	/// IViewRender::RenderView(const CViewSetup&, int nClearFlags, int whatToDraw), which draws a main view (client.dll
	/// 0x180311dc0 in 2026.09.17)
	inline constexpr Site RenderView = Site("CViewRender::RenderView")
		.InVTable("CViewRender")
		.WithSlot(Windows64, 6)
		.WithSignature(Windows64, "48 8B C4 44 89 48 20 44 89 40 18 48 89 50 10 48 89 48 08 55 53 56 41 57");

	/// In CClientShadowMgr::ComputeShadowDepthTextures (client.dll 0x18021b8f0), which renders the flashlights' shadow
	/// depth, view->UpdateShadowDepthTexture(pRenderTarget, pDepthTexture, shadowView): the call's vtable offset
	/// (client.dll 0x18021bcdd in 2026.09.17)
	inline constexpr Site UpdateShadowDepthCall = Site("view->UpdateShadowDepthTexture")
		.WithSignature(Windows64, "48 8B 0D ?? ?? ?? ?? 4C 8D 4C 24 40 4C 8B 85 ?? ?? ?? ?? 49 8B 57 30 48 8B 01 FF 90 {offset:i32}");
}

namespace gmx::client
{
	/// CViewSetup's fields up to m_bViewToProjectionOverride, as ComputeShadowDepthTextures fills them for a flashlight
	/// (client.dll 0x18021bbb0 to 0x18021bc8a in 2026.09.17): the SDK's layout
	struct ViewSetupFields
	{
		int x;
		int unscaledX;
		int y;
		int unscaledY;
		int width;
		int unscaledWidth;
		int height;
		int stereoEye;
		int unscaledHeight;
		bool ortho;
		float orthoLeft;
		float orthoTop;
		float orthoRight;
		float orthoBottom;
		float fov;
		float fovViewmodel;
		float origin[3];
		float angles[3];
		float zNear;
		float zFar;
		float zNearViewmodel;
		float zFarViewmodel;
		bool renderToSubrectOfLargerScreen;
		float aspectRatio;
		bool offCenter;
		float offCenterTop;
		float offCenterBottom;
		float offCenterLeft;
		float offCenterRight;
		bool doBloomAndToneMapping;
		bool cacheFullSceneState;
		bool viewToProjectionOverride;
	};
	static_assert(offsetof(ViewSetupFields, ortho) == 0x24);
	static_assert(offsetof(ViewSetupFields, orthoLeft) == 0x28);
	static_assert(offsetof(ViewSetupFields, fov) == 0x38);
	static_assert(offsetof(ViewSetupFields, origin) == 0x40);
	static_assert(offsetof(ViewSetupFields, angles) == 0x4c);
	static_assert(offsetof(ViewSetupFields, zNear) == 0x58);
	static_assert(offsetof(ViewSetupFields, aspectRatio) == 0x6c);
	static_assert(offsetof(ViewSetupFields, doBloomAndToneMapping) == 0x84);
	static_assert(offsetof(ViewSetupFields, viewToProjectionOverride) == 0x86);

	/// What's copied of the view a shadow view starts from: past the fields, its projection override and whatever
	/// Garry's Mod keeps after it
	inline constexpr std::size_t ViewSetupCopy = 0x100;
}
