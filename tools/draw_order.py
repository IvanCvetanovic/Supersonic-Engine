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

WHAT IS A DRAW. A call on a generator, any call that is handed one (`distribution(rng)`), and a call of a function or lambda of the same
file that advances one. A generator is:
  - a variable named like `rng` or `random`, or declared (`T x`, `T& x`, `auto x = T(..)`) as Rng, RandomStream, PresentationStream, a
    standard engine, or a class of ANY file of the tree that takes a generator's step;
  - in the same file: a class, function or lambda that updates a `seed` or `state` it holds, whatever the update, or that takes a
    generator's step on a member, a capture or a reference parameter of any name. The steps known are `x ^= x << n` (or `>>`),
    `x += <large>` and `x = x * <multiplier> + c` (or `% m`, `& mask`), from x and literals alone. Not `x *= <prime>`: that is a hash;
  - a lambda, or a function with a reference parameter, that returns `n++` or `++n` of what it holds by reference: an id handed out,
    which is as ordered. `rand()` counts too.

WHAT IS LEFT OPEN. Two draws of one statement with nothing between them that orders them: the arguments of one call or constructor, the two
sides of an arithmetic or comparison operator. Ordered, and not reported: separate statements and declarators, a braced list, `&&`, `||`,
`?:`, `<<`, `>>`, assignment, a draw inside another draw's own arguments, and an `if`, `for`, `while` or `switch` header before its body.

It reads spelling and not types, so it MISSES draws it cannot recognise: a generator passed on under another name, a step written another
way (through a helper, with a named constant), a function or lambda of another file that draws from a generator of its own, a member of a
class that is declared in another file and not named like a generator. No finding means none that it can see; only a build and run under a
second compiler shows there is none. It can also report two that are ordered in a way it does not follow. A line holding `draw-order-ok:` and a reason is not
reported. Exit status: 0 none, 1 found (or a control that did not behave), 2 a usage error.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIRECTORIES = ("src", "tests", "plugins", "tools")
EXTENSIONS = (".cpp", ".hpp", ".h", ".inc")

