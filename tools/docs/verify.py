#!/usr/bin/env python3
"""Check Flow example fidelity and crawl Zola output without a network connection."""
from functools import lru_cache
from html.parser import HTMLParser
import json
from pathlib import Path
import re
import sys
import tomllib
from urllib.parse import unquote, urljoin, urlsplit

ROOT = Path(__file__).resolve().parents[2]
DOCS = ROOT / "docs"
PUBLIC = DOCS / "public"
CONTENT = DOCS / "content"
GUIDES = CONTENT / "docs/guides"
CONFIG = tomllib.loads((DOCS / "zola.toml").read_text(encoding="utf-8"))
README = (ROOT / "README.md").read_text(encoding="utf-8")
FORMS = {
    "first-value": "execution", "pipelines": "pipe", "scheduling": "scheduling",
    "hosted": "hosted", "managed": "managed",
}


def require(ok, message):
    if not ok:
        sys.exit(f"docs check failed: {message}")


@lru_cache
def github_anchors(path):
    """GitHub heading IDs for the ATX headings used in Flow's Markdown."""
    headings = re.findall(r"^#{1,6} (.+)$", path.read_text(encoding="utf-8"), re.M)
    anchors = set()
    for heading in headings:
        slug = re.sub(r"[^\w -]", "", heading.lower()).replace(" ", "-")
        anchor = slug
        number = 1
        while anchor in anchors:
            anchor = f"{slug}-{number}"
            number += 1
        anchors.add(anchor)
    return anchors


def check_repository_link(origin, href):
    link = urlsplit(href)
    prefix = "/moeryomenko/flow/"
    if link.netloc != "github.com" or not link.path.startswith(prefix):
        return
    ref = link.path.removeprefix(prefix)
    if not ref.startswith(("blob/main/", "tree/main/")):
        return
    kind, _, name = ref.split("/", 2)
    path = ROOT / unquote(name)
    require(path.is_relative_to(ROOT) and ".." not in path.parts, f"{origin}: invalid {href}")
    require(path.is_file() if kind == "blob" else path.is_dir(), f"{origin}: missing {name}")
    if link.fragment and path.suffix == ".md":
        require(unquote(link.fragment) in github_anchors(path), f"{origin}: missing anchor {href}")


def verify_sources():
    def block(doc, marker, label):
        pattern = rf"^<!-- {re.escape(marker)} -->\n\s*```cpp\n(.*?)^```$"
        blocks = re.findall(pattern, doc, re.M | re.S)
        require(len(blocks) == 1, f"{label} needs exactly one {marker} block")
        return blocks[0]

    for page, file in FORMS.items():
        doc = (GUIDES / f"{page}.md").read_text(encoding="utf-8")
        name = f"examples/{file}.cpp"
        cpp = (ROOT / name).read_text(encoding="utf-8")
        require(block(doc, f"source: {name}", page) == cpp, f"{page} differs from {name}")
        if file == "execution":
            require(block(README, f"source: {name}", "README") == cpp, f"README differs from {name}")

    for page in ("errors", "queue", "memory"):
        doc = (GUIDES / f"{page}.md").read_text(encoding="utf-8")
        name = f"tools/docs/{page}.cpp"
        require(block(doc, f"demo: {page}", page) == (ROOT / name).read_text(encoding="utf-8"),
                f"{page} differs from {name}")

    app = re.findall(r"^```cmake\n(.*?)^```$", README, re.M | re.S)
    quick = (CONTENT / "docs/get-started/quickstart.md").read_text(encoding="utf-8")
    require(len(app) == 1 and app[0] in quick, "consumer CMake differs from the quickstart")
    for path in (ROOT / "README.md", DOCS / "README.md", *CONTENT.rglob("*.md")):
        text = path.read_text(encoding="utf-8")
        prose = re.sub(r"^```.*?^```", "", text, flags=re.M | re.S)
        for href in re.findall(r"\]\(([^ )]+)\)", prose):
            check_repository_link(path, href)
            ref = urlsplit(href)
            if ref.path and not ref.scheme and not ref.netloc and not ref.path.startswith("@/"):
                require((path.parent / unquote(ref.path)).exists(), f"{path}: missing {href}")
    print("Matched eight guide programs and checked repository links and anchors.")


class Page(HTMLParser):
    def __init__(self, path):
        super().__init__()
        self.ids = set()
        self.urls = []
        self.feed(path.read_text(encoding="utf-8"))
        self.close()

    def handle_starttag(self, tag, attributes):
        attrs = dict(attributes)
        if attrs.get("id"):
            self.ids.add(attrs["id"])
        for attr in ("href", "src", "poster"):
            if attrs.get(attr):
                self.urls.append(attrs[attr])
        if attrs.get("data-search-sources"):
            self.urls.extend(json.loads(attrs["data-search-sources"]))


