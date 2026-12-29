# Collects the licences of the Rust libraries linked into the worker. Run after changing render/Cargo.toml.
import json, os, subprocess
here = os.path.dirname(os.path.abspath(__file__)); r = os.path.join(here, 'render')
meta = json.loads(subprocess.check_output(['cargo', 'metadata', '--format-version', '1', '--locked', '--filter-platform', 'x86_64-pc-windows-msvc'], cwd=r))
used = set(subprocess.check_output(['cargo', 'tree', '--locked', '--target', 'x86_64-pc-windows-msvc', '-e', 'normal,no-proc-macro', '--prefix', 'none', '-f', '{p}'], cwd=r, text=True).split('\n'))
used = {tuple(l.split()[:2]) for l in used if l}
texts, missing = {}, []
for p in meta['packages']:
    if p['name'] == 'dcd_render' or (p['name'], 'v' + p['version']) not in used: continue
    d = os.path.dirname(p['manifest_path']); name = f"{p['name']} {p['version']} ({p['license']})"
    files = [f for f in sorted(os.listdir(d)) if f.upper().startswith(('LICENSE', 'LICENCE', 'COPYING', 'NOTICE')) and os.path.isfile(os.path.join(d, f))]
    mit = [f for f in files if 'MIT' in f.upper()]
    if not files: missing.append(name)
    for f in mit or files:
        t = open(os.path.join(d, f), encoding='utf8', errors='replace').read().strip(); texts.setdefault(t, []).append(name)
root = subprocess.check_output(['rustc', '--print', 'sysroot'], text=True).strip()
version = subprocess.check_output(['rustc', '--version'], text=True).split()[1]
for base, _, files in os.walk(os.path.join(root, 'share', 'doc')):
    if 'LICENSE-MIT' in files:
        t = open(os.path.join(base, 'LICENSE-MIT'), encoding='utf8').read().strip()
        texts.setdefault(t, []).append(f'Rust standard library {version} (MIT OR Apache-2.0)'); break
else: missing.append(f'Rust standard library {version} (MIT OR Apache-2.0)')
with open(os.path.join(here, 'THIRD-PARTY-NOTICES.txt'), 'w', encoding='utf8') as o:
    o.write('DcdThumbsWorker.exe contains these open source libraries.\n')
    if missing: o.write('\nNo licence file in the package, licence as stated by its author:\n' + '\n'.join('  ' + m for m in missing) + '\n')
    for t, n in texts.items(): o.write('\n' + '=' * 78 + '\n' + '\n'.join(sorted(set(n))) + '\n' + '-' * 78 + '\n' + t + '\n')
print(len(used) - 1, 'libraries,', len(texts), 'licence texts, without file:', missing)
