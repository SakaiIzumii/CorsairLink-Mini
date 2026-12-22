"""Create a self-contained demo from the same HTML used by the board."""
from pathlib import Path
import sys, tempfile, shutil, time

base = Path(__file__).resolve().parent
page = (base.parent/'main/index.html').read_text()
styles, aside = (base/'wrapper.html').read_text().split('<!--aside-->')
script = (base/'simulation.js').read_text()
assert page.count('<script>') == 1
page = page.replace('热点管理</title>', '离线模拟器</title>').replace('</head>',styles+'</head>')
page = page.replace('<main>',aside+'<main>').replace('<script>','<script>'+script+'</script><script>')
dst = Path(sys.argv[1] if len(sys.argv)>1 else 'demo.html')
dst.parent.mkdir(exist_ok=True, parents=True)
if dst.exists():
    shutil.copy2(dst, dst.with_name(dst.name+'.'+str(time.time_ns())+'.bak'))
with tempfile.NamedTemporaryFile('w',dir=dst.parent, delete=False) as f:
    f.write(page)
Path(f.name).replace(dst)
assert dst.read_text() == page
print('Generated:', dst, dst.stat().st_size)
