"""Dovakarn (2026-12-23): builds and runs keep-busy.cpp (on this PC's graphics card), then plants faults in a copy of KeepBusy.h, each of
which it has to find.   python tools/dovakarn-tests/keep-busy.py"""
import planted

FAULTS = {
    'the load is never handed over': ('a_context->Dispatch(now, 1, 1);', ''),
    'the load does not follow the wait': ('kWantedMs - a_ms;', '0 * a_ms + 0.01;'),
    'the load grows when it should shrink': ('kWantedMs - a_ms;', 'a_ms - kWantedMs;'),
    'the load has no upper end': ('0.0, kMostMs);', '0.0, 1e9);'),
    'the card is never asked how fast it is': ('groupsPerMs += (', 'groupsPerMs += 0 * ('),
    'the shader that was bound is gone': ('a_context->CSSetShader(shader.get(), nullptr, 0);', 'a_context->CSSetShader(nullptr, nullptr, 0);'),
    'the view that was bound is gone': ('ID3D11UnorderedAccessView* before = view.get();', 'ID3D11UnorderedAccessView* before = nullptr;'),
    'it wants far too long a wait': ('kWantedMs = 4.0', 'kWantedMs = 14.0'),
    'it is content with no wait': ('kWantedMs = 4.0', 'kWantedMs = 0.0'),
}

planted.main('Dovakarn/KeepBusy.h', 'keep-busy.cpp', FAULTS)
