#!/usr/bin/env python3
"""scan_names.py <word> <dir|zip>...: scan every file (zips opened recursively) for personal identifiers
(<word>, $USER, home folder name, OS account name tokens, and local home path prefix) in UTF-8/ASCII and UTF-16LE,
any case. Exit 1 = hit."""
import io, os, re, sys, zipfile

try:
    import pwd
except ImportError:
    pwd = None

GENERIC = {"user", "admin", "administrator", "owner", "root", "staff", "guest", "local", "default", "macbook", "desktop"}

raw_words = []
for w in (
    sys.argv[1] if len(sys.argv) > 1 else "",
    os.environ.get("USER", ""),
    os.path.basename(os.path.expanduser("~")),
    *os.environ.get("DSML_SCAN_WORDS", "").replace(",", " ").split(),
):
    w = w.strip().lower()
    if len(w) >= 3 and w not in raw_words:
        raw_words.append(w)

# Fixed literal substrings (case-insensitive, UTF-8 + UTF-16LE): usernames + local home path prefix
home_root = "/" + "users/"
plain_pats = []
for w in [*raw_words, home_root]:
    plain_pats.append((w, "bytes", w.encode("utf-8")))
    plain_pats.append((w, "utf16", w.encode("utf-16-le")))

# Word-bounded name tokens derived at runtime from the OS account full name (never hardcoded in source)
regex_pats = []
if pwd is not None:
    try:
        gecos = pwd.getpwuid(os.getuid()).pw_gecos.split(",")[0]
    except KeyError:
        gecos = ""
    seen = set(raw_words)
    for tok in re.findall(r"[A-Za-z]{4,}", gecos):
        low = tok.lower()
        if low in GENERIC or low in seen:
            continue
        seen.add(low)
        # UTF-8/ASCII: not preceded by a letter, not followed by a lowercase letter (catches standalone & CamelCase)
        regex_pats.append((low, "bytes-re", re.compile(rb"(?<![A-Za-z])" + re.escape(tok.encode("ascii")) + rb"(?![a-z])", re.I)))
        # UTF-16LE equivalent
        u16 = b"".join(re.escape(bytes([b, 0])) for b in low.encode("ascii"))
        regex_pats.append((low, "utf16-re", re.compile(rb"(?<![A-Za-z]\x00)" + u16 + rb"(?![a-z]\x00)", re.I)))

hits = 0


def scan_bytes(name, data):
    global hits
    low = data.lower()
    for label, kind, pat in plain_pats:
        if pat in low:
            hits += 1
            print("HIT", name, kind, label)
            return
    for label, kind, rx in regex_pats:
        if rx.search(data):
            hits += 1
            print("HIT", name, kind, label)
            return


def scan_zip_obj(prefix, zf):
    for n in zf.namelist():
        data = zf.read(n)
        full = f"{prefix}:{n}"
        scan_bytes(full, n.encode("utf-8", "surrogateescape") + b"\x00" + data)
        if n.lower().endswith(".zip") and data[:4] == b"PK\x03\x04":
            try:
                with zipfile.ZipFile(io.BytesIO(data)) as inner:
                    scan_zip_obj(full, inner)
            except zipfile.BadZipFile:
                pass


for a in sys.argv[2:]:
    if a.lower().endswith(".zip"):
        with zipfile.ZipFile(a) as z:
            scan_zip_obj(a, z)
    elif os.path.isfile(a):
        with open(a, "rb") as fh:
            scan_bytes(a, os.path.basename(a).encode("utf-8", "surrogateescape") + b"\x00" + fh.read())
    else:
        for r, _, fs in os.walk(a):
            for f in fs:
                p = os.path.join(r, f)
                with open(p, "rb") as fh:
                    data = fh.read()
                scan_bytes(p, p[len(a):].encode("utf-8", "surrogateescape") + b"\x00" + data)
                if f.lower().endswith(".zip") and data[:4] == b"PK\x03\x04":
                    try:
                        with zipfile.ZipFile(io.BytesIO(data)) as inner:
                            scan_zip_obj(p, inner)
                    except zipfile.BadZipFile:
                        pass

print(f"{hits} file(s) with personal identifiers")
sys.exit(1 if hits else 0)
