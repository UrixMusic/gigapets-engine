#!/usr/bin/env python3
"""slice_walk.py - take a group of lambdas out of runWalk() (src/app/walk.cpp) into a class in src/game/walk/<header>.

The lambdas of runWalk() become the methods of a class; whatever they use from the rest of the function (variables, other lambdas) comes in through an
`Env` struct holding references and std::functions under the same names, so the bodies read exactly as before. In runWalk() each moved lambda is left as a
small forwarder (same name), so the code that stays does not change.

    python tools/slice_walk.py spec.json [--dry]

spec.json:
  { "class": "ItemScreen",                 # the class (the header defines <class>Env and <class>)
    "header": "walk_items.hpp",            # file in src/game/walk/
    "lambdas": ["buildFiltered", ...],     # lambdas to move, by name (any order: they are kept in the order they are in walk.cpp)
    "assigns": ["svc.enterRoom"],          # statements 'target = [&](...) {...};' to move too (target stays a std::function the rest of the code calls)
    "types":  ["HoleFill"],                # local structs of runWalk() to move to the header first (their text is copied as is)
    "env":    { "name": "type" },          # types that the tool cannot find out (it asks the compiler for the rest, see below)
    "defaults": { "sfx": "int id, int vol = 255" }   # a helper with default arguments: it is kept as a method with those parameters
  }

How the Env is found: the tool generates the class with an empty Env, compiles (-fsyntax-only) and reads the "'x' was not declared" errors; for every such name it looks
the declaration up in runWalk() (a variable: its type; a lambda: the signature the compiler prints for it), adds it to Env and repeats until the compile is clean or
nothing new can be found (then it prints what is left, for the spec's "env"). It edits walk.cpp in place: use git to take it back.

Caveat: the class is built after the last moved lambda, so a forwarder must not be CALLED by code that runs before that line (a printout at setup, say): move such a call
below the construction (the game then dies at start with exit code 3: a call through the empty pointer).
"""
import json, re, subprocess, sys, os

NL = chr(10)
CR = chr(13)
SRC = 'src/app/walk.cpp'
FUNC = 'int runWalk('       # the function the lambdas are taken out of
DIR = 'src/game/walk'      # where the generated headers go
INCDIR = '../game/walk'    # how walk.cpp includes them
INC_BEFORE = None          # insert the #include before this line (default: after the last include of INCDIR)
_specs = [a for a in sys.argv[1:] if a.endswith('.json')]
if _specs:
    _sp = json.load(open(_specs[0]))
    SRC = _sp.get('source', SRC)
    FUNC = _sp.get('function', FUNC)
    DIR = _sp.get('dir', DIR)
    INCDIR = _sp.get('include_dir', INCDIR)
    INC_BEFORE = _sp.get('include_before', INC_BEFORE)
INC = ['-Isrc/engine', '-Isrc/loaders', '-Isrc/game', '-Ithird_party', '-ID:/libs/sdl2/x86_64-w64-mingw32/include']
CXX = ['g++', '-std=c++17', '-w', '-fsyntax-only'] + INC


def read(p):
    return open(p, encoding='utf-8', errors='replace', newline='').read().replace(CR + NL, NL)


def write(p, text):
    open(p, 'w', encoding='utf-8', newline='').write(text)


def statements(L, first, last):
    """top-level (indent 8) statements of runWalk between lines first..last: (start, end, header-line)"""
    out = []
    i = first
    while i < last:
        l = L[i]
        if l.startswith('        ') and not l.startswith('         ') and l.strip() and not l.strip().startswith('//') and l.strip() not in ('{', '}', '};'):
            j = i
            depth = 0
            # a statement ends at the first line at indent 8 that ends with ';' or '}' (lambda) once braces balance
            while True:
                code = re.sub(r'\s*//.*$', '', L[j])  # (a trailing comment is not code; strings with // in them do not occur here)
                depth += code.count('{') - code.count('}')
                if depth <= 0 and (code.rstrip().endswith(';') or code.rstrip().endswith('}')):
                    break
                j += 1
            out.append((i, j, l))
            i = j + 1
        else:
            i += 1
    return out


def lambda_header(l):
    l = re.sub(r'\s*//.*$', '', l)
    m = re.match(r'^        (?:(?:const )?auto (\w+)|([\w\.]+)) = \[(&|&[^\]]*)\]\s*(\(.*\))?\s*(->\s*[\w:<>\*& ,]+?)?\s*$', l)
    if not m:
        return None
    return (m.group(1) or m.group(2), m.group(4) or '()', (m.group(5) or '').strip())


