#!/usr/bin/env python3
"""Makes src/mods/native_decls.hpp: the engine's functions as bare declarations, for native mods that use GP_HOOK.

  python tools/gen_native_decls.py [build/GigaEngine.exe]

Why: a mod that #includes an engine header gets its own copy of every function the header defines inline, and a hook on it changes nothing the game runs
(see "Declare what you hook" in the native mods guide). A declaration without a body has no such copy: `&WorldDraw::drawEvent` is then the game's function.
This tool writes those declarations for you, so nobody has to type a signature or a mangled name.

How it works (and so what to trust):
  1. every header under src/ is scanned (comments, strings and bodies skipped) for function definitions and declarations at namespace and class scope;
  2. each becomes a declaration inside the same namespaces / class, with the types it mentions forward-declared;
  3. the whole thing is compiled once, and the mangled name of each function is read from the compiler's assembly;
  4. only functions whose mangled name is among the exe's exported symbols (nm) are kept. So every declaration in the output is a function the game really has,
     spelled so that the compiler gives it the same name.
What is left out, and said so on stderr: templates, virtual functions, operators, constructors, functions that return `auto` with a value (the type cannot be told
without compiling the engine), and anything whose parameter types the tool cannot name.
A mod includes this header INSTEAD of the headers that define the functions. Types it needs the fields of (gp::WorldItem ...) still come from the engine's own
headers, included BEFORE this one (a forward declaration after a full definition is harmless).
"""
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src")
OUT = os.path.join(SRC, "mods", "native_decls.hpp")
CXX = os.environ.get("CXX", "g++")

KEYWORDS = set("""alignas alignof and auto bool break case catch char class const consteval constexpr const_cast continue decltype default delete do double
dynamic_cast else enum explicit export extern false float for friend goto if inline int long mutable namespace new noexcept not nullptr operator or private
protected public register reinterpret_cast return short signed sizeof static static_assert static_cast struct switch template this throw true try typedef typeid
typename union unsigned using virtual void volatile while int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t size_t ptrdiff_t uintptr_t intptr_t
wchar_t char16_t char32_t""".split())
STD_HEADERS = {"string": "<string>", "vector": "<vector>", "map": "<map>", "set": "<set>", "function": "<functional>", "pair": "<utility>", "array": "<array>",
               "unordered_map": "<unordered_map>", "unordered_set": "<unordered_set>", "optional": "<optional>", "string_view": "<string_view>", "deque": "<deque>",
               "tuple": "<tuple>", "filesystem": "<filesystem>", "mutex": "<mutex>", "atomic": "<atomic>", "chrono": "<chrono>", "unique_ptr": "<memory>", "shared_ptr": "<memory>", "size_t": "<cstddef>", "uint8_t": "<cstdint>"}
SDL_STRUCTS = {"SDL_Renderer", "SDL_Texture", "SDL_Window", "SDL_FRect", "SDL_Rect", "SDL_Color", "SDL_Surface", "SDL_Point", "SDL_FPoint"}


# ---------------------------------------------------------------------------------------------------------------------------------------------- scanning
def strip(text):
    """comments, string and char literals and preprocessor lines out; newlines kept so that line numbers stay"""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * text.count("\n", i, j))
            i = j
        elif text.startswith('R"', i):  # raw string
            m = re.match(r'R"([^(]*)\(', text[i:])
            if m:
                end = text.find(")" + m.group(1) + '"', i)
                j = n if end < 0 else end + len(m.group(1)) + 2
                out.append('""' + "\n" * text.count("\n", i, j))
                i = j
            else:
                out.append(c)
                i += 1
        elif c == '"' or c == "'":
            q = c
            j = i + 1
            while j < n and text[j] != q:
                j += 2 if text[j] == "\\" else 1
            out.append(q + q)
            i = j + 1
        elif c == "#" and (not out or "".join(out[-40:]).rstrip(" \t").endswith("\n") or not out):
            while i < n and text[i] != "\n":
                if text[i] == "\\" and i + 1 < n:
                    i += 1
                i += 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def match_brace(t, i):
    """t[i] == '{': the index after its closing brace"""
    depth = 0
    n = len(t)
    while i < n:
        if t[i] == "{":
            depth += 1
        elif t[i] == "}":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return n


