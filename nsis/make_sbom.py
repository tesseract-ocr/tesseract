#!/usr/bin/env python3
#
# Copyright (C) 2026 Stefan Weil
#
# SPDX-License-Identifier: Apache-2.0
#
# Create a software bill of materials (SBOM) for the Tesseract installer
# for Windows as an SPDX 2.3 JSON document.
#
# The installer includes DLL files from MSYS2 packages. Which packages and
# which versions are used is only known when the installer is built.
# Therefore the SBOM for the installer is generated. It is based on the
# static SBOM for the source code (sbom.spdx.json) and gets the packages
# of the DLL files from the package database of pacman.

import argparse
import datetime
import hashlib
import json
import os
import re
import subprocess  # nosec B404
import sys
import urllib.parse
import uuid

NAMESPACE = 'https://github.com/tesseract-ocr/tesseract/sbom'
MSYS2_MIRROR = 'https://mirror.msys2.org/mingw'

# Relationship between a package and a file from that package which is
# included in the installer. CONTAINS cannot be used because it requires
# that all files of a package are listed.
FILE_RELATIONSHIP = 'OTHER'
FILE_RELATIONSHIP_COMMENT = \
    'The file is part of the package and included in the installer.'

# Files of the MSYS2 environment which are linked statically.
STATIC_FILES = ['lib/crt2.o', 'lib/libmingwex.a']


def run(*args):
    """Run a command and return its output."""
    env = dict(os.environ, LC_ALL='C')
    # The commands are fixed or given by the build script, and no shell is
    # used.
    result = subprocess.run(args, env=env, check=True,  # nosec B603
                            text=True, stdout=subprocess.PIPE)
    return result.stdout


def pacman_owner(path):
    """Return the name of the package which owns the given file."""
    return run('pacman', '--query', '--owns', '--quiet', path).strip()


def pacman_info(names):
    """Return a dictionary with the package information for each name."""
    packages = {}
    if not names:
        return packages
    info = {}
    key = None
    for line in run('pacman', '--query', '--info', *names).splitlines():
        if not line.strip():
            if info:
                packages[info['Name']] = info
            info = {}
            key = None
        elif line[0].isspace():
            # Continuation of the previous value.
            if key:
                info[key] += '  ' + line.strip()
        else:
            key, _, value = line.partition(':')
            key = key.strip()
            info[key] = value.strip()
    if info:
        packages[info['Name']] = info
    return packages


def checksums(path):
    """Return the SPDX checksums for a file."""
    # SPDX 2.3 requires a SHA1 checksum for each file. It identifies the
    # file and is not used for security, which is why there is a SHA256
    # checksum, too.
    # nosemgrep
    sha1 = hashlib.sha1(usedforsecurity=False)
    sha256 = hashlib.sha256()
    with open(path, 'rb') as file:
        for block in iter(lambda: file.read(1 << 20), b''):
            sha1.update(block)
            sha256.update(block)
    return [
        {'algorithm': 'SHA1', 'checksumValue': sha1.hexdigest()},
        {'algorithm': 'SHA256', 'checksumValue': sha256.hexdigest()},
    ]