def split_params(params):
    """'(int a, std::function<void(int, int)> f = {}, const T &x)' -> [('int a', 'a'), ...] (type text, name)"""
    inner = params.strip()[1:-1]
    parts, depth, cur = [], 0, ''
    for ch in inner:
        if ch in '<({[':
            depth += 1
        elif ch in '>)}]':
            depth -= 1
        if ch == ',' and depth == 0:
            parts.append(cur)
            cur = ''
        else:
            cur += ch
    if cur.strip():
        parts.append(cur)
    out = []
    for p in parts:
        core = re.sub(r'\s*=.*$', '', p.strip())
        m = re.search(r'([A-Za-z_]\w*)\s*$', core)
        out.append((p.strip(), m.group(1) if m else ''))
    return out


def run_walk_range(L):
    s = next(i for i, l in enumerate(L) if l.startswith(FUNC))
    e = next(i for i in range(s, len(L)) if L[i] == '}')
    return s, e


def convert(name, params, ret, body_lines, mname):
    rtype = 'auto' if not ret else ret.lstrip('-> ').strip()
    hdr = '    %s %s%s' % (rtype, mname, params)
    out = []
    for x in body_lines:
        out.append(x[4:] if x.startswith('    ') else x)
    if out and out[-1].strip() == '};':
        out[-1] = '    }'
    fixed = []
    for x in out:
        t = x.strip()
        if len(out) == 1 and t.startswith('{') and t.endswith('};') and len(t) > 2:  # the whole body on one line
            x = '    ' + t[:-1]
        fixed.append(x)
    return NL.join([hdr] + fixed)


