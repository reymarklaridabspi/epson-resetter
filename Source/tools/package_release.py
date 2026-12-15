"""Package only explicit distributable files; runtime records never enter releases."""
from pathlib import Path
import argparse
import hashlib
import re
import shutil
import zipfile

root = Path(__file__).resolve().parents[2]
version = re.search(r'^#define VERSION "(\d+\.\d+\.\d+)"', (root / 'Source/native/erp.c').read_text(), re.M).group(1)
parser = argparse.ArgumentParser()
parser.add_argument('--github-output', type=Path)
args = parser.parse_args()
destination = root / 'Source/out/release'
destination.mkdir(parents=True, exist_ok=True)
files = {
    'EpsonResetterPro.exe': root / 'Source/out/EpsonResetterPro.exe',
    'engine/ewr.exe': root / 'engine/ewr.exe',
    'engine/database.json': root / 'engine/database.json',
    'README.txt': root / 'README.txt',
    'IT_README.txt': root / 'IT_README.txt',
    'Licenses/EWR-Apache-2.0.txt': root / 'Licenses/EWR-Apache-2.0.txt',
}
sums = ''.join(hashlib.sha256(files[name].read_bytes()).hexdigest() + '  ' + name + '\n'
               for name in ('EpsonResetterPro.exe', 'engine/ewr.exe', 'engine/database.json'))
shutil.copy2(files['EpsonResetterPro.exe'], destination / 'EpsonResetterPro.exe')
(destination / 'SHA256SUMS.txt').write_text(sums, encoding='utf-8', newline='\n')
with zipfile.ZipFile(destination / f'EpsonResetterPro-{version}-win-x64.zip', 'w', zipfile.ZIP_DEFLATED) as package:
    for name, source in files.items():
        package.write(source, name)
    package.writestr('SHA256SUMS.txt', sums)
if args.github_output:
    with args.github_output.open('a') as output:
        output.write(f'version={version}\n')
print(f'Packaged v{version}: executable, checksums and portable ZIP; no runtime records.')
