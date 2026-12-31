#include "gmx/client/draw_host.h"

#include "shaderapi/gmx_shaderapi.h"

#include <windows.h>
#include <d3d9.h>

namespace gmx::client
{
	namespace
	{
		DrawHost* host_ = nullptr;
		/// What WatchTexturesMade passes the textures made on this thread to
		thread_local const std::function<void(void* texture)>* textureWatch = nullptr;
	}

	void SetDrawHost(DrawHost& host)
	{
		host_ = &host;
	}

	DrawHost& HostNow()
	{
		return *host_;
	}

	bool HasDrawHost()
	{
		return host_ != nullptr;
	}

	IDirect3DDevice9* DrawHost::Device()
	{
		auto* api = ShaderApi();
		return api ? static_cast<IDirect3DDevice9*>(api->D3D9Device()) : nullptr;
	}

	int DrawHost::DeviceResets()
	{
		auto* api = ShaderApi();
		return api ? api->DeviceResets() : 0;
	}

	void DrawHost::WatchTexturesMade(const std::function<void()>& make, const std::function<void(void* texture)>& seen)
	{
		auto* api = ShaderApi();
		auto* outer = textureWatch;
		textureWatch = &seen;
		auto forward = [](void*, void* texture) { (*textureWatch)(texture); };
		if (api)
			api->WatchTexturesMade(forward, nullptr);
		make();
		if (api)
			api->WatchTexturesMade(outer ? +forward : nullptr, nullptr);
		textureWatch = outer;
	}

	const world::Heavens& DrawHost::Heavens()
	{
		static const world::Heavens none;
		return none;
	}

	int DrawHost::SunQuality()
	{
		auto* api = ShaderApi();
		return api ? api->SunQuality() : 0;
	}

	float DrawHost::DetailDistance()
	{
		auto* api = ShaderApi();
		return api ? api->DetailDistance() : 1.0f;
	}

	float DrawHost::MeshDetail()
	{
		auto* api = ShaderApi();
		return api ? api->MeshDetail() : 1.0f;
	}

	float DrawHost::KeptShare()
	{
		auto* api = ShaderApi();
		return api ? api->KeptShare() : 1.0f;
	}

	float DrawHost::GlowAmount()
	{
		auto* api = ShaderApi();
		return api ? api->GlowAmount() : 1.0f;
	}

	float DrawHost::GlowLight()
	{
		auto* api = ShaderApi();
		return api ? api->GlowLight() : 1.0f;
	}

	float DrawHost::LampAmount()
	{
		auto* api = ShaderApi();
		return api ? api->LampAmount() : 1.0f;
	}

	bool DrawHost::LampHeads()
	{
		auto* api = ShaderApi();
		return api && api->LampHeads();
	}

	const std::unordered_map<std::uint16_t, WorldShadow>& DrawHost::Shadows()
	{
		static const std::unordered_map<std::uint16_t, WorldShadow> none;
		return none;
	}
}
