#include "gmx/client/lamp_heads.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/render_space.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/static_props.h"
#include "gmx/log.h"
#include "gmx/platform/device_memory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <map>
#include <string>
#include <utility>

#include <windows.h>

#include <d3d9.h>
#include <d3dcompiler.h>

namespace gmx::client
{
	namespace
	{
		constexpr double SquareSize = 262144.0;
		/// All of them are drawn up to here from the eye, then a share falling with the distance
		constexpr double AllDrawn = 131072.0;
		/// Past this they're too faint to see
		constexpr double Reach = 1572864.0;
		/// How many different ones there can be
		constexpr std::size_t MostHeads = 64;

		/// As the vertex shader takes it
		struct Head
		{
			/// From the square's corner
			float place[3];
			/// Its kind, and its number, 0 to 1, behind the point
			float what;
		};

		constexpr const char* ShaderSource = R"(
float4 viewProjection[4] : register(c0);
// the square's corner in the view's frame
float4 corner : register(c4);
// the eye, in the view's frame, and how wide a pixel is one unit ahead
float4 eye : register(c5);
// x the distance all are drawn to, z how far at most
float4 terms : register(c6);
// how wide and high a pixel is, the view being 2
float4 screen : register(c7);
// by kind: the light's colour, w how big it is. x how much of it shows from above, y its strength, z how many are lit
float4 kinds[128] : register(c8);

struct VsOut
{
	float4 position : POSITION;
	float4 at : TEXCOORD0;		// xy from the middle, w the view's z
	float4 colour : TEXCOORD1;
};

VsOut Vs(float2 side : POSITION, float4 head : TEXCOORD0)
{
	VsOut o;
	float kind = floor(head.w);
	float4 light = kinds[kind * 2.0], more = kinds[kind * 2.0 + 1.0];
	float number = frac(head.w) / max(more.z, 1e-6);
	float3 middle = corner.xyz + head.xyz, toEye = eye.xyz - middle;
	float distance = length(toEye);
	toEye /= max(distance, 1.0);
	// further off some stand for all, and those that go fade
	float share = terms.x / max(distance, terms.x);
	float there = saturate((share * 1.25 - number) * 5.0 / share) * saturate(4.0 - 4.0 * distance / terms.z);
	// a housing over it hides it from above
	there *= lerp(1.0, more.x, smoothstep(-0.02, 0.3, toEye.z));
	float own = light.w * 0.5, pixel = distance * eye.w;
	// up close its model has a glass that glows
	there *= smoothstep(0.25, 0.75, pixel / own);
	// in pixels. From 3 of them wide on it's as bright wherever its middle is between them, so it doesn't flicker
	float size = max(own / pixel, 1.5), radius = size * pixel;
	float bright = min(200000.0 * more.y / (radius * radius) / share, 4.4) * there;
	// out of what holds it
	float4 world = float4(middle + toEye * own, 1.0);
	o.position = float4(dot(viewProjection[0], world), dot(viewProjection[1], world), dot(viewProjection[2], world), dot(viewProjection[3], world));
	o.position.xy += side * screen.xy * (size * o.position.w);
	if (there <= 0.0 || number >= 1.0)
		o.position = float4(0, 0, -1, 1);
	o.at = float4(side, 0, o.position.z);
	o.colour = float4(light.rgb * bright, world.z);
	return o;
}

float4 fogParams : register(c2);
float4 fogColour : register(c3);
// x the eye's height, y the tone mapping scale
float4 eyeAndScale : register(c4);

float4 Ps(VsOut i) : COLOR
{
	float2 falls = 0.5 + 0.5 * cos(3.14159265 * i.at.xy);
	float light = falls.x * falls.y;
	// it's added, so fog only takes from it
	float fog = saturate(min(fogParams.z, i.at.w * fogParams.w - fogParams.x));
	if (fogColour.w > 0)
		fog = saturate(saturate((fogParams.y - i.colour.w) / (eyeAndScale.x - i.colour.w)) * i.at.w * fogParams.w);
	else
		fog *= fog;
	return float4(i.colour.rgb * (light * (1.0 - fog) * eyeAndScale.y), 1.0);
}
)";

