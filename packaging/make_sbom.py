# This file is part of "Ostinato"
#
# This is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>

"""SPDX 2.3 SBOM of the Windows distribution (the cmake --install output).

usage: python packaging/make_sbom.py <dist_dir> <version> <commit> <out_file>
           --qt-prefix <dir> --vcpkg-installed <dir> [--created YYYY-MM-DDTHH:MM:SSZ]
  e.g. python packaging/make_sbom.py out/ostinato-windows 1.3.0-custom.1 <git rev-parse HEAD>
           out/release/ostinato.spdx.json --qt-prefix C:/Qt/6.12.1/msvc2022_64
           --vcpkg-installed vcpkg_installed/x64-windows-static-md

One SPDX file per file of the distribution (dist_files(): the same filter as
the zip and the NuGet package), the packages that ship in it or that it is
built with, and the relationships between them. Qt files are matched by SHA1
against the SBOMs Qt installs under <qt-prefix>/sbom, and the packages of the
vcpkg ports come from <vcpkg-installed>/share/*/vcpkg.spdx.json. Only the
Python standard library is used. The output is deterministic: the same
inputs and the same --created give the same bytes (without --created the
current UTC time is used). Licenses never read from the repository, from a
Qt SBOM or from a vcpkg SBOM are written as NOASSERTION.
Exit code 1 and a message when the input cannot be described completely: no
bin/ostinato.exe, no Qt or vcpkg SBOM, a Qt file that is not in a Qt SBOM or
whose SHA1 differs, or a value that does not appear exactly once.
"""
import argparse
import datetime
import glob
import hashlib
import json
import os
import re
import struct
import sys
import uuid

REPO = 'https://github.com/jflores31/ostinato-1.3.0'
UPSTREAM = 'https://github.com/pstavirs/ostinato'
UPSTREAM_COMMIT = 'eb9d5eaf1ac00b446ec13fdcf605959c5d78194b'
# Ostinato's own license: the source headers say GPL v3 "or (at your option) any
# later version", e.g. client/applymsg.h:3-9 (evidence in docs/next/DEPENDENCIES.md).
OWN_LICENSE = 'GPL-3.0-or-later'
# extra/qhexedit2/src/VERSION.txt: "Release 0.8.4, 2017-01-16"
QHEXEDIT_VERSION = '0.8.4'
NOASSERTION = 'NOASSERTION'
COPYRIGHT = 'Copyright (C) 2010-2024 Srivats P.'
MSVC_NAME = 'Microsoft Visual C++ Redistributable'
MSVC_FILES = re.compile(r'^(msvcp140.*|vcruntime140.*|concrt140|vccorlib140)\.dll$', re.I)
# (file prefix, package name, homepage, version, comment). The qt-material URL is in
# client/themes/material-dark.qss:2. The QDarkStyleSheet name and version are in
# client/themes/qds-dark.qss:10 and :2213 and the same lines of qds-light.qss
# ("QDarkStyleSheet v3.0.2"); its URL is not in the repository.
THEME_COMPONENTS = (
    ('material-', 'material themes (qt-material)', 'https://github.com/UN-GCPDS/qt-material',
     None, 'named in client/themes/material-*.qss (qt-material)'),
    ('qds-', 'qds themes (QDarkStyle)', None, '3.0.2',
     'named in client/themes/qds-*.qss (QDarkStyleSheet v3.0.2)'),
)
NOT_BIN_SUBDIRS = ('themes', 'fonts', 'streams')


class SbomError(Exception):
    pass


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


def _hashes(path):
    sha1, sha256 = hashlib.sha1(), hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            sha1.update(block)
            sha256.update(block)
    return sha1.hexdigest(), sha256.hexdigest()


def _sha1_file(path):
    return _hashes(path)[0]


