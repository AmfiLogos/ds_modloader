#!/usr/bin/env python3
"""CHANGELOG.md of the three repos (ds_modloader, ds_multiplayer, ds_custommodes): one entry per released version.

Owner 2026-10-25 ("All three"): a CHANGELOG.md in each repo, a release check that FAILS when the version being released
has no entry, the GitHub release notes built FROM that entry, and an in-game "What's new" window (kit only) that shows
the entry once after the kit version changed. The same file serves all three repos (copy it unchanged).

Format (newest first; `lint` enforces it):
    # Changelog
    <free text>
    ## <player-visible name> (<id>)          one section per component: kit, multiplayer, custom-modes, gcd-cdr, ...
    ### Unreleased (<version>)               at most one, first in its section: the next version, still being filled
    ### <version> (<YYYY-MM-DD>)             one per released version, newest first
    - what changed, in plain English        bullets; a longer bullet goes on over lines indented by two spaces;
      (two spaces) more of the same bullet   a line ending in ":" groups the bullets under it ("Multiplayer:")
ROADMAP.md (same three repos): sections "## Now" and "## Next" list what is coming; each bullet there ends with an
id comment `<!-- id: <name> -->` (invisible on GitHub). The CHANGELOG bullet that ships it ends with
`<!-- roadmap: <name> -->` (also invisible; never shown in the What's new window). A line "Updated: YYYY-MM-DD" near
the top says when the roadmap was last brought up to date: each release moves its shipped items to "## Done" and
sets that date, so the roadmap is never older than the newest release.
A tag names its entry: v0.1.27 = (kit, 0.1.27); multiplayer-v0.1.26 = (multiplayer, 0.1.26); bepinex-mac-0.1.3 =
(bepinex-mac, 0.1.3).

Usage:
  changelog.py lint   [--file F]                          format + plain-player-language check (all entries)
  changelog.py check  --tag TAG [--file F] [--binary B]... [--notes N]
                                                           release check: a DATED entry for that version, not empty,
                                                           written in plain player English (no developer jargon);
                                                           --binary (kit): its in-game text is inside that loader
                                                           (dsload.dylib / baselib.dll, or every loader inside a kit
                                                           release file .dmg / .zip / Setup.exe), so the window shows it;
                                                           --notes: that release-notes file holds the entry (built from it)
  changelog.py notes  --tag TAG [--file F]                the entry's text (markdown) for the release notes
  changelog.py fill   --tag TAG --head H [--file F]       H with its line "<!-- CHANGELOG -->" replaced by the entry
  changelog.py cheader --version V --out O [--file F]     C header for the loader: the kit entry of version V as the
                                                           in-game text (empty when there is none: no window)
  changelog.py roadmap --roadmap R [--file F]             release check of ROADMAP.md R (owner 2026-10-16: "a clear to-do
                                                           on all GitHub projects"; PLAN_v013 item 12): FAIL when a "Now"
                                                           or "Next" bullet has no id, when a DATED entry of F ships one of
                                                           those ids, when R's "Updated: YYYY-MM-DD" line is older than
                                                           the newest dated entry of F, or when player bullets use
                                                           developer jargon (see ROADMAP below)
F defaults to CHANGELOG.md of the repo this tool sits in. Exit 1 = a check failed (the line says why).
"""
import argparse, os, re, sys