		struct Gpu
		{
			bool tried = false;
			bool failed = false;
			IDirect3DVertexShader9* vs = nullptr;
			IDirect3DPixelShader9* ps = nullptr;
			IDirect3DVertexDeclaration9* declaration = nullptr;
			IDirect3DVertexBuffer9* quad = nullptr;
			IDirect3DIndexBuffer9* indices = nullptr;
		};

		/// The render thread's
		Gpu& GpuNow()
		{
			static Gpu gpu;
			return gpu;
		}

		void ReleaseShared(Gpu& gpu)
		{
			for (IUnknown* object : std::initializer_list<IUnknown*>{gpu.vs, gpu.ps, gpu.declaration, gpu.quad, gpu.indices})
			{
				if (object)
					object->Release();
			}
			gpu = {};
		}

		template <class T>
		IDirect3DVertexBuffer9* VertexBufferOf(IDirect3DDevice9& device, const T* from, std::size_t count)
		{
			IDirect3DVertexBuffer9* buffer = nullptr;
			void* at = nullptr;
			const auto bytes = static_cast<UINT>(count * sizeof(T));
			if (FAILED(device.CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &buffer, nullptr)))
				return nullptr;
			if (SUCCEEDED(buffer->Lock(0, 0, &at, 0)))
			{
				std::memcpy(at, from, bytes);
				buffer->Unlock();
			}
			return buffer;
		}

		bool MakeShared(Gpu& gpu, IDirect3DDevice9& device)
		{
			if (gpu.tried)
				return !gpu.failed;
			gpu.tried = true;
			gpu.failed = true;
			auto* compiler = LoadLibraryA("d3dcompiler_47.dll");
			auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
			if (!compile)
			{
				Log::Error("lamp heads: no d3dcompiler_47.dll, they aren't drawn");
				return false;
			}
			auto shader = [&](const char* entry, const char* profile) -> ID3DBlob* {
				ID3DBlob* code = nullptr;
				ID3DBlob* errors = nullptr;
				const HRESULT made = compile(ShaderSource, std::strlen(ShaderSource), "lamp_heads", nullptr, nullptr, entry, profile, 0, 0, &code, &errors);
				if (FAILED(made))
				{
					const auto* text = errors ? static_cast<const char*>(errors->GetBufferPointer()) : "";
					Log::Error("lamp heads: {} didn't compile: {}", entry, text);
				}
				if (errors)
					errors->Release();
				return SUCCEEDED(made) ? code : nullptr;
			};
			auto* vs = shader("Vs", "vs_3_0");
			auto* ps = shader("Ps", "ps_3_0");
			const bool made = vs && ps && SUCCEEDED(device.CreateVertexShader(static_cast<const DWORD*>(vs->GetBufferPointer()), &gpu.vs)) &&
				SUCCEEDED(device.CreatePixelShader(static_cast<const DWORD*>(ps->GetBufferPointer()), &gpu.ps));
			for (auto* code : {vs, ps})
			{
				if (code)
					code->Release();
			}
			if (!made)
				return false;
			const D3DVERTEXELEMENT9 elements[] = {
				{0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
				{1, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
				D3DDECL_END(),
			};
			const float sides[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
			const std::uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
			void* at = nullptr;
			gpu.quad = VertexBufferOf(device, sides, 4);
			if (!gpu.quad || FAILED(device.CreateVertexDeclaration(elements, &gpu.declaration)) ||
				FAILED(device.CreateIndexBuffer(sizeof(indices), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &gpu.indices, nullptr)) ||
				FAILED(gpu.indices->Lock(0, 0, &at, 0)))
				return false;
			std::memcpy(at, indices, sizeof(indices));
			gpu.indices->Unlock();
			gpu.failed = false;
			return true;
		}
	}

	struct LampHeads::Square::Buffer
	{
		~Buffer()
		{
			if (heads)
				heads->Release();
		}
		IDirect3DVertexBuffer9* heads = nullptr;
	};

	LampHeads::LampHeads(std::shared_ptr<const LightAbove::Lamps> lamps) : lamps_(std::move(lamps))
	{
		std::map<std::pair<long long, long long>, std::vector<unsigned>> squares;
		// by head, its number among those that are drawn
		headOf_.resize(lamps_->heads.size(), MostHeads);
		for (std::size_t h = 0; h < headOf_.size(); ++h)
		{
			if (lamps_->heads[h].size <= 0.0f)
				continue;
			if (heads_.size() == MostHeads)
			{
				Log::Warning("lamp heads: only {} different ones are drawn", MostHeads);
				break;
			}
			headOf_[h] = heads_.size();
			heads_.push_back(lamps_->heads[h]);
		}
		for (unsigned i = 0; i < lamps_->lamps.size(); ++i)
		{
			const auto& lamp = lamps_->lamps[i];
			if (HeadOf(lamp) == MostHeads)
				continue;
			squares[{static_cast<long long>(std::floor(lamp.y / SquareSize)), static_cast<long long>(std::floor(lamp.x / SquareSize))}].push_back(i);
		}
		for (auto& [at, members] : squares)
		{
			auto& square = squares_.emplace_back();
			const auto numberOf = [&](unsigned i) { return static_cast<float>(lamps_->lamps[i].what >> 16) / 65536.0f; };
			std::ranges::stable_sort(members, {}, numberOf);
			square.lamps = std::move(members);
			std::ranges::transform(square.lamps, std::back_inserter(square.numbers), numberOf);
			float low = 1e30f, high = -1e30f;
			for (auto i : square.lamps)
			{
				const auto& lamp = lamps_->lamps[i];
				const float top = TopOf(lamp);
				low = std::min(low, top);
				high = std::max(high, top);
			}
			const double x = static_cast<double>(at.second) * SquareSize, y = static_cast<double>(at.first) * SquareSize;
			square.bounds = {{x, y, low - 64.0}, {x + SquareSize, y + SquareSize, high + 64.0}};
			square.buffer = std::make_shared<Square::Buffer>();
		}
	}

	std::size_t LampHeads::HeadOf(const GmxLamp& lamp) const
	{
		return headOf_[lamps_->headOf[lamp.what & 0xFFFFu]];
	}

	float LampHeads::TopOf(const GmxLamp& lamp)
	{
		return lamp.foot + static_cast<float>(lamp.more & 0xFFFFu) * 0.25f;
	}

	LampHeads::~LampHeads()
	{
		auto free = [squares = std::make_shared<std::vector<Square>>(std::move(squares_))] {
			squares->clear();
			ReleaseShared(GpuNow());
		};
		if (!QueueOnRenderThread(free))
			free();
	}

	void LampHeads::Draw(const math::Vector3d& eye, const math::Vector3d& frame, float unit, std::span<const GmxLampAmount> switches,
		const std::function<bool(const partition::Bounds&)>& visible)
	{
		const float all = HostNow().LampAmount();
		float lit = 0.0f;
		for (const auto& head : heads_)
			lit = std::max(lit, switches[head.onSwitch].lit * all);
		const auto viewProjection = CurrentViewProjection();
		if (lit <= 0.0f || unit <= 0.0f || !HostNow().LampHeads() || !viewProjection)
			return;
		if (const int resets = HostNow().DeviceResets(); resets != resets_)
		{
			// what's in a device that's gone can't be used
			if (resets_ >= 0)
			{
				QueueOnRenderThread([] { ReleaseShared(GpuNow()); });
				for (auto& square : squares_)
				{
					QueueOnRenderThread([old = std::exchange(square.buffer, std::make_shared<Square::Buffer>())] {});
					square.given = false;
				}
			}
			resets_ = resets;
		}
		struct Drawn
		{
			std::shared_ptr<Square::Buffer> buffer;
			/// To fill the buffer with, the first time
			std::vector<Head> heads;
			float corner[4];
			UINT count;
		};
		std::vector<Drawn> drawn;
		for (auto& square : squares_)
		{
			const auto& box = square.bounds;
			const double distance = partition::DistanceTo(box, eye);
			if (distance > Reach || !visible(box))
				continue;
			// the vertex shader's share for the nearest one there could be
			const double share = AllDrawn / std::max(distance, AllDrawn);
			const auto end = std::ranges::lower_bound(square.numbers, static_cast<float>(share * 1.25) * lit);
			if (end == square.numbers.begin())
				continue;
			auto& out = drawn.emplace_back();
			out.buffer = square.buffer;
			out.count = static_cast<UINT>(end - square.numbers.begin());
			const math::Vector3d corner{box.min.x, box.min.y, 0.0};
			const auto place = corner - frame;
			out.corner[0] = static_cast<float>(place.x);
			out.corner[1] = static_cast<float>(place.y);
			out.corner[2] = static_cast<float>(place.z);
			out.corner[3] = 0.0f;
			if (std::exchange(square.given, true))
				continue;
			for (std::size_t k = 0; k < square.lamps.size(); ++k)
			{
				const auto& lamp = lamps_->lamps[square.lamps[k]];
				out.heads.push_back({{static_cast<float>(lamp.x - corner.x), static_cast<float>(lamp.y - corner.y), TopOf(lamp)}, static_cast<float>(HeadOf(lamp)) + square.numbers[k]});
			}
		}
		if (drawn.empty())
			return;
		std::array<float, MostHeads * 8> kinds{};
		for (std::size_t k = 0; k < heads_.size(); ++k)
		{
			const auto& head = heads_[k];
			const auto amount = switches[head.onSwitch];
			std::copy_n(head.colour, 3, &kinds[k * 8]);
			kinds[k * 8 + 3] = head.size;
			kinds[k * 8 + 4] = head.above;
			// an eye takes what's far brighter than the rest for less than it is
			kinds[k * 8 + 5] = std::sqrt(head.strength * amount.bright);
			kinds[k * 8 + 6] = amount.lit * all;
		}
		const auto eyeInFrame = (eye - frame).ToFloat();
		OnRenderThread([drawn = std::move(drawn), kinds, viewProjection = *viewProjection, fog = ViewFogConstants(), eyeInFrame, unit](IDirect3DDevice9& device) {
			auto& gpu = GpuNow();
			platform::DeviceMemoryTag tag("lamp heads");
			D3DVIEWPORT9 view{};
			if (!MakeShared(gpu, device) || FAILED(device.GetViewport(&view)) || view.Height == 0)
				return;
			device.SetVertexShader(gpu.vs);
			device.SetPixelShader(gpu.ps);
			device.SetVertexDeclaration(gpu.declaration);
			device.SetStreamSource(0, gpu.quad, 0, sizeof(float) * 2);
			device.SetIndices(gpu.indices);
			device.SetVertexShaderConstantF(0, viewProjection.data(), 4);
			const float eyeAt[4] = {eyeInFrame.x, eyeInFrame.y, eyeInFrame.z, 1.0f / (unit * static_cast<float>(view.Height))};
			device.SetVertexShaderConstantF(5, eyeAt, 1);
			const float terms[4] = {static_cast<float>(AllDrawn), 0.0f, static_cast<float>(Reach), 0.0f};
			device.SetVertexShaderConstantF(6, terms, 1);
			const float screen[4] = {2.0f / static_cast<float>(view.Width), 2.0f / static_cast<float>(view.Height), 0.0f, 0.0f};
			device.SetVertexShaderConstantF(7, screen, 1);
			device.SetVertexShaderConstantF(8, kinds.data(), static_cast<UINT>(MostHeads * 2));
			device.SetPixelShaderConstantF(2, fog.data(), 3);
			device.SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
			device.SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			device.SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
			device.SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
			device.SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			device.SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
			device.SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
			device.SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			device.SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
			device.SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
			device.SetRenderState(D3DRS_STENCILENABLE, FALSE);
			device.SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
			device.SetRenderState(D3DRS_FOGENABLE, FALSE);
			device.SetRenderState(D3DRS_DEPTHBIAS, 0);
			device.SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0);
			device.SetRenderState(D3DRS_SRGBWRITEENABLE, TRUE);
			device.SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
			auto* api = HostNow().ShaderApi();
			if (api)
				api->SetHazeByVertex(true);
			for (const auto& each : drawn)
			{
				if (!each.heads.empty())
					each.buffer->heads = VertexBufferOf(device, each.heads.data(), each.heads.size());
				if (!each.buffer->heads)
					continue;
				device.SetVertexShaderConstantF(4, each.corner, 1);
				device.SetStreamSource(1, each.buffer->heads, 0, sizeof(Head));
				device.SetStreamSourceFreq(0, D3DSTREAMSOURCE_INDEXEDDATA | each.count);
				device.SetStreamSourceFreq(1, D3DSTREAMSOURCE_INSTANCEDATA | 1u);
				device.DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2);
			}
			if (api)
				api->SetHazeByVertex(false);
			device.SetStreamSourceFreq(0, 1);
			device.SetStreamSourceFreq(1, 1);
			device.SetStreamSource(1, nullptr, 0, 0);
		});
	}
}
