#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): joined grass on the graphics card, nothing of the game's in it: the store of all tufts and the list
// of what a draw takes from it. Used by GrassJoin.cpp, and by tools/grassjoin/join-test.cpp, which runs it without the game.
// Render thread only, but for Give.

#include "GrassJoinRules.h"

#include <DirectXPackedVector.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstring>

namespace DovakarnGrassJoin
{
	// A grass type's mesh 32 times over: a run of tufts is then drawn as one instance. Graphics cards take instances one by one, whatever
	// their size, and a tuft has a dozen corners
	class Mesh
	{
	public:
		static constexpr uint32_t kMostCorners = 65536 / Rules::kTuftsInRun;

		// False: too big, or the card would not. Then a tuft an instance, with the game's own mesh
		bool Make(ID3D11Device* a_device, const void* a_corners, uint32_t a_stride, uint32_t a_count, const uint16_t* a_indices, uint32_t a_indexCount)
		{
			if (!a_corners || !a_indices || !a_stride || !a_count || !a_indexCount || a_count > kMostCorners || a_indexCount > 1u << 20)
				return false;
			const std::size_t each = static_cast<std::size_t>(a_stride) * a_count;
			std::vector<std::byte> all(each * Rules::kTuftsInRun);
			std::vector<uint16_t> order(static_cast<std::size_t>(a_indexCount) * Rules::kTuftsInRun);
			for (uint32_t t = 0; t < Rules::kTuftsInRun; ++t) {
				std::memcpy(&all[t * each], a_corners, each);
				for (uint32_t i = 0; i < a_indexCount; ++i) {
					if (a_indices[i] >= a_count)
						return false;
					order[static_cast<std::size_t>(t) * a_indexCount + i] = static_cast<uint16_t>(a_indices[i] + t * a_count);
				}
			}
			const auto make = [&](const void* a_data, std::size_t a_bytes, UINT a_bind, ComPtr<ID3D11Buffer>& a_out) {
				const D3D11_BUFFER_DESC desc{ static_cast<UINT>(a_bytes), D3D11_USAGE_IMMUTABLE, a_bind, 0, 0, 0 };
				const D3D11_SUBRESOURCE_DATA data{ a_data, 0, 0 };
				return SUCCEEDED(a_device->CreateBuffer(&desc, &data, &a_out));
			};
			if (!make(all.data(), all.size(), D3D11_BIND_VERTEX_BUFFER, vertices) || !make(order.data(), order.size() * 2, D3D11_BIND_INDEX_BUFFER, indices))
				return false;
			corners = a_count;
			return true;
		}

		ID3D11Buffer* Vertices() const { return vertices.Get(); }
		ID3D11Buffer* Indices() const { return indices.Get(); }
		uint32_t Corners() const { return corners; }  // of one tuft; 0: not made

	private:
		template <class T>
		using ComPtr = Microsoft::WRL::ComPtr<T>;

		ComPtr<ID3D11Buffer> vertices, indices;
		uint32_t corners = 0;
	};

	class Store
	{
	public:
		static constexpr UINT kViews = 110;                  // vertex shader, t110 and t111: GrassJoin.hlsli
		static constexpr UINT kConstants = 7;                // the game's own slot for a group's number
		static constexpr uint32_t kFirstSize = 32 * 1024;    // runs: 32 MB
		static constexpr uint32_t kMostSize = 1024 * 1024;   // 1 GB, the most a view of 8 byte texels reaches
		static constexpr uint32_t kList = 1024 * 1024;       // runs a list may name before it starts again: about 15 frames of them
		static_assert(kMostSize <= Rules::kMostRuns);

		enum class Trouble
		{
			None,
			Full,    // of what it may take
			NoRoom,  // the card has none
		};

		// Where a shape's runs stand in the list
		struct Place
		{
			uint32_t first = 0;
			uint32_t round = 0;
		};

		static constexpr uint32_t kRank = 14;  // of a tuft's 16 numbers: InstanceData4.z

		uint32_t most = kMostSize;  // runs

		uint32_t Size() const { return gaps.Size(); }
		uint32_t Used() const { return gaps.Used(); }
		std::size_t Gaps() const { return gaps.Count(); }
		uint32_t Moves() const { return moves; }
		Trouble Refused() const { return refused; }
		// One run of zeros: bound where the game's draw wants a buffer of tufts, and never read (nothing is read past its end)
		ID3D11Buffer* Nothing() const { return nothing.Get(); }