STD_ENGINES = {"mt19937", "mt19937_64", "minstd_rand", "minstd_rand0", "default_random_engine", "ranlux24", "ranlux48", "knuth_b"}
GENERATOR_TYPES = {"Rng", "RandomStream", "PresentationStream"} | STD_ENGINES
GENERATOR_NAME = re.compile(r"^(rng|random|\w*Rng|\w+_rng)$")
NOT_DRAWS = {"seed", "State", "Reseed", "Restore", "Get", "Stream", "Root", "Claim", "ClaimRunSeed", "size", "empty", "clear"}
STATE_NAMES = {"seed", "state"}
# What may stand beside the state on the right of a step: casts and the types they name. Anything else is an input, as a hash takes.
CASTS = {"static_cast", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int32_t", "int64_t", "size_t", "unsigned", "int", "long", "std"}
INTEGER = re.compile(r"^(0[xX][0-9a-fA-F']+|\d[\d']*)[uUlL]*$")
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


def by_value(params):
    """The parameters taken by value: what is done to them is not seen outside."""
    return {w for k, w in enumerate(params) if is_name(w) and (k + 1 == len(params) or params[k + 1] in (",", "=")) and (not k or params[k - 1] != "&")}


def by_reference(params):
    return {params[k + 1] for k in range(len(params) - 1) if params[k] == "&" and is_name(params[k + 1])}


def methods_of(words, begin, end):
    """The (name, parameters, body) of each member function written in the class body that the span holds."""
    out = []
    i = begin + 1
    while i < end - 1:
        if words[i] == "{":
            i = closing(words, i) + 1
            continue
        if is_name(words[i]) and words[i + 1] == "(" and words[i] not in CONTROL:
            params = words[i + 2 : closing(words, i + 1)]
            j = closing(words, i + 1) + 1
            while j < end and words[j] in ("const", "noexcept", "override"):
                j += 1
            if words[j] == ":":  # a constructor's initialisers
                while j < end and words[j] != "{":
                    j += 1
            if words[j] == "{":
                out.append((words[i], params, j, closing(words, j)))
                i = closing(words, j) + 1
                continue
        i += 1
    return out


def generator_classes(words, advancing):
    """The classes of a file with a method that advances a member, as `advancing` judges it: name -> (body, methods that draw)."""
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
            for name, params, begin, end in methods:
                if name in drawing or name == words[i + 1]:
                    continue
                for k in range(begin, end):
                    if (advancing(words, k) and words[k] not in by_value(params) and not declared_here(words, begin, end, words[k])) or (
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


def integer(word):
    match = INTEGER.match(word)
    if not match:
        return None
    digits = match.group(1).replace("'", "")
    return int(digits, 16 if digits[:2] in ("0x", "0X") else 10)


def steps(words, i):
    """Whether word `i` takes its next value from itself and literals alone, as a generator's state does, whatever it is called."""
    name = words[i]
    if not is_name(name) or (i and words[i - 1] in (".", "->")) or i + 3 >= len(words):
        return False
    op = words[i + 1]
    if op == "^=":  # xorshift
        after = words[i + 2 : i + 7]
        after = after[1:] if after[:1] == ["("] else after
        return len(after) >= 3 and after[0] == name and after[1] in ("<<", ">>") and integer(after[2]) is not None
    if op == "+=":  # Weyl; a smaller literal is a count
        n = integer(words[i + 2])
        return n is not None and n >= 1 << 16 and words[i + 3] in (";", ")")
    if op != "=":
        return False
    right, depth = [], 0
    for word in words[i + 2 :]:
        depth += {"(": 1, ")": -1}.get(word, 0)
        if depth < 0 or (not depth and word in (";", ",")):
            break
        right.append(word)
    if name not in right or any(is_name(w) and w != name and w not in CASTS for w in right):
        return False

    def beside(k):
        return [n for n in map(integer, right[max(k - 1, 0) : k] + right[k + 1 : k + 2]) if n is not None]

    multiplies = any(w == "*" and any(n >= 1000 for n in beside(k)) for k, w in enumerate(right))
    return multiplies and any(w in ("%", "&") or (w == "+" and beside(k)) for k, w in enumerate(right))


def declared_name(words, at):
    """The variable that the generator type at `at` declares, as `T x`, `T& x` or `auto x = T(..);`, or None."""
    j = at + 1
    while j < len(words) and words[j] in ("&", "*", "const"):
        j += 1
    if j + 1 < len(words) and is_name(words[j]) and words[j + 1] != "::":
        return words[j]
    if at + 1 < len(words) and words[at + 1] in ("(", "{"):
        end = closing(words, at + 1)
        k = at
        while k >= 2 and words[k - 1] == "::":
            k -= 2
        if k >= 2 and words[k - 1] == "=" and is_name(words[k - 2]) and words[end + 1 : end + 2] == [";"]:
            return words[k - 2]
    return None


def scope_of(words, at):
    """Where a name declared at `at` is seen: from there to the end of its block, or of the body that follows a parameter list. None,
    the whole file, for a member or a name at file or namespace scope."""
    depth = 0
    for i in range(at - 1, -1, -1):
        if words[i] in (")", "]", "}"):
            depth += 1
        elif words[i] in ("(", "[", "{"):
            if depth:
                depth -= 1
            elif words[i] == "{":
                head = i - 1
                while head >= 0 and words[head] not in (";", "{", "}"):
                    head -= 1
                head = words[head + 1 : i]
                if ")" not in head and any(w in ("struct", "class", "union", "namespace") for w in head):
                    return None
                return at, closing(words, i)
            elif words[i] == "(":
                j = closing(words, i) + 1
                while j < len(words) and words[j] not in ("{", ";"):
                    j += 1
                return (at, closing(words, j)) if j < len(words) and words[j] == "{" else None
    return None


class Names:
    """The names that are generators, each where it is seen."""

    def __init__(self):
        self.spans = {}

    def add(self, name, span):
        self.spans.setdefault(name, []).append(span)

    def has(self, name, at):
        return any(span is None or span[0] <= at <= span[1] for span in self.spans.get(name, ()))


def counted(words, begin, end):
    """The names a `return` of the body increments or decrements: a number handed out, once."""
    out = []
    for i in range(begin, end):
        if words[i] != "return":
            continue
        for k in range(i + 1, end):
            if words[k] == ";":
                break
            if words[k] in ("++", "--"):
                at = k + 1 if is_name(words[k + 1]) else k - 1
                if is_name(words[at]) and words[at - 1] not in (".", "->") and words[at + 1] not in (".", "->", "["):
                    out.append(words[at])
    return out


def generators(words, classes, known):
    """The generator variables of a file, those that are handed to what draws from them, and its functions and lambdas that draw.
    `known` names the generator classes of the whole tree."""
    types = GENERATOR_TYPES | set(classes) | known
    objects, handed = Names(), Names()
    for i, w in enumerate(words):
        if GENERATOR_NAME.match(w) and w not in types:
            objects.add(w, None)
            handed.add(w, None)
        name = declared_name(words, i) if w in types else None
        if name:
            span = scope_of(words, i)
            objects.add(name, span)
            if w in STD_ENGINES or w in classes or w in known:
                handed.add(name, span)

    # Each candidate: a name, the span of its body, its parameters and whether it is a lambda. A lambda is `name = [..`; a function is
    # `name(..&..) {`, one that can advance what its caller holds.
    bodies = []
    for i, w in enumerate(words[:-2]):
        if not is_name(w) or w in CONTROL:
            continue
        if words[i + 1] == "=" and words[i + 2] == "[":
            params = []
            j = closing(words, i + 2) + 1
            if j < len(words) and words[j] == "(":
                params = words[j + 1 : closing(words, j)]
                j = closing(words, j) + 1
            while j < len(words) and words[j] not in ("{", ";"):
                j += 1
            if j < len(words) and words[j] == "{":
                bodies.append((w, j, closing(words, j), params, True))
        elif words[i + 1] == "(":
            end = closing(words, i + 1)
            params = words[i + 2 : end]
            if by_reference(params) and end + 1 < len(words) and words[end + 1] == "{":
                bodies.append((w, end + 1, closing(words, end + 1), params, False))

    # name -> what a call of it advances: the name of a captured seed or generator, or None for the one the call is handed.
    functions = {}
    changed = True
    while changed:
        changed = False
        for name, begin, end, params, is_lambda in bodies:
            if name in functions:
                continue
            references, values = by_reference(params), by_value(params)

            def found():
                """(what is advanced, whether the body updates it itself)"""
                for what in counted(words, begin, end):
                    yield what, True
                for i in range(begin, end):
                    if advances(words, i) or steps(words, i):
                        yield words[i], True
                    else:
                        call = draw_at(words, i, objects, handed, functions)
                        if call:
                            yield call[1], False

            for what, updated in found():
                root = what.split(".")[0]
                if root in references:  # what it is handed
                    functions[name] = None
                elif (is_lambda or not updated) and root not in values and not declared_here(words, begin, end, root):
                    functions[name] = what
                else:
                    continue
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
    if objects.has(w, i):
        owner = w
        k = i
        while k >= 2 and words[k - 1] in (".", "->") and is_name(words[k - 2]):
            k -= 2
            owner = words[k] + "." + owner
        if following == "(" and before not in GENERATOR_TYPES and not is_name(before) and before not in ("&", "*", ">"):
            return i + 1, owner  # rng(), an operator call
        if following in (".", "->") and i + 3 < len(words) and words[i + 3] == "(" and words[i + 2] not in NOT_DRAWS:
            return i + 3, owner
    if w == "rand" and words[i + 1 : i + 3] == ["(", ")"] and before not in (".", "->") and (not is_name(before) or before == "return"):
        return i + 1, "rand"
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
            generator = [a for a in argument if handed.has(a, j)]
            advanced = argument[0] if len(argument) == 1 else generator[0] if len(generator) == 1 else ""
        return j, advanced
    depth = 0
    for k in range(j, closing(words, j) + 1):
        if words[k] in ("(", "[", "{"):
            depth += 1
        elif words[k] in (")", "]", "}"):
            depth -= 1
        elif depth == 1 and handed.has(words[k], k) and words[k - 1] in ("(", ",") and words[k + 1] in (",", ")"):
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


def scan(text, known=frozenset()):
    """The lines of `text` that hold two draws in an order the compiler chooses. `known`: the generator classes of other files."""
    tokens = tokens_of(text)
    words = [t for t, _ in tokens]
    classes = generator_classes(words, lambda w, k: advances(w, k) or steps(w, k))
    objects, handed, functions = generators(words, classes, known)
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


def read(path):
    with open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read()


def elsewhere(texts):
    """The classes that take a generator's step: what another file may declare a variable as. A `state` that is only assigned is no
    sign of one outside its own file."""
    out = set()
    for text in texts:
        out.update(generator_classes([t for t, _ in tokens_of(text)], steps))
    return frozenset(out)


def check(paths):
    found = 0
    known = elsewhere(read(p) for p in sorted(set(tree()) | {os.path.abspath(p) for p in paths}))
    for path in paths:
        text = read(path)
        lines = text.split("\n")
        for first, second in scan(text, known):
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
    "a class of another file": "other::Mix64 gen(5); compare(grid, Cell{ gen.below(40), gen.below(30) }, Cell{ gen.below(40), gen.below(30) });",
    "a class of another file, built with auto": "const auto gen = other::Mix64(5); same(open[gen.below(9)], open[gen.below(9)]);",
    "a lambda over x": "uint32_t x = 1; const auto next = [&x] { x = x * 1103515245u + 12345u; return x; }; place(next(), next());",
    "a lambda over s": "uint64_t s = 1; const auto next = [&] { s ^= s << 13; s ^= s >> 7; return s; }; place(next(), next());",
    "a Weyl step": "uint64_t w = 1; const auto next = [&w] { w += 0x9E3779B97F4A7C15ull; return w; }; place(next(), next());",
    "a member called x": "struct G { uint32_t x; uint32_t next() { x = x * 1664525u + 1013904223u; return x; } };\n    G g{1u}; place(g.next(), g.next());",
    "a member called s": "struct G { uint64_t s; uint64_t next() { s = s * 6364136223846793005ull + 1442695040888963407ull; return s; } };\n    G g{1u}; place(g.next(), g.next());",
    "a lambda handed a state": "const auto roll = [](uint64_t& s) { s ^= s << 13; return s; }; uint64_t t = 1; place(roll(t), roll(t));",
    "an engine declared with auto": "auto gen = std::mt19937(5); place(spread(gen), spread(gen));",
    "a generator declared with auto": "auto two = Rng(7); place(two.unit(), two.unit());",
    "the C library's": "place(std::rand(), std::rand());",
    "an id counter": "uint32_t n = 0; const auto id = [&n] { return ++n; }; make(id(), id());",
}

# Another file of the tree, for the controls above and below: one generator, and one class that only has a `state`.
ELSEWHERE = """
struct Mix64 { uint64_t state; uint64_t next() { state += 0x9E3779B97F4A7C15ull; return state ^ (state >> 31); }
               uint32_t below(uint32_t n) { return next() % n; } };
struct Door { int state; void shut() { state = 1; } int look() const { return state; } };
"""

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
    "a class of another file that is no generator": "other::Door door; same(door.look(), door.look());",
    "a hash of its argument": "const auto mix = [](uint64_t v) { v ^= v >> 33; return v; }; same(mix(1), mix(2));",
    "a hash of its input": "const auto fold = [](uint64_t h, int v) { h = (h ^ uint64_t(v)) * 1099511628211ull; return h; }; same(fold(1, 2), fold(3, 4));",
    "an FNV hash": "uint64_t h = 1; const auto byte = [&h](int v) { h ^= v; h *= 1099511628211ull; return h; }; same(byte(1), byte(2));",
    "a scale": "int size = 1; const auto grown = [&](float by) { size = size * 1000; return by; }; same(grown(1.0f), grown(2.0f));",
    "a count that is not returned": "int calls = 0; const auto twice = [&calls](int v) { ++calls; return v * 2; }; same(twice(1), twice(2));",
    "a count only read": "int n = 0; const auto after = [&n] { return n + 1; }; same(after(), after());",
    "another block's generator name": "{ other::Mix64 a(7); (void)a.next(); }\n    { Grid a = open(9); same(picture(a), picture(a)); }",
}


def selftest():
    broken = 0
    known = elsewhere([ELSEWHERE])
    for expected, cases in ((True, FOUND), (False, PASSED)):
        for name, code in cases.items():
            text = PREAMBLE + "    " + code + "\n}\n"
            lines = text.split("\n")
            reported = [p for p in scan(text, known) if not any("draw-order-ok:" in lines[n - 1] for n in p)]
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
    print("draw order: no two draws it can recognise are left to the compiler's order in %d files." % len(paths))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