class Sbom:
    """SPDX document for the installer."""

    def __init__(self):
        """Create an empty document."""
        self.ids = set()
        self.packages = []
        self.files = []
        self.relationships = []
        self.license_refs = {}

    def spdxid(self, kind, name):
        """Return a new unique SPDX identifier."""
        base = f'SPDXRef-{kind}-' + re.sub(r'[^A-Za-z0-9.-]', '-', name)
        spdxid = base
        number = 1
        while spdxid in self.ids:
            number += 1
            spdxid = f'{base}-{number}'
        self.ids.add(spdxid)
        return spdxid

    def relate(self, element, relationship, related, comment=None):
        """Add a relationship between two elements."""
        entry = {
            'spdxElementId': element,
            'relationshipType': relationship,
            'relatedSpdxElement': related,
        }
        if comment:
            entry['comment'] = comment
        self.relationships.append(entry)

    def add_package(self, package):
        """Add a package and return its SPDX identifier."""
        self.ids.add(package['SPDXID'])
        self.packages.append(package)
        return package['SPDXID']

    def add_file(self, path, package_id):
        """Add a file which belongs to the given package."""
        name = os.path.basename(path)
        spdxid = self.spdxid('File', name)
        self.files.append({
            'SPDXID': spdxid,
            'fileName': './' + name,
            'checksums': checksums(path),
            'fileTypes': ['ARCHIVE' if name.endswith('.jar') else 'BINARY'],
            'licenseConcluded': 'NOASSERTION',
            'copyrightText': 'NOASSERTION',
        })
        self.relate(package_id, FILE_RELATIONSHIP, spdxid,
                    FILE_RELATIONSHIP_COMMENT)
        return spdxid

    def license(self, text, package):
        """Convert the licenses of a pacman package to an SPDX expression."""
        # MSYS2 marks SPDX license expressions with the prefix "spdx:".
        # Return None if a license is given in another form.
        expressions = []
        for entry in re.split(r'\s{2,}', text.strip()):
            if not entry.startswith('spdx:'):
                return None
            expression = entry[len('spdx:'):].strip()
            if not re.fullmatch(r'[A-Za-z0-9.+() -]+', expression):
                return None
            for ref in re.findall(r'LicenseRef-[A-Za-z0-9.-]+', expression):
                self.license_refs.setdefault(ref, package)
            expressions.append(expression)
        if not expressions:
            return None
        if len(expressions) == 1:
            return expressions[0]
        return ' AND '.join(f'({expression})' for expression in expressions)


def msys2_package(sbom, info, repo, comment):
    """Add a package from MSYS2 and return its SPDX identifier."""
    name = info['Name']
    version = info['Version']
    arch = info.get('Architecture', 'any')
    licenses = info.get('Licenses', 'None')
    declared = sbom.license(licenses, name)
    # pacman replaces the colon of an epoch in the name of the package file.
    filename = f'{name}-{version}-{arch}.pkg.tar.zst'.replace(':', '~')
    purl = 'pkg:alpm/msys2/{}@{}?arch={}'.format(
        urllib.parse.quote(name, safe=''),
        urllib.parse.quote(version, safe=''), arch)
    package = {
        'SPDXID': sbom.spdxid('Package', name),
        'name': name,
        'versionInfo': version,
        'summary': ' '.join(info.get('Description', '').split()),
        'comment': comment,
        'primaryPackagePurpose': 'LIBRARY',
        'supplier': 'Organization: MSYS2',
        'downloadLocation': f'{MSYS2_MIRROR}/{repo}/' +
                            urllib.parse.quote(filename),
        'filesAnalyzed': False,
        'licenseDeclared': declared or 'NOASSERTION',
        'licenseConcluded': 'NOASSERTION',
        'copyrightText': 'NOASSERTION',
        'externalRefs': [{
            'referenceCategory': 'PACKAGE-MANAGER',
            'referenceType': 'purl',
            'referenceLocator': purl,
        }],
    }
    if not declared and licenses != 'None':
        package['licenseComments'] = f'License given by MSYS2: {licenses}'
    url = info.get('URL', 'None')
    if url.startswith('http'):
        package['homepage'] = url
    return sbom.add_package(package)


def libtiff_package(sbom, args):
    """Add the libtiff which was built for the installer."""
    version = args.tiff_version
    package = {
        'SPDXID': sbom.spdxid('Package', 'libtiff'),
        'name': 'libtiff',
        'versionInfo': version,
        'summary': 'TIFF library',
        'comment': 'Built for the installer from the source package of '
                   'MSYS2, without support for JBIG compression. The '
                   'binary package of MSYS2 is not used because it needs '
                   'the JBIG-KIT library, which is licensed under the GNU '
                   'General Public License.',
        'primaryPackagePurpose': 'LIBRARY',
        'homepage': 'https://libtiff.gitlab.io/libtiff/',
        'downloadLocation': args.tiff_url or 'NOASSERTION',
        'filesAnalyzed': False,
        'licenseDeclared': 'libtiff',
        'licenseConcluded': 'NOASSERTION',
        'copyrightText': 'NOASSERTION',
        'externalRefs': [
            {
                'referenceCategory': 'PACKAGE-MANAGER',
                'referenceType': 'purl',
                'referenceLocator': 'pkg:generic/libtiff@' +
                                    urllib.parse.quote(version, safe=''),
            },
            {
                'referenceCategory': 'SECURITY',
                'referenceType': 'cpe23Type',
                'referenceLocator': f'cpe:2.3:a:libtiff:libtiff:{version}:'
                                    '*:*:*:*:*:*:*',
            },
        ],
    }
    if args.tiff_sha256:
        package['checksums'] = [{'algorithm': 'SHA256',
                                 'checksumValue': args.tiff_sha256}]
    return sbom.add_package(package)


