"""Assemble locally built Windows/Linux CyInstaller distributions; never upload."""
from pathlib import Path
import argparse
import hashlib
import json
import shutil
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--windows', type=Path, required=True)
parser.add_argument('--linux', type=Path, required=True)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--engine', type=Path, required=True)
parser.add_argument('--previous', type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parent.parent
manifest = root / '.cyinstaller/cyinstaller-release.json'
shared = json.loads(manifest.read_text(encoding='utf-8'))
if shared.get('signing') != {'mode': 'github'}:
    raise SystemExit('This distribution explicitly requires signing.mode=github.')
version = None
assets = []
for folder, platform in [(args.windows, 'win-x64'), (args.linux, 'linux-x64')]:
    update = json.loads((folder / 'update.json').read_text(encoding='utf-8'))
    source = json.loads((folder / 'cyinstaller.json').read_text(encoding='utf-8'))
    if source['app']['id'] != shared['app']['id'] or source['signing'] != shared['signing']:
        raise SystemExit(f'{folder}: application identity/trust policy differs')
    version = version or update['version']
    if version != update['version'] or platform not in update['assets']:
        raise SystemExit(f'{folder}: mismatched version or platform')
    for item in update['assets'][platform].values():
        path = folder / item['file']
        if path.name != item['file'] or path.stat().st_size != item['size']:
            raise SystemExit(f'{folder}: invalid asset path or size')
        if hashlib.sha256(path.read_bytes()).hexdigest() != item['sha256']:
            raise SystemExit(f'{path}: incorrect SHA-256')
        assets.append(path)
if args.out.exists() and any(args.out.iterdir()):
    raise SystemExit('Output must be empty; keep previous distributions in a separate folder.')
args.out.mkdir(parents=True, exist_ok=True)
shutil.copy2(manifest, args.out / 'cyinstaller.json')
for path in assets:
    shutil.copy2(path, args.out / path.name)
command = [str(args.engine), 'release-manifest', '--manifest', str(manifest), '--changelog', str(root / 'CHANGELOG.md'),
           '--version', version, '--assets', str(args.out)]
if args.previous:
    command += ['--previous', str(args.previous)]
subprocess.run(command, check=True)
checksums = ''.join(f'{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.name}\n'
                    for path in sorted(args.out.iterdir()) if path.is_file() and path.name != 'SHA256SUMS.txt')
(args.out / 'SHA256SUMS.txt').write_text(checksums, encoding='utf-8')
print(f'Prepared CyAudioLab {version}: {args.out.resolve()}')