class Fn:
    def __init__(self, scope, cls, ret, name, params, const, static, file, body):
        self.scope, self.cls, self.ret, self.name, self.params, self.const, self.static = scope, cls, ret, name, params, const, static
        self.file, self.body = file, body


class Types:
    def __init__(self):
        self.kinds = {}  # qualified name -> "struct" | "class" | "enum class:<underlying>" | "alias"
        self.aliases = {}  # qualified name -> text of the `using`


def split_top(s, sep=","):
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "<([{":
            depth += 1
        elif ch in ">)]}":
            depth -= 1
        if ch == sep and depth == 0:
            out.append(cur)
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur)
    return out


QUALIFIERS = {"const", "volatile", "unsigned", "signed", "struct", "class", "enum", "typename", "long", "short"}


def drop_name(a):
    """`const std::string &s` -> `const std::string &`; a parameter without a name is left as it is"""
    m = re.match(r"^(.*?[\s&*>\)\]])([A-Za-z_]\w*)\s*(\[[^\]]*\])?$", a, re.S)
    if not m:
        return a
    before, name = m.group(1).strip(), m.group(2)
    if name in KEYWORDS or name in QUALIFIERS or not before:
        return a
    if all(w in QUALIFIERS for w in re.findall(r"[A-Za-z_]\w*", before)) and not re.search(r"[&*>\)]", before):
        return a  # `const Foo`: Foo is the type
    return before + (" " + m.group(3) if m.group(3) else "")


def clean_params(p):
    """no default values; `void` alone is no parameters"""
    parts = []
    for a in split_top(p):
        a = a.strip()
        if not a:
            continue
        depth = 0
        for k, ch in enumerate(a):  # cut at a top level '='
            if ch in "<([{":
                depth += 1
            elif ch in ">)]}":
                depth -= 1
            elif ch == "=" and depth == 0:
                a = a[:k].strip()
                break
        parts.append(drop_name(a))
    if parts == ["void"]:
        return ""
    return ", ".join(parts)


FN_RE = re.compile(r"^(?P<head>.*?)(?P<name>~?[A-Za-z_][\w]*(?:\s*::\s*~?[A-Za-z_]\w*)*)\s*\((?P<params>.*)\)\s*(?P<tail>[^()]*)$", re.S)


def parse_function(stmt, scope, cls, file, body, types_seen):
    s = " ".join(stmt.split())
    s = re.sub(r"^((public|private|protected)\s*:\s*)+", "", s)
    if not s or s.startswith("template") or " template<" in s or "operator" in s or s.startswith("using ") or s.startswith("typedef"):
        return None, "template/operator/using"
    if re.search(r"\b(friend|virtual|typedef|static_assert)\b", s):
        return None, "virtual/friend"
    # a function with a trailing return type or a function-pointer return is not worth the trouble
    m = FN_RE.match(s)
    if not m:
        return None, "no match"
    head, name, params, tail = m.group("head").strip(), re.sub(r"\s+", "", m.group("name")), m.group("params"), m.group("tail").strip()
    if head.count("<") != head.count(">") or head.count("(") != head.count(")"):
        return None, "not a function"          # a data member such as std::function<void(int)> f;
    if "=" in head or "." in head or "->" in head and not tail.startswith("->"):
        return None, "not a function"
    tail_nospace = tail
    if re.search(r"=\s*(0|delete|default)\b", tail) or "&" in tail or "override" in tail and False:
        return None, "pure/deleted/ref-qualified"
    const = bool(re.search(r"\bconst\b", tail))
    trailing = re.search(r"->\s*(.+)$", tail)
    qual_owner = None
    if "::" in name:  # an out-of-class definition: Class::fn  (or ns::Class::fn: told apart once all the types are known, see fix_owners)
        owner, _, name = name.rpartition("::")
        qual_owner = owner.split("::")
    if name.startswith("~") or (cls and name == cls[-1]):
        return None, "constructor/destructor"
    static = bool(re.search(r"\bstatic\b", head))
    head = re.sub(r"\b(inline|static|constexpr|explicit|extern|virtual|__attribute__\s*\(\(.*?\)\)|\[\[[^\]]*\]\])\s*", "", head).strip()
    ret = head
    if not ret:
        return None, "constructor"
    if ret == "auto" or ret.endswith(" auto"):
        if trailing:
            ret = trailing.group(1).strip()
        elif body is not None and not re.search(r"\breturn\s+[^;\s]", body):
            ret = "void"  # a deduced return type, and the body returns nothing
        else:
            return None, "auto return with a value"
    if "decltype" in ret or "auto" in params.split() or "auto" in params.replace("*", " ").replace("&", " ").split():
        return None, "decltype/auto"
    fn = Fn(list(scope), list(cls), ret, name, clean_params(params), const, static, file, body)
    fn.qual_owner = qual_owner
    return fn, None