COMMENT = re.compile(r"\s*<!--.*?-->")
MD_LINK = re.compile(r"\[([^\]]+)\]\([^)]+\)")
RM_ID = re.compile(r"<!--\s*id:\s*([a-z0-9][a-z0-9-]*)\s*-->")
RM_SHIP = re.compile(r"<!--\s*roadmap:\s*([a-z0-9][a-z0-9-]*)\s*-->")
RM_UPDATED = re.compile(r"^Updated: (\d{4}-\d{2}-\d{2})\s*$")
DATE_IN_LINE = re.compile(r"\b(20\d{2}-\d{2}-\d{2})\b")
MOD_MAKER_LINE = re.compile(r"^-?\s*For mod makers:", re.I)
PLAYER_CHECK_SINCE = "2026-12-01"
JARGON_RULES = (
    ("code call / namespace", re.compile(r"\b\w+\(\)|::|\$\$")),
    ("code class.member name", re.compile(r"\b[A-Z][A-Za-z0-9_]+\.[A-Za-z_][A-Za-z0-9_]*\b")),
    ("code identifier with underscore", re.compile(r"\b[A-Za-z0-9]+_[A-Za-z0-9_]+\b")),
    ("source or binary filename", re.compile(r"\b[\w-]+\.(?:c|h|m|mm|cpp|py|sh|js|ts|tsv|json|dll|dylib|so)\b", re.I)),
    ("hex address", re.compile(r"\b0x[0-9a-fA-F]{3,}\b")),
    ("raw Steam build ID", re.compile(r"\b(?:build\s+\d{6,}|\d{8})\b", re.I)),
    ("raw internal mod ID", re.compile(
        r"\b(?:gcd-cdr|sound-fix|zetu-suite|live-hp|multi-bar|weapon-slot|locked-slots|"
        r"custom-modes|hell-difficulty|recruit-passives|dsmp-bridge)\b"
    )),
    ("developer jargon", re.compile(
        r"\b(?:"
        r"MSVC|inlined|inlining|RVAs?|UCRT|FMA3|il2cpp|QuickJS|arm64|x64|coroutines?|"
        r"float\s+boxing|dirty-checked|table\s+deltas?|lockstep|determinism|deterministic|"
        r"hooks?|hooked|fallbacks?|pooled|backend|compiler|minified|content-hashed|"
        r"PlayerSettings|EquipBypassList|bgsubs|DASText|CheckGameOver|SetUnits|OnSetUnit|TryResolve|"
        r"fastboot|structs?|predicate|scrubbing|share-link\s+bit|raycastTarget|zero-collision|"
        r"world-frame|per-frame|slot\s+mapping|static\s+archive|incremental\s+parallel|lazily|"
        r"lookups?|offsets?|trampolines?|deserializ\w*|serializ\w*|vtable|pointers?|regex|mutex|"
        r"thread-safe|code\s+patch(?:es)?|binary\s+patch(?:es)?|opcode|bytecode|malloc|refcount|"
        r"null-deref|segfault"
        r")\b",
        re.I,
    )),
)
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
MARK = "<!-- CHANGELOG -->"
H2 = re.compile(r"^## (?P<name>.+) \((?P<id>[a-z0-9][a-z0-9-]*)\)\s*$")
H3 = re.compile(r"^### (?:Unreleased \((?P<uver>\d+(?:\.\d+)+)\)|(?P<ver>\d+(?:\.\d+)+) \((?P<date>\d{4}-\d{2}-\d{2})\))\s*$")
TAG = re.compile(r"^(?:v(?P<kv>\d+(?:\.\d+)+)|(?P<id>[a-z0-9][a-z0-9-]*?)-v?(?P<ver>\d+(?:\.\d+)+))$")


def die(msg):
    print(msg)
    sys.exit(1)


def vkey(v):
    return tuple(int(x) for x in v.split("."))


def parse(path):
    """-> (sections {id: {"name", "entries": [{"ver", "date" (None = Unreleased), "body": [lines], "line"}]}}, errors)"""
    try:
        lines = open(path, encoding="utf-8").read().split("\n")
    except OSError as e:
        die(f"CHANGELOG FAIL: cannot read {path}: {e}")
    secs, errs, cur, ent = {}, [], None, None
    for n, raw in enumerate(lines, 1):
        s = raw.rstrip()
        if s.startswith("#### "):
            errs.append(f"{path}:{n}: no heading below ### (use bullets)")
        elif s.startswith("### "):
            m = H3.match(s)
            if not m:
                errs.append(f"{path}:{n}: version heading must be '### <version> (<YYYY-MM-DD>)' or '### Unreleased (<version>)'")
                ent = None
                continue
            if cur is None:
                errs.append(f"{path}:{n}: version heading before any '## <name> (<id>)' section")
                continue
            ent = {"ver": m.group("ver") or m.group("uver"), "date": m.group("date"), "body": [], "line": n}
            cur["entries"].append(ent)
        elif s.startswith("## "):
            m = H2.match(s)
            if not m:
                errs.append(f"{path}:{n}: section heading must be '## <name> (<id>)'")
                cur = ent = None
                continue
            if m.group("id") in secs:
                errs.append(f"{path}:{n}: section ({m.group('id')}) twice")
            cur = secs.setdefault(m.group("id"), {"name": m.group("name"), "entries": []})
            ent = None
        elif ent is not None:
            ent["body"].append(s)
    for e in (e for sec in secs.values() for e in sec["entries"]):
        while e["body"] and not e["body"][0].strip():
            e["body"].pop(0)
        while e["body"] and not e["body"][-1].strip():
            e["body"].pop()
    return secs, errs


