"""Release files of the Windows distribution (the cmake --install output).

usage: python packaging/make_release.py <dist_dir> <version> <commit> <out_dir>
           --qt-prefix <dir> --vcpkg-installed <dir>
  e.g. python packaging/make_release.py out/ostinato-windows 1.3.0-custom.1 <git rev-parse HEAD> out/release
           --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md

Writes to out_dir:
  ostinato-<version>-windows-x64.zip   the distribution under one folder
  Ostinato.<version>.nupkg             NuGet package, files under tools/ostinato-windows
  ostinato-<version>-windows-x64.spdx.json   SPDX 2.3 SBOM (packaging/make_sbom.py)
  SHA256SUMS                           of the three
Files a user may have left in the distribution (bin/streams/, *.ini, *.log)
are not packed. The .nupkg is laid out as nuget pack does - nuspec,
[Content_Types].xml, _rels/.rels and core properties - so that no .NET SDK
is needed; its <repository> links the package to the GitHub repository.
"""
import argparse
import datetime
import hashlib
import importlib.util
import os
import sys
import zipfile
from xml.sax.saxutils import escape


def _load_make_sbom():
    # By path, next to this file: also works with python -I (no script directory in sys.path).
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'make_sbom.py')
    spec = importlib.util.spec_from_file_location('make_sbom', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


make_sbom = _load_make_sbom()
dist_files = make_sbom.dist_files

ID = 'Ostinato'
REPO = make_sbom.REPO
TAGS = 'ostinato packet-generator traffic-generator network windows'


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
    ap = argparse.ArgumentParser(description='Release files of the Windows distribution.')
    ap.add_argument('dist_dir')
    ap.add_argument('version')
    ap.add_argument('commit')
    ap.add_argument('out_dir')
    ap.add_argument('--qt-prefix', required=True, help='Qt kit with its sbom directory')
    ap.add_argument('--vcpkg-installed', required=True,
                    help='vcpkg directory of the target triplet, e.g. vcpkg_installed/x64-windows-static-md')
    args = ap.parse_args()
    dist, version, commit, out = args.dist_dir, args.version, args.commit, args.out_dir
    if not os.path.isfile(os.path.join(dist, 'bin', 'ostinato.exe')):
        sys.exit(f'{dist} is not a distribution: no bin/ostinato.exe (run cmake --install first)')
    # The SBOM is built (and so validated) first: if it fails, nothing is written.
    created = datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')
    try:
        doc = make_sbom.build_sbom(dist, version, commit, args.qt_prefix, args.vcpkg_installed,
                                   created)
    except make_sbom.SbomError as e:
        sys.exit(f'error: {e}')
    os.makedirs(out, exist_ok=True)
    zip_path, zip_count = write_zip(dist, version, out)
    pkg_path, pkg_count = write_nupkg(dist, version, commit, out)
    sbom_path = make_sbom.dump_sbom(doc, os.path.join(out, f'ostinato-{version}-windows-x64.spdx.json'))
    sbom_files, sbom_packages = len(doc['files']), len(doc['packages'])
    with open(os.path.join(out, 'SHA256SUMS'), 'w', newline='\n') as f:
        for p in (zip_path, pkg_path, sbom_path):
            f.write(f'{sha256(p)}  {os.path.basename(p)}\n')
    for p, n, what in ((zip_path, zip_count, 'files'), (pkg_path, pkg_count, 'files'),
                       (sbom_path, sbom_files, f'files, {sbom_packages} packages')):
        print(f'{os.path.basename(p)}: {n} {what}, {os.path.getsize(p)} bytes, sha256 {sha256(p)}')


if __name__ == '__main__':
    main()
