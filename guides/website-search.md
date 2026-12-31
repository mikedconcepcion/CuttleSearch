# Put a search box on your website

Your site is a folder of HTML pages, and somebody wants to find one of them. This takes a script that reads the folder,
the search server, and a page with a box in it. All three are here whole, and they run as they are.

You need Python 3 and CuttleSearch from its [releases](https://github.com/mikedconcepcion/CuttleSearch/releases/latest),
unpacked. The commands below are run in its folder, and `public` stands for the folder with your site.

## 1. Read the pages

Save this as `read_pages.py`. It writes the pages' words to `docs.jsonl` for the search server, and `pages.json` into
your site. A search answers with a page's number and some of its text, and `pages.json` is where your own page looks up
the address and the title that belong to the number.

```python
import json, pathlib, sys
from html.parser import HTMLParser

class Page(HTMLParser):
    LEAVE = ("script", "style", "nav", "header", "footer")      # the same on every page, so no help in a search

    def __init__(self):
        super().__init__()
        self.left, self.in_title, self.title, self.words = 0, False, "", []

    def handle_starttag(self, tag, attrs):
        self.left += tag in self.LEAVE
        self.in_title = tag == "title"

    def handle_endtag(self, tag):
        self.left -= tag in self.LEAVE
        self.in_title = False

    def handle_data(self, text):
        if self.in_title:
            self.title += text
        elif not self.left:
            self.words.append(text)

site, pages = pathlib.Path(sys.argv[1]), {}
with open("docs.jsonl", "w", encoding="utf-8") as docs:
    for number, file in enumerate(sorted(site.rglob("*.html")), 1):
        page = Page()
        page.feed(file.read_text(encoding="utf-8"))
        address = "/" + file.relative_to(site).as_posix().removesuffix("index.html")
        pages[number] = {"address": address, "title": page.title.strip() or address}
        docs.write(json.dumps({"id": number, "title": page.title.strip(),
                               "body": " ".join(" ".join(page.words).split())}) + "\n")
(site / "pages.json").write_text(json.dumps(pages), encoding="utf-8")
print(len(pages), "pages")
```

```bash
python read_pages.py public
python scripts/make_rows.py docs.jsonl docs.rows
```

## 2. Start the search server

A browser lets a page read another address only if that address agrees, so name your site with `--allow-origin`. While
you try it out, that is the address of the small web server in step 3:

```bash
./cuttlesearch-host-nodb docs.rows --http 8787 --allow-origin http://localhost:8000
```

## 3. Add the page

Save this as `search.html` in your site, or put its form and script into a page you have:

```html
<!DOCTYPE html>
<html lang="en">
<meta charset="utf-8">
<title>Search</title>
<form>
  <input type="search" name="q" aria-label="Search this site">
  <button>Search</button>
</form>
<p id="note" role="status"></p>
<ol id="hits"></ol>
<script>
const server = "http://127.0.0.1:8787";
const q = new URLSearchParams(location.search).get("q");

async function search() {
  const [reply, pages] = await Promise.all([
    fetch(`${server}/search?k=10&q=${encodeURIComponent(q)}`).then(r => r.json()),
    fetch("/pages.json").then(r => r.json())]);
  for (const hit of reply.hits) {
    const link = document.createElement("a"), row = document.createElement("li");
    link.href = pages[hit.id].address;
    link.textContent = pages[hit.id].title;
    row.append(link, " ", hit.text);          // added as text, so nothing in a page can run here
    document.querySelector("#hits").append(row);
  }
  document.querySelector("#note").textContent = reply.hits.length ? "" : "No page has these words.";
}

if (q) {
  document.querySelector("[name=q]").value = q;
  search().catch(() => { document.querySelector("#note").textContent = "The search isn't answering."; });
}
</script>
```

```bash
python -m http.server 8000 --directory public
```

Open `http://localhost:8000/search.html` and search. The words end up in the page's address (`search.html?q=refund`), so
a search can be linked and the back button works.

## When the site changes

Run step 1 again and restart the server; a small site's index is ready in well under a second. If your pages come out
of a [CuttleDB](https://github.com/mikedconcepcion/CuttleDB) table, skip the files and
[let the server follow the table](https://mikedconcepcion.github.io/CuttleSearch/docs/api/#data-lifecycle).

## On the internet

The search server speaks plain HTTP and listens to its own machine, so a web server such as nginx stands in front of it
and adds encryption and a limit on how often one visitor may ask. [Running it on a server](https://mikedconcepcion.github.io/CuttleSearch/docs/deployment/) has the
files for that. If nginx passes `/search` on the same address as your site, set `server` to `""` and leave
`--allow-origin` out.

A host that only hands out files, as GitHub Pages does, can't run the search server. It needs a machine of its own, and
a small one will do.