		// Everything but the store itself. False: the card would not, and it is not asked again
		bool Open(ID3D11Device* a_device, ID3D11DeviceContext* a_context)
		{
			if (context)
				return true;
			if (dead)
				return false;
			device = a_device;
			D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
			adds = SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options))) && options.MapNoOverwriteOnDynamicBufferSRV;
			const std::array<std::byte, Rules::kRunBytes> zeros{};
			list = MakeBuffer(kList * 4, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE);
			constants = MakeBuffer(32, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER);
			nothing = MakeBuffer(Rules::kRunBytes, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, zeros.data());
			listView = list ? MakeView(list.Get(), DXGI_FORMAT_R32_UINT, kList) : nullptr;
			if (list && constants && nothing && listView) {
				context = a_context;
				return true;
			}
			Close();
			dead = true;
			return false;
		}

		// All of it back to the card
		void Close()
		{
			Drop();
			list = constants = nothing = nullptr;
			listView = nullptr;
			context = nullptr;
			started = false;
			NextRound();
		}

		// The store alone, whatever is in it
		void Drop()
		{
			if (context) {
				ID3D11ShaderResourceView* const none[2]{};
				context->VSSetShaderResources(kViews, 2, none);
			}
			tufts = nullptr;
			tuftsView = nullptr;
			gaps.Clear();
			refused = Trouble::None;
		}

		// Copies a group's tufts in: in the order they are let go with distance (Rules::Spread; a_type tells grass types apart), each with
		// its place in it, 0 to 1, in a number the game leaves empty; the last run filled up with zeros. Returns its first run; nothing if
		// there is no room (Refused)
		std::optional<uint32_t> Put(const void* a_tufts, uint32_t a_count, uint32_t a_type)
		{
			const uint32_t runs = Rules::RunsFor(a_count);
			auto start = gaps.Take(runs);
			if (!start && Grow(runs))
				start = gaps.Take(runs);
			if (!start)
				return std::nullopt;
			const auto* from = static_cast<const uint16_t*>(a_tufts);
			spread.Order(from, a_count, a_type, order);
			sorted.assign(static_cast<std::size_t>(runs) * Rules::kRunBytes / 2, 0);
			for (uint32_t i = 0; i < a_count; ++i) {
				uint16_t* tuft = &sorted[i * 16ull];
				std::memcpy(tuft, from + order[i] * 16ull, Rules::kTuftBytes);
				tuft[kRank] = DirectX::PackedVector::XMConvertFloatToHalf((static_cast<float>(i) + 0.5f) / static_cast<float>(a_count));
			}
			const D3D11_BOX to{ *start * Rules::kRunBytes, 0, 0, (*start + runs) * Rules::kRunBytes, 1, 1 };
			context->UpdateSubresource(tufts.Get(), 0, &to, sorted.data(), 0, 0);
			return start;
		}

		// Any thread, one at a time
		void Give(uint32_t a_first, uint32_t a_runs)
		{
			gaps.Give(a_first, a_runs);
			refused = Trouble::None;
		}

		// Far bigger than what is in it
		bool Wide() const { return Size() && (!Used() || (Size() > 2 * kFirstSize && Used() < Size() / 3)); }

		// A store as big as what is in it needs. a_each calls what it is given for all that is in the store: (first run, runs), the first
		// run is changed to where it lies now. Every list written before is then wrong
		template <class Each>
		bool Shrink(Each&& a_each)
		{
			const uint32_t size = std::max(kFirstSize, Used() + Used() / 2);
			auto made = MakeStore(size);
			if (!made.second)
				return false;
			Rules::Gaps fresh;
			fresh.Grow(size);
			a_each([&](uint32_t& a_first, uint32_t a_runs) {
				const uint32_t start = *fresh.Take(a_runs);  // from one gap, one after the other: it always fits
				const D3D11_BOX from{ a_first * Rules::kRunBytes, 0, 0, (a_first + a_runs) * Rules::kRunBytes, 1, 1 };
				context->CopySubresourceRegion(made.first.Get(), 0, start * Rules::kRunBytes, 0, 0, tufts.Get(), 0, &from);
				a_first = start;
			});
			Drop();
			tufts = std::move(made.first);
			tuftsView = std::move(made.second);
			gaps = std::move(fresh);
			++moves;
			return true;
		}

		// Puts runs (Rules::PackRun) into the list, unless they still stand there
		bool List(const std::vector<uint32_t>& a_runs, Place& a_place)
		{
			if (a_place.round == round)
				return true;
			const auto size = static_cast<uint32_t>(a_runs.size());
			if (size > kList)
				return false;
			const bool again = !adds || !started || size > kList - at;
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(context->Map(list.Get(), 0, again ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped)))
				return false;
			if (again) {
				at = 0;
				started = true;
				NextRound();
			}
			std::memcpy(static_cast<uint32_t*>(mapped.pData) + at, a_runs.data(), size * sizeof(uint32_t));
			context->Unmap(list.Get(), 0);
			a_place = { at, round };
			at += size;
			return true;
		}

		// What GrassJoin.hlsli reads, for a draw of the runs in this place: an instance each with a mesh of 32 tufts (a_corners of one of
		// them), 32 instances each with the game's own (a_corners 0). a_wider: how much wider the tufts that are
		// left stand, 0 not at all, 1 the square root of what is missing
		bool Bind(const Place& a_place, uint32_t a_corners, float a_from, float a_least, float a_wider)
		{
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(context->Map(constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				return false;
			const struct
			{
				uint32_t first;
				float from2, least, wider;
				uint32_t tuftsEach;
				float tuftsPerCorner, pad[2];
			} data{ a_place.first, a_from > 0 ? a_from * a_from : 1e30f, a_least, a_wider, a_corners ? Rules::kTuftsInRun : 1, a_corners ? 1.0f / static_cast<float>(a_corners) : 0, {} };
			static_assert(sizeof(data) == 32);
			std::memcpy(mapped.pData, &data, sizeof(data));
			context->Unmap(constants.Get(), 0);
			ID3D11ShaderResourceView* const views[]{ tuftsView.Get(), listView.Get() };
			context->VSSetShaderResources(kViews, 2, views);
			context->VSSetConstantBuffers(kConstants, 1, constants.GetAddressOf());
			return true;
		}

	private:
		template <class T>
		using ComPtr = Microsoft::WRL::ComPtr<T>;

		ComPtr<ID3D11Buffer> MakeBuffer(uint32_t a_bytes, D3D11_USAGE a_usage, UINT a_bind, const void* a_data = nullptr)
		{
			D3D11_BUFFER_DESC desc{};
			desc.ByteWidth = a_bytes;
			desc.Usage = a_usage;
			desc.BindFlags = a_bind;
			desc.CPUAccessFlags = a_usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0;
			const D3D11_SUBRESOURCE_DATA data{ a_data, 0, 0 };
			ComPtr<ID3D11Buffer> made;
			return SUCCEEDED(device->CreateBuffer(&desc, a_data ? &data : nullptr, &made)) ? made : nullptr;
		}
		ComPtr<ID3D11ShaderResourceView> MakeView(ID3D11Buffer* a_buffer, DXGI_FORMAT a_format, uint32_t a_elements)
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
			desc.Format = a_format;
			desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			desc.Buffer.NumElements = a_elements;
			ComPtr<ID3D11ShaderResourceView> made;
			return SUCCEEDED(device->CreateShaderResourceView(a_buffer, &desc, &made)) ? made : nullptr;
		}
		std::pair<ComPtr<ID3D11Buffer>, ComPtr<ID3D11ShaderResourceView>> MakeStore(uint32_t a_runs)
		{
			auto made = MakeBuffer(a_runs * Rules::kRunBytes, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE);
			auto view = made ? MakeView(made.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, a_runs * Rules::kTuftsInRun * 4) : nullptr;
			return { made, view };
		}

		// More room, what is in it stays where it is
		bool Grow(uint32_t a_runs)
		{
			if (refused != Trouble::None)
				return false;
			const uint32_t had = Size();
			const auto size = static_cast<uint32_t>(std::min<uint64_t>(std::max<uint64_t>({ kFirstSize, had + had / 2ull, had + 0ull + a_runs }), std::min(most, kMostSize)));
			if (size < had || size - had < a_runs) {
				refused = Trouble::Full;
				return false;
			}
			auto made = MakeStore(size);
			if (!made.second) {
				refused = Trouble::NoRoom;
				return false;
			}
			if (tufts) {
				const D3D11_BOX all{ 0, 0, 0, had * Rules::kRunBytes, 1, 1 };
				context->CopySubresourceRegion(made.first.Get(), 0, 0, 0, 0, tufts.Get(), 0, &all);
			}
			tufts = std::move(made.first);
			tuftsView = std::move(made.second);
			gaps.Grow(size);
			++moves;
			return true;
		}

		void NextRound()
		{
			if (++round == 0)
				round = 1;
		}

		ID3D11Device* device = nullptr;
		ID3D11DeviceContext* context = nullptr;
		ComPtr<ID3D11Buffer> tufts, list, constants, nothing;
		ComPtr<ID3D11ShaderResourceView> tuftsView, listView;
		Rules::Gaps gaps;
		Rules::Spread spread;
		std::vector<uint32_t> order;
		std::vector<uint16_t> sorted;
		uint32_t at = 0, round = 1, moves = 0;
		bool adds = false;  // the list may be added to while the card reads what stands before
		bool started = false;
		bool dead = false;
		Trouble refused = Trouble::None;
	};
}
