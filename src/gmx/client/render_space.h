#pragma once

#include "gmx/math/vector.h"

#include <array>
#include <optional>

// Where positions given to the material system are, from its current view and model matrices. In a 3D view with no
// model matrix they're world positions. A 2D view (HUDPaint, cam.Start2D) has the identity view and screen positions,
// and under a model matrix (cam.PushModelMatrix, cam.Start3D2D) they're that matrix's local positions

namespace gmx::client
{
	struct RenderSpace
	{
		bool view3D = true;
		bool modelIdentity = true;

		bool World() const { return view3D && modelIdentity; }
	};

	/// Where the IMaterialSystem is kept, and the slots of its GetRenderContext and its context's GetMatrix
	void SetRenderSpace(void* const* materials, int getRenderContextSlot, int getMatrixSlot);

	/// What the current render context has. Until SetRenderSpace, a 3D view with no model matrix
	RenderSpace CurrentRenderSpace();

	/// The current render context's projection times its view, as the material system keeps matrices: row major, for
	/// column vectors. Nullopt until SetRenderSpace
	std::optional<std::array<float, 16>> CurrentViewProjection();

	/// The current render context's view, row major for column vectors. Nullopt until SetRenderSpace
	std::optional<std::array<float, 16>> CurrentView();

	/// The current render context's projection, row major for column vectors. Nullopt until SetRenderSpace
	std::optional<std::array<float, 16>> CurrentProjection();

	/// Where the current view's eye is, from its view matrix
	std::optional<std::array<float, 3>> CurrentEye();

	enum class MatrixStack
	{
		View,
		Model,
	};

	/// Moves what's drawn until PopTranslation: the current view or model matrix, times a translation
	void PushTranslation(MatrixStack stack, const math::Vector3d& by);
	void PopTranslation(MatrixStack stack);

	/// MaterialFogMode_t
	enum class FogMode
	{
		None = 0,
		Linear = 1,
		/// Water's: how much of the way to a point is under fogZ
		LinearBelowFogZ = 2,
	};

	/// The fog the render context has for the view being drawn
	struct ViewFog
	{
		FogMode mode = FogMode::None;
		float start = 0.0f;
		float end = 0.0f;
		float fogZ = 0.0f;
		float maxDensity = 1.0f;
		std::array<unsigned char, 3> colour{};
	};

	/// Nullopt until SetRenderSpace. Main thread
	std::optional<ViewFog> CurrentFog();

	/// The HDR tone mapping scale shaders multiply their colour by, 1 without HDR. Main thread
	float ToneMappingScale();
}
