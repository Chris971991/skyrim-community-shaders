"""Dovakarn (2026-12-23): builds and runs far-once.cpp, then plants faults in a copy of the rules, each of which it has to find.
   python tools/dovakarn-tests/far-once.py"""
import planted

FAULTS = {
    'the lit shader does not cut the holes': ('((a_number - kLitBase) | kCutsHoles) + kLitBase', '((a_number - kLitBase) | 0u) + kLitBase'),
    'the flag goes into the sum, not into the flags': ('((a_number - kLitBase) | kCutsHoles) + kLitBase', 'a_number | kCutsHoles'),
    'far land asks for a shader that is not there': ('if ((a_shape.flags & kLand) || !(a_shape.alphaFlags', 'if (!(a_shape.alphaFlags'),
    'the lit side does not know what was left out': ('&& Chosen(a_mode, a_shape) ? kMarkOwnDepth : a_mark;', '&& Chosen(a_mode, a_shape) ? a_mark : a_mark;'),
    'the mark of things without a far flag is forgotten': (' || a_mark == kMarkPlain ||', ' ||'),
    'switching off leaves our mark on a kept pass': ('return a_mark == kMarkOwnDepth && !(a_shape.flags & kLand) && !Chosen(a_mode, a_shape);', 'return a_mark == kMarkOwnDepth && (a_shape.flags & kLand) && !Chosen(a_mode, a_shape);'),
    'a near shape that reads the shadow mask is left out': ('a_shape.block && !(a_shape.flags & kReceivesShadows) &&', 'a_shape.block &&'),
    'everything near is left out': ('return a_shape.block && ', 'return '),
    'a shape Terrain Blending draws later is left out': ('kRefracts | kBlendsLate | kTrees)', 'kRefracts | kTrees)'),
    'mode 1 takes the rocks too': ('return a_mode >= Mode::Objects;', 'return true;'),
    'mode 2 takes the trees too': ('&& a_mode >= Mode::All;', '&& a_mode >= Mode::Objects;'),
    'a shape that fades with a dot pattern is left out': (' && a_shape.alpha >= 1.0f;', ';'),
    'off is not off': ('if (a_mode == Mode::Off || ', 'if ('),
    'HD far objects are forgotten': ('(1ull << 34) | (1ull << 63);      ', '(1ull << 34);      '),
    'the look forgets the flag for holes': ('kLitBase + (kPlainLit | kCutsHoles) : a_number;', 'kLitBase + kPlainLit : a_number;'),
    'the look takes far rocks and land too': ('return !(a_shape.flags & (kLand | kObjects)) && (a_shape.alphaFlags', 'return (a_shape.alphaFlags'),
    'the look asks for shaders that are not there': ('return a_look && a_number == kLitBase + kPlainLit && ForLook(a_mode, a_shape) ? kLitBase + (kPlainLit | kCutsHoles)', 'return a_look && ForLook(a_mode, a_shape) ? ((a_number - kLitBase) | kCutsHoles) + kLitBase'),
    'switching the look off leaves its shader on a kept pass': ('return !a_look && a_number ==', 'return a_look && a_number =='),
    'the look is on when it is off': ('return a_look && a_number == kLitBase + kPlainLit', 'return (a_look || true) && a_number == kLitBase + kPlainLit'),
    'the far ones come first': ('ring != a.ring ? ring < a.ring', 'ring != a.ring ? ring > a.ring'),
    'the same shader is not kept together': ('number != a.number ? number < a.number : was < a.was', 'was < a.was'),
    'the list keeps its old end': ('		a_last = static_cast<Pass*>(a_places.back().pass);\n		a_last->passGroupNext = nullptr;', '		(void)a_last;\n		static_cast<Pass*>(a_places.back().pass)->passGroupNext = nullptr;'),
    'the list goes round for ever': ('		a_last->passGroupNext = nullptr;\n', ''),
    'one pass is lost': ('for (size_t i = 0; i + 1 < a_places.size(); ++i)\n', 'for (size_t i = 0; i + 2 < a_places.size(); ++i)\n'),
    'the switch for the holes stays down (far trees are solid cards)': ('			a_switch = true;\n', ''),
    'the engine is not told of the switch': ('			a_changed |= kSwitchChanged;', '			a_changed |= 0 * kSwitchChanged;'),
    'the depth of what was left out never gets in': ('if (now < Blended[at.xy]) {', 'if (now < 0) {'),
    'the farther depth wins': ('if (now < Blended[at.xy]) {', 'if (now > Blended[at.xy]) {'),
    'the small picture is forgotten': ('\t\tBlended16[at.xy] = now;\n', ''),
}

planted.main('Dovakarn/FarOnce.h', 'far-once.cpp', FAULTS)