def scan_file(path, fns, types, skipped):
    with open(path, encoding="utf-8", errors="replace") as f:
        t = strip(f.read().replace("\r\n", "\n"))
    stack = []  # entries: ("ns", name) | ("cls", name) | ("skip", None)
    stmt = ""
    i, n = 0, len(t)
    rel = os.path.relpath(path, SRC).replace("\\", "/")

    def scopes():
        return [e[1] for e in stack if e[0] == "ns"], [e[1] for e in stack if e[0] == "cls"]

    while i < n:
        c = t[i]
        if c == ";":
            ns, cls = scopes()
            s = stmt.strip()
            um = re.match(r"^using\s+(\w+)\s*=\s*(.+)$", " ".join(s.split())) if s.startswith("using") else None
            if um and not cls:
                types.aliases["::".join(ns + [um.group(1)])] = (ns, um.group(1), um.group(2))
                types.kinds["::".join(ns + [um.group(1)])] = "alias"
            elif re.match(r"^(struct|class)\s+\w+$", " ".join(s.split())):
                nm = s.split()[-1]
                types.kinds.setdefault("::".join(ns + cls + [nm]), s.split()[0])
            elif "(" in s and (not stack or stack[-1][0] in ("ns", "cls")):
                fn, why = parse_function(s, ns, cls, rel, None, None)
                if fn:
                    fns.append(fn)
                elif why not in ("not a function", "no match"):
                    skipped.append((rel, s[:90], why))
            stmt = ""
            i += 1
        elif c == "{":
            ns, cls = scopes()
            s = " ".join(stmt.split())
            if not (not stack or stack[-1][0] in ("ns", "cls")):  # inside a body: not our business
                i = match_brace(t, i)
                stmt = ""
                continue
            m_ns = re.match(r"^(?:inline\s+)?namespace\s*([\w:]*)$", s)
            m_ext = re.match(r'^extern\s+""$', s)
            m_cls = re.match(r"^(?:template\s*<.*?>\s*)?(struct|class|union)\s+(?:\[\[[^\]]*\]\]\s*)?(\w+)\s*(?:final\s*)?(?::[^{]*)?$", s)
            m_enum = re.match(r"^enum\s+(class\s+|struct\s+)?(\w+)\s*(?::\s*([\w:\s]+))?$", s)
            if m_ns:
                name = m_ns.group(1)
                stack.append(("ns", name) if name else ("skip", None))
                if name and "::" in name:
                    stack.pop()
                    for part in name.split("::"):
                        stack.append(("ns", part))
                    stack.append(("nsmarker", len(name.split("::"))))
                stmt = ""
                i += 1
            elif m_ext:
                stack.append(("ext", None))
                stmt = ""
                i += 1
            elif m_cls and "(" not in s:
                if s.startswith("template"):
                    j = match_brace(t, i)
                    stmt = ""
                    i = j
                    continue
                types.kinds.setdefault("::".join(ns + cls + [m_cls.group(2)]), m_cls.group(1))
                stack.append(("cls", m_cls.group(2)))
                stmt = ""
                i += 1
            elif m_enum:
                underlying = (m_enum.group(3) or "").strip()
                scoped = bool(m_enum.group(1))
                key = "::".join(ns + cls + [m_enum.group(2)])
                types.kinds.setdefault(key, ("enum class:" if scoped else "enum:") + (underlying or ("int" if scoped else "")))
                i = match_brace(t, i)
                stmt = ""
            elif "(" in s:
                j = match_brace(t, i)
                fn, why = parse_function(s, ns, cls, rel, t[i:j], None)
                if fn:
                    fns.append(fn)
                elif why not in ("not a function", "no match", "constructor"):
                    skipped.append((rel, s[:90], why))
                i = j
                # a constructor's initialiser list, or `= default`, may end with ; handled by the next loop
                stmt = ""
            else:
                i = match_brace(t, i)
                stmt = ""
        elif c == "}":
            if stack:
                e = stack.pop()
                if e[0] == "nsmarker":
                    for _ in range(e[1]):
                        stack.pop()
            stmt = ""
            i += 1
        else:
            stmt += c
            i += 1