def verify_site(base):
    site = urlsplit(base)
    require(site.scheme in {"http", "https"} and site.netloc and base.endswith("/"),
            "provide an absolute site URL ending in /")
    for path in PUBLIC.rglob("*"):
        require(not path.is_symlink() and (not path.is_file() or path.stat().st_nlink == 1),
                f"unexpected link {path}")
        require(not any(x.startswith(".") or x in ("themes", "content") for x in path.relative_to(PUBLIC).parts),
                f"private path {path}")
        if path.is_file():
            require(path.suffix in {".html", ".js", ".css", ".svg", ".txt", ".xml"},
                    f"unexpected artifact {path}")
    for name in ("index.html", "404.html", "main.css", "search_index.en.js",
                 "docs/get-started/quickstart/index.html", "docs/api/index.html",
                 "devlab-license.txt", "devlab-notices.txt", "vendor/devlab-notices/NOTICE.txt"):
        require((PUBLIC / name).is_file() and (PUBLIC / name).stat().st_size, f"missing {name}")
    pages = {p.relative_to(PUBLIC).as_posix(): Page(p) for p in PUBLIC.rglob("*.html")}
    index = (PUBLIC / "search_index.en.js").read_text(encoding="utf-8")
    require("sync_wait" in index, "missing sync_wait from the search index")
    search = json.JSONDecoder().raw_decode(index.split("=", 1)[1].strip())[0]
    documents = search["documentStore"]["docs"]
    expected = set()
    for source in CONTENT.rglob("*.md"):
        route = source.relative_to(CONTENT).with_suffix("")
        if route.name == "_index":
            route = route.parent
        expected.add((route / "index.html").as_posix())
    require(set(pages) == expected | {"404.html"}, "HTML routes differ from the content tree")
    require(set(documents) == {base + name.removesuffix("index.html") for name in expected},
            "search routes differ from the published pages")
    graph = {k: set() for k in pages}

    def check(origin, href):
        route = origin.removesuffix("index.html")
        link = urlsplit(urljoin(base + route, href))
        check_repository_link(origin, href)
        require(link.scheme not in {"file", "javascript"}, f"{origin}: invalid link {href}")
        if link.netloc != site.netloc or link.scheme not in {"https", "http"}:
            return
        path = unquote(link.path)
        if path == site.path.rstrip("/"):
            path += "/"
        require(path.startswith(site.path), f"{origin}: URL escapes site prefix: {href}")
        rel = path[len(site.path):]
        if site.path != "/":
            require(not rel.startswith(site.path.lstrip("/")), f"{origin}: repeated prefix {href}")
        require(".." not in Path(rel).parts and not rel.startswith("/"), f"invalid {href}")
        if not rel or rel.endswith("/") or (PUBLIC / rel).is_dir():
            rel = (Path(rel) / "index.html").as_posix()
        require((PUBLIC / rel).is_file(), f"{origin} -> {href}: missing {rel}")
        if rel in pages:
            graph[origin].add(rel)
            if link.fragment:
                require(unquote(link.fragment) in pages[rel].ids, f"{origin}: missing anchor {href}")

    for name, page in pages.items():
        for href in page.urls:
            check(name, href)
    for css in PUBLIC.rglob("*.css"):
        for href in re.findall(r"""url\(\s*['"]?([^'")]+)""", css.read_text(encoding="utf-8")):
            check(css.relative_to(PUBLIC).as_posix(), href.strip())
    readmes = README + "\n" + (DOCS / "README.md").read_text(encoding="utf-8")
    for href in re.findall(r"\]\(([^ )]+)\)", readmes):
        if href.startswith(CONFIG["base_url"]):
            check("index.html", base + href[len(CONFIG["base_url"]):])
    reached, pending = set(), ["index.html"]
    while pending:
        page = pending.pop()
        if page not in reached:
            reached.add(page)
            pending.extend(graph[page] - reached)
    missing = set(pages) - reached - {"404.html"}
    require(not missing, f"unreachable pages: {sorted(missing)}")
    print(f"Checked {len(pages)} HTML files, including 404, at {base}")


if __name__ == "__main__":
    if sys.argv[1:] == ["sources"]:
        verify_sources()
    elif len(sys.argv) == 3 and sys.argv[1] == "site":
        verify_site(sys.argv[2])
    else:
        sys.exit("usage: verify.py sources | verify.py site BASE_URL")