def main():
    spec = json.load(open(sys.argv[1]))
    dry = '--dry' in sys.argv
    L = read(SRC).split(NL)
    rs, re_ = run_walk_range(L)
    st = statements(L, rs + 1, re_)
    want = set(spec['lambdas'])
    assigns = set(spec.get('assigns', []))
    found = {}
    for (a, b, hline) in st:
        h = lambda_header(hline)
        if h and (h[0] in want or h[0] in assigns):
            found[h[0]] = (a, b, h)
    missing = [n for n in list(want) + list(assigns) if n not in found]
    if missing:
        raise SystemExit('not found as lambdas at the top level of runWalk: ' + ', '.join(missing))
    order = sorted(found.items(), key=lambda kv: kv[1][0])
    last_pos = order[-1][1][1]

    # types to move
    type_texts = []
    type_ranges = []
    for t in spec.get('types', []):
        s0 = next(i for i in range(rs, re_) if L[i].strip().startswith('struct ' + t) and L[i].startswith('        struct'))
        c = s0
        while L[c - 1].strip().startswith('//'):
            c -= 1
        e0 = next(i for i in range(s0, re_) if L[i].startswith('        };'))
        type_texts.append(NL.join(x[8:] if x.startswith('        ') else x for x in L[c:e0 + 1]))
        type_ranges.append((c, e0))

    static_texts = []
    for pre in spec.get('statics', []):
        hit = [(a, b, h) for (a, b, h) in st if h.strip().startswith(pre)]
        if not hit:
            raise SystemExit('static not found: ' + pre)
        a, b, h = hit[0]
        c = a
        while L[c - 1].strip().startswith('//'):
            c -= 1
        txt = [x[4:] if x.startswith('    ') else x for x in L[c:b + 1]]
        txt[len(L[c:a])] = txt[len(L[c:a])].replace('static ', 'static inline ', 1)
        static_texts.append(NL.join(txt))
        type_ranges.append((c, b))

    methods = []
    methods_names = []
    assign_info = []
    for name, (a, b, (n2, params, ret)) in order:
        comments = []
        c = a
        while L[c - 1].strip().startswith('//'):
            c -= 1
        comments = ['    ' + x.strip() for x in L[c:a]]
        mname = name
        if name in assigns:
            mname = name.replace('.', '_') + 'Run'
            assign_info.append((name, mname, params))
        else:
            methods_names.append(name)
        body = L[a + 1:b + 1]
        methods.append(NL.join(comments + [convert(name, params, ret, body, mname)]))

    cls = spec['class']
    env_types = dict(spec.get('env', {}))
    defaults = spec.get('defaults', {})
    cache_file = 'build/slice_env_%s.json' % cls
    env = {}
    if os.path.exists(cache_file):
        env = {k: v for k, v in json.load(open(cache_file)).items() if not v.startswith('?')}   # (a type the probe could not give is asked for again)
    env.update(env_types)

    def gen_header():
        h = []
        h.append('// %s - sliced out of runWalk() by tools/slice_walk.py: the lambdas of walk.cpp listed in the tool\'s spec are the methods of %s.' % (spec['header'], cls))
        h.append('// What they need from the rest of the walk session comes in through %sEnv, under the names they had, so the bodies read as before.' % cls)
        h.append('#pragma once')
        h.append('#include <functional>')
        h.append('#include <map>')
        h.append('#include <memory>')
        h.append('#include <vector>')
        h.append('')
        for t in type_texts:
            h.append(t)
            h.append('')
        h.append('struct %sEnv' % cls)
        h.append('{')
        for n, t in sorted(env.items()):
            t = t.replace('std::__cxx11::basic_string<char>', 'std::string')
            t = re.sub(r'\w+\([^)]*\)::', '', t)  # a struct local to runWalk(), moved to the header by the spec's types: its plain name
            t = re.sub(r'runWalk\([^)]*\)::', '', t)   # a struct local to runWalk(): moved to the header by the spec's "types", so its plain name
            if t.startswith('fn:'):
                h.append('    std::function<%s> %s;' % (t[3:], n + ('Fn' if n in defaults else '')))
            elif t.startswith('?'):
                raise SystemExit("type of %s is unknown (%s): put it in the spec env" % (n, t))
            else:
                if '$' in t:                       # a declarator the spec spells out ('const int (&$)[3]')
                    h.append('    %s;' % t.replace('$', n))
                    continue
                if not t.endswith('&'):
                    t += ' &'   # a variable of runWalk() (a pointer too: the code may point it elsewhere): the Env refers to it
                h.append('    %s%s;' % (t if t.endswith('&') else t + ' ', n))
        h.append('};')
        h.append('')
        h.append('class %s : public %sEnv' % (cls, cls))
        h.append('{')
        h.append('public:')
        h.append('    explicit %s(%sEnv env) : %sEnv(std::move(env)) {}' % (cls, cls, cls))
        for n, params in defaults.items():
            args = ', '.join(re.sub(r'\s*=.*', '', p).split()[-1].lstrip('&*') for p in params.split(','))
            h.append('    void %s(%s) { %sFn(%s); }' % (n, params, n, args))
        h.append('')
        for t in static_texts:
            h.append(t)
            h.append('')
        body = (NL + NL).join(methods)
        # a lambda inside a moved body that captures an Env member by name ([&create, slot]): members are not captured by name, `this` is
        def fixcap(m):
            items = [x.strip() for x in m.group(1).split(',')]
            keep = [x for x in items if not (x.startswith('&') and x[1:] in env)]
            if len(keep) == len(items):
                return m.group(0)
            if 'this' not in keep and '&' not in keep and '=' not in keep:
                keep.insert(0, 'this')
            return '[' + ', '.join(keep) + ']'
        body = re.sub(r'\[([^\[\]]*)\](?=\s*[({])', fixcap, body)
        h.append(body)
        h.append('};')
        return NL.join(h) + NL

    # ---- new walk.cpp text
    def gen_walk():
        new = list(L)
        remove = []
        ctl = '%sCtl' % (cls[0].lower() + cls[1:])
        # forwarders at each original place; the controller is built after the last one
        repl = {}
        for name, (a, b, (n2, params, ret)) in order:
            c = a
            while L[c - 1].strip().startswith('//'):
                c -= 1
            if name in assigns:
                tgt, mname, prm = [x for x in assign_info if x[0] == name][0]
                names = ', '.join(n for t, n in split_params(prm)) if prm.strip() != '()' else ''
                ret_kw = 'return ' if False else ''
                repl[(a, b)] = (c, ['        %s = [&]%s { return (*%s).%s(%s); };' % (tgt, prm, ctl, mname, names)])
            else:
                if '(' in params and 'auto' not in params and params.strip() != '()':
                    sp_ = split_params(params)
                    repl[(a, b)] = (c, ['        auto %s = [&]%s -> decltype(auto) { return (*%s).%s(%s); };' % (name, params, ctl, name, ', '.join(n for t, n in sp_))])
                elif params.strip() == '()':
                    repl[(a, b)] = (c, ['        auto %s = [&]() -> decltype(auto) { return (*%s).%s(); };' % (name, ctl, name)])
                else:
                    repl[(a, b)] = (c, ['        auto %s = [&](auto &&...a) -> decltype(auto) { return (*%s).%s(std::forward<decltype(a)>(a)...); };' % (name, ctl, name)])
        # build the new line list
        out = []
        i = 0
        spans = sorted([(v[0], k[1], v[1]) for k, v in repl.items()] + [(c, e0, None) for (c, e0) in type_ranges])
        pos = 0
        for (s0, e0, rep) in spans:
            out.extend(L[pos:s0])
            if rep:
                out.extend(rep)
            pos = e0 + 1
            if e0 == last_pos:
                pass
        out.extend(L[pos:])
        # declare the controller pointer before the first extracted lambda and build it after the last
        first_a = min(v[0] for v in repl.values())
        # find indices in `out` by searching the forwarder text
        first_text = [x for x in out if x.startswith('        auto %s = [&]' % order[0][0]) or x.startswith('        %s = [&]' % order[0][0])]
        idx_first = out.index(first_text[0])
        out.insert(idx_first, '        std::unique_ptr<%s> %s; // built below, once everything it takes is declared (%s)' % (cls, ctl, spec['header']))
        last_name = order[-1][0]
        last_text = [x for x in out if x.startswith('        auto %s = [&]' % last_name) or x.startswith('        %s = [&]' % last_name)]
        idx_last = out.index(last_text[0])
        init = ['        {',
                '            %sEnv env{%s};' % (cls, ', '.join(sorted(env.keys()))),
                '            %s = std::make_unique<%s>(std::move(env));' % (ctl, cls)]
        init.append('        }')
        out[idx_last + 1:idx_last + 1] = init
        text = NL.join(out)
        inc = '#include "%s/%s"' % (INCDIR, spec['header'])
        if inc not in text:
            if INC_BEFORE and INC_BEFORE in text:
                text = text.replace(INC_BEFORE, inc + NL + INC_BEFORE, 1)
            else:
                lines = text.split(NL)
                last = max(i for i, l in enumerate(lines) if l.startswith('#include "%s/' % INCDIR))   # after the last walk header: it may use their types
                lines.insert(last + 1, inc)
                text = NL.join(lines)
        return text

    return spec, gen_header, gen_walk, env, cache_file, dry, defaults


