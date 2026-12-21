#!/usr/bin/env python3
"""Check docs/wiki/ against the code, and mirror it to the GitHub wiki.

WHY THE WIKI IS AUTHORED HERE AND NOT ON GITHUB
-----------------------------------------------
A GitHub wiki is a second repository with no pull requests, no CI and no notion
of the commit it describes. Pages edited there drift from the code in silence,
which is the disease ADR-010 was written about. So `docs/wiki/` is the source,
reviewed with the change that makes it true, and the GitHub wiki is build output
(ADR-025). An edit made on GitHub is overwritten by the next publish.

WHAT `check` DETECTS
--------------------
  symbol    a documented API name that is not in the header the page cites.
            This is the one that matters: a renamed function leaves a reference
            page that reads perfectly and is wrong.
  coverage  a header `Engine/include/Engine.h` exports, or a file of the C# SDK,
            that no API page cites. New public surface has to be documented.
  link      a wiki page or #anchor that does not exist.
  sidebar   a page the sidebar does not list, so nobody can find it.

Dead repo paths and missing `Verified:` stamps are check_docs.py's job; these
pages are in its scope and it is not repeated here.

It does NOT prove that a description is true. That needs a reader.

THE CONVENTION THE SYMBOL CHECK READS
-------------------------------------
On an `API-*.md` page a line `**Header:** `path`` (several paths allowed) opens a
scope that lasts until the next one. In every table row in that scope, each
code span in the FIRST cell must name an identifier found in one of the scope's
files: `Scene::createEntity(name)` is checked as `createEntity` and `Scene`.

USAGE
-----
    python scripts/wiki.py check
    python scripts/wiki.py self-test
    python scripts/wiki.py render <dir>       # write publishable pages
    python scripts/wiki.py publish            # clone, render, commit, push
    python scripts/wiki.py publish --dry-run  # everything except the push
"""
from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

WIKI = "docs/wiki"
SPECIAL = {"_Sidebar", "_Footer"}
UMBRELLA = "Engine/include/Engine.h"
SDK_GLOB = "Scripting/CatSplat.SDK/*.cs"

LINK = re.compile(r"(!?\[[^\]]*\])\(([^)\s]+)\)")
SPAN = re.compile(r"`([^`]+)`")
HEADER_LINE = re.compile(r"^\*\*Headers?:\*\*")
IDENT = re.compile(r"[A-Za-z_]\w*")
EXTERNAL = ("http://", "https://", "mailto:")

# Words that appear in a signature without being the thing documented.
NOISE = {"const", "static", "virtual", "override", "void", "bool", "int", "float",
         "double", "auto", "class", "struct", "enum", "std", "public", "string",
         "explicit", "inline", "constexpr", "operator", "abstract", "readonly",
         "ref", "out", "get", "set", "using", "typename", "template", "namespace"}


def strip_fences(text: str) -> list[str]:
    out, fenced = [], False
    for line in text.splitlines():
        if line.lstrip().startswith("```"):
            fenced = not fenced
            out.append("")
        else:
            out.append("" if fenced else line)
    return out


