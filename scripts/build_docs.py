"""
docs/*.md -> docs/index.html (single page with a sidebar; opened by F1 / 设置 › 关于 › 使用手册).
Run:  python scripts/build_docs.py       (needs: pip install markdown)
"""
import html, os, re
import markdown

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOCS = os.path.join(ROOT, 'docs')

GROUPS = [
    ('基础', ['01-quick-start.md', '02-interface.md', '03-basics.md']),
    ('进阶', ['04-advanced.md', '05-ai-assistant.md', '09-interactive.md']),
    ('运维与开发', ['06-deployment.md', '07-faq.md', '08-developer.md', 'api-reference.md']),
    ('互动与格式规范', ['script-api.md', 'ai-script-guide.md', 'uwv-format.md']),
]

CSS = '''
:root { --bg:#f6f7f9; --panel:#ffffff; --text:#1b1f27; --text2:#4b5563; --muted:#6b7280; --border:#e5e7eb; --accent:#2563eb;
        --code:#f1f3f6; --side:#ffffff; --hover:#eef2ff; }
@media (prefers-color-scheme: dark) {
  :root:not([data-theme="light"]) { --bg:#0e1117; --panel:#151922; --text:#e6e9ef; --text2:#b4bccb; --muted:#8892a3; --border:#262c38;
        --accent:#5b8cff; --code:#1c2230; --side:#11151c; --hover:#1a2133; }
}
* { box-sizing: border-box; }
html, body { margin:0; background:var(--bg); color:var(--text); }
body { font: 15px/1.75 "Segoe UI", "Microsoft YaHei", "PingFang SC", sans-serif; }
nav { position:fixed; top:0; left:0; bottom:0; width:260px; overflow-y:auto; background:var(--side); border-right:1px solid var(--border); padding:20px 14px; }
nav .brand { font-weight:700; font-size:16px; margin:0 8px 2px; }
nav .sub { color:var(--muted); font-size:12px; margin:0 8px 16px; }
nav h4 { color:var(--muted); font-size:12px; font-weight:600; letter-spacing:.05em; margin:18px 8px 6px; }
nav a { display:block; padding:6px 10px; border-radius:8px; color:var(--text2); text-decoration:none; font-size:14px; }
nav a:hover { background:var(--hover); color:var(--text); }
main { margin-left:260px; padding:32px 48px 80px; max-width:1060px; }
section { background:var(--panel); border:1px solid var(--border); border-radius:14px; padding:12px 36px 28px; margin-bottom:28px; }
h1 { font-size:26px; margin:22px 0 10px; } h2 { font-size:20px; margin:30px 0 8px; padding-top:6px; border-top:1px solid var(--border); }
h3 { font-size:16px; margin:22px 0 6px; } p, li { color:var(--text2); }
a { color:var(--accent); }
code { background:var(--code); padding:1px 6px; border-radius:5px; font-family: Consolas, "Cascadia Mono", monospace; font-size:13px; }
pre { background:var(--code); padding:14px 16px; border-radius:10px; overflow-x:auto; } pre code { padding:0; background:none; }
table { border-collapse:collapse; width:100%; margin:12px 0; font-size:14px; }
th, td { border:1px solid var(--border); padding:7px 10px; text-align:left; vertical-align:top; } th { background:var(--code); }
blockquote { margin:12px 0; padding:8px 14px; border-left:3px solid var(--accent); background:var(--hover); border-radius:0 8px 8px 0; }
blockquote p { margin:4px 0; }
img { max-width:100%; border-radius:10px; border:1px solid var(--border); margin:8px 0; }
@media (max-width: 820px) { nav { position:static; width:auto; border-right:0; border-bottom:1px solid var(--border); } main { margin:0; padding:16px; }
  section { padding:8px 16px 20px; } }
'''


def anchor(fn):
    return 'ch-' + re.sub(r'[^0-9a-zA-Z]+', '-', os.path.splitext(fn)[0]).strip('-').lower() or 'ch'


def main():
    sections, nav = [], []
    for title, files in GROUPS:
        nav.append('<h4>%s</h4>' % html.escape(title))
        for fn in files:
            p = os.path.join(DOCS, fn)
            if not os.path.exists(p):
                continue
            md = open(p, encoding='utf-8').read()
            m = re.search(r'^#\s+(.+)$', md, re.M)
            heading = m.group(1).strip() if m else fn
            # links between chapters -> in-page anchors
            for _, others in GROUPS:
                for o in others:
                    md = md.replace('](%s)' % o, '](#%s)' % anchor(o))
            body = markdown.markdown(md, extensions=['tables', 'fenced_code', 'sane_lists'])
            sections.append('<section id="%s">%s</section>' % (anchor(fn), body))
            nav.append('<a href="#%s">%s</a>' % (anchor(fn), html.escape(heading)))
    page = '''<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>UltraWall 使用手册</title><style>%s</style></head>
<body><nav><div class="brand">UltraWall Studio</div><div class="sub">超宽幕编播器 · 使用手册</div>%s</nav>
<main>%s</main></body></html>''' % (CSS, '\n'.join(nav), '\n'.join(sections))
    out = os.path.join(DOCS, 'index.html')
    open(out, 'w', encoding='utf-8').write(page)
    print('wrote', out, len(sections), 'chapters')


if __name__ == '__main__':
    main()
