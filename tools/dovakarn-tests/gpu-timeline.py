"""Dovakarn (2026-12-23): builds and runs gpu-timeline.cpp (on this PC's graphics card), then plants faults in a copy of the timeline,
each of which it has to find.   python tools/dovakarn-tests/gpu-timeline.py"""
import planted

FAULTS = {
    'a time goes to the part after it': ('const auto& mark = slot.marks[i - 1];', 'const auto& mark = slot.marks[i];'),
    'the same part twice in a row is cut in two': ('slot.marks[slot.used - 1].part == a_part', 'slot.marks[slot.used - 1].part == UINT32_MAX'),
    'the end of a frame is not marked': ("Stamp(slot, UINT32_MAX);  // (there is always room for this one)", ''),
    'a full frame loses its end': ('if (slot.used >= kMostMarks) {', 'if (slot.used >= kMostMarks) {\n\t\t\t\tslot.used = kMostMarks / 2;'),
    'marks without room are not told': ('++slot.left;', ''),
    'a slot under way is used again': ('if (slot.underWay || (', 'if (('),
    'the clock is taken for another': ('1000.0 / static_cast<double>(clock.Frequency)', '1000.0 / 3.0e9'),
    'dots and triangles are mixed up': ('span.triangles = seen.CPrimitives;', 'span.triangles = seen.PSInvocations;'),
    'the counting runs on past its part': ('context->End(going);', '(void)going;'),
    'the tag gets lost': ('a_out.tag = slot.tag;', 'a_out.tag = 0;'),
    'the extra gets lost': ('a_out.extra = slot.extra;', 'a_out.extra = 0;'),
}

planted.main('Dovakarn/GpuTimeline.h', 'gpu-timeline.cpp', FAULTS)
