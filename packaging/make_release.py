"""Release files of the Windows distribution (the cmake --install output).

usage: python packaging/make_release.py <dist_dir> <version> <commit> <out_dir>
  e.g. python packaging/make_release.py out/ostinato-windows 1.3.0-custom.1 <git rev-parse HEAD> out/release

Writes to out_dir:
  ostinato-<version>-windows-x64.zip   the distribution under one folder
  Ostinato.<version>.nupkg             NuGet package, files under tools/ostinato-windows
  SHA256SUMS                           of both
Files a user may have left in the distribution (bin/streams/, *.ini, *.log)
are not packed. The .nupkg is laid out as nuget pack does - nuspec,
[Content_Types].xml, _rels/.rels and core properties - so that no .NET SDK
is needed; its <repository> links the package to the GitHub repository.
"""
import hashlib
import os
import sys
import zipfile
from xml.sax.saxutils import escape

ID = 'Ostinato'
REPO = 'https://github.com/jflores31/ostinato-1.3.0'
TAGS = 'ostinato packet-generator traffic-generator network windows'


def dist_files(dist):
    for root, dirs, files in os.walk(dist):
        dirs.sort()
        rel_root = os.path.relpath(root, dist).replace(os.sep, '/')
        if rel_root == 'bin/streams' or rel_root.startswith('bin/streams/'):
            continue
        for name in sorted(files):
            if name.lower().endswith(('.ini', '.log')):
                continue
            rel = name if rel_root == '.' else rel_root + '/' + name
            yield os.path.join(root, name), rel


def write_zip(dist, version, out):
    folder = f'ostinato-{version}-windows-x64'
    path = os.path.join(out, folder + '.zip')
    count = 0
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for src, rel in dist_files(dist):
            z.write(src, folder + '/' + rel)
            count += 1
    return path, count


def nuspec(version, commit):
    description = (
        'Ostinato 1.3.0 network packet crafter and traffic generator - GUI '
        'client (ostinato.exe) and agent (drone.exe) - ported to Qt 6.12, MSVC '
        'and CMake, for Windows 10/11 x64. Requires Npcap, installed '
        'separately. The distribution is under tools/ostinato-windows: run '
        'Ostinato.exe or Drone.exe from there.')
    return f'''<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://schemas.microsoft.com/packaging/2013/05/nuspec.xsd">
  <metadata>
    <id>{ID}</id>
    <version>{version}</version>
    <title>Ostinato (Windows x64, Qt 6 build)</title>
    <authors>Srivats P., JESHU</authors>
    <description>{escape(description)}</description>
    <license type="expression">GPL-3.0-or-later</license>
    <projectUrl>{REPO}</projectUrl>
    <repository type="git" url="{REPO}.git" commit="{commit}" />
    <releaseNotes>{REPO}/releases/tag/v{version}</releaseNotes>
    <copyright>Copyright (C) 2010-2024 Srivats P.</copyright>
    <tags>{TAGS}</tags>
  </metadata>
</package>
'''


def write_nupkg(dist, version, commit, out):
    path = os.path.join(out, f'{ID}.{version}.nupkg')
    files = [(src, 'tools/ostinato-windows/' + rel) for src, rel in dist_files(dist)]
    exts = sorted({os.path.splitext(rel)[1][1:].lower() for _, rel in files} - {''})
    no_ext = [rel for _, rel in files if not os.path.splitext(rel)[1]]
    props = hashlib.sha1(f'{ID}{version}'.encode()).hexdigest()
    types = ['<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml" />',
             '<Default Extension="psmdcp" ContentType="application/vnd.openxmlformats-package.core-properties+xml" />',
             '<Default Extension="nuspec" ContentType="application/octet" />']
    types += [f'<Default Extension="{e}" ContentType="application/octet" />' for e in exts]
    types += [f'<Override PartName="/{rel}" ContentType="application/octet" />' for rel in no_ext]
    content_types = ('<?xml version="1.0" encoding="utf-8"?><Types xmlns='
                     '"http://schemas.openxmlformats.org/package/2006/content-types">'
                     + ''.join(types) + '</Types>')
    rels = ('<?xml version="1.0" encoding="utf-8"?><Relationships xmlns='
            '"http://schemas.openxmlformats.org/package/2006/relationships">'
            f'<Relationship Type="http://schemas.microsoft.com/packaging/2010/07/manifest" Target="/{ID}.nuspec" Id="R1" />'
            '<Relationship Type="http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties" '
            f'Target="/package/services/metadata/core-properties/{props}.psmdcp" Id="R2" />'
            '</Relationships>')
    core = ('<?xml version="1.0" encoding="utf-8"?><coreProperties '
            'xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:dcterms="http://purl.org/dc/terms/" '
            'xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" '
            'xmlns="http://schemas.openxmlformats.org/package/2006/metadata/core-properties">'
            f'<dc:creator>Srivats P., JESHU</dc:creator><dc:identifier>{ID}</dc:identifier>'
            f'<version>{version}</version><keywords>{TAGS}</keywords>'
            '<lastModifiedBy>make_release.py</lastModifiedBy></coreProperties>')
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.writestr('_rels/.rels', rels)
        z.writestr(f'{ID}.nuspec', nuspec(version, commit))
        for src, rel in files:
            z.write(src, rel)
        z.writestr(f'package/services/metadata/core-properties/{props}.psmdcp', core)
        z.writestr('[Content_Types].xml', content_types)
    return path, len(files)


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    dist, version, commit, out = sys.argv[1:5]
    if not os.path.isfile(os.path.join(dist, 'bin', 'ostinato.exe')):
        sys.exit(f'{dist} is not a distribution: no bin/ostinato.exe (run cmake --install first)')
    os.makedirs(out, exist_ok=True)
    zip_path, zip_count = write_zip(dist, version, out)
    pkg_path, pkg_count = write_nupkg(dist, version, commit, out)
    with open(os.path.join(out, 'SHA256SUMS'), 'w', newline='\n') as f:
        for p in (zip_path, pkg_path):
            f.write(f'{sha256(p)}  {os.path.basename(p)}\n')
    for p, n in ((zip_path, zip_count), (pkg_path, pkg_count)):
        print(f'{os.path.basename(p)}: {n} files, {os.path.getsize(p)} bytes, sha256 {sha256(p)}')


if __name__ == '__main__':
    main()
