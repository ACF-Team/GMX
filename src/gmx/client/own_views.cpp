#include "gmx/client/own_views.h"

#include "gmx/client/bone_setup_patch.h"
#include "gmx/client/client_binary.h"
#include "gmx/client/far_entities.h"
#include "gmx/client/render_space.h"
#include "gmx/engine/double_queries.h"
#include "gmx/lua/userdata.h"
#include "gmx/mirror/mirror.h"
#include "gmx/platform/rtti.h"
#include "gmx/server/lua_wrapping.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace gmx::client
{
	namespace
	{
		namespace wrapping = server::wrapping;
		using lua::lua_State;
		using math::Vector3d;
		using math::Vector3f;

		constexpr double OriginGrid = 4096.0;
		/// Views left open by Lua errors go away with the frame
		constexpr std::size_t MaxViews = 64;
		/// matrix3x4_t: three rows of four, the translation last in each
		constexpr std::size_t BoneFloats = 12;

		struct OwnView
		{
			std::array<float, 16> view;
			Vector3d origin;
		};

		std::vector<OwnView>& Views()
		{
			static std::vector<OwnView> views;
			return views;
		}

		const ClientBinary* binary_ = nullptr;

		double Largest(const Vector3d& v)
		{
			return std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
		}

		bool IsZero(const Vector3d& v)
		{
			return v.x == 0.0 && v.y == 0.0 && v.z == 0.0;
		}

		std::optional<Vector3d> Moved()
		{
			auto frame = engine::ClientFrame();
			return frame && !IsZero(*frame) ? frame : std::nullopt;
		}

		template <class T>
		T& Field(void* object, std::ptrdiff_t offset)
		{
			return *reinterpret_cast<T*>(static_cast<std::byte*>(object) + offset);
		}

		/// cam.Start(view)
		int StartWrapper(lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = Moved();
			auto eye = frame && api.type(L, 1) == lua::Table ? wrapping::VectorField(L, 1, "origin") : std::nullopt;
			if (!eye)
				return wrapping::CallOriginal(L);
			auto origin = ViewOrigin(*eye, *frame);
			// a copy, so the caller's own table isn't changed
			api.createtable(L, 0, 12);
			int copy = api.gettop(L);
			api.pushnil(L);
			while (api.next(L, 1))
			{
				api.pushvalue(L, -2);
				api.insert(L, -2);
				api.rawset(L, copy);
			}
			api.getfield(L, lua::RegistryIndex, "Vector");
			lua::PushVector(api, L, *eye - origin, api.gettop(L));
			api.remove(L, -2);
			api.setfield(L, copy, "origin");
			api.insert(L, 1);
			api.remove(L, 2);
			int results = wrapping::CallOriginal(L);
			if (origin != *frame && CurrentRenderSpace().view3D)
			{
				auto& views = Views();
				if (views.size() >= MaxViews)
					views.erase(views.begin());
				if (auto view = CurrentView())
					views.push_back({*view, origin});
			}
			return results;
		}

		/// IMesh:Draw. Its vertices are world positions when there's no model matrix
		int MeshDrawWrapper(lua_State* L)
		{
			auto frame = Moved();
			if (!frame || !CurrentRenderSpace().World())
				return wrapping::CallOriginal(L);
			auto origin = DrawingOrigin(*frame);
			if (IsZero(origin))
				return wrapping::CallOriginal(L);
			PushTranslation(MatrixStack::Model, -origin);
			int results = wrapping::CallOriginal(L);
			PopTranslation(MatrixStack::Model);
			return results;
		}

		/// CLuaEmitter:Draw, CNewParticleEffect:Render: particles are where the frame has them
		int ParticlesWrapper(lua_State* L)
		{
			auto frame = Moved();
			auto origin = frame ? DrawingOrigin(*frame) : Vector3d{};
			if (!frame || origin == *frame)
				return wrapping::CallOriginal(L);
			PushTranslation(MatrixStack::View, *frame - origin);
			int results = wrapping::CallOriginal(L);
			PopTranslation(MatrixStack::View);
			return results;
		}

		/// An entity's floats measured from a view's origin for a while: its origin, render origin, clip plane, bones and
		/// attachments
		class InView
		{
		public:
			InView(std::byte* entity, std::uint32_t handle, const Vector3d& frame, const Vector3d& origin) : entity_(entity), shift_(frame - origin)
			{
				const auto& b = *binary_;
				using GetAbsOriginFn = const Vector3f* (*)(void* entity);
				// works the transform out when it's stale
				abs_ = *(*reinterpret_cast<GetAbsOriginFn**>(entity))[GetAbsOriginSlot](entity);
				local_ = Field<Vector3f>(entity, b.localOrigin);
				render_ = Field<Vector3f>(entity, b.renderOrigin);
				clip_ = Field<float>(entity, b.renderClipDistance);
				auto exact = ExactOrigin(handle, abs_, frame);
				Field<Vector3f>(entity, b.absOrigin) = mirror::Narrow(exact - origin);
				if (Field<std::uint32_t>(entity, b.moveParent) == InvalidHandle)
					Field<Vector3f>(entity, b.localOrigin) = mirror::Narrow(exact - origin);
				if (Field<bool>(entity, b.renderOriginSet))
					Field<Vector3f>(entity, b.renderOrigin) = mirror::Narrow(Vector3d(render_) + shift_);
				Field<float>(entity, b.renderClipDistance) = mirror::Narrow(clip_ + math::Dot(Vector3d(Field<Vector3f>(entity, b.renderClipNormal)), shift_));
				if (platform::DerivesFrom(entity, "C_BaseAnimating"))
				{
					bones_ = Shifted(Field<float*>(entity, b.boneCache), Field<int>(entity, b.boneCount), BoneFloats,
						[&](int bone, const Vector3f& floats) {
							auto world = ExactBone(handle, bone, floats);
							return world ? *world - origin : Vector3d(floats) + shift_;
						});
					attachments_ = Shifted(Attachments(), AttachmentCount(), AttachmentFloats,
						[&](int, const Vector3f& floats) { return Vector3d(floats) + shift_; });
				}
				BeginPlaced(handle, origin);
			}

			~InView()
			{
				const auto& b = *binary_;
				EndPlaced();
				Restore(Field<float*>(entity_, b.boneCache), Field<int>(entity_, b.boneCount), BoneFloats, bones_);
				if (!attachments_.empty())
					Restore(Attachments(), AttachmentCount(), AttachmentFloats, attachments_);
				Field<Vector3f>(entity_, b.absOrigin) = abs_;
				Field<Vector3f>(entity_, b.localOrigin) = local_;
				Field<Vector3f>(entity_, b.renderOrigin) = render_;
				Field<float>(entity_, b.renderClipDistance) = clip_;
			}

			InView(const InView&) = delete;
			InView& operator=(const InView&) = delete;

		private:
			struct Kept
			{
				Vector3f before;
				Vector3f placed;
			};

			float* Attachments() const { return Field<float*>(entity_, binary_->boneCount + AttachmentsAfterBoneCount); }
			int AttachmentCount() const { return Field<int>(entity_, binary_->boneCount + AttachmentCountAfterBoneCount); }

			static Vector3f Translation(const float* matrix) { return {matrix[3], matrix[7], matrix[11]}; }

			static void Put(float* matrix, const Vector3f& translation)
			{
				matrix[3] = translation.x;
				matrix[7] = translation.y;
				matrix[11] = translation.z;
			}

			template <class Place>
			static std::vector<Kept> Shifted(float* matrices, int count, std::size_t stride, Place place)
			{
				std::vector<Kept> kept;
				if (!matrices || count <= 0)
					return kept;
				kept.resize(static_cast<std::size_t>(count));
				for (int i = 0; i < count; ++i)
				{
					auto* matrix = matrices + static_cast<std::size_t>(i) * stride;
					auto& one = kept[static_cast<std::size_t>(i)];
					one.before = Translation(matrix);
					one.placed = mirror::Narrow(place(i, one.before));
					Put(matrix, one.placed);
				}
				return kept;
			}

			/// What was worked out meanwhile goes back to the frame, the rest gets its own floats back
			void Restore(float* matrices, int count, std::size_t stride, const std::vector<Kept>& kept) const
			{
				if (!matrices || kept.empty())
					return;
				for (int i = 0; i < count; ++i)
				{
					auto* matrix = matrices + static_cast<std::size_t>(i) * stride;
					auto now = Translation(matrix);
					if (static_cast<std::size_t>(i) < kept.size() && mirror::SameBits(now, kept[static_cast<std::size_t>(i)].placed))
						Put(matrix, kept[static_cast<std::size_t>(i)].before);
					else
						Put(matrix, mirror::Narrow(Vector3d(now) - shift_));
				}
			}

			std::byte* entity_;
			Vector3d shift_;
			Vector3f abs_;
			Vector3f local_;
			Vector3f render_;
			float clip_ = 0.0f;
			std::vector<Kept> bones_;
			std::vector<Kept> attachments_;
		};

		/// Entity:DrawModel, with what it's parented to: its bones can come from there
		int DrawModelWrapper(lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = Moved();
			auto handle = frame && !Views().empty() ? lua::EntityHandleAt(api, L, 1) : std::nullopt;
			auto origin = handle ? DrawingOrigin(*frame) : Vector3d{};
			if (!handle || origin == *frame)
				return wrapping::CallOriginal(L);
			std::vector<std::unique_ptr<InView>> placed;
			for (auto at = *handle; at != InvalidHandle && !PlacedOrigin(at);)
			{
				auto* entity = ClientEntity(at);
				if (!entity)
					break;
				placed.push_back(std::make_unique<InView>(entity, at, *frame, origin));
				at = Field<std::uint32_t>(entity, binary_->moveParent);
			}
			return wrapping::CallOriginal(L);
		}

		/// ClientsideModel and the like. The game makes them at zero floats, which is the frame: they start at the world's
		/// origin
		int CreateWrapper(lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = Moved();
			int results = wrapping::CallOriginal(L);
			auto handle = frame && results >= 1 ? lua::EntityHandleAt(api, L, 1) : std::nullopt;
			auto* entity = handle ? ClientEntity(*handle) : nullptr;
			if (entity && Field<Vector3f>(entity, binary_->localOrigin) == Vector3f{})
			{
				auto world = mirror::Narrow(-*frame);
				reinterpret_cast<void (*)(void*, const Vector3f*)>(binary_->setLocalOrigin)(entity, &world);
			}
			return results;
		}
	}

	math::Vector3d ViewOrigin(const math::Vector3d& eye, const math::Vector3d& frame)
	{
		if (!std::isfinite(Largest(eye)) || Largest(eye - frame) <= OwnViewDistance)
			return frame;
		return {std::round(eye.x / OriginGrid) * OriginGrid, std::round(eye.y / OriginGrid) * OriginGrid, std::round(eye.z / OriginGrid) * OriginGrid};
	}

	math::Vector3d DrawingOrigin(const math::Vector3d& frame)
	{
		const auto& views = Views();
		if (views.empty())
			return frame;
		auto view = CurrentView();
		for (auto at = views.rbegin(); view && at != views.rend(); ++at)
		{
			if (at->view == *view)
				return at->origin;
		}
		return frame;
	}

	void ForgetOwnViews()
	{
		Views().clear();
	}

	std::expected<void, std::string> InstallOwnViews(const lua::Api& api, lua_State* L, const ClientBinary& binary)
	{
		binary_ = &binary;
		Views().clear();
		std::string missing;
		auto take = [&](const std::expected<void, std::string>& wrapped) {
			if (!wrapped)
				missing += (missing.empty() ? "" : ", ") + wrapped.error();
		};
		take(wrapping::WrapLibrary(api, L, "cam", "Start", &StartWrapper));
		take(wrapping::Wrap(api, L, "IMesh", "Draw", &MeshDrawWrapper));
		take(wrapping::Wrap(api, L, "Entity", "DrawModel", &DrawModelWrapper));
		take(wrapping::Wrap(api, L, "CLuaEmitter", "Draw", &ParticlesWrapper));
		take(wrapping::Wrap(api, L, "CNewParticleEffect", "Render", &ParticlesWrapper));
		take(wrapping::WrapGlobal(api, L, "ClientsideModel", &CreateWrapper));
		take(wrapping::WrapLibrary(api, L, "ents", "CreateClientProp", &CreateWrapper));
		take(wrapping::WrapLibrary(api, L, "ents", "CreateClientside", &CreateWrapper));
		if (!missing.empty())
			return std::unexpected(missing);
		return {};
	}
}