def parse_args():
    """Return the arguments from the command line."""
    parser = argparse.ArgumentParser(
        description='Create an SBOM for the Tesseract installer for Windows')
    parser.add_argument('--source-sbom', required=True,
                        help='SBOM for the source code (sbom.spdx.json)')
    parser.add_argument('--name', required=True,
                        help='name of the installer without extension')
    parser.add_argument('--version', required=True,
                        help='version of the installer')
    parser.add_argument('--commit', default='',
                        help='Git commit of the source code')
    parser.add_argument('--prefix', default='/clang64',
                        help='installation directory of the MSYS2 packages')
    parser.add_argument('--dlldir', required=True,
                        help='directory with the DLL files from MSYS2')
    parser.add_argument('--bindir', required=True,
                        help='directory with the Tesseract binaries')
    parser.add_argument('--file', action='append', default=[],
                        help='other Tesseract binary which is installed')
    parser.add_argument('--jardir',
                        help='directory with the jar files for ScrollView')
    parser.add_argument('--compiler',
                        help='compiler which was used for the binaries')
    parser.add_argument('--plugin', action='append', default=[],
                        help='NSIS plugin which is used by the installer')
    parser.add_argument('--tiff-version',
                        help='version of the libtiff which was built for '
                             'the installer')
    parser.add_argument('--tiff-url',
                        help='URL of the source package for that libtiff')
    parser.add_argument('--tiff-sha256',
                        help='SHA-256 checksum of that source package')
    parser.add_argument('--output', required=True, help='SBOM to be written')
    return parser.parse_args()


def installer_package(sbom, args):
    """Add the installer and return its SPDX identifier."""
    installer = sbom.add_package({
        'SPDXID': 'SPDXRef-Package-installer',
        'name': args.name,
        'versionInfo': args.version,
        'summary': 'Tesseract OCR installer for Windows',
        'packageFileName': args.name + '.exe',
        'primaryPackagePurpose': 'INSTALL',
        'supplier': 'Organization: Tesseract OCR project',
        'homepage': 'https://github.com/tesseract-ocr/tesseract',
        'downloadLocation': 'NOASSERTION',
        'filesAnalyzed': False,
        'licenseDeclared': 'NOASSERTION',
        'licenseConcluded': 'NOASSERTION',
        'licenseComments': 'The installer includes software with different '
                           'licenses. See the licenses of the packages.',
        'copyrightText': 'NOASSERTION',
    })
    sbom.relate('SPDXRef-DOCUMENT', 'DESCRIBES', installer)
    return installer


def tesseract_package(sbom, args, source_packages, installer):
    """Add Tesseract, built from the source code, with its binaries."""
    tesseract = dict(source_packages['SPDXRef-Package-tesseract'])
    source_version = tesseract['versionInfo']
    tesseract['versionInfo'] = args.version
    if args.commit:
        tesseract['downloadLocation'] = \
            f'git+https://github.com/tesseract-ocr/tesseract.git@{args.commit}'
        tesseract['sourceInfo'] = \
            f'Built from Git commit {args.commit} (source version ' \
            f'{source_version}).'
        for ref in tesseract.get('externalRefs', []):
            if ref['referenceType'] == 'purl':
                ref['referenceLocator'] = \
                    f'pkg:github/tesseract-ocr/tesseract@{args.commit}'
    tesseract = sbom.add_package(tesseract)
    sbom.relate(installer, 'CONTAINS', tesseract)
    for name in sorted(os.listdir(args.bindir)):
        if name.lower().endswith(('.dll', '.exe')):
            sbom.add_file(os.path.join(args.bindir, name), tesseract)
    for path in args.file:
        sbom.add_file(path, tesseract)
    return tesseract


def find_dll_files(args):
    """Find the DLL files which are not built from the Tesseract code."""
    # Return a dictionary with the DLL files for each MSYS2 package and a
    # list with the DLL files of the libtiff which was built for the
    # installer.
    owners = {}
    built = []
    prefix = os.path.join(os.path.realpath(args.prefix), '')
    for name in sorted(os.listdir(args.dlldir)):
        if not name.lower().endswith('.dll'):
            continue
        path = os.path.join(args.dlldir, name)
        if os.path.realpath(path).startswith(prefix):
            installed = os.path.join(args.prefix, 'bin', name)
            owners.setdefault(pacman_owner(installed), []).append(path)
        elif name.startswith('libtiff') and args.tiff_version:
            built.append(path)
        else:
            sys.exit(f'{path}: DLL file from unknown source')
    return owners, built


