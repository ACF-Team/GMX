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

	/// DrawOpaqueRenderables_Range(CEntry* begin, CEntry* end, ERenderDepthMode), which draws a view's opaque entities
	/// (client.dll 0x18030cd30 in 2026.12.03). A CEntry without a renderable is skipped
	inline constexpr Site DrawOpaqueRange = Site("DrawOpaqueRenderables_Range")
		.WithSignature(Windows64,
			"48 3B CA 0F 83 ?? ?? ?? ?? 55 41 54 41 57 48 83 EC 40 4C 89 6C 24 38 41 8B E8 4C 89 74 24 30 4C 8B E2 48 89 5C 24 60 4C 8B F9");
	/// CClientRenderablesList::CEntry: the renderable is first
	inline constexpr Value<std::size_t> RenderableEntrySize = Value<std::size_t>("CClientRenderablesList::CEntry size").With(Windows64, 0x10);
	inline constexpr Value<int> ShadowCastTypeSlot = Value<int>("IClientRenderable::ShadowCastType slot").With(Windows64, 31);
	inline constexpr Value<int> RenderBoundsSlot = Value<int>("IClientRenderable::GetRenderBoundsWorldspace slot").With(Windows64, 21);
	inline constexpr Value<int> ClientUnknownSlot = Value<int>("IClientRenderable::GetIClientUnknown slot").With(Windows64, 0);
	/// Null for a static prop
	inline constexpr Value<int> BaseEntitySlot = Value<int>("IClientUnknown::GetBaseEntity slot").With(Windows64, 7);
	/// IClientRenderable's place in C_BaseEntity. A plain number: InVTable takes it as one
	inline constexpr std::uint32_t EntityRenderableBase = 8;
	inline constexpr int FxBlendSlot = 13;
	/// How solid an entity is, 0 to 255: movzx eax, byte ptr [rcx + m_nRenderFXBlend]; ret (client.dll 0x1801b4810 in 2026.12.03)
	inline constexpr Site FxBlend = Site("C_BaseEntity::GetFxBlend")
		.InVTable("C_BaseEntity", EntityRenderableBase)
		.WithSlot(Windows64, FxBlendSlot)
		.WithSignature(Windows64, "0F B6 81 ?? ?? ?? ?? C3");
	/// Tests m_fEffects for EF_NODRAW and EF_NOSHADOW first, its offset from the renderable (client.dll 0x1801bba80 in 2026.12.03)
	inline constexpr Site EntityShadowCastType = Site("C_BaseEntity::ShadowCastType")
		.InVTable("C_BaseEntity", EntityRenderableBase)
		.WithSlot(Windows64, 31)
		.WithSignature(Windows64, "48 83 EC 28 F6 81 {effects:i32} 30");

	/// CVRenderView::Push3DView(view, flags, renderTarget, frustum, depthTexture), which starts any 3D view, and the one without the
	/// last (engine.dll 0x180153ea0 and 0x180153d50 in 2026.09.17)
	inline constexpr Site Push3DView = Site("CVRenderView::Push3DView")
		.InVTable("CVRenderView")
		.WithSlot(Windows64, 37)
		.WithSignature(Windows64, "48 8B 0D ?? ?? ?? ?? 4C 8B 11 49 FF A2 B8 00 00 00");
	inline constexpr Site Push3DViewNoDepth = Site("CVRenderView::Push3DView without a depth texture")
		.InVTable("CVRenderView")
		.WithSlot(Windows64, 38)
		.WithSignature(Windows64, "48 83 EC 38 48 8B 0D ?? ?? ?? ?? 48 8B 44 24 60 48 C7 44 24 28 00 00 00 00 48 89 44 24 20 4C 8B 11 41 FF 92 B8 00 00 00");

	/// util.GetSunInfo (client.dll 0x1800f0170 in 2026.09.17): the function giving the map's env_sun (C_Sun*, null
	/// without one, 0x1801fd550) and where C_Sun keeps m_vDirection, the way to the sun
	inline constexpr Site SunInfo = Site("util.GetSunInfo")
		.WithSignature(Windows64,
			"48 83 EC 70 4C 8B F1 E8 {getSun:rel32} 48 8B F8 48 85 C0 75 12 4C 8D 5C 24 70 49 8B 7B 20 4D 8B 73 28 49 8B E3 5D C3 "
			"48 89 9C 24 80 00 00 00 48 8D 4D B0 45 33 C0 48 89 B4 24 88 00 00 00 33 D2 E8 ?? ?? ?? ?? 4C 8D 87 {direction:i32}");

	/// CurTime (client.dll 0x1800d9980 in 2026.09.17): gpGlobals, whose curtime is a double at 0x10
	inline constexpr Site CurTime = Site("CurTime")
		.WithSignature(Windows64, "48 8B 0D ?? ?? ?? ?? 48 8B 05 {globals:rel32} 48 8B 11 F2 0F 10 48 10 FF 92 F0 00 00 00");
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
