#include "gmx/engine/origin_encoding_patch.h"

#include "gmx/activation.h"
#include "gmx/engine/bit_buffer.h"
#include "gmx/engine/double_queries.h"
#include "gmx/engine/origin_encoding_sites.h"
#include "gmx/hooking/detour.h"
#include "gmx/log.h"
#include "gmx/memory/image_search.h"
#include "gmx/mirror/mirror.h"
#include "gmx/platform/process.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#include <bit>
#include <cstring>
#include <format>
#include <mutex>
#include <ranges>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gmx::engine
{
	namespace
	{
		// g_PropTypeFns' rows GMX changes, by their GetTypeNameString
		constexpr std::string_view RowNames[] = {"DPT_Vector", "DPT_Float"};
		enum Row
		{
			VectorRow = 0,
			FloatRow = 1,
		};

		/// SendProp's flags: SPROP_NORMAL
		constexpr std::uint32_t FlagNormal = 1u << 5;

		/// What a prop is to GMX. Stock props keep stock encoding
		enum class Kind : std::int8_t
		{
			Stock,
			/// An entity's m_vecOrigin, world unless parented
			EntityOrigin,
			/// A world position: effects, beams, ragdoll bones
			Position,
			/// From the entity it's on, which for the world is anywhere in it: a rope's ends. Stock's wraps at 16384
			Offset,
			/// Where a beam entity ends, world unless parented as its origin is
			EntityEnd,
			/// One axis of a world position sent as three floats
			Axis0,
			Axis1,
			Axis2,
		};

		constexpr std::string_view EntityOriginName = "m_vecOrigin";
		constexpr std::string_view PositionNames[] = {"m_vecStart", "m_vecEnd", "m_vecStartPoint", "m_vecEndPoint", "m_vecPos", "m_vStart"};
		constexpr std::string_view EntityEndName = "m_vecEndPos";
		constexpr std::string_view OffsetNames[] = {"m_vecStartOffset", "m_vecEndOffset"};
		constexpr std::string_view PositionPrefixes[] = {"m_ragPos["};
		constexpr std::string_view AxisPrefixes[] = {"m_vOrigin[", "m_vStart[", "m_vecOrigin["};

		/// CRecvProxyData, as FastCopy fills it: a buffer for one is this big
		constexpr std::size_t RecvProxyDataSize = 0x28;
		/// DVariant's types
		constexpr int VariantFloat = 1;
		constexpr int VariantVector = 2;

		constexpr int AxisBits = 64;
		/// Server doubles for positions it sent lately, by their floats
		constexpr std::size_t RecentDoubles = 64;

		using EncodeFn = void (*)(const std::byte* object, const float* value, const std::byte* prop, std::byte* out, int objectId);
		using DecodeFn = void (*)(std::byte* info);
		using CompareFn = int (*)(const std::byte* prop, std::byte* first, std::byte* second);
		using IsZeroFn = bool (*)(const std::byte* prop, std::byte* in);
		using SkipFn = void (*)(const std::byte* prop, std::byte* in);
		using ProxyFn = void (*)(std::byte* info, void* object, void* field);
		using SendProxyFn = void (*)(const std::byte* prop, const std::byte* object, const std::byte* field, std::byte* out, int element,
			int objectId);
		using FastCopyFn = void (*)(const std::byte* sendProp, const std::byte* recvProp, const std::byte* sendData, std::byte* recvData,
			int objectId);

		struct Originals
		{
			EncodeFn encode = nullptr;
			DecodeFn decode = nullptr;
			CompareFn compare = nullptr;
			IsZeroFn isZero = nullptr;
			SkipFn skip = nullptr;
			FastCopyFn fastCopy = nullptr;
		};

		/// The game's numbers the hooks use (origin_encoding_sites.h), for this build: g_PropTypeFns' columns, then
		/// SendProp's, DecodeInfo's, RecvProp's and CRecvProxyData's fields
		struct Layout
		{
			std::size_t rowFunctions = 0;
			std::size_t encode = 0;
			std::size_t decode = 0;
			std::size_t compareDeltas = 0;
			std::size_t fastCopy = 0;
			std::size_t typeName = 0;
			std::size_t isEncodedZero = 0;
			std::size_t skipProp = 0;
			std::ptrdiff_t propName = 0;
			std::ptrdiff_t propFlags = 0;
			std::ptrdiff_t sendPropProxy = 0;
			std::ptrdiff_t propOffset = 0;
			std::ptrdiff_t decodeRecvProp = 0;
			std::ptrdiff_t decodeValue = 0;
			std::ptrdiff_t decodeObjectId = 0;
			std::ptrdiff_t decodeStruct = 0;
			std::ptrdiff_t decodeData = 0;
			std::ptrdiff_t decodeSendProp = 0;
			std::ptrdiff_t decodeIn = 0;
			std::ptrdiff_t recvPropProxy = 0;
			std::ptrdiff_t recvPropOffset = 0;
			std::ptrdiff_t proxyDataType = 0;
			std::ptrdiff_t proxyDataElement = 0;
		};

		std::expected<Layout, std::string> ResolveLayout()
		{
			Layout layout;
			std::string missing;
			auto take = [&missing](const auto& value, auto& into) {
				if (auto got = value.Get())
					into = *got;
				else if (missing.empty())
					missing = got.error();
			};
			take(sites::PropTypeRowFunctions, layout.rowFunctions);
			take(sites::PropTypeEncode, layout.encode);
			take(sites::PropTypeDecode, layout.decode);
			take(sites::PropTypeCompareDeltas, layout.compareDeltas);
			take(sites::PropTypeFastCopy, layout.fastCopy);
			take(sites::PropTypeTypeName, layout.typeName);
			take(sites::PropTypeIsEncodedZero, layout.isEncodedZero);
			take(sites::PropTypeSkipProp, layout.skipProp);
			take(sites::SendPropName, layout.propName);
			take(sites::SendPropFlags, layout.propFlags);
			take(sites::SendPropProxy, layout.sendPropProxy);
			take(sites::SendPropOffset, layout.propOffset);
			take(sites::DecodeRecvProp, layout.decodeRecvProp);
			take(sites::DecodeValue, layout.decodeValue);
			take(sites::DecodeObjectId, layout.decodeObjectId);
			take(sites::DecodeStruct, layout.decodeStruct);
			take(sites::DecodeData, layout.decodeData);
			take(sites::DecodeSendProp, layout.decodeSendProp);
			take(sites::DecodeIn, layout.decodeIn);
			take(sites::RecvPropProxy, layout.recvPropProxy);
			take(sites::RecvPropOffset, layout.recvPropOffset);
			take(sites::ProxyDataType, layout.proxyDataType);
			take(sites::ProxyDataElement, layout.proxyDataElement);
			if (!missing.empty())
				return std::unexpected(missing);
			return layout;
		}

		struct State
		{
			Layout layout;
			std::atomic<bool> wide = false;
			std::atomic<OriginProvider> provider = nullptr;
			std::array<Originals, 2> rows;
			std::mutex mutex;
			std::unordered_map<const std::byte*, Kind> props;
			std::unordered_map<int, ReceivedOrigin> received;
			std::unordered_map<int, ReceivedOrigin> receivedEnds;
			std::array<std::pair<math::Vector3f, math::Vector3d>, RecentDoubles> recent{};
			std::atomic<FieldProvider> fieldProvider = nullptr;
			std::size_t nextRecent = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		const Layout& Offsets()
		{
			return Current().layout;
		}

		template <class T>
		T& At(std::byte* base, std::ptrdiff_t offset)
		{
			return *reinterpret_cast<T*>(base + offset);
		}

		template <class T>
		T At(const std::byte* base, std::ptrdiff_t offset)
		{
			T value;
			std::memcpy(&value, base + offset, sizeof(value));
			return value;
		}

		bool StartsWith(std::string_view text, std::string_view prefix)
		{
			return text.substr(0, prefix.size()) == prefix;
		}

		Kind Classify(const std::byte* prop, Row row)
		{
			auto* text = At<const char*>(prop, Offsets().propName);
			if (!text || (At<std::uint32_t>(prop, Offsets().propFlags) & FlagNormal))
				return Kind::Stock;
			std::string_view name(text);
			if (row == VectorRow)
			{
				if (name == EntityOriginName)
					return Kind::EntityOrigin;
				if (name == EntityEndName)
					return Kind::EntityEnd;
				for (auto position : PositionNames)
				{
					if (name == position)
						return Kind::Position;
				}
				for (auto offset : OffsetNames)
				{
					if (name == offset)
						return Kind::Offset;
				}
				for (auto prefix : PositionPrefixes)
				{
					if (StartsWith(name, prefix))
						return Kind::Position;
				}
				return Kind::Stock;
			}
			for (auto prefix : AxisPrefixes)
			{
				if (StartsWith(name, prefix) && name.size() == prefix.size() + 2 && name.back() == ']' && name[prefix.size()] >= '0' &&
					name[prefix.size()] <= '2')
					return static_cast<Kind>(static_cast<int>(Kind::Axis0) + (name[prefix.size()] - '0'));
			}
			return Kind::Stock;
		}

		/// What GMX makes of a prop, while wide
		Kind KindOf(const std::byte* prop, Row row)
		{
			auto& state = Current();
			if (!state.wide || !prop)
				return Kind::Stock;
			std::scoped_lock lock(state.mutex);
			auto [found, added] = state.props.try_emplace(prop, Kind::Stock);
			if (added)
				found->second = Classify(prop, row);
			return found->second;
		}

		int AxisOf(Kind kind)
		{
			return static_cast<int>(kind) - static_cast<int>(Kind::Axis0);
		}

		constexpr int Axes(Row row)
		{
			return row == VectorRow ? 3 : 1;
		}

		SentOrigin ReadWide(std::byte* in, int axes)
		{
			SentOrigin sent;
			sent.world = ReadBits(in, 1) != 0;
			for (int axis = 0; axis < axes; ++axis)
				sent.value[axis] = std::bit_cast<double>(ReadBits(in, AxisBits));
			return sent;
		}

		math::Vector3f InClientFrame(const SentOrigin& sent)
		{
			auto frame = ClientFrame();
			if (!sent.world || !frame)
				return mirror::Narrow(sent.value);
			return mirror::Narrow(sent.value - *frame);
		}

		/// The double a recent position was, by its floats
		std::optional<math::Vector3d> Recent(State& state, const math::Vector3f& floats)
		{
			std::scoped_lock lock(state.mutex);
			for (std::size_t i = 0; i < RecentDoubles; ++i)
			{
				const auto& [kept, sent] = state.recent[(state.nextRecent + RecentDoubles - 1 - i) % RecentDoubles];
				if (!(sent == math::Vector3d{}) && mirror::SameBits(kept, floats))
					return sent;
			}
			return std::nullopt;
		}

		/// A position the server worked out: in a frame its floats are relative to it, else maybe one it kept
		math::Vector3d Sent(const math::Vector3f& floats)
		{
			if (auto frame = ThreadFrame())
				return math::Vector3d(floats) + *frame;
			return Recent(Current(), floats).value_or(math::Vector3d(floats));
		}

		/// One axis of a position sent as floats: the whole vector is in the struct, the axis's float at the prop's offset
		double SentAxis(const std::byte* object, const std::byte* prop, float value, int axis)
		{
			if (auto frame = ThreadFrame())
				return static_cast<double>(value) + (*frame)[axis];
			if (!object)
				return value;
			const auto* field = object + At<int>(prop, Offsets().propOffset);
			math::Vector3f floats;
			std::memcpy(&floats, field - axis * static_cast<std::ptrdiff_t>(sizeof(float)), sizeof(floats));
			const float mine[3] = {floats.x, floats.y, floats.z};
			if (!mirror::SameBits(mine[axis], value))
				return value;
			return Sent(floats)[axis];
		}

		/// What the server module has the double of for a position prop
		std::optional<math::Vector3d> FieldDouble(const std::byte* object, const std::byte* prop, const math::Vector3f& floats)
		{
			auto provider = Current().fieldProvider.load();
			auto* name = At<const char*>(prop, Offsets().propName);
			if (!provider || !object || !name)
				return std::nullopt;
			return provider(object, name, floats);
		}

		/// What the server sends for a wide prop, from the floats its send proxy gave: an axis's in value[0]
		template <Row R>
		SentOrigin SentFor(Kind kind, const std::byte* object, const float* value, const std::byte* prop, int objectId)
		{
			if constexpr (R == FloatRow)
				return {.value = {SentAxis(object, prop, value[0], AxisOf(kind)), 0.0, 0.0}, .world = true};
			else
			{
				auto& state = Current();
				math::Vector3f floats{value[0], value[1], value[2]};
				if (kind == Kind::Offset)
					return {.value = math::Vector3d(floats), .world = false};
				std::optional<SentOrigin> sent;
				if (auto provider = state.provider.load(); provider && objectId >= 0 && (kind == Kind::EntityOrigin || kind == Kind::EntityEnd))
				{
					sent = provider(objectId, floats);
					// only whether it's parented, for the double is its origin's
					if (sent && kind == Kind::EntityEnd)
						sent->value = sent->world ? Sent(floats) : math::Vector3d(floats);
				}
				if (!sent && kind == Kind::Position && !ThreadFrame())
				{
					if (auto field = FieldDouble(object, prop, floats))
						sent = SentOrigin{.value = *field};
				}
				if (!sent)
					sent = SentOrigin{.value = Sent(floats)};
				return *sent;
			}
		}

		template <Row R>
		void EncodeHook(const std::byte* object, const float* value, const std::byte* prop, std::byte* out, int objectId)
		{
			auto& state = Current();
			auto kind = KindOf(prop, R);
			if (kind == Kind::Stock)
				return state.rows[R].encode(object, value, prop, out, objectId);
			auto sent = SentFor<R>(kind, object, value, prop, objectId);
			WriteBits(out, sent.world ? 1 : 0, 1);
			for (int axis = 0; axis < Axes(R); ++axis)
				WriteBits(out, std::bit_cast<std::uint64_t>(sent.value[axis]), AxisBits);
		}

		void Received(State& state, Kind kind, int index, std::ptrdiff_t field, const SentOrigin& sent, const math::Vector3f& floats)
		{
			if (index < 0 || (kind != Kind::EntityOrigin && kind != Kind::EntityEnd))
				return;
			std::scoped_lock lock(state.mutex);
			if (kind == Kind::EntityEnd)
			{
				state.receivedEnds[index] = {floats, sent.value, sent.world, field};
				return;
			}
			bool first = !state.received.contains(index);
			state.received[index] = {floats, sent.value, sent.world, field};
			static int logged = 0;
			const auto& value = sent.value;
			if (first && logged < 32 && std::max({std::abs(value.x), std::abs(value.y)}) > 1.0e6)
			{
				++logged;
				Log::Info("received entity {} at {:.6f} {:.6f} {:.6f}", index, value.x, value.y, value.z);
			}
		}

		template <Row R>
		void DecodeHook(std::byte* info)
		{
			auto& state = Current();
			const auto& layout = state.layout;
			auto kind = KindOf(At<const std::byte*>(info, layout.decodeSendProp), R);
			if (kind == Kind::Stock)
				return state.rows[R].decode(info);
			auto* in = At<std::byte*>(info, layout.decodeIn);
			if constexpr (R == FloatRow)
			{
				auto sent = ReadWide(in, 1);
				int axis = AxisOf(kind);
				auto frame = ClientFrame();
				double value = sent.value[0] - (sent.world && frame ? (*frame)[axis] : 0.0);
				float narrowed = mirror::Narrow(value);
				std::memcpy(info + layout.decodeValue, &narrowed, sizeof(narrowed));
			}
			else
			{
				auto sent = ReadWide(in, 3);
				auto floats = InClientFrame(sent);
				std::memcpy(info + layout.decodeValue, &floats, sizeof(floats));
				Received(state, kind, At<int>(info, layout.decodeObjectId),
					At<std::byte*>(info, layout.decodeData) - At<std::byte*>(info, layout.decodeStruct), sent, floats);
			}
			auto* recvProp = At<std::byte*>(info, layout.decodeRecvProp);
			if (recvProp)
				At<ProxyFn>(recvProp, layout.recvPropProxy)(info, At<void*>(info, layout.decodeStruct),
					At<void*>(info, layout.decodeData));
		}

		/// Singleplayer's backdoor: the server's entity straight into the client's, as a send and a receive in one would
		template <Row R>
		void FastCopyHook(const std::byte* sendProp, const std::byte* recvProp, const std::byte* sendData, std::byte* recvData, int objectId)
		{
			auto& state = Current();
			const auto& layout = state.layout;
			auto kind = KindOf(sendProp, R);
			if (kind == Kind::Stock || !recvProp)
				return state.rows[R].fastCopy(sendProp, recvProp, sendData, recvData, objectId);

			alignas(16) std::byte data[RecvProxyDataSize]{};
			At<const std::byte*>(data, layout.decodeRecvProp) = recvProp;
			At<int>(data, layout.proxyDataType) = R == VectorRow ? VariantVector : VariantFloat;
			At<int>(data, layout.proxyDataElement) = 0;
			At<int>(data, layout.decodeObjectId) = objectId;
			auto* value = data + layout.decodeValue;
			At<SendProxyFn>(const_cast<std::byte*>(sendProp), layout.sendPropProxy)(sendProp, sendData,
				sendData + At<int>(sendProp, layout.propOffset), value, 0, objectId);

			auto sent = SentFor<R>(kind, sendData, reinterpret_cast<const float*>(value), sendProp, objectId);
			if constexpr (R == FloatRow)
			{
				auto frame = ClientFrame();
				float narrowed = mirror::Narrow(sent.value[0] - (sent.world && frame ? (*frame)[AxisOf(kind)] : 0.0));
				std::memcpy(value, &narrowed, sizeof(narrowed));
			}
			else
			{
				auto floats = InClientFrame(sent);
				std::memcpy(value, &floats, sizeof(floats));
				Received(state, kind, objectId, At<int>(recvProp, layout.recvPropOffset), sent, floats);
			}
			auto proxy = At<ProxyFn>(recvProp, layout.recvPropProxy);
			proxy(data, recvData, recvData + At<int>(recvProp, layout.recvPropOffset));
		}

		template <Row R>
		int CompareHook(const std::byte* prop, std::byte* first, std::byte* second)
		{
			auto& state = Current();
			if (KindOf(prop, R) == Kind::Stock)
				return state.rows[R].compare(prop, first, second);
			bool differ = ReadBits(first, 1) != ReadBits(second, 1);
			for (int axis = 0; axis < Axes(R); ++axis)
				differ |= ReadBits(first, AxisBits) != ReadBits(second, AxisBits);
			return differ ? 1 : 0;
		}

		template <Row R>
		bool IsEncodedZeroHook(const std::byte* prop, std::byte* in)
		{
			auto& state = Current();
			if (KindOf(prop, R) == Kind::Stock)
				return state.rows[R].isZero(prop, in);
			auto value = ReadWide(in, Axes(R)).value;
			return value[0] == 0.0 && value[1] == 0.0 && value[2] == 0.0;
		}

		template <Row R>
		void SkipHook(const std::byte* prop, std::byte* in)
		{
			auto& state = Current();
			if (KindOf(prop, R) == Kind::Stock)
				return state.rows[R].skip(prop, in);
			ReadWide(in, Axes(R));
		}

		/// The row whose GetTypeNameString gives typeName: `lea rax, name` then `ret`
		std::expected<void**, std::string> FindRow(const ModuleImage& image, std::string_view typeName)
		{
			auto names = FindStrings(image, typeName);
			if (names.empty())
				return std::unexpected(std::format("no {} name", typeName));
			auto name = names.front();

			const auto* code = reinterpret_cast<const std::uint8_t*>(image.code.data());
			auto codeBase = reinterpret_cast<std::uintptr_t>(image.code.data());
			std::uintptr_t nameFunction = 0;
			for (std::size_t at = 0; at + 8 <= image.code.size(); ++at)
			{
				if (code[at] != 0x48 || code[at + 1] != 0x8D || code[at + 2] != 0x05 || code[at + 7] != 0xC3)
					continue;
				std::int32_t displacement;
				std::memcpy(&displacement, code + at + 3, sizeof(displacement));
				if (codeBase + at + 7 + displacement == name)
				{
					nameFunction = codeBase + at;
					break;
				}
			}
			if (!nameFunction)
				return std::unexpected(std::format("no GetTypeNameString for {}", typeName));

			const auto& layout = Offsets();
			for (auto* word : FindWords(image, nameFunction))
			{
				auto rowAt = reinterpret_cast<std::uintptr_t>(word - layout.typeName);
				if (!IsReadable(image, rowAt, layout.rowFunctions * sizeof(std::uintptr_t)))
					continue;
				auto** row = reinterpret_cast<void**>(rowAt);
				bool allCode = true;
				for (std::size_t f = 0; f < layout.rowFunctions; ++f)
				{
					auto address = reinterpret_cast<std::uintptr_t>(row[f]);
					allCode = allCode && address >= codeBase && address < codeBase + image.code.size();
				}
				if (allCode)
					return row;
			}
			return std::unexpected(std::format("no g_PropTypeFns row for {}", typeName));
		}

		template <Row R>
		std::expected<void, std::string> Swap(const ModuleImage& image)
		{
			auto row = FindRow(image, RowNames[R]);
			if (!row)
				return std::unexpected(row.error());
			auto& originals = Current().rows[R];
			void** functions = *row;
			const auto& column = Offsets();
			// swapped already: the row holds the hooks, not the originals
			if (functions[column.encode] == reinterpret_cast<void*>(&EncodeHook<R>))
				return {};
			originals.encode = reinterpret_cast<EncodeFn>(functions[column.encode]);
			originals.decode = reinterpret_cast<DecodeFn>(functions[column.decode]);
			originals.compare = reinterpret_cast<CompareFn>(functions[column.compareDeltas]);
			originals.isZero = reinterpret_cast<IsZeroFn>(functions[column.isEncodedZero]);
			originals.skip = reinterpret_cast<SkipFn>(functions[column.skipProp]);
			originals.fastCopy = reinterpret_cast<FastCopyFn>(functions[column.fastCopy]);
			auto put = [functions, originals, column](bool on) {
				functions[column.encode] = on ? reinterpret_cast<void*>(&EncodeHook<R>) : reinterpret_cast<void*>(originals.encode);
				functions[column.decode] = on ? reinterpret_cast<void*>(&DecodeHook<R>) : reinterpret_cast<void*>(originals.decode);
				functions[column.compareDeltas] = on ? reinterpret_cast<void*>(&CompareHook<R>) : reinterpret_cast<void*>(originals.compare);
				functions[column.isEncodedZero] = on ? reinterpret_cast<void*>(&IsEncodedZeroHook<R>) : reinterpret_cast<void*>(originals.isZero);
				functions[column.skipProp] = on ? reinterpret_cast<void*>(&SkipHook<R>) : reinterpret_cast<void*>(originals.skip);
				functions[column.fastCopy] = on ? reinterpret_cast<void*>(&FastCopyHook<R>) : reinterpret_cast<void*>(originals.fastCopy);
			};
			// g_PropTypeFns is in .data: written in place. The game decodes whatever server it's on, so there the hooks
			// stay (they're stock while origins aren't wide); srcds puts the originals back while GMX is off
			if (platform::IsDedicatedServer())
				OnGmxSwitch(put);
			else
				put(true);
			return {};
		}
	}

	namespace
	{
		struct LocalCopy
		{
			using InitFn = void (*)(const std::byte* sendTable, const void* sendProxies, void* recvTable, const void* recvProxies, int* slow,
				int* fast);
			std::optional<Detour> detour;
			InitFn original = nullptr;
			std::ptrdiff_t propType = 0;
			std::ptrdiff_t precalc = 0;
			std::ptrdiff_t props = 0;
			std::ptrdiff_t propCount = 0;
		};

		LocalCopy& Copying()
		{
			static LocalCopy copying;
			return copying;
		}

		/// Position props go through their proxies: without one while it sorts them, they aren't standard
		void InitFastCopyHook(const std::byte* sendTable, const void* sendProxies, void* recvTable, const void* recvProxies, int* slow, int* fast)
		{
			auto& copying = Copying();
			std::vector<std::pair<void**, void*>> hidden;
			if (const auto* precalc = At<const std::byte*>(sendTable, copying.precalc))
			{
				auto* const* props = At<std::byte* const*>(precalc, copying.props);
				for (int i = 0; i < At<int>(precalc, copying.propCount); ++i)
				{
					auto* prop = props[i];
					const int type = prop ? At<int>(prop, copying.propType) : 0;
					if ((type != VariantVector && type != VariantFloat) || Classify(prop, type == VariantVector ? VectorRow : FloatRow) == Kind::Stock)
						continue;
					auto** proxy = &At<void*>(prop, Offsets().sendPropProxy);
					hidden.emplace_back(proxy, std::exchange(*proxy, nullptr));
				}
			}
			copying.original(sendTable, sendProxies, recvTable, recvProxies, slow, fast);
			// a prop can be in there twice
			for (auto [proxy, original] : hidden | std::views::reverse)
				*proxy = original;
		}

		std::expected<void, std::string> HookLocalCopy(const ModuleImage& image)
		{
			auto& copying = Copying();
			for (auto [into, value] : {std::pair{&copying.propType, &sites::SendPropTypeOffset}, std::pair{&copying.precalc, &sites::SendTablePrecalc},
					 std::pair{&copying.props, &sites::PrecalcProps}, std::pair{&copying.propCount, &sites::PrecalcPropCount}})
			{
				auto got = value->Get();
				if (!got)
					return std::unexpected(got.error());
				*into = *got;
			}
			auto site = sites::InitFastCopy.Resolve(image);
			if (!site)
				return std::unexpected(site.error());
			auto detour = Detour::Create(reinterpret_cast<void*>(site->Address()), reinterpret_cast<void*>(&InitFastCopyHook));
			if (!detour)
				return std::unexpected(detour.error());
			copying.original = detour->Original<LocalCopy::InitFn>();
			if (auto enabled = detour->Enable(); !enabled)
				return enabled;
			copying.detour = std::move(*detour);
			return {};
		}
	}

	void SetOriginProvider(OriginProvider provider)
	{
		Current().provider = provider;
	}

	void SetWideOrigins(bool wide)
	{
		auto& state = Current();
		if (state.wide.exchange(wide) != wide)
			Log::Info("origins go {}", wide ? "wide, as doubles" : "stock");
		// a new connection's send props can land where another's were
		std::scoped_lock lock(state.mutex);
		state.props.clear();
		if (!wide)
		{
			state.received.clear();
			state.receivedEnds.clear();
		}
	}

	bool WideOrigins()
	{
		return Current().wide;
	}

	std::optional<ReceivedOrigin> LastReceivedOrigin(int entityIndex)
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		auto found = state.received.find(entityIndex);
		if (found == state.received.end())
			return std::nullopt;
		return found->second;
	}

	std::optional<ReceivedOrigin> LastReceivedEnd(int entityIndex)
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		auto found = state.receivedEnds.find(entityIndex);
		if (found == state.receivedEnds.end())
			return std::nullopt;
		return found->second;
	}

	void RenarrowReceived()
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		for (auto* all : {&state.received, &state.receivedEnds})
		{
			for (auto& [index, received] : *all)
				received.floats = InClientFrame({received.value, received.world});
		}
	}

	void ForgetReceived()
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		state.received.clear();
		state.receivedEnds.clear();
		state.props.clear();
	}

	void NoteSentDouble(const math::Vector3d& value)
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		state.recent[state.nextRecent++ % RecentDoubles] = {mirror::Narrow(value), value};
	}

	void SetFieldProvider(FieldProvider provider)
	{
		Current().fieldProvider = provider;
	}

	std::expected<void, std::string> OriginEncodingPatch::Apply(const ModuleImage& image)
	{
		auto layout = ResolveLayout();
		if (!layout)
			return std::unexpected(layout.error());
		Current().layout = *layout;
		if (!platform::IsDedicatedServer())
		{
			if (auto hooked = HookLocalCopy(image); !hooked)
				return hooked;
		}
		// both found before either is changed
		auto vectors = FindRow(image, RowNames[VectorRow]);
		if (!vectors)
			return std::unexpected(vectors.error());
		auto floats = FindRow(image, RowNames[FloatRow]);
		if (!floats)
			return std::unexpected(floats.error());
		if (auto swapped = Swap<VectorRow>(image); !swapped)
			return swapped;
		if (auto swapped = Swap<FloatRow>(image); !swapped)
			return swapped;
		// a level's doubles aren't the next one's
		OnGmxSwitch([](bool) {
			auto& state = Current();
			std::scoped_lock lock(state.mutex);
			state.recent = {};
			state.props.clear();
		});
		return {};
	}
}