def slug(heading: str) -> str:
    """GitHub's heading anchor: lowercase, punctuation dropped, spaces to '-'."""
    h = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", heading).replace("`", "")
    h = re.sub(r"[^\w\- ]", "", h.strip().lower())
    return h.replace(" ", "-")


def anchors(text: str) -> set[str]:
    seen: dict[str, int] = {}
    out = set()
    for line in strip_fences(text):
        m = re.match(r"^#{1,6}\s+(.*?)\s*#*$", line)
        if m:
            s = slug(m.group(1))
            n = seen.get(s, 0)
            seen[s] = n + 1
            out.add(s if n == 0 else f"{s}-{n}")
        out.update(re.findall(r'<a (?:id|name)="([^"]+)"', line))
    return out


def documented_names(cell: str) -> list[str]:
    """The identifiers a first cell claims exist. Parameters are not claims."""
    names = []
    for span in SPAN.findall(cell):
        head = span.split("(", 1)[0]          # drop the parameter list
        head = re.sub(r"<[^<>]*>", "", head)  # and template arguments
        head = head.split("=", 1)[0]
        ids = [i for i in IDENT.findall(head) if i not in NOISE]
        if not ids:
            continue
        # `Type::member`, `Type.member` name both; `float speed` names the last.
        tail = re.search(r"([A-Za-z_]\w*(?:(?:::|\.)~?[A-Za-z_]\w*)*)\s*$", head)
        names.extend(i for i in IDENT.findall(tail.group(1)) if i not in NOISE) if tail else names.append(ids[-1])
    return names


def first_cell(row: str) -> str:
    """The first cell of a table row; `\\|` is a literal pipe, not a divider."""
    return re.split(r"(?<!\\)\|", row.strip()[1:], maxsplit=1)[0]


# GitHub's Mermaid cuts a label off at its wrapping limit (120 px) whenever the
# browser is zoomed or the display is scaled: it wraps only if the measured width
# EQUALS the limit, and scaling makes that 120.00001. So the limit is raised out of
# reach and long labels carry their own <br/>. Arrow labels have a fixed 200 px limit
# that no setting moves, which is why theirs is the shorter length.
DIAGRAM = re.compile(r"^```mermaid\r?\n(.*?)^```", re.S | re.M)
WRAP_KEY = {"flowchart": "flowchart", "stateDiagram-v2": "state"}
ARROW = re.compile(r"""\|"?([^|"]+)"?\||(?:--|==|-\.)\s+"?([^"|>\-=][^"|>]*?)"?\s+(?:-->|---|==>|\.->)"""
                   r"""|-->\s*[\w\[\]*]+\s*:\s*(.+)$""")
ARROW_MAX, NODE_MAX = 26, 40


def diagram_findings(where: str, body: str) -> list[str]:
    out = []
    for m in DIAGRAM.finditer(body):
        lines = m.group(1).splitlines()
        at = body.count("\n", 0, m.start()) + 2
        kind = next((w.split()[0] for w in lines if w.strip() and not w.startswith("%%")), "")
        if kind not in WRAP_KEY:
            continue
        want = '%%{init: {"' + WRAP_KEY[kind] + '": {"wrappingWidth": 1000}}}%%'
        if lines[0].strip() != want:
            out.append(f"{where}:{at}: diagram: labels will be cut off; start it with {want}")
        for i, line in enumerate(lines):
            arrows = [next(g for g in a.groups() if g) for a in ARROW.finditer(line)]
            nodes = [] if line.startswith("%%") else re.findall(r'"([^"]+)"', line)
            for label, limit in [(a, ARROW_MAX) for a in arrows] + [(q, NODE_MAX) for q in nodes]:
                for part in re.split(r"<br\s*/?>", label):
                    if len(part) > limit:
                        out.append(f"{where}:{at + i}: diagram: '{part}' is over {limit} characters; add <br/>")
    return out


def check(repo: Path) -> list[str]:
    root = repo / WIKI
    pages = {p.stem: p for p in sorted(root.glob("*.md"))}
    text = {k: p.read_text(encoding="utf-8") for k, p in pages.items()}
    tags = {k: anchors(t) for k, t in text.items()}
    findings, cited = [], set()
    cache: dict[str, set[str]] = {}

    def words(rel: str) -> set[str]:
        if rel not in cache:
            f = repo / rel
            cache[rel] = set(IDENT.findall(f.read_text(encoding="utf-8", errors="replace"))) if f.is_file() else set()
        return cache[rel]

    for name, body in text.items():
        scope: list[str] = []
        for n, line in enumerate(strip_fences(body), 1):
            where = f"{WIKI}/{name}.md:{n}"
            for m in LINK.finditer(SPAN.sub("", line)):
                target, _, frag = m.group(2).partition("#")
                if target.startswith(EXTERNAL):
                    continue
                if target and not (root / target).resolve().exists():
                    findings.append(f"{where}: link: {target} does not exist")
                    continue
                stem = Path(target).stem if target else name
                if frag and "/" not in target and stem in tags and frag not in tags[stem]:
                    findings.append(f"{where}: link: no heading #{frag} in {stem}")
            if not name.startswith("API-"):
                continue
            if HEADER_LINE.match(line):
                scope = SPAN.findall(line)
                cited.update(scope)
                findings.extend(f"{where}: symbol: cited header {s} does not exist"
                                for s in scope if not (repo / s).is_file())
            elif scope and line.lstrip().startswith("|"):
                have = set().union(*(words(s) for s in scope))
                findings.extend(f"{where}: symbol: `{i}` is not in {', '.join(scope)}"
                                for i in documented_names(first_cell(line)) if i not in have)

    for folder in (WIKI, "docs/manual"):
        for p in sorted((repo / folder).glob("*.md")):
            findings.extend(diagram_findings(f"{folder}/{p.name}", p.read_text(encoding="utf-8")))

    umbrella = repo / UMBRELLA
    if umbrella.is_file():
        public = [str((umbrella.parent / i).resolve().relative_to(repo.resolve()).as_posix())
                  for i in re.findall(r'^#include "([^"]+)"', umbrella.read_text(encoding="utf-8"), re.M)]
        public += [p.relative_to(repo).as_posix() for p in sorted(repo.glob(SDK_GLOB))]
        findings.extend(f"{WIKI}: coverage: {h} is public and no API page cites it"
                        for h in public if h not in cited)

    if "_Sidebar" in text:
        listed = {Path(m.group(2).split("#")[0]).stem for m in LINK.finditer(text["_Sidebar"])}
        findings.extend(f"{WIKI}/{k}.md: sidebar: not listed in _Sidebar.md"
                        for k in pages if k not in SPECIAL and k not in listed)
    return findings


def render_page(body: str, blob: str) -> str:
    """Repo-relative links to wiki links. Fenced code is left alone."""
    def fix(m: re.Match) -> str:
        label, target = m.groups()
        path, _, frag = target.partition("#")
        frag = f"#{frag}" if frag else ""
        if not path or path.startswith(EXTERNAL):
            return m.group(0)
        if path.startswith("../"):
            parts = ["docs", "wiki"]
            for seg in path.split("/"):
                if seg == "..":
                    parts.pop()
                elif seg != ".":
                    parts.append(seg)
            return f"{label}({blob}/{'/'.join(parts)}{frag})"
        if path.endswith(".md"):
            return f"{label}({path[:-3]}{frag})"
        return m.group(0)

    out, fenced = [], False
    for line in body.splitlines():
        if line.lstrip().startswith("```"):
            fenced = not fenced
        out.append(line if fenced else LINK.sub(fix, line))
    return "\n".join(out) + "\n"