def library_packages(sbom, args, installer, tesseract):
    """Add the packages with DLL files and with statically linked code."""
    owners, built = find_dll_files(args)
    if built:
        package = libtiff_package(sbom, args)
        sbom.relate(installer, 'CONTAINS', package)
        sbom.relate(package, 'RUNTIME_DEPENDENCY_OF', tesseract)
        for path in built:
            sbom.add_file(path, package)
    # Packages from MSYS2 with files which are linked statically.
    static_owners = set()
    for name in STATIC_FILES:
        path = os.path.join(args.prefix, name)
        if os.path.exists(path):
            static_owners.add(pacman_owner(path))
    repo = os.path.basename(os.path.normpath(args.prefix))
    infos = pacman_info(sorted(set(owners) | static_owners))
    for name in sorted(owners):
        package = msys2_package(
            sbom, infos[name], repo,
            'Package from MSYS2. The installer includes the DLL files of '
            'this package.')
        sbom.relate(installer, 'CONTAINS', package)
        sbom.relate(package, 'RUNTIME_DEPENDENCY_OF', tesseract)
        for path in owners[name]:
            sbom.add_file(path, package)
    for name in sorted(static_owners - set(owners)):
        package = msys2_package(
            sbom, infos[name], repo,
            'Package from MSYS2. Code from this package is linked '
            'statically.')
        sbom.relate(tesseract, 'STATIC_LINK', package)


def java_packages(sbom, args, source_packages, installer, tesseract):
    """Add the Java libraries for ScrollView."""
    for spdxid, package in source_packages.items():
        purls = [ref['referenceLocator']
                 for ref in package.get('externalRefs', [])
                 if ref['referenceLocator'].startswith('pkg:maven/')]
        if not purls:
            continue
        jar = os.path.join(
            args.jardir, f"{package['name']}-{package['versionInfo']}.jar")
        if not os.path.exists(jar):
            continue
        package = dict(package)
        package['comment'] = 'Java library for the debugging viewer ' \
                             'ScrollView.'
        sbom.add_package(package)
        sbom.relate(installer, 'CONTAINS', spdxid)
        sbom.relate(spdxid, 'RUNTIME_DEPENDENCY_OF', tesseract)
        sbom.add_file(jar, spdxid)
    scrollview = os.path.join(args.jardir, 'ScrollView.jar')
    if os.path.exists(scrollview):
        sbom.add_file(scrollview, tesseract)


def tool_packages(sbom, args, installer, tesseract):
    """Add the tools which are used to build the installer."""
    if args.compiler:
        version = run(args.compiler, '--version').splitlines()[0].strip()
        compiler = sbom.add_package({
            'SPDXID': 'SPDXRef-Package-llvm-mingw',
            'name': 'llvm-mingw',
            'versionInfo': version,
            'summary': 'LLVM/Clang/LLD based mingw-w64 toolchain',
            'comment': 'Cross compiler for the Tesseract binaries. Its '
                       'runtime library (compiler-rt) can be linked '
                       'statically.',
            'primaryPackagePurpose': 'APPLICATION',
            'homepage': 'https://github.com/mstorsjo/llvm-mingw',
            'downloadLocation': 'NOASSERTION',
            'filesAnalyzed': False,
            'licenseDeclared': 'NOASSERTION',
            'licenseConcluded': 'NOASSERTION',
            'copyrightText': 'NOASSERTION',
        })
        sbom.relate(compiler, 'BUILD_TOOL_OF', tesseract)
    version = run('makensis', '-VERSION').strip().lstrip('v')
    nsis = sbom.add_package({
        'SPDXID': 'SPDXRef-Package-nsis',
        'name': 'nsis',
        'versionInfo': version,
        'summary': 'Nullsoft Scriptable Install System',
        'comment': 'The installer and the uninstaller include code from '
                   'NSIS.',
        'primaryPackagePurpose': 'APPLICATION',
        'homepage': 'https://nsis.sourceforge.io/',
        'downloadLocation': 'NOASSERTION',
        'filesAnalyzed': False,
        'licenseDeclared': 'NOASSERTION',
        'licenseConcluded': 'NOASSERTION',
        'copyrightText': 'NOASSERTION',
    })
    sbom.relate(nsis, 'BUILD_TOOL_OF', installer)
    for path in args.plugin:
        name = os.path.splitext(os.path.basename(path))[0]
        plugin = sbom.add_package({
            'SPDXID': sbom.spdxid('Package', 'nsis-plugin-' + name),
            'name': 'nsis-plugin-' + name,
            'summary': f'NSIS plugin {name}',
            'comment': 'The installer includes this plugin and uses it '
                       'while it is running. It is not installed.',
            'primaryPackagePurpose': 'LIBRARY',
            'homepage': f'https://nsis.sourceforge.io/{name}_plug-in',
            'downloadLocation': 'NOASSERTION',
            'filesAnalyzed': False,
            'licenseDeclared': 'NOASSERTION',
            'licenseConcluded': 'NOASSERTION',
            'copyrightText': 'NOASSERTION',
        })
        sbom.relate(installer, 'CONTAINS', plugin)
        sbom.add_file(path, plugin)