def player_jargon(lines, where):
    """Return problems when player-facing lines contain developer jargon, code names, or raw internal IDs.

    Lines starting with '- For mod makers:' (and their indented continuation lines) are exempt so explicit
    mod-author notes remain allowed. Comments and markdown link targets are stripped before scanning.
    """
    probs, skip_dev = [], False
    for raw in lines:
        s = raw.rstrip()
        if not s.strip():
            continue
        if not s.startswith("  "):
            skip_dev = bool(MOD_MAKER_LINE.match(s))
        if skip_dev:
            continue
        plain = MD_LINK.sub(r"\1", COMMENT.sub("", s))
        for label, rx in JARGON_RULES:
            m = rx.search(plain)
            if m:
                probs.append(
                    f"{where}: player-facing note has {label} {m.group(0)!r} "
                    f"(rewrite in plain player English, or start a mod-author note with '- For mod makers:')"
                )
                break
    return probs


def lint(secs, errs, path):
    for sid, sec in secs.items():
        seen, prev = set(), None
        for i, e in enumerate(sec["entries"]):
            where = f"{path}:{e['line']}: ({sid}) {e['ver']}"
            if e["date"] is None and i:
                errs.append(f"{where}: 'Unreleased' must be the first entry of its section")
            if e["ver"] in seen:
                errs.append(f"{where}: version twice")
            seen.add(e["ver"])
            if prev and vkey(e["ver"]) >= vkey(prev):
                errs.append(f"{where}: not newest first (after {prev})")
            prev = e["ver"]
            if not any(l.strip() for l in e["body"]):
                errs.append(f"{where}: empty entry")
            for l in e["body"]:
                if l.strip() and not (l.startswith("- ") or l.startswith("  ") or l.endswith(":") or l[0].isalnum()):
                    errs.append(f"{where}: line '{l[:60]}' is not a bullet ('- '), a continuation (two spaces) or a group line")
                    break
            if e["date"] is None or e["date"] >= PLAYER_CHECK_SINCE:
                errs.extend(player_jargon(e["body"], where))
    return errs


def find(secs, tag):
    m = TAG.match(tag)
    if not m:
        die(f"CHANGELOG FAIL: '{tag}' is not a release tag (v0.1.N, <id>-v0.1.N)")
    sid, ver = ("kit", m.group("kv")) if m.group("kv") else (m.group("id"), m.group("ver"))
    e = next((e for e in secs.get(sid, {}).get("entries", []) if e["ver"] == ver), None)
    return sid, ver, e


def loaders(path):
    """[(label, bytes)]: a loader file itself, or every loader inside a kit release file (check_keys.py unpacks them)"""
    if path.endswith((".dmg", ".zip", ".exe")):
        sys.path.insert(0, os.path.join(os.path.dirname(HERE), "release_sign"))
        import check_keys
        found = check_keys.loaders(path)
        if not found:
            die(f"CHANGELOG FAIL: no loader found in {path}")
        return found
    return [(path, open(path, "rb").read())]


def display(body):
    """the in-game text: markdown links -> their text, no backticks / bold marks; bullets and groups stay"""
    out = []
    for l in body:
        l = COMMENT.sub("", l)                     # roadmap ids (<!-- roadmap: x -->) never show in the game
        l = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", l)
        l = l.replace("`", "").replace("**", "")
        out.append(l)
    return "\n".join(out)