def git(*args: str, cwd: Path) -> str:
    return subprocess.run(["git", *args], cwd=cwd, check=True, text=True,
                          capture_output=True).stdout.strip()


def render(repo: Path, dest: Path, web: str) -> int:
    dest.mkdir(parents=True, exist_ok=True)
    pages = sorted((repo / WIKI).glob("*.md"))
    for p in pages:
        (dest / p.name).write_text(render_page(p.read_text(encoding="utf-8"), f"{web}/blob/master"),
                                   encoding="utf-8", newline="\n")
    if (repo / WIKI / "images").is_dir():
        shutil.copytree(repo / WIKI / "images", dest / "images", dirs_exist_ok=True)
    return len(pages)


def publish(repo: Path, dry: bool) -> int:
    origin = git("remote", "get-url", "origin", cwd=repo)
    base = origin.removesuffix(".git")
    with tempfile.TemporaryDirectory() as td:
        clone = Path(td) / "wiki"
        r = subprocess.run(["git", "clone", "--quiet", f"{base}.wiki.git", str(clone)],
                           text=True, capture_output=True)
        if r.returncode:
            print(r.stderr.strip())
            print("The wiki repository does not exist until its first page is saved in the\n"
                  f"browser. Open {base}/wiki, create any page, and run this again.")
            return 1
        for old in clone.iterdir():           # deleted pages must disappear too
            if old.name != ".git":
                shutil.rmtree(old) if old.is_dir() else old.unlink()
        n = render(repo, clone, base)
        git("add", "-A", cwd=clone)
        if not git("status", "--porcelain", cwd=clone):
            print("wiki: already up to date")
            return 0
        print(git("diff", "--cached", "--stat", cwd=clone).splitlines()[-1].strip())
        if dry:
            print(f"wiki: {n} page(s) rendered; dry run, nothing pushed")
            return 0
        git("commit", "-m", f"Publish docs/wiki @ {git('rev-parse', '--short', 'HEAD', cwd=repo)}", cwd=clone)
        git("push", "origin", "HEAD", cwd=clone)
        print(f"wiki: {n} page(s) published to {base}/wiki")
    return 0