def _read_text(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError as e:
        raise SbomError(f'cannot read {path}: {e}')


def _exactly_one(pattern, text, what, flags=0):
    found = re.findall(pattern, text, flags)
    if len(found) != 1:
        raise SbomError(f'{what}: expected exactly one match of {pattern!r}, found {len(found)}')
    return found[0]


def _spdx_id(prefix, name):
    return prefix + re.sub(r'[^A-Za-z0-9.-]', '-', name)


def _pe_file_version(path):
    """FileVersion of VS_FIXEDFILEINFO (signature 0xFEEF04BD), as a.b.c.d."""
    with open(path, 'rb') as f:
        data = f.read()
    at = data.find(struct.pack('<I', 0xFEEF04BD))
    if at < 0 or at + 16 > len(data):
        raise SbomError(f'{path}: no VS_FIXEDFILEINFO (signature 0xFEEF04BD)')
    ms, ls = struct.unpack_from('<II', data, at + 8)
    return f'{ms >> 16}.{ms & 0xFFFF}.{ls >> 16}.{ls & 0xFFFF}'


def authenticode_stripped_sha1(path):
    """SHA1 of a signed PE file as it was before code signing, or None.

    Qt installs signed DLLs but its SBOMs list the unsigned binaries. The file
    must be a PE (MZ, "PE\\0\\0" at e_lfanew, optional header magic 0x10B or
    0x20B) whose security data directory (index 4: offset, size) is not empty
    and ends exactly at the end of the file. The result is the SHA1 of bytes
    [0:offset] with the 8 bytes of that directory entry and the 4 bytes of the
    optional header CheckSum set to zero. Anything else gives None.
    """
    with open(path, 'rb') as f:
        data = f.read()
    if len(data) < 0x40 or data[:2] != b'MZ':
        return None
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    if pe + 24 > len(data) or data[pe:pe + 4] != b'PE\0\0':
        return None
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    if magic == 0x20B:
        dirs = opt + 112
    elif magic == 0x10B:
        dirs = opt + 96
    else:
        return None
    entry = dirs + 4 * 8
    if entry + 8 > len(data):
        return None
    offset, size = struct.unpack_from('<II', data, entry)
    if offset == 0 or size == 0 or offset + size != len(data):
        return None
    body = bytearray(data[:offset])
    body[entry:entry + 8] = bytes(8)
    body[opt + 64:opt + 68] = bytes(4)
    return hashlib.sha1(bytes(body)).hexdigest()


def _load_qt(qt_prefix):
    sbom_dir = os.path.join(qt_prefix, 'sbom')
    if not os.path.isdir(sbom_dir):
        raise SbomError(f'{sbom_dir} not found: --qt-prefix must be a Qt kit with its sbom directory')
    docs = []
    for path in sorted(glob.glob(os.path.join(sbom_dir, '*.spdx.json'))):
        name = os.path.basename(path)
        m = re.match(r'^(.+?)-\d[\d.]*\.spdx\.json$', name)
        if not m:
            continue
        try:
            with open(path, encoding='utf-8') as f:
                doc = json.load(f)
        except (OSError, ValueError) as e:
            raise SbomError(f'cannot read Qt SBOM {path}: {e}')
        docs.append({
            'repo': m.group(1), 'path': path, 'doc': doc,
            'sha1': _sha1_file(path),
            'ref': 'DocumentRef-' + re.sub(r'[^A-Za-z0-9.-]', '-', m.group(1)),
            'files': {}, 'packages': {p['SPDXID']: p for p in doc.get('packages', [])},
            'owners': {},
        })
    if not docs:
        raise SbomError(f'no *.spdx.json in {sbom_dir}')
    index = {}
    for d in docs:
        for f in d['doc'].get('files', []):
            d['files'][f['SPDXID']] = f
            index.setdefault(f['fileName'], []).append((d, f))
        for r in d['doc'].get('relationships', []):
            if r.get('relationshipType') == 'CONTAINS':
                d['owners'].setdefault(r['relatedSpdxElement'], set()).add(r['spdxElementId'])
    return docs, index


def _qt_name(rel):
    """Name of a distribution file in the Qt SBOMs, or None if it is not a Qt file."""
    parts = rel.split('/')
    if parts[0] != 'bin' or not rel.lower().endswith('.dll'):
        return None
    if len(parts) == 2:
        return './' + rel if re.match(r'^Qt6.*\.dll$', parts[1], re.I) else None
    if len(parts) == 3 and parts[1] not in NOT_BIN_SUBDIRS:
        return f'./plugins/{parts[1]}/{parts[2]}'
    return None


def _component(rel, qt_name):
    name = rel.split('/')[-1]
    if qt_name:
        return 'qt'
    if rel.startswith('bin/fonts/'):
        return 'inter'
    if rel.startswith('bin/themes/'):
        for prefix, _, _, _, _ in THEME_COMPONENTS:
            if name.startswith(prefix):
                return prefix
        return 'own'
    if rel.count('/') == 1 and rel.startswith('bin/') and MSVC_FILES.match(name):
        return 'msvc'
    if rel in ('COPYING', 'Ostinato.exe', 'Drone.exe', 'bin/ostinato.exe', 'bin/drone.exe'):
        return 'own'
    return 'other'


def _file_type(rel):
    low = rel.lower()
    if low.endswith(('.exe', '.dll', '.rcc', '.ttf')):
        return 'BINARY'
    return 'TEXT'


def _vcpkg_packages(vcpkg_installed):
    paths = sorted(glob.glob(os.path.join(vcpkg_installed, 'share', '*', 'vcpkg.spdx.json')))
    if not paths:
        raise SbomError(f'no share/*/vcpkg.spdx.json in {vcpkg_installed}')
    out = []
    for path in paths:
        try:
            with open(path, encoding='utf-8') as f:
                doc = json.load(f)
        except (OSError, ValueError) as e:
            raise SbomError(f'cannot read {path}: {e}')
        ports = [p for p in doc.get('packages', []) if p.get('SPDXID') == 'SPDXRef-port']
        if len(ports) != 1:
            raise SbomError(f'{path}: expected exactly one SPDXRef-port package, found {len(ports)}')
        port = ports[0]
        res = sorted((p for p in doc.get('packages', [])
                      if str(p.get('SPDXID', '')).startswith('SPDXRef-resource-')),
                     key=lambda p: p['SPDXID'])
        vcpkg_commit = re.search(r'@([0-9a-f]{40})$', port.get('downloadLocation', ''))
        out.append({
            'name': port['name'], 'version': port.get('versionInfo', NOASSERTION),
            'download': res[0].get('downloadLocation', NOASSERTION) if res else NOASSERTION,
            'checksums': [c for c in (res[0].get('checksums', []) if res else [])],
            'license': port.get('licenseConcluded', NOASSERTION),
            'commit': vcpkg_commit.group(1) if vcpkg_commit else NOASSERTION,
        })
    return out


def _package(spdx_id, name, **kw):
    pkg = {
        'SPDXID': spdx_id, 'name': name,
        'downloadLocation': kw.pop('download', NOASSERTION),
        'filesAnalyzed': kw.pop('files_analyzed', False),
        'licenseConcluded': kw.pop('license', NOASSERTION),
        'licenseDeclared': kw.pop('declared', NOASSERTION),
        'copyrightText': kw.pop('copyright', NOASSERTION),
    }
    version = kw.pop('version', None)
    if version:
        pkg['versionInfo'] = version
    for key, field in (('checksums', 'checksums'), ('comment', 'comment'),
                       ('purpose', 'primaryPackagePurpose'), ('homepage', 'homepage'),
                       ('verification', 'packageVerificationCode'), ('has_files', 'hasFiles')):
        if key in kw:
            pkg[field] = kw.pop(key)
    assert not kw, kw
    return pkg


def build_sbom(dist, version, commit, qt_prefix, vcpkg_installed, created):
    """Returns the SPDX document as a dict (see the module docstring)."""
    if not os.path.isfile(os.path.join(dist, 'bin', 'ostinato.exe')):
        raise SbomError(f'{dist} is not a distribution: no bin/ostinato.exe (run cmake --install first)')
    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    qt_docs, qt_index = _load_qt(qt_prefix)
    vcpkg = _vcpkg_packages(vcpkg_installed)

    # Reads of the repository: every one must give exactly one result.
    cmake_client = _read_text(os.path.join(repo_root, 'client', 'CMakeLists.txt'))
    m = re.findall(r'Inter-(\d+\.\d+)\.zip of the v\1 release, SHA-256\s*\n#\s*([0-9a-f]{64})\b',
                   cmake_client)
    if len(m) != 1:
        raise SbomError('client/CMakeLists.txt: expected exactly one "Inter-<v>.zip ... SHA-256" '
                        f'comment with its hash, found {len(m)}')
    inter_version, inter_sha256 = m[0]
    npcap_ps = _read_text(os.path.join(repo_root, '.github', 'scripts', 'install-npcap-sdk.ps1'))
    npcap_url = _exactly_one(r"\$url\s*=\s*'([^']+)'", npcap_ps, 'Npcap SDK URL')
    npcap_sha256 = _exactly_one(r"\$sha256\s*=\s*'([0-9a-f]{64})'", npcap_ps, 'Npcap SDK SHA-256')
    npcap_version = _exactly_one(r'npcap-sdk-(\d+\.\d+)\.zip', npcap_url, 'Npcap SDK version')

    # Files.
    entries = []
    for src, rel in sorted(dist_files(dist), key=lambda t: t[1]):
        sha1, sha256 = _hashes(src)
        entries.append({'src': src, 'rel': rel, 'sha1': sha1, 'sha256': sha256,
                        'qt_name': _qt_name(rel)})
    files, relationships, used_docs, used_refs = [], [], {}, set()
    ids = {}
    seen_ids = set()
    by_component = {}
    qt_packages = {}
    for e in entries:
        rel, comp = e['rel'], _component(e['rel'], e['qt_name'])
        spdx_id = _spdx_id('SPDXRef-File-', rel)
        if spdx_id in seen_ids:
            raise SbomError(f'two files map to the SPDX id {spdx_id}')
        seen_ids.add(spdx_id)
        ids[rel] = spdx_id
        entry = {
            'SPDXID': spdx_id, 'fileName': './' + rel,
            'checksums': [{'algorithm': 'SHA1', 'checksumValue': e['sha1']},
                          {'algorithm': 'SHA256', 'checksumValue': e['sha256']}],
            'fileTypes': [_file_type(rel)],
            'licenseConcluded': NOASSERTION, 'licenseInfoInFiles': [NOASSERTION],
            'copyrightText': NOASSERTION,
        }
        if comp == 'own':
            entry['licenseConcluded'] = OWN_LICENSE
            entry['comment'] = 'Ostinato'
        elif comp == 'inter':
            entry['licenseConcluded'] = 'OFL-1.1'
            entry['comment'] = 'Inter ' + inter_version
        elif comp == 'msvc':
            entry['comment'] = MSVC_NAME
        elif comp == 'qt':
            def _sha1_of(f):
                return {c['checksumValue'] for c in f.get('checksums', [])
                        if c['algorithm'] == 'SHA1'}
            candidates = qt_index.get(e['qt_name'], [])
            matches = [(d, f) for d, f in candidates if e['sha1'] in _sha1_of(f)]
            how = 'identical to'
            if not matches:
                stripped = authenticode_stripped_sha1(e['src'])
                matches = [(d, f) for d, f in candidates if stripped and stripped in _sha1_of(f)]
                how = ('matches', ' after removing its Authenticode signature (the Qt SBOM lists '
                                  'files before code signing)')
            if not matches:
                known = sorted({h for d, f in candidates for h in _sha1_of(f)})
                raise SbomError(
                    f'Qt file {rel}: no entry {e["qt_name"]} with SHA1 {e["sha1"]} '
                    f'(unsigned: {authenticode_stripped_sha1(e["src"])}) in the Qt SBOMs '
                    + ('(not listed at all)' if not candidates else
                       f'(listed with SHA1 {", ".join(known)})'))
            doc, qf = matches[0]
            owners = sorted(doc['owners'].get(qf['SPDXID'], ()))
            if not owners:
                raise SbomError(f'Qt file {rel}: {qf["SPDXID"]} in {doc["path"]} is not CONTAINed by any package')
            entry['licenseConcluded'] = qf.get('licenseConcluded', NOASSERTION)
            used_refs.update(re.findall(r'LicenseRef-[A-Za-z0-9.-]+', entry['licenseConcluded']))
            used_docs[doc['ref']] = doc
            names = []
            for owner in owners:
                pname = doc['packages'].get(owner, {}).get('name', owner)
                names.append(f'{pname} ({doc["ref"]}:{owner})')
                qt_packages[f'{doc["ref"]}:{owner}'] = True
            elem = f'{qf["fileName"]} of the Qt {doc["repo"]} SBOM'
            how_text = (f'identical to {elem}' if how == 'identical to'
                        else f'matches {elem}{how[1]}')
            entry['comment'] = f'Qt file: {how_text}; contained in ' + ', '.join(names)
        else:
            entry['comment'] = 'component not identified'
        by_component.setdefault(comp, []).append(rel)
        files.append(entry)

    # Packages.
    sha1s = sorted(e['sha1'] for e in entries)
    verification = hashlib.sha1(''.join(sha1s).encode('ascii')).hexdigest()
    packages = []
    root_id = 'SPDXRef-Package-ostinato'
    packages.append(_package(
        root_id, 'Ostinato', version=version,
        download=f'git+{REPO}@{commit}', files_analyzed=True,
        license=OWN_LICENSE, declared=OWN_LICENSE, copyright=COPYRIGHT, purpose='APPLICATION',
        comment='Windows x64 distribution built with Qt 6, MSVC and CMake. License: GPL "or later" '
                'header, e.g. client/applymsg.h:3-9.',
        verification={'packageVerificationCodeValue': verification},
        has_files=[ids[e['rel']] for e in entries]))
    up_id = 'SPDXRef-Package-ostinato-upstream'
    packages.append(_package(
        up_id, 'Ostinato (upstream)', version='1.3.0',
        download=f'git+{UPSTREAM}@{UPSTREAM_COMMIT}',
        license=OWN_LICENSE, declared=OWN_LICENSE,
        comment='Tag v1.3.0 of pstavirs/ostinato; the first commit of this repository is that '
                'tree plus earlier local changes (see docs/next/SOURCE_PROVENANCE.md).'))
    rels = [('SPDXRef-DOCUMENT', 'DESCRIBES', root_id),
            (root_id, 'DESCENDANT_OF', up_id)]
    for v in vcpkg:
        pid = _spdx_id('SPDXRef-Package-vcpkg-', v['name'])
        pkg = dict(version=v['version'], download=v['download'], license=v['license'],
                   comment=f'vcpkg port {v["name"]} {v["version"]}, vcpkg commit {v["commit"]}; '
                           'statically linked')
        if v['checksums']:
            pkg['checksums'] = v['checksums']
        packages.append(_package(pid, v['name'], **pkg))
        rels.append((root_id, 'STATIC_LINK', pid))
    for ref in sorted(qt_packages):
        rels.append((root_id, 'DYNAMIC_LINK', ref))
    if by_component.get('msvc'):
        versions = {}
        for rel in by_component['msvc']:
            versions[rel.split('/')[-1]] = _pe_file_version(os.path.join(dist, rel))
        if 'vcruntime140.dll' not in versions:
            raise SbomError('bin/vcruntime140.dll is missing: the version of the MSVC runtime is read from it')
        main_version = versions['vcruntime140.dll']
        comment = 'Runtime DLLs of the MSVC redistributable (InstallRequiredSystemLibraries); '
        if len(set(versions.values())) > 1:
            comment += 'FileVersion per file: ' + ', '.join(f'{k} {versions[k]}' for k in sorted(versions))
        else:
            comment += 'all files have the same FileVersion'
        packages.append(_package('SPDXRef-Package-msvc-runtime', MSVC_NAME, version=main_version,
                                 comment=comment + '; license not verified'))
        rels.append((root_id, 'CONTAINS', 'SPDXRef-Package-msvc-runtime'))
        for rel in by_component['msvc']:
            rels.append(('SPDXRef-Package-msvc-runtime', 'CONTAINS', ids[rel]))

    if by_component.get('inter'):
        packages.append(_package(
            'SPDXRef-Package-inter', 'Inter', version=inter_version, download='https://github.com/rsms/inter',
            license='OFL-1.1', declared='OFL-1.1',
            checksums=[{'algorithm': 'SHA256', 'checksumValue': inter_sha256}],
            comment=f'SHA256 is that of Inter-{inter_version}.zip (client/CMakeLists.txt); '
                    'license text in bin/fonts/OFL.txt'))
        rels.append((root_id, 'CONTAINS', 'SPDXRef-Package-inter'))
        for rel in by_component['inter']:
            rels.append(('SPDXRef-Package-inter', 'CONTAINS', ids[rel]))

    packages.append(_package(
        'SPDXRef-Package-qhexedit2', 'qhexedit2', version=QHEXEDIT_VERSION,
        comment='vendored in upstream Ostinato 1.3.0 (extra/qhexedit2); static library. '
                'extra/qhexedit2/src/VERSION.txt says 0.8.4 (qhexedit.h says 0.8.3). The license '
                'text shipped is LGPL 2.1 (extra/qhexedit2/src/license.txt) but the sources have '
                'no header saying "only" or "or later": license not verified'))
    rels.append((root_id, 'STATIC_LINK', 'SPDXRef-Package-qhexedit2'))

    for prefix, pname, homepage, theme_version, basis in THEME_COMPONENTS:
        if by_component.get(prefix):
            pid = _spdx_id('SPDXRef-Package-theme-', prefix.rstrip('-'))
            extra = {}
            if homepage:
                extra['homepage'] = homepage
            if theme_version:
                extra['version'] = theme_version
            packages.append(_package(
                pid, pname, download=NOASSERTION,
                comment=f'{basis}; license notice not shipped, see docs/next/DEPENDENCIES.md; '
                        'license not verified', **extra))
            rels.append((root_id, 'CONTAINS', pid))
            for rel in by_component[prefix]:
                rels.append((pid, 'CONTAINS', ids[rel]))

    packages.append(_package(
        'SPDXRef-Package-npcap-sdk', 'Npcap SDK', version=npcap_version, download=npcap_url,
        checksums=[{'algorithm': 'SHA256', 'checksumValue': npcap_sha256}],
        comment='Headers and import libraries used to build only; not distributed; '
                'license not verified (see docs/next/DEPENDENCIES.md)'))
    rels.append(('SPDXRef-Package-npcap-sdk', 'BUILD_DEPENDENCY_OF', root_id))
    packages.append(_package(
        'SPDXRef-Package-npcap', 'Npcap',
        comment='not included, installed separately; license not verified'))
    rels.append((root_id, 'DEPENDS_ON', 'SPDXRef-Package-npcap'))

    # Licenses: only the extracted ones the Qt SBOMs define and that are used.
    extracted = []
    for ref in sorted(used_refs):
        found = None
        for d in qt_docs:
            for info in d['doc'].get('hasExtractedLicensingInfos', []):
                if info.get('licenseId') == ref:
                    found = info
                    break
            if found:
                break
        if not found:
            raise SbomError(f'{ref} is used by a Qt file but no Qt SBOM defines it')
        extracted.append({k: found[k] for k in sorted(found)})

    externals = [{'externalDocumentId': d['ref'], 'spdxDocument': d['doc']['documentNamespace'],
                  'checksum': {'algorithm': 'SHA1', 'checksumValue': d['sha1']}}
                 for d in sorted(used_docs.values(), key=lambda d: d['ref'])]
    namespace_id = uuid.uuid5(uuid.NAMESPACE_URL, REPO + '@' + commit + '/' + version)
    name = f'ostinato-{version}-windows-x64'
    doc = {
        'spdxVersion': 'SPDX-2.3', 'dataLicense': 'CC0-1.0', 'SPDXID': 'SPDXRef-DOCUMENT',
        'name': name, 'documentNamespace': f'{REPO}/spdx/{name}-{namespace_id}',
        'creationInfo': {
            'created': created, 'creators': ['Tool: make_sbom.py'],
            'comment': 'Generated from the installed distribution (packaging/make_sbom.py). '
                       'Npcap runtime is not part of it.'},
        'externalDocumentRefs': externals,
        'hasExtractedLicensingInfos': extracted,
        'packages': packages,
        'files': files,
        'relationships': [{'spdxElementId': a, 'relationshipType': t, 'relatedSpdxElement': b}
                          for a, t, b in sorted(set(rels))],
    }
    if not externals:
        del doc['externalDocumentRefs']
    if not extracted:
        del doc['hasExtractedLicensingInfos']
    return doc


def dump_sbom(doc, out_file):
    """Writes an SBOM dict: indent 2, ASCII, LF, one final newline."""
    out_dir = os.path.dirname(os.path.abspath(out_file))
    os.makedirs(out_dir, exist_ok=True)
    with open(out_file, 'w', encoding='utf-8', newline='\n') as f:
        f.write(json.dumps(doc, indent=2, ensure_ascii=True) + '\n')
    return out_file


def write_sbom(dist, version, commit, qt_prefix, vcpkg_installed, created, out_file):
    """Writes the SBOM; returns (path, number of files, number of packages)."""
    doc = build_sbom(dist, version, commit, qt_prefix, vcpkg_installed, created)
    dump_sbom(doc, out_file)
    return out_file, len(doc['files']), len(doc['packages'])


def main(argv=None):
    ap = argparse.ArgumentParser(description='SPDX 2.3 SBOM of the Windows distribution.')
    ap.add_argument('dist_dir')
    ap.add_argument('version')
    ap.add_argument('commit')
    ap.add_argument('out_file')
    ap.add_argument('--qt-prefix', required=True)
    ap.add_argument('--vcpkg-installed', required=True)
    ap.add_argument('--created', help='YYYY-MM-DDTHH:MM:SSZ (default: now, UTC)')
    args = ap.parse_args(argv)
    created = args.created or datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')
    if not re.fullmatch(r'\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ', created):
        ap.error('--created must look like 2026-12-04T10:22:32Z')
    try:
        path, n_files, n_packages = write_sbom(args.dist_dir, args.version, args.commit,
                                               args.qt_prefix, args.vcpkg_installed, created,
                                               args.out_file)
    except SbomError as e:
        sys.exit(f'error: {e}')
    print(f'{os.path.basename(path)}: {n_files} files, {n_packages} packages')


if __name__ == '__main__':
    main()