if __name__ == '__main__' and not (len(sys.argv) > 2 and sys.argv[1] in ('--probe', '--auto')):
    spec, gen_header, gen_walk, env, cache_file, dry, defaults = main()
    hdr_path = DIR + '/' + spec['header']
    write(hdr_path, gen_header())
    write(SRC, gen_walk())
    print('wrote', hdr_path, 'and edited', SRC)


# ---------------------------------------------------------------------------------------------------------------------------------
# python tools/slice_walk.py --probe spec.json name1 name2 ...   asks the compiler for the types of those names (as they are where the last moved lambda is)
def probe(spec_path, names):
    spec = json.load(open(spec_path))
    L = read(SRC).split(NL)
    rs, re_ = run_walk_range(L)
    st = statements(L, rs + 1, re_)
    wanted = set(spec['lambdas']) | set(spec.get('assigns', []))
    positions = [a for (a, b, h) in st if lambda_header(h) and lambda_header(h)[0] in wanted]
    at = max(positions)

    def build(lines_for):
        out = list(L[:at]) + lines_for + list(L[at:])
        out.insert(rs, 'template <class T> struct slice_show;')
        write('src/app/walk_probe_tmp.cpp', NL.join(out))
        r = subprocess.run(CXX + ['src/app/walk_probe_tmp.cpp'], capture_output=True, text=True)
        os.remove('src/app/walk_probe_tmp.cpp')
        return r.stderr

    lines = ['        { slice_show<decltype(%s)> probe_%s; }' % (n, n) for n in names]
    err = build(lines)
    result = {}
    lambdas = []
    for n in names:
        m = re.search(r"slice_show<(.*)> probe_%s\b" % re.escape(n), err)
        if not m:
            result[n] = '?'
            continue
        t = m.group(1).strip()
        if '<lambda(' in t:
            lambdas.append(n)
        else:
            result[n] = t
    if lambdas:
        lines = ['        { slice_show<decltype(&std::remove_reference_t<decltype(%s)>::operator())> probe_%s; }' % (n, n) for n in lambdas]
        err = build(lines)
        for n in lambdas:
            m = re.search(r"slice_show<(.*)> probe_%s\b" % re.escape(n), err)
            if not m:
                result[n] = '?'
                continue
            t = m.group(1).strip()
            mm = re.match(r'^(.*?) \(.*::<lambda\((.*?)\)>::\*\)\((.*?)\) const$', t)
            if not mm:
                result[n] = '? ' + t
                continue
            result[n] = 'fn:%s(%s)' % (mm.group(1).strip(), mm.group(3))
    # forwarders of earlier slices are generic lambdas: take the parameters from the method they call, and ask the compiler what a call of the forwarder returns
    unknown = [n for n, t in result.items() if t.startswith('?')]
    sigs = {}
    for n in unknown:
        for f in os.listdir(DIR):
            txt = read(DIR + '/' + f)
            m = re.search(r'\n    (?:auto|[\w:<>&\* ,]+?) %s(\(.*?\))\s*\n    \{' % re.escape(n), txt, re.S)
            if m:
                ps = split_params(m.group(1))
                sigs[n] = [re.sub(r'\s*=.*$', '', t).strip() for t, nm in ps]
                sigs[n] = [t[:len(t) - len(nm)].strip() if nm and t.endswith(nm) else t for t, nm in zip(sigs[n], [nm for _, nm in ps])]
                break
    if sigs:
        lines = []
        for n, types in sigs.items():
            call = ', '.join('std::declval<%s>()' % t for t in types)
            lines.append('        { slice_show<decltype(%s(%s))> probe_%s; }' % (n, call, n))
        err = build(lines)
        for n, types in sigs.items():
            m = re.search(r"slice_show<(.*)> probe_%s" % re.escape(n), err)
            if m:
                result[n] = 'fn:%s(%s)' % (m.group(1).strip(), ', '.join(types))
    result = {k: v for k, v in result.items() if not v.startswith('decltype(')}   # (not a variable of runWalk(): a local of the moved code that only looked missing because of an earlier error)
    cache_file = 'build/slice_env_%s.json' % spec['class']
    env = json.load(open(cache_file)) if os.path.exists(cache_file) else {}
    env.update(result)
    json.dump(env, open(cache_file, 'w'), indent=1)
    for n, t in result.items():
        print('%-24s %s' % (n, t))