# ---------------------------------------------------------------------------------------------------------------------------------------------- output
def type_names(text):
    """qualified identifiers in a piece of a signature that may be types"""
    out = []
    for m in re.finditer(r"(?<![\w:.])((?:::)?[A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*)", text):
        name = re.sub(r"\s+", "", m.group(1))
        if name.split("::")[0] in KEYWORDS or name in KEYWORDS:
            continue
        out.append(name)
    return out


def resolve(name, scope, types):
    """the qualified name a type used in `scope` stands for, or None"""
    parts = name.lstrip(":").split("::")
    for k in range(len(scope), -1, -1):
        cand = "::".join(scope[:k] + parts)
        if cand in types.kinds:
            return cand
    return None


def qualified(fn):
    return "::".join(fn.scope + fn.cls + [fn.name])


def probe_expr(fn):
    q = qualified(fn)
    if fn.cls and not fn.static:
        c = "::".join(fn.scope + fn.cls)
        return "static_cast<%s (%s::*)(%s)%s>(&%s)" % (fn.ret, c, fn.params, " const" if fn.const else "", q)
    return "static_cast<%s (*)(%s)>(&%s)" % (fn.ret, fn.params, q)


class Node:
    def __init__(self, kind, name):
        self.kind, self.name = kind, name  # "ns" | "cls"
        self.kids, self.fwd, self.lines = {}, [], []  # fwd: type declarations; lines: (text, fn index) declarations of functions