def extracted_licenses(sbom, source):
    """Return the licenses which are not in the SPDX license list."""
    used = json.dumps(sbom.packages)
    extracted = [entry for entry in source.get('hasExtractedLicensingInfos', [])
                 if entry['licenseId'] in used]
    known = {entry['licenseId'] for entry in extracted}
    for ref, package in sorted(sbom.license_refs.items()):
        if ref not in known:
            extracted.append({
                'licenseId': ref,
                'name': ref,
                'extractedText': 'The text of this license is part of the '
                                 f'MSYS2 package {package}.',
            })
    return extracted


def spdx_document(sbom, name, installer, extracted):
    """Return the SPDX document."""
    # The same input gives the same document, see
    # https://reproducible-builds.org/docs/source-date-epoch/.
    epoch = os.environ.get('SOURCE_DATE_EPOCH')
    if epoch:
        created = datetime.datetime.fromtimestamp(int(epoch),
                                                  datetime.timezone.utc)
    else:
        created = datetime.datetime.now(datetime.timezone.utc)
    content = json.dumps([sbom.packages, sbom.files], sort_keys=True)
    docid = uuid.uuid5(uuid.NAMESPACE_URL, f'{NAMESPACE}/{name}/{content}')

    document = {
        'spdxVersion': 'SPDX-2.3',
        'dataLicense': 'CC0-1.0',
        'SPDXID': 'SPDXRef-DOCUMENT',
        'name': name,
        'documentNamespace': f'{NAMESPACE}/{name}-{docid}',
        'comment': 'Software bill of materials for the Tesseract OCR '
                   'installer for Windows. It lists Tesseract and the '
                   'software from other projects which is included in the '
                   'installer. This file was generated by nsis/make_sbom.py '
                   'when the installer was built.',
        'creationInfo': {
            'created': created.strftime('%Y-%m-%dT%H:%M:%SZ'),
            'creators': [
                'Organization: Tesseract OCR project',
                'Tool: make_sbom.py',
            ],
        },
        'documentDescribes': [installer],
    }
    if extracted:
        document['hasExtractedLicensingInfos'] = extracted
    document['packages'] = sbom.packages
    document['files'] = sbom.files
    document['relationships'] = sbom.relationships
    return document


def main():
    """Create the SBOM for the installer."""
    args = parse_args()

    with open(args.source_sbom, encoding='utf-8') as file:
        source = json.load(file)
    source_packages = {p['SPDXID']: p for p in source['packages']}

    sbom = Sbom()
    installer = installer_package(sbom, args)
    tesseract = tesseract_package(sbom, args, source_packages, installer)
    library_packages(sbom, args, installer, tesseract)
    if args.jardir:
        java_packages(sbom, args, source_packages, installer, tesseract)
    tool_packages(sbom, args, installer, tesseract)
    document = spdx_document(sbom, args.name, installer,
                             extracted_licenses(sbom, source))

    with open(args.output, 'w', encoding='utf-8') as file:
        json.dump(document, file, indent=2)
        file.write('\n')
    print(f'{args.output}: {len(sbom.packages)} packages, '
          f'{len(sbom.files)} files', file=sys.stderr)


if __name__ == '__main__':
    main()