def c_lit(s):
    b = s.encode("utf-8")
    out, col = ['"'], 0
    for ch in b:
        c = chr(ch)
        if c == "\\": out.append("\\\\")
        elif c == '"': out.append('\\"')
        elif c == "\n": out.append('\\n"\n    "')
        elif 32 <= ch < 127: out.append(c)
        else: out.append(f'\\{ch:03o}')              # octal: never runs into the next character (hex escapes do)
    out.append('"')
    return "".join(out)


def roadmap(secs, path, rpath):
    """-> list of problems of ROADMAP.md rpath against the parsed CHANGELOG (see the module text)"""
    try:
        lines = open(rpath, encoding="utf-8").read().split("\n")
    except OSError as e:
        return [f"{rpath}: cannot read: {e}"]
    probs, part, items, updated = [], None, {}, None
    for n, l in enumerate(lines, 1):
        m = RM_UPDATED.match(l)
        if m:
            updated = m.group(1)
        if l.startswith("## "):
            part = l[3:].strip().split()[0].lower() if l[3:].strip() else ""
        elif part in ("now", "next") and l.startswith("- "):
            ids = RM_ID.findall(l)
            if ids:
                for i in ids:
                    items[i] = (n, part, l)
            elif not l.startswith("- Nothing"):
                probs.append(f"{rpath}:{n}: a '{part.title()}' item has no id: end it with '<!-- id: <name> -->'")
            probs.extend(player_jargon([l], f"{rpath}:{n}"))
        elif part == "done" and l.startswith("- "):
            dm = DATE_IN_LINE.search(l)
            if dm and dm.group(1) >= PLAYER_CHECK_SINCE:
                probs.extend(player_jargon([l], f"{rpath}:{n}"))
    shipped = {}
    for sid, sec in secs.items():
        for e in sec["entries"]:
            if e["date"]:
                for l in e["body"]:
                    for i in RM_SHIP.findall(l):
                        shipped.setdefault(i, f"({sid}) {e['ver']} ({e['date']})")
    for i, (n, part, l) in sorted(items.items(), key=lambda x: x[1][0]):
        if i in shipped:
            probs.append(f"{rpath}:{n}: '{i}' is still under '{part.title()}' but shipped in {shipped[i]} of {path}: "
                         f"move it to '## Done'")
    dates = [e["date"] for sec in secs.values() for e in sec["entries"] if e["date"]]
    newest = max(dates) if dates else None
    if updated is None:
        probs.append(f"{rpath}: no line 'Updated: YYYY-MM-DD' (the day the roadmap was last brought up to date)")
    elif newest and updated < newest:
        probs.append(f"{rpath}: 'Updated: {updated}' is older than the newest release in {path} ({newest}): move what "
                     f"shipped to '## Done', check Now / Next, then set the date")
    return probs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["lint", "check", "notes", "fill", "cheader", "roadmap"])
    ap.add_argument("--file", default=os.path.join(REPO, "CHANGELOG.md"))
    ap.add_argument("--tag")
    ap.add_argument("--binary", action="append", default=[])
    ap.add_argument("--head")
    ap.add_argument("--notes")
    ap.add_argument("--version")
    ap.add_argument("--out")
    ap.add_argument("--roadmap")
    a = ap.parse_args()
    secs, errs = parse(a.file)

    if a.cmd == "lint":
        errs = lint(secs, errs, a.file)
        for e in errs:
            print(e)
        n = sum(len(s["entries"]) for s in secs.values())
        if errs or not n:
            die(f"CHANGELOG LINT FAIL: {len(errs)} problem(s), {n} entries in {a.file}")
        print(f"CHANGELOG LINT OK: {len(secs)} sections, {n} entries")
        return

    if a.cmd == "roadmap":
        if not a.roadmap:
            die("roadmap needs --roadmap")
        if errs:
            for e in errs:
                print(e)
            die(f"ROADMAP FAIL: {a.file} has {len(errs)} format problem(s) (changelog.py lint)")
        probs = roadmap(secs, a.file, a.roadmap)
        for p in probs:
            print(p)
        if probs:
            die(f"ROADMAP FAIL: {len(probs)} problem(s) in {a.roadmap}")
        print(f"ROADMAP OK {a.roadmap}")
        return

    if a.cmd == "cheader":
        if not a.version or not a.out:
            die("cheader needs --version and --out")
        e = next((e for e in secs.get("kit", {}).get("entries", []) if e["ver"] == a.version), None)
        text = display(e["body"]) if e and not errs else ""
        if not text:
            print(f"changelog: no kit entry for {a.version} in {a.file}: the loader shows no What's new window"
                  + (f" ({len(errs)} format problem(s): run changelog.py lint)" if errs else ""), file=sys.stderr)
        h = ("/* made by tools/changelog/changelog.py cheader from CHANGELOG.md: the kit entry of this release (the What's\n"
             "   new window, src/dsl_whatsnew.c). Never edit; never commit. */\n"
             f"#define DSL_WHATSNEW_VER {c_lit(a.version)}\n"
             f"static const char DSL_WHATSNEW_TEXT[] =\n    {c_lit(text)};\n")
        os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
        tmp = a.out + ".tmp"
        open(tmp, "w", encoding="utf-8").write(h)
        os.replace(tmp, a.out)
        return

    if not a.tag:
        die(f"{a.cmd} needs --tag")
    if errs:
        for e in errs:
            print(e)
        die(f"CHANGELOG FAIL: {a.file} has {len(errs)} format problem(s) (changelog.py lint)")
    sid, ver, e = find(secs, a.tag)
    if e is None:
        die(f"CHANGELOG MISSING: no entry for {sid} {ver} (tag {a.tag}) in {a.file}: add '### {ver} (<date>)' under "
            f"'## <name> ({sid})' with what changed, in plain English")
    if a.cmd == "check":
        if e["date"] is None:
            die(f"CHANGELOG FAIL: {sid} {ver} is still 'Unreleased' in {a.file}: the release commit renames it "
                f"'### {ver} (<YYYY-MM-DD>)'")
        if not any(l.strip() for l in e["body"]):
            die(f"CHANGELOG FAIL: the {sid} {ver} entry is empty")
        if e["date"] is None or e["date"] >= PLAYER_CHECK_SINCE:
            jerrs = player_jargon(e["body"], f"{a.file}:{e['line']}: ({sid}) {ver}")
            if jerrs:
                for je in jerrs:
                    print(je)
                die(f"CHANGELOG FAIL: the {sid} {ver} entry has {len(jerrs)} developer-jargon problem(s)")
        text, nb = display(e["body"]).encode("utf-8"), 0
        for b in a.binary:
            for what, data in loaders(b):
                nb += 1
                if text not in data:
                    die(f"CHANGELOG FAIL: {what} does not hold the {sid} {ver} entry: it was built before the entry was final "
                        f"(rebuild the loader after the CHANGELOG change), so the What's new window would not show it")
        if a.notes and "\n".join(e["body"]) not in open(a.notes, encoding="utf-8").read():
            die(f"CHANGELOG FAIL: the release notes {a.notes} do not hold the {sid} {ver} entry (build them with "
                f"changelog.py fill: the head's line '{MARK}' becomes the entry)")
        print(f"CHANGELOG OK {sid} {ver} ({e['date']}, {sum(1 for l in e['body'] if l.startswith('- '))} bullets"
              + (f", in {nb} loader(s)" if a.binary else "") + (", in the notes" if a.notes else "") + ")")
    elif a.cmd == "notes":
        print("\n".join(e["body"]))
    elif a.cmd == "fill":
        if not a.head:
            die("fill needs --head")
        head = open(a.head, encoding="utf-8").read().split("\n")
        if sum(1 for l in head if l.strip() == MARK) != 1:
            die(f"CHANGELOG FAIL: {a.head} needs exactly one line '{MARK}' (the notes take their 'What changed' from CHANGELOG.md)")
        out = []
        for l in head:
            out.extend(e["body"] if l.strip() == MARK else [l])
        sys.stdout.write("\n".join(out))


if __name__ == "__main__":
    main()
