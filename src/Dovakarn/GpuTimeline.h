#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): time stamps in the graphics card's work, laid end to end. Direct3D 11 only, nothing of the game in it
// (tools/dovakarn-tests/gpu-timeline.cpp tries it on a real card).
//
// A frame is a row of marks: each says "from here on it is part N". The time between two marks is the first one's. Nothing here ever
// waits for the card: a frame is read when it is finished, a few frames later, and when all slots are still under way a frame is left out.
// With counting on, the triangles and the shaded dots between two marks are asked for as well (dearer: only when wanted).

#include <d3d11.h>
#include <winrt/base.h>

#include <array>
#include <cstdint>
#include <vector>

namespace DovakarnShadows::Gpu
{
	class Timeline
	{
	public:
		static constexpr uint32_t kSlots = 8;        // frames under way at once
		static constexpr uint32_t kMostMarks = 3000;  // in one frame; what comes after stays with the last part that got one

		struct Span
		{
			uint32_t part;
			double ms;
			uint64_t triangles;  // that reached the screen's edge test (after culling), 0 when not counted
			uint64_t dots;       // pixel shader runs, 0 when not counted
		};
		struct Frame
		{
			std::vector<Span> spans;
			double ms = 0;       // first mark to last
			uint64_t tag = 0;    // what Begin was given
			uint32_t extra = 0;  // what End was given
			uint32_t marks = 0;
			uint32_t left = 0;  // changes that found no room (a change back to the part it believes in needs none)
		};

		void Start(ID3D11Device* a_device, ID3D11DeviceContext* a_context)
		{
			device = a_device;
			context = a_context;
		}

		bool Recording() const { return recording; }
		bool Ready() const { return device && context; }

		// A new frame; a_part is what it begins with. False: every slot is still under way, this frame is left out.
		bool Begin(uint32_t a_part, uint64_t a_tag, bool a_count)
		{
			if (!Ready() || recording)
				return false;
			auto& slot = slots[write];
			if (slot.underWay || (!slot.disjoint && !Make(D3D11_QUERY_TIMESTAMP_DISJOINT, slot.disjoint)))
				return false;
			slot.used = 0;
			slot.left = 0;
			slot.tag = a_tag;
			slot.count = a_count;
			context->Begin(slot.disjoint.get());
			recording = true;
			Mark(a_part);
			return true;
		}

		// From here on it is a_part
		void Mark(uint32_t a_part)
		{
			if (!recording)
				return;
			auto& slot = slots[write];
			if (slot.used && slot.marks[slot.used - 1].part == a_part)
				return;
			if (slot.used >= kMostMarks) {
				++slot.left;
				return;
			}
			Stamp(slot, a_part);
		}

		// The frame is over
		void End(uint32_t a_extra)
		{
			if (!recording)
				return;
			auto& slot = slots[write];
			Stamp(slot, UINT32_MAX);  // (there is always room for this one)
			context->End(slot.disjoint.get());
			slot.extra = a_extra;
			slot.underWay = true;
			recording = false;
			write = (write + 1) % kSlots;
		}

		// The oldest frame that is finished, or false. a_out keeps its memory from call to call.
		bool Take(Frame& a_out)
		{
			auto& slot = slots[read];
			if (!slot.underWay)
				return false;
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
			if (Get(slot.disjoint.get(), clock) != S_OK)
				return false;
			// (the clock's answer comes last, so everything before it is there; a failure drops the frame, never waits)
			slot.underWay = false;
			read = (read + 1) % kSlots;
			a_out.spans.clear();
			a_out.ms = 0;
			a_out.tag = slot.tag;
			a_out.extra = slot.extra;
			a_out.marks = slot.used;
			a_out.left = slot.left;
			if (clock.Disjoint || !clock.Frequency)
				return true;  // the card changed its pace in this frame: no spans, the caller sees it is empty
			const double toMs = 1000.0 / static_cast<double>(clock.Frequency);
			uint64_t before = 0, first = 0;
			for (uint32_t i = 0; i < slot.used; ++i) {
				uint64_t now = 0;
				if (Get(slot.marks[i].time.get(), now) != S_OK) {
					a_out.spans.clear();
					a_out.ms = 0;
					return true;
				}
				if (i == 0) {
					first = now;
				} else {
					const auto& mark = slot.marks[i - 1];
					Span span{ mark.part, now > before ? static_cast<double>(now - before) * toMs : 0.0, 0, 0 };
					D3D11_QUERY_DATA_PIPELINE_STATISTICS seen{};
					if (slot.count && mark.counts && Get(mark.counts.get(), seen) == S_OK) {
						span.triangles = seen.CPrimitives;
						span.dots = seen.PSInvocations;
					}
					a_out.spans.push_back(span);
				}
				before = now;
			}
			a_out.ms = before > first ? static_cast<double>(before - first) * toMs : 0.0;
			return true;
		}

	private:
		struct MarkQuery
		{
			winrt::com_ptr<ID3D11Query> time;
			winrt::com_ptr<ID3D11Query> counts;
			uint32_t part = 0;
		};
		struct Slot
		{
			winrt::com_ptr<ID3D11Query> disjoint;
			std::vector<MarkQuery> marks;  // grows to what the busiest frame needed
			uint32_t used = 0;
			uint32_t left = 0;
			uint32_t extra = 0;
			uint64_t tag = 0;
			bool count = false;
			bool underWay = false;
		};

		bool Make(D3D11_QUERY a_kind, winrt::com_ptr<ID3D11Query>& a_out) const
		{
			const D3D11_QUERY_DESC desc{ a_kind, 0 };
			return SUCCEEDED(device->CreateQuery(&desc, a_out.put()));
		}
		template <class T>
		HRESULT Get(ID3D11Query* a_query, T& a_out) const
		{
			return context->GetData(a_query, &a_out, sizeof(T), D3D11_ASYNC_GETDATA_DONOTFLUSH);
		}
		void Stamp(Slot& a_slot, uint32_t a_part)
		{
			if (a_slot.used >= a_slot.marks.size())
				a_slot.marks.resize(a_slot.used + 64);
			if (a_slot.count && a_slot.used) {
				if (auto* going = a_slot.marks[a_slot.used - 1].counts.get())
					context->End(going);
			}
			auto& mark = a_slot.marks[a_slot.used];
			if (!mark.time && !Make(D3D11_QUERY_TIMESTAMP, mark.time))
				return;
			context->End(mark.time.get());
			mark.part = a_part;
			if (a_slot.count && a_part != UINT32_MAX && (mark.counts || Make(D3D11_QUERY_PIPELINE_STATISTICS, mark.counts)))
				context->Begin(mark.counts.get());
			++a_slot.used;
		}

		ID3D11Device* device = nullptr;
		ID3D11DeviceContext* context = nullptr;
		std::array<Slot, kSlots> slots{};
		uint32_t write = 0;
		uint32_t read = 0;
		bool recording = false;
	};
}
