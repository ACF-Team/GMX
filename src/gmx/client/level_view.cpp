#include "gmx/client/level_view.h"

#include "gmx/client/air.h"
#include "gmx/client/detail_objects.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/level_renderer_sites.h"
#include "gmx/client/light_above.h"
#include "gmx/client/render_space.h"
#include "gmx/client/sun_shadows.h"
#include "gmx/client/water.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace gmx::client
{
	namespace
	{
		constexpr int MaterialView = 0;
		constexpr int MaterialProjection = 1;
		constexpr int MaterialModel = 10;
		/// The frame's steps, as the game client's
		constexpr double FrameStep = 4096.0;

		struct Slots
		{
			int getRenderContext = 0;
			int beginRender = 0;
			int endRender = 0;
			int clearBuffers = 0;
			int matrixMode = 0;
			int pushMatrix = 0;
			int popMatrix = 0;
			int loadMatrix = 0;
			int getMatrix = 0;
			int pushRenderTarget = 0;
			int popRenderTarget = 0;
		};
		Slots slots;

		std::expected<void, std::string> ReadSlots()
		{
			std::string error;
			auto take = [&](int& out, const Value<int>& value) {
				if (auto got = value.Get())
					out = *got;
				else if (error.empty())
					error = got.error();
			};
			take(slots.getRenderContext, sites::GetRenderContextSlot);
			take(slots.beginRender, sites::BeginRenderSlot);
			take(slots.endRender, sites::EndRenderSlot);
			take(slots.clearBuffers, sites::ClearBuffersSlot);
			take(slots.matrixMode, sites::MatrixModeSlot);
			take(slots.pushMatrix, sites::PushMatrixSlot);
			take(slots.popMatrix, sites::PopMatrixSlot);
			take(slots.loadMatrix, sites::LoadMatrixSlot);
			take(slots.getMatrix, sites::GetMatrixSlot);
			take(slots.pushRenderTarget, sites::PushRenderTargetSlot);
			take(slots.popRenderTarget, sites::PopRenderTargetSlot);
			if (!error.empty())
				return std::unexpected(error);
			return {};
		}

		template <class Fn>
		Fn Virtual(void* object, int slot)
		{
			return (*static_cast<Fn* const*>(object))[slot];
		}

		struct Axes
		{
			math::Vector3d forward, right, up;
		};

		/// AngleVectors
		Axes AxesOf(const std::array<double, 3>& angles)
		{
			constexpr double Degree = std::numbers::pi / 180.0;
			double sp = std::sin(angles[0] * Degree), cp = std::cos(angles[0] * Degree);
			double sy = std::sin(angles[1] * Degree), cy = std::cos(angles[1] * Degree);
			double sr = std::sin(angles[2] * Degree), cr = std::cos(angles[2] * Degree);
			return {{cp * cy, cp * sy, -sp}, {-sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp}, {cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp}};
		}

		/// World to the camera's right, up and back
		LevelMatrix ViewOf(const Axes& axes, const math::Vector3d& eye)
		{
			const auto back = -axes.forward;
			LevelMatrix out{};
			const math::Vector3d* rows[3] = {&axes.right, &axes.up, &back};
			for (std::size_t r = 0; r < 3; ++r)
			{
				for (std::size_t c = 0; c < 3; ++c)
					out[r * 4 + c] = (*rows[r])[c];
				out[r * 4 + 3] = -math::Dot(*rows[r], eye);
			}
			out[15] = 1.0;
			return out;
		}

		/// D3DXMatrixOrthoOffCenterRH, around the middle
		LevelMatrix OrthoOf(double halfWidth, double halfHeight, double zNear, double zFar)
		{
			LevelMatrix out{};
			out[0] = 1.0 / halfWidth;
			out[5] = 1.0 / halfHeight;
			out[10] = 1.0 / (zNear - zFar);
			out[11] = zNear / (zNear - zFar);
			out[15] = 1.0;
			return out;
		}

		/// D3DXMatrixPerspectiveRH
		LevelMatrix PerspectiveOf(double tanAcross, double tanUp, double zNear, double zFar)
		{
			LevelMatrix out{};
			out[0] = 1.0 / tanAcross;
			out[5] = 1.0 / tanUp;
			out[10] = zFar / (zNear - zFar);
			out[11] = zNear * zFar / (zNear - zFar);
			out[14] = -1.0;
			return out;
		}

		math::Frustum FrustumOf(const LevelMatrix& view, const LevelMatrix& projection)
		{
			LevelMatrix m{};
			for (std::size_t r = 0; r < 4; ++r)
				for (std::size_t c = 0; c < 4; ++c)
					for (std::size_t k = 0; k < 4; ++k)
						m[r * 4 + c] += projection[r * 4 + k] * view[k * 4 + c];
			math::Frustum out;
			auto plane = [&](std::size_t i, double w, std::size_t row, double sign) {
				double p[4];
				for (std::size_t c = 0; c < 4; ++c)
					p[c] = w * m[12 + c] + sign * m[row * 4 + c];
				double length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
				out[i] = {{static_cast<float>(p[0] / length), static_cast<float>(p[1] / length), static_cast<float>(p[2] / length)}, static_cast<float>(-p[3] / length)};
			};
			plane(0, 1.0, 0, 1.0);
			plane(1, 1.0, 0, -1.0);
			plane(2, 1.0, 1, 1.0);
			plane(3, 1.0, 1, -1.0);
			plane(4, 0.0, 2, 1.0);
			plane(5, 1.0, 2, -1.0);
			return out;
		}

		void Load(void* context, int mode, const LevelMatrix& matrix)
		{
			float m[16];
			for (std::size_t k = 0; k < 16; ++k)
				m[k] = static_cast<float>(matrix[k]);
			Virtual<void (*)(void*, int)>(context, slots.matrixMode)(context, mode);
			Virtual<void (*)(void*, const float*)>(context, slots.loadMatrix)(context, m);
		}

		constexpr LevelMatrix Identity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

		/// A space's matrices on the context, and the ones before back after it
		class Matrices
		{
		public:
			Matrices(void* context, const LevelMatrix& view, const LevelMatrix& projection) : context_(context)
			{
				const std::pair<int, const LevelMatrix*> loaded[] = {{MaterialProjection, &projection}, {MaterialView, &view}, {MaterialModel, &Identity}};
				for (const auto& [mode, matrix] : loaded)
				{
					Virtual<void (*)(void*, int)>(context, slots.matrixMode)(context, mode);
					Virtual<void (*)(void*)>(context, slots.pushMatrix)(context);
					Load(context, mode, *matrix);
				}
			}
			~Matrices()
			{
				for (int mode : {MaterialModel, MaterialView, MaterialProjection})
				{
					Virtual<void (*)(void*, int)>(context_, slots.matrixMode)(context_, mode);
					Virtual<void (*)(void*)>(context_, slots.popMatrix)(context_);
				}
			}
			Matrices(const Matrices&) = delete;
			Matrices& operator=(const Matrices&) = delete;

		private:
			void* context_;
		};

		/// The level into a cascade's depth
		void DrawCascade(void* context, const SunCascade& cascade, const math::Vector3d& frame, void* target, void* depth)
		{
			Virtual<void (*)(void*, void*, void*, int, int, int, int)>(context, slots.pushRenderTarget)(context, target, depth, 0, 0, cascade.resolution,
				cascade.resolution);
			Virtual<void (*)(void*, bool, bool, bool)>(context, slots.clearBuffers)(context, false, true, false);
			const auto eye = cascade.origin - frame;
			const auto view = ViewOf({cascade.forward, cascade.right, cascade.up}, eye);
			const auto projection = cascade.spread > 0.0 ? PerspectiveOf(cascade.spread, cascade.spread, cascade.zNear, cascade.zFar) :
														   OrthoOf(cascade.extent, cascade.extent, cascade.zNear, cascade.zFar);
			{
				Matrices matrices(context, view, projection);
				DrawLevel(ShadowDepthPass, eye, frame, FrustumOf(view, projection));
			}
			Virtual<void (*)(void*)>(context, slots.popRenderTarget)(context);
		}

		/// Views let go of leave their shadow maps to the next ones
		std::vector<std::unique_ptr<SunShadows>> spareShadows;
		int views = 0;
	}

	struct LevelView::Kept
	{
		std::unique_ptr<SunShadows> sun;
	};

	std::expected<void, std::string> StartLevelViews(DrawHost& host)
	{
		if (auto read = ReadSlots(); !read)
			return read;
		SetDrawHost(host);
		static void* materials = nullptr;
		materials = host.Materials();
		if (!materials)
			return std::unexpected("no material system");
		SetRenderSpace(&materials, slots.getRenderContext, slots.getMatrix);
		return StartLevelRenderer();
	}

	LevelSpace SpaceOf(const LevelCamera& camera)
	{
		const auto axes = AxesOf(camera.angles);
		auto eye = camera.eye;
		double zNear = camera.zNear, zFar = camera.zFar;
		LevelSpace space;
		if (camera.halfHeight > 0.0)
		{
			const double back = camera.halfHeight * UsualHeightScale();
			eye -= axes.forward * back;
			space.projection = OrthoOf(camera.halfHeight * camera.aspect, camera.halfHeight, zNear + back, zFar + back);
		}
		else
		{
			const double across = std::tan(camera.fov * std::numbers::pi / 360.0);
			space.projection = PerspectiveOf(across, across / camera.aspect, zNear, zFar);
		}
		for (std::size_t axis = 0; axis < 3; ++axis)
			space.frame[axis] = std::round(eye[axis] / FrameStep) * FrameStep;
		space.eye = eye - space.frame;
		space.view = ViewOf(axes, space.eye);
		space.frustum = FrustumOf(space.view, space.projection);
		return space;
	}

	LevelView::LevelView() : kept_(std::make_unique<Kept>())
	{
		if (spareShadows.empty())
		{
			kept_->sun = std::make_unique<SunShadows>();
			kept_->sun->id = ++views;
		}
		else
		{
			kept_->sun = std::move(spareShadows.back());
			spareShadows.pop_back();
		}
	}

	LevelView::~LevelView()
	{
		ForgetDetailView(kept_->sun->id);
		RenderSunShadows(*kept_->sun, nullptr, {});
		spareShadows.push_back(std::move(kept_->sun));
	}

	void LevelView::Draw(const LevelCamera& camera, const std::function<void(const LevelSpace& space)>& over)
	{
		auto* materials = HostNow().Materials();
		auto* context = materials ? Virtual<void* (*)(void*)>(materials, slots.getRenderContext)(materials) : nullptr;
		if (!context)
			return;
		Virtual<void (*)(void*)>(context, slots.beginRender)(context);
		const auto space = SpaceOf(camera);
		const bool orthographic = camera.halfHeight > 0.0;
		{
			Matrices matrices(context, space.view, space.projection);
			TakeViewDetail(orthographic);
			BeginAir(space.eye, space.frame);
			BeginLitView();
			SunView view{space.eye, space.frame, {static_cast<float>(camera.angles[0]), static_cast<float>(camera.angles[1]), static_cast<float>(camera.angles[2])},
				1.0 / space.projection[0], 1.0 / space.projection[5]};
			if (orthographic)
			{
				// as wide as it is where the eye was before it was moved back
				view.tanUp = 1.0 / UsualHeightScale();
				view.tanAcross = view.tanUp * camera.aspect;
			}
			RenderSunShadows(*kept_->sun, &view, [&](const SunCascade& cascade, void* target, void* depth) { DrawCascade(context, cascade, space.frame, target, depth); });
			if (!orthographic)
			{
				DrawLampShadows(view, [&](const SunCascade& from, bool moves, void* target, void* depth) -> std::uint64_t {
					// nothing here does
					if (!moves)
						DrawCascade(context, from, space.frame, target, depth);
					return 0;
				});
			}
			SetDetailView(kept_->sun->id);
			if (!orthographic)
				DrawAirSky();
			DrawLevel(WaterSurfacePass, space.eye, space.frame, space.frustum, orthographic);
			DrawWater();
			if (!orthographic)
				DrawClouds();
			EndLitView();
			EndAir();
			if (over)
				over(space);
		}
		Virtual<void (*)(void*)>(context, slots.endRender)(context);
	}
}
