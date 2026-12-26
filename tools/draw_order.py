#!/usr/bin/env python3
"""Two random draws in one expression whose order C++ leaves to the compiler.

    python3 tools/draw_order.py              # the tree: src, tests, plugins and tools
    python3 tools/draw_order.py FILE...      # those files
    python3 tools/draw_order.py selftest     # the check's own controls

WHY IT EXISTS. `wall(rng.below(10), rng.below(10))` draws two numbers, and which argument gets the first is the compiler's choice: GCC 13
on x86-64 takes the last argument's first, Clang 18 the first's. So the two build different worlds from one seed, and every run under GCC
alone agrees with itself. Two suites passed under GCC and failed under Clang for that reason (test_crowd's soak control and
test_formations' pin). Neither compiler warns about it and GCC has no option that takes the other order, so it is looked for in the text:
a second compiler is the only other thing that sees it.

WHAT IS A DRAW. A call on a generator (a variable named like `rng` or `random`, or declared as Rng, std::mt19937, RandomStream or
PresentationStream), any call that is handed one (`distribution(rng)`), and a call of a function or lambda of the same file that advances a
`seed` or `state` it holds by reference (`jitter(seed)`, `pick(n)`, and what calls them).

WHAT IS LEFT OPEN. Two draws of one statement with nothing between them that orders them: the arguments of one call or constructor, the two
sides of an arithmetic or comparison operator. Ordered, and not reported: separate statements and declarators, a braced list, `&&`, `||`,
`?:`, `<<`, `>>`, assignment, a draw inside another draw's own arguments, and an `if`, `for`, `while` or `switch` header before its body.

It reads spelling and not types, so it can miss a draw behind a name it does not know (a generator passed on under another name, one in
another file) and it can report two that are ordered in a way it does not follow. A line holding `draw-order-ok:` and a reason is not
reported. Exit status: 0 none, 1 found (or a control that did not behave), 2 a usage error.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIRECTORIES = ("src", "tests", "plugins", "tools")
EXTENSIONS = (".cpp", ".hpp", ".h", ".inc")

GENERATOR_TYPES = {"Rng", "mt19937", "mt19937_64", "RandomStream", "PresentationStream"}
GENERATOR_NAME = re.compile(r"^(rng|random|\w*Rng|\w+_rng)$")
NOT_DRAWS = {"seed", "State", "Reseed", "Restore", "Get", "Stream", "Root", "Claim", "ClaimRunSeed", "size", "empty", "clear"}
STATE_NAMES = {"seed", "state"}
UPDATES = {"=", "+=", "-=", "*=", "^=", "|=", "&=", "<<=", ">>=", "++", "--"}
CONTROL = {"if", "for", "while", "switch", "catch"}
ALWAYS_ORDERS = {"&&", "||", "?", ":", ";", "=", "+=", "-=", "*=", "/=", "%=", "^=", "|=", "&=", "<<=", ">>=", "<<", ">>"}

TOKEN = re.compile(
    r"""(?P<skip>\s+|//[^\n]*|/\*.*?\*/|(?<![\w])(?:u8|[uUL])?R"(?P<tag>[^(\s]*)\(.*?\)(?P=tag)"|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'
        |^[ \t]*\#(?:[^\n\\]|\\.|\\\n)*)
      |(?P<id>[A-Za-z_]\w*)
      |(?P<num>\.?\d(?:[\w.]|'\w|(?<=[eEpP])[+-])*)
      |(?P<op><<=|>>=|->\*|\.\.\.|::|->|\+\+|--|<<|>>|<=|>=|==|!=|&&|\|\||\+=|-=|\*=|/=|%=|\^=|&=|\|=|.)""",
    re.DOTALL | re.MULTILINE | re.VERBOSE,
)


def tokens_of(text):
    out, line = [], 1
    for match in TOKEN.finditer(text):
        if match.group("skip") is None:
            out.append((match.group(), line))
        line += match.group().count("\n")
    return out


def is_name(token):
    return token[:1].isalpha() or token[:1] == "_"


def closing(words, at):
    """The index of the bracket that closes the one at `at`."""
    depth = 0
    for i in range(at, len(words)):
        if words[i] in ("(", "[", "{"):
            depth += 1
        elif words[i] in (")", "]", "}"):
            depth -= 1
            if depth == 0:
                return i
    return len(words) - 1


def declared_here(words, begin, end, name):
    """Whether the span declares `name`, so that drawing from it changes nothing outside."""
    for i in range(begin + 1, end):
        if words[i] != name:
            continue
        before = words[i - 1]
        if before in ("*", "&"):  # `auto* state`, not `*state = ..`
            before = words[i - 2]
        if before not in ("return", "else") and (is_name(before) or before == ">"):
            return True
    return False


def methods_of(words, begin, end):
    """The (name, body) pairs of the member functions written in the class body that the span holds."""
    out = []
    i = begin + 1
    while i < end - 1:
        if words[i] == "{":
            i = closing(words, i) + 1
            continue
        if is_name(words[i]) and words[i + 1] == "(" and words[i] not in CONTROL:
            j = closing(words, i + 1) + 1
            while j < end and words[j] in ("const", "noexcept", "override"):
                j += 1
            if words[j] == ":":  # a constructor's initialisers
                while j < end and words[j] != "{":
                    j += 1
            if words[j] == "{":
                out.append((words[i], j, closing(words, j)))
                i = closing(words, j) + 1
                continue
        i += 1
    return out


def generator_classes(words):
    """The classes of a file that hold a `seed` or `state` and advance it: name -> (body, methods that draw)."""
    out = {}
    for i, w in enumerate(words[:-2]):
        if w not in ("struct", "class") or not is_name(words[i + 1]):
            continue
        j = i + 2
        while j < len(words) and words[j] not in ("{", ";", "(", ")"):
            j += 1
        if j >= len(words) or words[j] != "{":
            continue
        methods = methods_of(words, j, closing(words, j))
        drawing = set()
        changed = True
        while changed:
            changed = False
            for name, begin, end in methods:
                if name in drawing or name == words[i + 1]:
                    continue
                for k in range(begin, end):
                    if (advances(words, k) and not declared_here(words, begin, end, words[k])) or (
                        words[k] in drawing and words[k + 1] == "(" and words[k - 1] not in (".", "->", "::")
                    ):
                        drawing.add(name)
                        changed = True
                        break
        if drawing:
            out[words[i + 1]] = ((j, closing(words, j)), drawing)
    return out


def advances(words, i):
    return words[i] in STATE_NAMES and words[i - 1] not in (".", "->") and (words[i + 1] in UPDATES or words[i - 1] in ("++", "--"))


def generators(words, classes):
    """The generator variables of a file, those that are handed to what draws from them, and its functions and lambdas that draw."""
    types = GENERATOR_TYPES | set(classes)
    objects = {w for w in words if GENERATOR_NAME.match(w) and w not in types}
    handed = set(objects)
    for i, w in enumerate(words):
        if w in types:
            j = i + 1
            while j < len(words) and words[j] in ("&", "*", "const"):
                j += 1
            if j + 1 < len(words) and is_name(words[j]) and words[j + 1] != "::":
                objects.add(words[j])
                if w.startswith("mt19937") or w in classes:
                    handed.add(words[j])

    # Each candidate: a name with the span of its body. A lambda is `name = [..`; a function is `name(.. & seed ..) {`.
    bodies = []
    for i, w in enumerate(words[:-2]):
        if not is_name(w) or w in CONTROL:
            continue
        if words[i + 1] == "=" and words[i + 2] == "[":
            j = closing(words, i + 2) + 1
            if j < len(words) and words[j] == "(":
                j = closing(words, j) + 1
            while j < len(words) and words[j] not in ("{", ";"):
                j += 1
            if j < len(words) and words[j] == "{":
                bodies.append((w, j, closing(words, j), False))
        elif words[i + 1] == "(":
            end = closing(words, i + 1)
            params = words[i + 2 : end]
            by_reference = any(params[k] == "&" and params[k + 1] in STATE_NAMES for k in range(len(params) - 1))
            if by_reference and end + 1 < len(words) and words[end + 1] == "{":
                bodies.append((w, end + 1, closing(words, end + 1), True))

    # name -> what a call of it advances: the name of a captured seed or generator, or None for the one the call is handed.
    functions = {}
    changed = True
    while changed:
        changed = False
        for name, begin, end, by_parameter in bodies:
            if name in functions:
                continue
            for i in range(begin, end):
                what = words[i] if advances(words, i) else None
                if what is None:
                    call = draw_at(words, i, objects, handed, functions)
                    what = call[1] if call else None
                if what is not None and (by_parameter or not declared_here(words, begin, end, what.split(".")[0])):
                    functions[name] = None if by_parameter else what
                    changed = True
                    break
    return objects, handed, functions


def draw_at(words, i, objects, handed, functions):
    """When the call that starts at word `i` is a draw, the index of its `(` and what it advances ("" when that is not known)."""
    w = words[i]
    if not is_name(w) or w in CONTROL:
        return None
    before = words[i - 1] if i else ""
    following = words[i + 1] if i + 1 < len(words) else ""
    if w in objects:
        owner = w
        k = i
        while k >= 2 and words[k - 1] in (".", "->") and is_name(words[k - 2]):
            k -= 2
            owner = words[k] + "." + owner
        if following == "(" and before not in GENERATOR_TYPES and not is_name(before) and before not in ("&", "*", ">"):
            return i + 1, owner  # rng(), an operator call
        if following in (".", "->") and i + 3 < len(words) and words[i + 3] == "(" and words[i + 2] not in NOT_DRAWS:
            return i + 3, owner
    j = i + 1
    if following == "<":  # f<T>(..)
        depth = 0
        while j < len(words) and words[j] not in (";", "{", "("):
            depth += {"<": 1, ">": -1, ">>": -2}.get(words[j], 0)
            j += 1
            if depth <= 0:
                break
    if j >= len(words) or words[j] != "(":
        return None
    if w in functions and before not in (".", "->", "::", "&") and (not is_name(before) or before == "return"):
        advanced = functions[w]
        if advanced is None:  # it advances what it is handed
            argument = words[j + 1 : closing(words, j)]
            advanced = argument[0] if len(argument) == 1 else ""
        return j, advanced
    depth = 0
    for k in range(j, closing(words, j) + 1):
        if words[k] in ("(", "[", "{"):
            depth += 1
        elif words[k] in (")", "]", "}"):
            depth -= 1
        elif depth == 1 and words[k] in handed and words[k - 1] in ("(", ",") and words[k + 1] in (",", ")"):
            # A declaration's parameters are types and names, never a bare generator, so this is a call.
            return j, words[k]
    return None


class Frame:
    def __init__(self, kind, ident):
        self.kind, self.ident, self.separators, self.opener = kind, ident, [], ""


class Statement:
    def __init__(self):
        self.frames = [Frame("", 0)]
        self.draws = []  # (path, ident of the draw's own parentheses, line, what it advances); path: ((frame, separators seen), ..)
        self.waiting = {}  # word index of a draw's `(` -> the draw's index
        self.head = None

    def path(self):
        return tuple((f, len(f.separators)) for f in self.frames)


def unordered(first, second):
    path_a, own_a = first[0], first[1]
    path_b, own_b = second[0], second[1]
    if first[3] and second[3] and first[3] != second[3]:
        return False  # two generators: neither's numbers depend on the other
    if any(f.ident == own_a for f, _ in path_b) or any(f.ident == own_b for f, _ in path_a):
        return False
    common = 0
    while common < min(len(path_a), len(path_b)) and path_a[common][0] is path_b[common][0]:
        common += 1
    frame, seen_a = path_a[common - 1]
    seen_b = path_b[common - 1][1]
    for separator in frame.separators[min(seen_a, seen_b) : max(seen_a, seen_b)]:
        if separator in ALWAYS_ORDERS or (separator == "," and frame.kind in ("", "{")):
            return False
    return True


def scan(text):
    """The lines of `text` that hold two draws in an order the compiler chooses."""
    tokens = tokens_of(text)
    words = [t for t, _ in tokens]
    classes = generator_classes(words)
    objects, handed, functions = generators(words, classes)
    found = []
    serial = [0]

    def finish(statement):
        for b in range(1, len(statement.draws)):
            for a in range(b):
                if unordered(statement.draws[a], statement.draws[b]):
                    found.append((statement.draws[a][2], statement.draws[b][2]))
                    return

    statement = Statement()
    resume = []  # for each open block: the statement it interrupted, or None
    lambda_closed = False
    for i, (w, line) in enumerate(tokens):
        before = words[i - 1] if i else ""
        call = draw_at(words, i, objects, handed, functions)
        if call is None:  # a method of a generator calling another, unqualified
            for (begin, end), drawing in classes.values():
                if begin < i < end and w in drawing and words[i + 1] == "(" and before not in (".", "->", "::") and (not is_name(before) or before == "return"):
                    call = i + 1, "state"
        if call is not None and call[0] not in statement.waiting:
            statement.waiting[call[0]] = (statement.path(), line, call[1])

        if statement.head is None:
            statement.head = w
        if w in ("(", "["):
            serial[0] += 1
            frame = Frame(w, serial[0])
            frame.opener = before
            statement.frames.append(frame)
            if i in statement.waiting:
                path, at, advanced = statement.waiting.pop(i)
                statement.draws.append((path, frame.ident, at, advanced))
        elif w in (")", "]"):
            if len(statement.frames) > 1:
                frame = statement.frames.pop()
                lambda_closed = w == ")" and frame.opener == "]"
                header = frame.opener in CONTROL or (frame.opener == "constexpr" and statement.head == "if")
                if w == ")" and header and len(statement.frames) == 1:
                    finish(statement)
                    statement = Statement()
        elif w == "{":
            lambda_body = before == "]" or (before == ")" and lambda_closed) or before == "mutable" or (
                before not in (")", "=", ",", "(", "{") and "->" in words[max(0, i - 4) : i] and "]" in words[max(0, i - 24) : i]
            )
            block = before in ("", ")", "else", "do", "try", "const", "noexcept", "override", "final", ";", "{", "}", ":") or (
                len(statement.frames) == 1 and statement.head in ("struct", "class", "namespace", "enum", "union", "template", "extern")
            )
            if lambda_body:
                resume.append(statement)
                statement = Statement()
            elif block:
                finish(statement)
                resume.append(None)
                statement = Statement()
            else:
                serial[0] += 1
                statement.frames.append(Frame("{", serial[0]))
        elif w == "}":
            if len(statement.frames) > 1 and statement.frames[-1].kind == "{":
                statement.frames.pop()
            else:
                finish(statement)
                outer = resume.pop() if resume else None
                statement = outer if outer is not None else Statement()
        elif w == ";" and len(statement.frames) == 1:
            finish(statement)
            statement = Statement()
        elif w == "," or w in ALWAYS_ORDERS:
            statement.frames[-1].separators.append(w)
    finish(statement)
    return found


def check(paths):
    found = 0
    for path in paths:
        with open(path, encoding="utf-8", errors="replace") as handle:
            text = handle.read()
        lines = text.split("\n")
        for first, second in scan(text):
            if any("draw-order-ok:" in lines[n - 1] for n in (first, second)):
                continue
            found += 1
            where = str(first) if first == second else "%d and %d" % (first, second)
            print("%s:%d: two random draws whose order the compiler chooses (line %s): %s" % (os.path.relpath(path, ROOT), first, where, lines[first - 1].strip()))
    return found


def tree():
    out = []
    for directory in DIRECTORIES:
        for folder, _, names in os.walk(os.path.join(ROOT, directory)):
            out.extend(os.path.join(folder, n) for n in names if n.endswith(EXTENSIONS))
    return sorted(out)


# The controls. A check that cannot fail is the failure this repository has shipped before, and one that reports what is ordered would be
# worked round with markers until it said nothing.
PREAMBLE = """
struct Rng { uint64_t state; uint64_t next() { state ^= state << 13; return state; } uint32_t below(uint32_t n) { return next() % n; }
             float unit() { return float(next()); } float between(float a, float b) { return a + unit() * (b - a); } };
float jitter(uint32_t& seed) { seed = seed * 3u; return float(seed); }
void body(Rng& rng, uint32_t& seed) {
    const auto pick = [&seed](int n) { seed = seed * 5u; return int(seed % n); };
    const auto open = [&]() { return Cell{pick(4)}; };
"""

FOUND = {
    "two methods in a call's arguments": "room.wall(rng.below(10), rng.below(10));",
    "inside a generator's own method": "struct Lcg { uint32_t state; float range() { state *= 3u; return float(state); }\n      vec3 point() { return vec3(range(), range(), range()); } };",
    "an object of a generator with another name": "struct Bits { uint32_t state; uint32_t next() { return state += 3u; } };\n    Bits bits{1u}; place(bits.next(), bits.next());",
    "an argument with arithmetic on each": "for (int w = 0; w < 24; ++w) room.wall(2 + rng.below(10), 2 + rng.below(10));",
    "a function handed a seed twice": "for (int i = 0; i < 9; ++i) units.push_back(make(registry, 3.0f * jitter(seed), 3.0f * jitter(seed)));",
    "a lambda and a lambda that calls one": "move(registry, units[static_cast<size_t>(pick(48))], open());",
    "two operands of a product": "v += line.normal * (in + rng.between(0.0f, 1.0f) * static_cast<float>(rng.below(2)));",
    "two operands of a sum": "const float s = rng.unit() + rng.unit();",
    "a constructor's arguments": "const glm::vec2 at(rng.unit(), rng.unit());",
    "over two lines": "add(rng.unit(),\n        rng.unit());",
    "a standard distribution": "std::mt19937 engine(1); place(spread(engine), spread(engine));",
    "a generator of the engine": "RandomStream stream = service.Stream(1); place(stream.Unit(), stream.Range(0.0f, 1.0f));",
    "in the condition of an if": "if (rng.unit() < rng.unit()) {}",
    "inside a lambda that is an argument": "each([&](int) { place(rng.unit(), rng.unit()); });",
}

PASSED = {
    "a statement each": "const float x = rng.unit();\n    const float y = rng.unit();",
    "a declarator each": "const float x = rng.unit(), y = rng.unit();",
    "a braced list": "const glm::vec2 at{rng.unit(), rng.unit()};\n    place(glm::vec2{rng.unit(), rng.unit()});",
    "and, or, a condition": "const bool b = rng.unit() < 0.5f && rng.unit() < 0.5f;\n    const float c = rng.unit() < 0.5f ? rng.unit() : rng.unit();",
    "a draw in a draw's arguments": "const uint32_t n = rng.below(1u + rng.below(3));",
    "a header, then its body": "if (rng.unit() < 0.5f) place(rng.unit());\n    for (int i = 0; i < pick(3); ++i) place(pick(2));",
    "a loop's parts": "for (int i = pick(2); i < 8; i += pick(3)) {}",
    "a lambda's statements": "const auto two = [&rng] {\n        const float x = rng.unit();\n        const float y = rng.unit();\n        return x + y;\n    };",
    "a comment and a string": "// wall(rng.below(1), rng.below(2))\n    log(\"rng.unit() rng.unit()\");",
    "a seed only read": "say(std::to_string(seed) + std::to_string(seed));",
    "declarations of generators": "Rng a(1), b(2);\n    collide(Rng(3), Rng(4));",
    "two generators": "Rng a(1), b(2);\n    same(a.below(3) == b.below(3), other.rng.unit() == mine.rng.unit());",
    "a generator only read": "RandomStream a = service.Stream(1);\n    same(fold(a) == fold(a), bits(a));",
    "a generator that is the callee's own": "const auto run = [] { Rng rng{5u}; return rng.next(); };\n    same(run() == run());",
    "a member called state": "const auto turned = [&](float x) { component.state = x; return x; };\n    same(turned(1.0f) > turned(2.0f));",
    "a local called state": "const auto levels = [&](int e) { const auto* state = find(e); return state; };\n    same(levels(1) == levels(2));",
    "an assignment and a stream": "cells[pick(3)] = pick(4);\n    out << rng.unit() << rng.unit();",
    "marked": "place(rng.unit(), rng.unit());  // draw-order-ok: both are the same distribution and only the set is used",
}


def selftest():
    broken = 0
    for expected, cases in ((True, FOUND), (False, PASSED)):
        for name, code in cases.items():
            text = PREAMBLE + "    " + code + "\n}\n"
            lines = text.split("\n")
            reported = [p for p in scan(text) if not any("draw-order-ok:" in lines[n - 1] for n in p)]
            if bool(reported) != expected:
                print("CONTROL BROKEN: %s: %s" % (name, "not found" if expected else "reported, lines %s" % reported))
                broken += 1
    if not broken:
        print("draw order: %d orders left to the compiler found, %d ordered pairs not reported." % (len(FOUND), len(PASSED)))
    return 1 if broken else 0


def main(argv):
    sys.stdout.reconfigure(errors="replace")  # a reported line may hold what a Windows console cannot show
    if argv == ["selftest"]:
        return selftest()
    if any(a.startswith("-") or a == "selftest" for a in argv):
        print(__doc__)
        return 2
    paths = argv or tree()
    missing = [p for p in paths if not os.path.isfile(p)]
    if missing or not paths:
        print("draw order: no such file: %s" % ", ".join(missing), file=sys.stderr)
        return 2
    found = check(paths)
    if found:
        print("draw order: %d found. Give each draw its own statement, in the order GCC takes them (usually the last argument's first) "
              "where a value was recorded with it." % found)
        return 1
    print("draw order: no two draws left to the compiler's order in %d files." % len(paths))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
