"""Dovakarn (2026-12-23): builds and runs card-cuts.cpp, then plants faults in a copy of CardCuts.h, each of which it has to find.
python tools/dovakarn-tests/card-cuts.py"""
import planted

FAULTS = {
    'left out although it is on': ('return a_on || a_effects ||', 'return (a_on && false) || a_effects ||'),
    'left out although ENB effects read it': ('return a_on || a_effects ||', 'return a_on || (a_effects && false) ||'),
    'the switch does nothing': (' || !on.iblOnlyWhenOn', ''),
    'the server wins over the player': ('Whole(a_own, a_key, DovakarnShadows::Reader::Whole(a_server, a_key, a_missing))', 'Whole(a_server, a_key, DovakarnShadows::Reader::Whole(a_own, a_key, a_missing))'),
    'the server is not asked': ('DovakarnShadows::Reader::Whole(a_server, a_key, a_missing)', '(a_server ? a_missing : 0)'),
    'never read again': ('seen == DovakarnShadows::rereads)', 'seen != UINT32_MAX)'),
    'read every frame': ('seen = DovakarnShadows::rereads;', ''),
    'our pass runs without the denoiser': ('return a_denoiser && a_light', 'return (a_denoiser || true) && a_light'),
    'our pass runs without the light': ('a_denoiser && a_light &&', 'a_denoiser && (a_light || true) &&'),
    'our pass runs with mirrors': ('!a_mirrors', '(!a_mirrors || true)'),
    'our pass runs at half size': ('a_resolution == 0', 'a_resolution != 2'),
    'our pass runs with two radii': ('a_hollowsRadius == a_lightRadius', '(a_hollowsRadius == a_lightRadius || true)'),
    'our pass forgets the light from afar': ('a_fromAfar == 0.0f', '(a_fromAfar == 0.0f || true)'),
    'more far off than near by': (' && wanted < close', ''),
    'none at all far off': ('wanted > 0.0f && ', ''),
    'nonsense goes through': ('std::clamp(whole("SsgiFarSlices", 4), 0, 64)', 'whole("SsgiFarSlices", 4)'),
    'the distance is not read': ('whole("SsgiFarFrom", 12000)', '12000'),
    'the soft shadow map of any size': ('a_width == a_dots * 16', '(a_width == a_dots * 16 || true)'),
    'of one that is no square': ('a_width == a_height &&', '(a_width == a_height || true) &&'),
    'the soft shadow map cannot be turned off': ('on.softShadowLess && ', ''),
    'its switch is not read': ('whole("SoftShadowLess", 1)', '1'),
    'off without a file': ('whole("IblOnlyWhenOn", 1)', 'whole("IblOnlyWhenOn", 0)'),
}

planted.main('Dovakarn/CardCuts.h', 'card-cuts.cpp', FAULTS)
