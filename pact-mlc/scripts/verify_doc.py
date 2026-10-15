#!/usr/bin/env python3
from pathlib import Path
from html.parser import HTMLParser
from urllib.parse import unquote,urlsplit
import json
from playwright.sync_api import sync_playwright
ROOT=Path(__file__).resolve().parents[1]
DOCUMENT=ROOT/'实现与验证.html'
OUT=ROOT/'results/qa'
class Links(HTMLParser):
    def __init__(self):super().__init__();self.links=[];self.ids=set()
    def handle_starttag(self,tag,attrs):
        attrs=dict(attrs)
        if 'id' in attrs:
            assert attrs['id'] not in self.ids,('duplicate id',attrs['id'])
            self.ids.add(attrs['id'])
        if tag=='a' and 'href' in attrs:self.links.append(attrs['href'])
parser=Links();parser.feed(DOCUMENT.read_text())
parsed_documents={DOCUMENT.resolve():parser}
for link in parser.links:
    url=urlsplit(link)
    if not url.scheme and not url.netloc:
        target=(ROOT/unquote(url.path)).resolve() if url.path else DOCUMENT.resolve()
        assert target.is_file(),link
        if url.fragment and target.suffix.lower() in ('.html','.htm'):
            if target not in parsed_documents:
                other=Links();other.feed(target.read_text());parsed_documents[target]=other
            assert unquote(url.fragment) in parsed_documents[target].ids,('missing anchor',link)
OUT.mkdir(exist_ok=True)
results={}
with sync_playwright() as p:
    browser=p.chromium.launch(headless=True)
    for name,width,height in [('desktop',1440,900),('mobile',390,844)]:
        page=browser.new_page(viewport={'width':width,'height':height})
        errors=[];page.on('pageerror',lambda error:errors.append(str(error)))
        page.goto(DOCUMENT.as_uri())
        layout=page.evaluate('''() => ({width:innerWidth,
          document:document.documentElement.scrollWidth,
          body:document.body.scrollWidth})''')
        assert layout['document']<=width,(name,layout)
        assert not errors,errors
        page.screenshot(path=str(OUT/f'implementation-{name}.png'))
        results[name]=layout
        page.close()
    browser.close()
summary={'status':'passed','local_links':sum(not urlsplit(x).scheme for x in parser.links),
         'viewports':results,'scope':'document links and layout only'}
(OUT/'document.json').write_text(json.dumps(summary,indent=2)+'\n')
print(json.dumps(summary,indent=2))
