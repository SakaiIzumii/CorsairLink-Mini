#!/usr/bin/env python3
"""Optional Playwright checks. Use an installed Node Playwright and browser binaries.
Every server binds to 127.0.0.1; no real board or wireless tests."""
import argparse, os, pathlib, subprocess, sys, tempfile
root=pathlib.Path(__file__).resolve().parents[2]
def run():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--engine', choices=['chromium','webkit'],default='chromium')
    p.add_argument('--chrome',action='store_true',help='Use a local Google Chrome instead of Playwright Chromium')
    p.add_argument('--out',type=pathlib.Path,help='Save generated, simulated test materials to a NEW folder')
    args=p.parse_args()
    os.umask(0o077)
    env={**os.environ,'P':str(root),'CL_BROWSER_CHANNEL':'chrome' if args.chrome else ''}
    with tempfile.TemporaryDirectory() as tmp:
        cwd=pathlib.Path(tmp)
        if args.out:
            cwd=args.out.resolve()
            cwd.mkdir(mode=0o700,parents=True,exist_ok=False)
        def execute(*cmd):
            subprocess.run(cmd,cwd=cwd,env=env,check=True,timeout=120)
        execute(sys.executable,'-B',root/'tests/run.py','--out','checks')
        execute(sys.executable,root/'demo/render.py','served/index.html')
        folder=root/'tools/bench'
        page=(folder/'compare.html').read_text().replace('/*@STATS*/',(folder/'stats.js').read_text())
        (cwd/'served/compare.html').write_text(page)
        for which in ('demo','live','lan','compare'):
            execute('node',root/'tests/browser'/(which+'-test.cjs'),args.engine)
        print('PASS local browser suite:',args.engine)
if __name__=='__main__':
    run()