if len(sys.argv) > 2 and sys.argv[1] == '--probe':
    probe(sys.argv[2], sys.argv[3:])
    sys.exit(0)


# python tools/slice_walk.py --auto spec.json   : generate, compile, probe whatever is missing, regenerate (until it compiles, at most 5 rounds).  Needs walk.cpp committed (it is restored with git).
def auto(spec_path):
    spec = json.load(open(spec_path))
    hdr = DIR + '/' + spec['header']
    for rnd in range(5):
        subprocess.run(['git', 'checkout', SRC], capture_output=True)
        if os.path.exists(hdr):
            os.remove(hdr)
        r = subprocess.run([sys.executable, __file__, spec_path], capture_output=True, text=True)
        if r.returncode:
            print(r.stdout + r.stderr)
            return 1
        c = subprocess.run(CXX + ['src/app/gigaengine.cpp'], capture_output=True, text=True)
        errs = [l for l in c.stderr.split(NL) if 'error' in l]
        missing = sorted(set(re.findall(r"'([A-Za-z_0-9]+)' was not declared", c.stderr)))
        if not errs:
            print('round %d: compiles clean' % rnd)
            return 0
        if not missing:
            print('round %d: errors that are not missing names:' % rnd)
            print(NL.join(errs[:15]))
            return 1
        dflt = spec.get('defaults', {})
        missing = sorted(set(m[:-2] if m.endswith('Fn') and m[:-2] in dflt else m for m in missing))  # (a helper with default arguments is probed under its own name)
        print('round %d: missing %s' % (rnd, ' '.join(missing)))
        subprocess.run(['git', 'checkout', SRC], capture_output=True)
        os.remove(hdr)
        p = subprocess.run([sys.executable, __file__, '--probe', spec_path] + missing, capture_output=True, text=True)
        print(p.stdout[-1500:])
        bad = [l for l in p.stdout.split(NL) if len(l.split(None, 1)) == 2 and l.split(None, 1)[1].startswith('?')]
        if bad:
            print('types the probe could not give (put them in the spec env):')
            print(NL.join(bad))
            return 1
    return 1


if len(sys.argv) > 2 and sys.argv[1] == '--auto':
    sys.exit(auto(sys.argv[2]))