def layout(items, types, std_used, forward):
    """the declarations as text, one per line, grouped so that a class is defined once: returns (lines, {line number: index into items}).
    Two passes: first every type's forward declaration and the aliases (in their namespaces), then the functions (classes defined once, nested types inside)."""
    root = Node("ns", "")
    class_keys = set()
    for fn, *_r in items:
        for j in range(len(fn.cls)):
            class_keys.add("::".join(fn.scope + fn.cls[: j + 1]))
    for q in forward["types"]:
        parent = q.rpartition("::")[0]
        if types.kinds.get(parent, "") in ("struct", "class", "union"):
            class_keys.add(parent)

    def node_for(path):
        n = root
        for k, part in enumerate(path):
            key = "::".join(path[: k + 1])
            n = n.kids.setdefault(part, Node("cls" if key in class_keys else "ns", part))
        return n

    aliases = []
    for q in sorted(forward["types"]):
        kind = types.kinds[q]
        parts = q.split("::")
        if kind.startswith("enum class:"):
            decl = "enum class " + parts[-1] + " : " + kind.split(":", 1)[1] + ";"
        elif kind.startswith("enum:"):
            if not kind.split(":", 1)[1]:
                continue
            decl = "enum " + parts[-1] + " : " + kind.split(":", 1)[1] + ";"
        elif kind == "alias":
            continue
        else:
            decl = kind + " " + parts[-1] + ";"
        node_for(parts[:-1]).fwd.append(decl)
    for q in sorted(forward["aliases"]):
        ns, nm, text = types.aliases[q]
        aliases.append((ns, "using " + nm + " = " + text))
    for idx, (fn, *_r) in enumerate(items):
        n = node_for(fn.scope + fn.cls)
        n.lines.append((("static " if fn.static and fn.cls else "") + fn.ret + " " + fn.name + "(" + fn.params + ")" + (" const" if fn.const else "") + ";", idx))

    out = ["// native_decls.hpp - GENERATED by tools/gen_native_decls.py; do not edit. The engine's functions as bare declarations, for GP_HOOK.",
           "// A native mod includes this INSTEAD of the headers that define the functions (a header that defines one inline gives the mod its own copy, and a hook on",
           "// that changes nothing). Types whose fields the mod needs come from the engine's headers, included BEFORE this file. See the native mods guide.",
           "#pragma once", "#include <cstdint>", "#include <cstddef>"]
    for h in sorted(std_used):
        if h not in ("<cstdint>", "<cstddef>"):
            out.append("#include " + h)
    for sname in sorted(forward["sdl"]):
        out.append("struct " + sname + ";")
    out.append("")
    where = {}

    def pass1(n):  # forward declarations of the types that live in namespaces
        for key in sorted(n.kids):
            k = n.kids[key]
            if k.kind != "ns":
                continue
            out.append("namespace %s {" % k.name)
            out.extend(k.fwd)
            pass1(k)
            out.append("}")
    out.extend(root.fwd)
    pass1(root)
    for ns, text in aliases:
        out.append("".join("namespace %s { " % p for p in ns) + text + "; " + "} " * len(ns))
    out.append("")

    def pass2(n):
        # classes first (a function may name a nested type, StarterPool::Entry, so its class has to be defined by then), then this scope's functions, then the namespaces
        order = sorted(n.kids, key=lambda key: (n.kids[key].kind != "cls", key))
        for key in order:
            k = n.kids[key]
            if k.kind == "ns":
                continue
            out.append("struct %s {" % k.name)
            out.append("public:")
            out.extend(k.fwd)  # nested types are declared inside their class
            pass2(k)               # nested classes, then the class's own functions
            out.append("};")
        for text, idx in n.lines if n is not root else []:
            out.append(text)
            where[len(out) - 1] = idx
        for key in order:
            k = n.kids[key]
            if k.kind != "ns":
                continue
            out.append("namespace %s {" % k.name)
            pass2(k)
            out.append("}")
    pass2(root)
    for text, idx in root.lines:
        out.append(text)
        where[len(out) - 1] = idx
    return out, where


def fix_owners(fns, types):
    """`ns::Class::fn` defined outside its class: which of the leading names are namespaces and which are classes"""
    out = []
    for fn in fns:
        owner = getattr(fn, "qual_owner", None)
        if owner is None:
            out.append(fn)
            continue
        found = False
        for k in range(len(owner)):
            for base in range(len(fn.scope), -1, -1):
                key = "::".join(fn.scope[:base] + owner[: k + 1])
                if types.kinds.get(key, "") in ("struct", "class", "union"):
                    fn.scope = fn.scope[:base] + owner[:k]
                    fn.cls = owner[k:]
                    found = True
                    break
            if found:
                break
        if found:
            out.append(fn)
    return out


def sig_type(fn):
    """the function's type as a pointer: a member takes the object first (const if the member is)"""
    if fn.cls and not fn.static:
        c = "::".join(fn.cls)
        return "%s (*)(%s%s *%s)" % (fn.ret, "const " if fn.const else "", c, (", " + fn.params) if fn.params else "")
    return "%s (*)(%s)" % (fn.ret, fn.params)


def tag_name(fn, used):
    base = "GpFn_" + "_".join(fn.cls + [fn.name])
    key = (tuple(fn.scope), base)
    name, k = base, 2
    while (tuple(fn.scope), name) in used:
        name = "%s_%d" % (base, k)
        k += 1
    used.add((tuple(fn.scope), name))
    return name


