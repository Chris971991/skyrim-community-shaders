"""Dovakarn (2026-12-23): builds and runs pass-order.cpp, then plants faults in a copy of PassOrder.h, each of which it has to find.
   python tools/dovakarn-tests/pass-order.py"""
import planted

FAULTS = {
    'the last pass still points on': ('\t\t\ta_next(row.back().pass) = nullptr;\n', ''),
    'the tail stays where it was': ('\t\t\ta_tail = row.back().pass;\n', ''),
    'the head stays where it was': ('\t\t\ta_head = row.front().pass;\n', ''),
    'the last one is lost': ('i + 1 < row.size(); ++i)', 'i + 2 < row.size(); ++i)'),
    'those of one kind change places': ('a.at < b.at', 'a.at > b.at'),
    'the cut-out ones are not kept apart': ('if (cutOut != a_o.cutOut)\n\t\t\t\treturn cutOut < a_o.cutOut;\n', ''),
    'by material before technique': ('if (technique != a_o.technique)\n\t\t\t\treturn technique', 'if (material != a_o.material)\n\t\t\t\treturn material < a_o.material;\n\t\t\tif (technique != a_o.technique)\n\t\t\t\treturn technique'),
    'a list with another end is sorted all the same': (' || row.back().pass != a_tail', ''),
    'two are sorted too': ('row.size() < 3', 'row.size() < 2'),
    'a list out of order passes for one in order': ('sorted &= row.size() < 2 ||', 'sorted = row.size() < 2 ||'),
    'the last list stays in': ('\t\t\trow.clear();\n', ''),
}

planted.main('Dovakarn/PassOrder.h', 'pass-order.cpp', FAULTS)