def self_test() -> int:
    """Prove every check detects. A gate nobody has watched fail is not a gate."""
    api = "**Header:** `Engine/src/a.h`\n\n| Member | Does |\n|---|---|\n"
    cases = [
        ("a good page", api + "| `Foo::bar(int nope)` | x |\n", None),
        ("a renamed symbol", api + "| `Foo::gone()` | x |\n", "symbol"),
        ("a missing header", "**Header:** `Engine/src/zz.h`\n", "symbol"),
        ("an uncited public header", "nothing\n", "coverage"),
        ("a dead page link", api + "[x](Nope.md)\n", "link"),
        ("a dead anchor", api + "[x](#nope)\n", "link"),
        ("a live anchor", api + "## Two Words\n[x](#two-words)\n", None),
        ("a diagram GitHub would clip", api + '```mermaid\nflowchart TD\n A["b"]\n```\n', "diagram"),
        ("a long arrow label", api + '```mermaid\n%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%\nflowchart TD\n'
         ' A -->|"compared in tests and the catalogue"| B\n```\n', "diagram"),
        ("a diagram that fits", api + '```mermaid\n%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%\nflowchart TD\n'
         ' A -->|"compared"| B["c"]\n```\n', None),
        ("a link in a fence", api + "```\n[x](Nope.md)\n```\n", None),
    ]
    bad = 0
    for title, body, want in cases + [("an unlisted page", api, "sidebar")]:
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            for rel, content in {UMBRELLA: '#include "../src/a.h"\n',
                                 "Engine/src/a.h": "struct Foo { void bar(int n); };\n",
                                 f"{WIKI}/API-A.md": body,
                                 f"{WIKI}/_Sidebar.md": "" if want == "sidebar" else "[a](API-A.md)\n"}.items():
                (repo / rel).parent.mkdir(parents=True, exist_ok=True)
                (repo / rel).write_text(content, encoding="utf-8")
            kinds = {f.split(": ")[1] for f in check(repo)}
            if (want is None and kinds) or (want and want not in kinds):
                print(f"SELF-TEST FAILED: {title} produced {sorted(kinds)}, expected {want}")
                bad += 1
    got = render_page("[a](B.md#c) [d](../manual/e.md) ![i](images/x.png)\n", "U")
    if got != "[a](B#c) [d](U/docs/manual/e.md) ![i](images/x.png)\n":
        print(f"SELF-TEST FAILED: links rendered as {got!r}")
        bad += 1
    if not bad:
        print("self-test OK: symbol, coverage, link, sidebar and diagram findings all detect; links render")
    return 1 if bad else 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["check", "self-test", "render", "publish"])
    ap.add_argument("dest", nargs="?")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--only", help="report findings only for pages whose path contains this")
    args = ap.parse_args()
    repo = Path(__file__).resolve().parent.parent

    if args.command == "self-test":
        return self_test()
    if args.command == "render":
        if not args.dest:
            ap.error("render needs a destination directory")
        web = git("remote", "get-url", "origin", cwd=repo).removesuffix(".git")
        print(f"wiki: {render(repo, Path(args.dest), web)} page(s) rendered")
        return 0

    findings = [f for f in check(repo) if not args.only or args.only in f]
    for f in findings:
        print(f"  {f}")
    print(f"wiki gate: {len(list((repo / WIKI).glob('*.md')))} page(s), {len(findings)} finding(s)")
    if findings:
        return 1
    return publish(repo, args.dry_run) if args.command == "publish" else 0


if __name__ == "__main__":
    sys.exit(main())