def write_tags(final, types, skipped):
    """the output: per function a tag with the verified mangled name and the exact signature. The tag is written inside the function's own namespace, so the
    types in its signature are found exactly as they are in the source; and nothing here defines a class or a function, so the file can sit beside the engine's headers."""
    forward = {"types": set(), "aliases": set(), "sdl": set()}
    std_used = set()
    for fn, fwd, ali, std, sdl, sym in final:
        forward["types"] |= fwd
        forward["aliases"] |= ali
        forward["sdl"] |= sdl
        std_used |= std
    lines, _w = layout([], types, std_used, forward)  # with no functions this writes just the includes, forward declarations and aliases
    head = [l for l in lines if not l.startswith("//") and l != "#pragma once"]
    top = ["// native_decls.hpp - GENERATED by tools/gen_native_decls.py from the headers under src/ and the exe's exported symbols; do not edit.",
           "// For each engine function a tag: its mangled name (checked against the exe) and its exact signature as a function pointer type. Include the engine headers whose",
           "// types you need FIRST (this file only forward-declares), then this file, then:",
           "//     static void myDrawEvent(WorldDraw *self, const gp::WorldItem &e, float x, float y) { GP_ORIGINAL_FN(GpFn_WorldDraw_drawEvent)(self, e, x, y); }",
           "//     GP_HOOK_FN(GpFn_WorldDraw_drawEvent, myDrawEvent);       // a replacement of another type is a compile error",
           "// A tag is named GpFn_<Class>_<function> and sits in the function's own namespace (gp::GpFn_clearFrame). A member function takes the object first (const C * for",
           "// a const member). Nothing here defines a class or a function and nothing takes an address, so a function the engine defines inline in a header cannot hand",
           "// you the mod's own copy. Left out: templates, virtual functions, operators, constructors, `auto` returns with a value, and anything that names a type nested in a",
           "// class (write those by hand with api->detour).",
           "#pragma once"]
    used = set()
    entries = []
    for fn, fwd, ali, std, sdl, sym in sorted(final, key=lambda x: (x[0].file, qualified(x[0]))):
        nm = tag_name(fn, used)
        text = "struct %s { using Fn = %s; static constexpr const char *sym = \"%s\"; static inline Fn orig = nullptr; };" % (nm, sig_type(fn), sym)
        wrapped = "".join("namespace %s { " % p for p in fn.scope) + text + " }" * len(fn.scope)
        entries.append((fn, wrapped))
    nl = chr(10)
    with tempfile.TemporaryDirectory() as tmp:
        for attempt in range(8):
            hdr = nl.join(top + head + [e[1] for e in entries]) + nl
            path = os.path.join(tmp, "tags.hpp")
            with open(path, "w") as f:
                f.write(hdr)
            r = subprocess.run([CXX, "-std=c++17", "-fsyntax-only", "-w", "-x", "c++", path], capture_output=True, text=True)
            if r.returncode == 0:
                break
            first = len(top) + len(head) + 1  # line number of the first entry
            bad = set()
            for m in re.finditer(r"tags[.]hpp:(\d+):\d+: error", r.stderr):
                k = int(m.group(1)) - first
                if 0 <= k < len(entries):
                    bad.add(k)
            if not bad:
                print(r.stderr[:1500], file=sys.stderr)
                sys.exit("the generated tags do not compile and the errors could not be pinned to a function")
            for k in sorted(bad):
                skipped.append((entries[k][0].file, qualified(entries[k][0]), "tag does not compile"))
            entries = [e for k, e in enumerate(entries) if k not in bad]
        else:
            sys.exit("gave up making the tags compile")
    with open(OUT, "w", encoding="utf-8", newline=nl) as f:
        f.write(hdr)
    return len(entries)


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "GigaEngine.exe")
    if not os.path.exists(exe):
        sys.exit("no exe at %s (build the game with: make -j12 RELEASE=1 NATIVE=1)" % exe)
    nm = subprocess.run(["nm", exe], capture_output=True, text=True).stdout.split("\n")
    exported = set(l.split()[-1] for l in nm if re.match(r"^[0-9a-f]+ [TtDdBbRr] ", l))
    fns, skipped, types = [], [], Types()
    for dp, _, fs in os.walk(SRC):
        for f in sorted(fs):
            if f.endswith(".hpp") and f != "native_decls.hpp":
                scan_file(os.path.join(dp, f), fns, types, skipped)
    fns = fix_owners(fns, types)
    # one per signature
    seen, uniq = set(), []
    for fn in fns:
        key = (qualified(fn), fn.params, fn.const, fn.static)
        if key not in seen:
            seen.add(key)
            uniq.append(fn)
    fns = uniq
    print("scanned: %d candidate functions, %d skipped, %d types" % (len(fns), len(skipped), len(types.kinds)), file=sys.stderr)

    def prepare(fn_list):
        """the declarations of those functions that only mention types we can spell; with what they need"""
        keep, why = [], {}
        for fn in fn_list:
            fwd, ali, std, sdl, ok = set(), set(), set(), set(), True
            if fn.cls:  # the tag names the object's class
                ckey = "::".join(fn.scope + fn.cls)
                if len(fn.cls) > 1 or ckey not in types.kinds:
                    skipped.append((fn.file, qualified(fn), "nested class " + ckey))
                    continue
                fwd.add(ckey)
            for part in (fn.ret, fn.params):
                for name in type_names(part):
                    base = name.split("::")[0]
                    if name.startswith("std::") or name in ("size_t", "uint8_t") or name.split("::")[0] == "std":
                        short = name.split("::")[1] if name.startswith("std::") else name
                        if short in STD_HEADERS:
                            std.add(STD_HEADERS[short])
                        continue
                    if name in SDL_STRUCTS:
                        sdl.add(name)
                        continue
                    if base.startswith("SDL_") or base.startswith("Uint") or base.startswith("Sint"):
                        ok = False
                        why[fn.name] = "SDL type " + name
                        break
                    q = resolve(name, fn.scope + fn.cls, types)
                    if q is None:
                        if re.fullmatch(r"[a-z]\w*", name) and name not in KEYWORDS and "::" not in name and len(name) <= 2:
                            continue  # a parameter's own name
                        # an unknown word: a parameter name is also an identifier; treat names that are not capitalised-looking and unqualified as parameter names
                        if "::" not in name and not (name[0].isupper()):
                            continue
                        ok = False
                        why[fn.name] = "unknown type " + name
                        break
                    kind = types.kinds[q]
                    if types.kinds.get(q.rpartition("::")[0], "") in ("struct", "class", "union"):
                        ok = False
                        why[fn.name] = "nested type " + q
                        break
                    if kind == "alias":
                        ans = types.aliases[q][0]
                        deps = set()
                        for nm2 in type_names(types.aliases[q][2]):
                            if nm2.startswith("std::"):
                                short = nm2.split("::")[1]
                                if short in STD_HEADERS:
                                    std.add(STD_HEADERS[short])
                                continue
                            if nm2.split("::")[0] in ("size_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t", "int64_t") or nm2 in SDL_STRUCTS:
                                if nm2 in SDL_STRUCTS:
                                    sdl.add(nm2)
                                continue
                            q2 = resolve(nm2, ans, types)
                            if q2 is None or types.kinds[q2] in ("alias",) or types.kinds[q2].startswith("enum:") and not types.kinds[q2].split(":", 1)[1]:
                                ok = False
                                why[fn.name] = "alias needs " + nm2
                                break
                            deps.add(q2)
                        if not ok:
                            break
                        ali.add(q)
                        fwd |= deps
                    else:
                        if kind == "enum:" or kind.startswith("enum:") and not kind.split(":", 1)[1]:
                            ok = False
                            why[fn.name] = "unfixed enum " + q
                            break
                        fwd.add(q)
                if not ok:
                    break
            if ok:
                keep.append((fn, fwd, ali, std, sdl))
            else:
                skipped.append((fn.file, qualified(fn), why.get(fn.name, "?")))
        return keep

    keep = prepare(fns)
    mangled = {}
    with tempfile.TemporaryDirectory() as tmp:
        for attempt in range(8):
            forward = {"types": set(), "aliases": set(), "sdl": set()}
            std_used = set()
            for fn, fwd, ali, std, sdl in keep:
                forward["types"] |= fwd
                forward["aliases"] |= ali
                forward["sdl"] |= sdl
                std_used |= std
            lines, where = layout(keep, types, std_used, forward)
            header_path = os.path.join(tmp, "decls.hpp")
            with open(header_path, "w") as f:
                f.write("\n".join(lines) + "\n")
            probe = ['#include "decls.hpp"', "template <class T> void sink(T);"]
            for k, (fn, *_r) in enumerate(keep):
                probe.append("void probe_%d() { sink(%s); }" % (k, probe_expr(fn)))
            pp = os.path.join(tmp, "probe.cpp")
            with open(pp, "w") as f:
                f.write("\n".join(probe) + "\n")
            r = subprocess.run([CXX, "-std=c++17", "-S", "-O0", "-w", "-I", tmp, pp, "-o", os.path.join(tmp, "probe.s")], capture_output=True, text=True)
            if r.returncode == 0:
                break
            if os.environ.get("GEN_DEBUG") and attempt == 0:
                import shutil
                shutil.copy(header_path, os.path.join(os.environ.get("TEMP", "."), "decls_debug.hpp"))
                print(r.stderr[:3500], file=sys.stderr)
            if os.environ.get("GEN_DEBUG"):
                msgs = {}
                for m in re.finditer(r": error: (.*)", r.stderr):
                    key = re.sub(r"'[^']*'", "'_'", m.group(1))[:90]
                    msgs[key] = msgs.get(key, 0) + 1
                print("attempt %d: %d errors; top:" % (attempt, sum(msgs.values())), file=sys.stderr)
                for key, c in sorted(msgs.items(), key=lambda x: -x[1])[:8]:
                    print("   %5d  %s" % (c, key), file=sys.stderr)
            bad_decl, bad_probe = set(), set()
            for m in re.finditer(r"(decls\.hpp|probe\.cpp):(\d+):\d+: error", r.stderr):
                line = int(m.group(2))
                if m.group(1) == "decls.hpp":
                    if line - 1 in where:
                        bad_decl.add(where[line - 1])
                else:
                    bad_probe.add(line - 3)
            bad = set(k for k in bad_decl | bad_probe if 0 <= k < len(keep))
            if not bad:
                print(r.stderr[:2000], file=sys.stderr)
                sys.exit("the generated declarations do not compile and the errors could not be pinned to a function")
            for k in sorted(bad):
                skipped.append((keep[k][0].file, qualified(keep[k][0]), "does not compile"))
            keep = [x for k, x in enumerate(keep) if k not in bad]
        else:
            sys.exit("gave up making the declarations compile")
        asm = open(os.path.join(tmp, "probe.s"), encoding="utf-8", errors="replace").read()
        # the probe functions: find each one's block and the _Z symbol it refers to (not sink<...> or itself)
        for k, (fn, *_r) in enumerate(keep):
            m = re.search(r"^_Z\d+probe_%dv:\n(.*?)^\s*\.seh_endproc" % k, asm, re.S | re.M)
            if not m:
                continue
            syms = [s for s in re.findall(r"\b(_Z[A-Za-z0-9_]+)", m.group(1)) if "sink" not in s and "probe_" not in s]
            if syms:
                mangled[k] = syms[0]
    final, unmatched = [], 0
    for k, (fn, fwd, ali, std, sdl) in enumerate(keep):
        sym = mangled.get(k)
        if sym and sym in exported:
            final.append((fn, fwd, ali, std, sdl, sym))
        else:
            unmatched += 1
            skipped.append((fn.file, qualified(fn), "not in the exe (inlined away, or never used)" if sym else "no symbol found"))
    forward = {"types": set(), "aliases": set(), "sdl": set()}
    std_used = set()
    for fn, fwd, ali, std, sdl, sym in final:
        forward["types"] |= fwd
        forward["aliases"] |= ali
        forward["sdl"] |= sdl
        std_used |= std
    written = write_tags(final, types, skipped)
    print("wrote %s: %d functions the exe really has (%d left out)" % (os.path.relpath(OUT, ROOT), written, len(skipped) + unmatched), file=sys.stderr)
    reasons = {}
    for _f, _s, why in skipped:
        reasons[why.split(" ")[0] + " " + " ".join(why.split(" ")[1:2])] = reasons.get(why.split(" ")[0] + " " + " ".join(why.split(" ")[1:2]), 0) + 1
    for why, c in sorted(reasons.items(), key=lambda x: -x[1])[:12]:
        print("  left out: %-32s %d" % (why.strip(), c), file=sys.stderr)


if __name__ == "__main__":
    main()
