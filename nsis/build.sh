#!/bin/bash

# GitHub actions - Create Tesseract installer for Windows

# Author: Stefan Weil (2010-2026)

# Usage: nsis/build.sh MODE [HOST [PREFIX [TAG]]]
#
#   MODE     binaries          build and install the Windows binaries (no installer)
#           installer         build the NSIS installer from the installed binaries
#                             (manual build, unsigned uninstaller)
#           installer-capture first pass of the signing build: build the NSIS
#                             installer once (fast, NOSOLID) so that the raw,
#                             unsigned uninstaller (which makensis generates and
#                             embeds during the build) is copied out into the
#                             signing directory
#           installer-embed   second pass of the signing build: build the NSIS
#                             installer again, embedding the signed binaries and
#                             replacing the uninstaller with the signed one
#             all             build the binaries and the installer (default)
#
# The "installer-capture" and "installer-embed" modes are only used by the
# GitHub workflow when code signing is enabled; together they implement the
# two-pass makensis build that signs the uninstaller (see the "Signing" section
# below).
#
# The cross compiler for HOST and the libraries for Windows in PREFIX
# must be installed before this script is run. The GitHub workflow uses
# the action https://github.com/stweil/setup-msys2-cross for that. Without
# GitHub Actions, the script setup.sh from that repository does the same.
# For the MSYS2 environment CLANG64 it is run like this:
#
#     setup.sh CLANG64 \
#       curl-winssl giflib icu leptonica libarchive libidn2 openjpeg2 \
#       openssl pango libpng libtiff libwebp
#
# It also shows the directories which must be added to PATH.
#
# Supported combinations of HOST and PREFIX:
#
#     x86_64-w64-mingw32   /clang64      (default)
#     x86_64-w64-mingw32   /ucrt64
#     aarch64-w64-mingw32  /clangarm64   (Windows on ARM)
#
# Signing
#
# When code signing is enabled, the GitHub workflow runs four steps so that
# every PE file that is built from the source code in this repository -
# including the uninstaller - is signed:
#
#   1. "binaries" builds the Tesseract programs, the library and winpath.exe,
#      installs them (stripped) into the installation directory, and collects
#      them in a signing directory. It does not build the installer.
#   2. "installer-capture" runs makensis once (with unsigned binaries) and,
#      through the !uninstfinalize hook, copies the raw uninstaller that
#      makensis generated into the signing directory. The installer produced
#      here is discarded. The uninstaller cannot be signed as a separate
#      artifact after the fact, because stock makensis has no option to embed
#      a pre-built uninstaller: it is generated and embedded into the installer
#      in a single step, and the !uninstfinalize hook runs a local command on
#      the build machine during that step.
#   3. The workflow signs everything in the signing directory (the binaries
#      and the uninstaller) with SignPath and copies the signed files back:
#      the Tesseract programs and library into the installation directory,
#      winpath.exe into the nsis directory, and the uninstaller stays in the
#      signing directory.
#   4. "installer-embed" runs makensis again. This time the binaries in the
#      installation directory are the signed ones, and the !uninstfinalize
#      hook overwrites the freshly generated uninstaller with the signed one
#      (from SIGN_DIR) before it is embedded. The uninstaller is identical in
#      both passes (it does not embed the Tesseract binaries), so the signature
#      from step 3 is valid in the final installer.
#
# The "all" mode (and "installer", for manual builds without signing) runs a
# single makensis pass that does not recompile the binaries, so that any signed
# binaries that were copied back in the meantime are not overwritten. The
# installer itself is signed in a second signing request after the embed pass.
# The DLL files of the other open source projects, and the ScrollView jars, are
# not signed.

set -e
set -x

LANG=C.UTF-8

# What to build: binaries, installer, or both.
MODE=${1:-all}
# Host triplet of the cross compiler.
HOST=${2:-x86_64-w64-mingw32}
# Installation directory of the MSYS2 packages (used as sysroot).
MINGW=${3:-/clang64}
# Version tag. When not given, a date-based tag is created.
TAG=${4:-}

ROOTDIR=$PWD
BUILDDIR=bin/ndebug/$HOST

if [ "$(id -u)" -eq 0 ]; then
  SUDO=
else
  SUDO=sudo
fi

# The installation directory. The Tesseract programs and library, the
# ScrollView jars, the tessdata files and the HTML documentation are
# installed here. The NSIS installer embeds the files from this directory.
MINGW_INSTALL=$PWD/$BUILDDIR$MINGW
# The directory with the Tesseract binaries that are staged for signing.
SIGN_DIR=$PWD/$BUILDDIR/sign

# Publish the directories to the workflow (absolute paths).
if [ -n "$GITHUB_OUTPUT" ]; then
  echo "install_dir=${MINGW_INSTALL}" >> "$GITHUB_OUTPUT"
  echo "bin_dir=${MINGW_INSTALL}/bin" >> "$GITHUB_OUTPUT"
  echo "sign_dir=${SIGN_DIR}" >> "$GITHUB_OUTPUT"
  echo "nsis_dir=${PWD}/$BUILDDIR/nsis" >> "$GITHUB_OUTPUT"
fi

# Resolve the version tag that was created in the "binaries" mode (or, when
# the tag is passed as an argument, use that one). Both the "binaries" and the
# "installer" mode resolve the tag this way, so that both the embedded binary
# version and the installer use the same version string.
resolve_tag() {
  if [ -z "$TAG" ]; then
    TAG=$(git describe --always --tags | sed s/^v//)
  fi
  if [ -n "$GITHUB_OUTPUT" ]; then
    echo "tag=$TAG" >> "$GITHUB_OUTPUT"
    echo "version=$(cat "$ROOTDIR/VERSION")" >> "$GITHUB_OUTPUT"
  fi
}

# Create the version tag and run autogen. autogen generates the build system
# and include/tesseract/version.h, which both embed the version tag.
create_tag_and_autogen() {
  if [ -z "$TAG" ]; then
    TAG=$(cat VERSION).$(date +%Y%m%d)
  fi
  # Create the tag if it does not exist yet. An existing tag is only used
  # when it is an annotated tag of HEAD: configure and nsis/Makefile.am get
  # the version from git describe, which would not be $TAG for a tag of an
  # earlier commit.
  if git rev-parse --quiet --verify "refs/tags/v$TAG" >/dev/null; then
    if [ "$(git cat-file -t "refs/tags/v$TAG")" != tag ] ||
       [ "$(git rev-parse "refs/tags/v$TAG^{commit}")" != "$(git rev-parse HEAD)" ]; then
      echo "The tag v$TAG exists and is not an annotated tag of HEAD." >&2
      echo "Remove it (git tag -d v$TAG) or pass another tag as argument." >&2
      exit 1
    fi
  else
    # configure gets the version from git describe, which only uses
    # annotated tags. Such a tag needs a tagger. Set it for this command
    # only, so that the git configuration is not changed and no personal
    # data is needed.
    GIT_COMMITTER_NAME="github-actions[bot]" \
    GIT_COMMITTER_EMAIL="41898282+github-actions[bot]@users.noreply.github.com" \
    git tag -a "v$TAG" -m "Tesseract $TAG"
  fi
  resolve_tag
  # Run autogen (generates the build system and include/tesseract/version.h).
  ./autogen.sh
}

# Compile the Tesseract programs, the library and the training tools. This is
# only needed for the "binaries" mode (and "all"); the "installer" mode reuses
# the binaries that were already built, so that the signed binaries that were
# copied back in the meantime are not rebuilt. Leaves the working directory in
# $BUILDDIR.
build_binaries() {
  # Install packages.
  $SUDO apt-get update --quiet
  $SUDO apt-get install --assume-yes --no-install-recommends --quiet \
    asciidoctor ruby-asciidoctor-pdf curl \
    automake libtool make pkg-config default-jdk-headless \
    nsis python3-venv unzip zip

  create_tag_and_autogen

  # Build the Tesseract programs, the library and the training tools.
  mkdir -p "$BUILDDIR" && cd "$BUILDDIR"

  # Run configure.
  # The compiler uses $MINGW as sysroot, and $HOST-pkg-config only finds
  # the packages which are installed there, so no search paths are needed.
  # Disable OpenMP (see https://github.com/tesseract-ocr/tesseract/issues/1662).
  ../../../configure --disable-openmp --host="$HOST" --prefix="/usr/$HOST" \
    CXX="$HOST-clang++" \
    CXXFLAGS="-fno-math-errno -Wall -Wextra -Wpedantic -g -O2"

  make all -j$(nproc)
  make training -j$(nproc)

  # winpath.exe is a program built from this repository (in the nsis build
  # directory). It is signed together with the other Tesseract programs. The
  # INetC plugin used by the installer is downloaded by "make winsetup".
  make -C nsis winpath.exe
}

# Install the Tesseract programs, library, jars, tessdata and HTML into the
# installation directory, and stage the Tesseract programs and library for
# signing. The installed files are stripped, because they are signed after
# they have been installed (stripping after signing would invalidate the
# signature).
install_and_stage() {
  make install-jars install training-install html prefix="$MINGW_INSTALL" \
    INSTALL_STRIP_FLAG="-s --strip-program=$HOST-strip"
  # Collect the Tesseract programs and library that are staged for signing
  # (only the files that are built from the source code in this
  # repository). The DLL files of the other open source projects and the
  # ScrollView jars are not staged and are not signed.
  rm -rf "$SIGN_DIR"
  mkdir -p "$SIGN_DIR"
  cp "${MINGW_INSTALL}"/bin/*.exe "${MINGW_INSTALL}"/bin/*.dll "$SIGN_DIR"/
  cp nsis/winpath.exe "$SIGN_DIR"/
}

# Build libtiff without support for JBIG compression.
#
# The libtiff of MSYS2 needs the JBIG-KIT library (libjbig-0.dll), which is
# licensed under the GNU General Public License. An installer with that
# library would have to meet the conditions of that license as a whole.
# Therefore the installer gets a libtiff which was built from the same
# source code and with the same options as the one of MSYS2, but without
# JBIG. Such a libtiff cannot read TIFF images with JBIG compression.
# Leptonica and Tesseract are still built with the headers and the import
# library of MSYS2, which are the same for both builds.
#
# The source code is taken from the source package of MSYS2 for the
# installed binary package, so it is always the same release. MSYS2 signs
# its source packages with the keys which pacman already uses for the
# binary packages.
build_libtiff() {
  local package pkgver srcpkg
  package=$(pacman --query --owns --quiet "$MINGW/bin/libtiff-6.dll")
  # Version of the package, for example 4.7.2-2.
  pkgver=$(pacman --query "$package" | sed 's/^.* //')
  # Version of libtiff without epoch and package release.
  TIFF_VERSION=$(echo "$pkgver" | sed 's/^[0-9]*://; s/-[^-]*$//')
  # The colon of an epoch is replaced in file names.
  srcpkg=mingw-w64-libtiff-${pkgver//:/\~}.src.tar.zst
  TIFF_URL=https://mirror.msys2.org/mingw/sources/$srcpkg
  TIFF_BINDIR=$PWD/libtiff/install/bin
  if [ ! -f "$TIFF_BINDIR/libtiff-6.dll" ]; then
    rm -rf libtiff
    mkdir -p libtiff/build
    curl --fail --location --retry 5 --silent --show-error \
      --output "libtiff/$srcpkg" "$TIFF_URL" \
      --output "libtiff/$srcpkg.sig" "$TIFF_URL.sig"
    $SUDO pacman-key --verify "libtiff/$srcpkg.sig" "libtiff/$srcpkg"
    tar --extract --zstd --file "libtiff/$srcpkg" --directory libtiff \
      --no-same-owner
    tar --extract --gzip --directory libtiff --no-same-owner \
      --file "libtiff/mingw-w64-libtiff/tiff-$TIFF_VERSION.tar.gz"
    build_libtiff_dll
  fi
  TIFF_SHA256=$(sha256sum "libtiff/$srcpkg" | cut -d' ' -f1)
}

build_libtiff_dll() {
  (
    cd libtiff/build
    "../tiff-$TIFF_VERSION/configure" --host="$HOST" \
      --prefix="$(dirname "$TIFF_BINDIR")" \
      CC="$HOST-clang" CXX="$HOST-clang++" \
      CFLAGS="-g -O2 -fno-strict-aliasing" \
      --disable-static --enable-shared --disable-cxx \
      --disable-jbig --enable-lerc --enable-libdeflate --enable-webp \
      --disable-docs --disable-tools --disable-tests --disable-contrib
    make -j"$(nproc)"
    make install-strip
  )
  test -f "$TIFF_BINDIR/libtiff-6.dll"
}

# Create the symbolic links for the DLL files that are needed by the
# installer. The DLL for libtiff is the one from build_libtiff. This includes the DLL files of the compiler (C++ standard
# library, unwinder, threads). They are part of the MSYS2 environment which
# was used as sysroot. They are not signed.
make_dll_links() {
  test -d venv || python3 -m venv venv
  source venv/bin/activate
  pip install pefile
  build_libtiff
  rm -rf dll
  mkdir -p dll
  ln -svf $("$ROOTDIR/nsis/find_deps.py" --dlldir "$TIFF_BINDIR" --dlldir "$MINGW/bin" "$MINGW_INSTALL"/bin/*.exe "$MINGW_INSTALL"/bin/*.dll) dll/
  # The library which is the reason for build_libtiff must not be included.
  if [ -e dll/libjbig-0.dll ]; then
    echo "The installer would include libjbig-0.dll." >&2
    exit 1
  fi
}

# Create the software bill of materials (SBOM) for the installer. It lists
# Tesseract and the packages of the DLL files from make_dll_links with the
# versions which were installed by pacman. The installer includes the SBOM,
# therefore it must be created before makensis is run. It is created again
# in each pass, so the checksums of the Tesseract binaries are those of the
# signed binaries in the last pass.
make_sbom() {
  local version setup
  # The Makefile for the installer uses the same version.
  version=$(git -C "$ROOTDIR" describe --always --tags | sed s/^v//)
  case "$HOST" in
    aarch64-*) setup=tesseract-ocr-arm64-setup ;;
    x86_64-*) setup=tesseract-ocr-w64-setup ;;
    *) setup=tesseract-ocr-w32-setup ;;
  esac
  # Remove any SBOM of an earlier version.
  rm -f nsis/*.spdx.json
  SBOM=nsis/$setup-$version.spdx.json
  # The installer uses the INetC plugin and installs winpath.exe, which is
  # not in the installation directory.
  make -C nsis Plugins/x86-unicode/INetC.dll winpath.exe
  "$ROOTDIR/nsis/make_sbom.py" \
    --source-sbom "$ROOTDIR/sbom.spdx.json" \
    --name "$setup-$version" --version "$version" \
    --commit "$(git -C "$ROOTDIR" rev-parse HEAD)" \
    --prefix "$MINGW" --dlldir dll --bindir "$MINGW_INSTALL/bin" \
    --file nsis/winpath.exe \
    --jardir "$MINGW_INSTALL/share/tessdata" \
    --compiler "$HOST-clang" \
    --plugin nsis/Plugins/x86-unicode/INetC.dll \
    --tiff-version "$TIFF_VERSION" --tiff-url "$TIFF_URL" \
    --tiff-sha256 "$TIFF_SHA256" \
    --output "$SBOM"
  # Check the SBOM. A license from MSYS2 which is not a valid SPDX license
  # expression makes the SBOM invalid, but must not stop the build.
  # make_dll_links activated the Python environment.
  pip install spdx-tools
  if ! pyspdxtools --infile "$SBOM"; then
    echo "::warning::The SBOM $SBOM is not a valid SPDX document"
  fi
}

# Build the NSIS installer from the installed binaries: a single makensis pass
# that does not recompile the binaries, so that signed binaries that were
# copied back in the meantime are preserved. No SIGN_DIR is passed, so the
# uninstaller is embedded unsigned (the manual build).
build_installer() {
  make_dll_links
  make_sbom
  make -C nsis winsetup prefix="$MINGW_INSTALL" SBOM="$PWD/$SBOM"
}

# Create a portable ZIP archive with the files of the installer, for programs
# and users which cannot run the installer. It is created after the installer,
# so that it gets the same (signed or unsigned) binaries. Like the installer,
# it includes no language data.
build_portable() {
  case "$HOST" in
    aarch64-*) PORTABLE=tesseract-ocr-arm64-portable-$TAG;;
    x86_64-*) PORTABLE=tesseract-ocr-w64-portable-$TAG;;
    *) PORTABLE=tesseract-ocr-w32-portable-$TAG;;
  esac
  PORTABLE_DIR=nsis/$PORTABLE
  rm -rf "$PORTABLE_DIR" "$PORTABLE_DIR.zip"
  mkdir -p "$PORTABLE_DIR/doc" "$PORTABLE_DIR/tessdata/configs" \
    "$PORTABLE_DIR/tessdata/tessconfigs"
  cp "$MINGW_INSTALL"/bin/*.exe "$MINGW_INSTALL"/bin/libtesseract-*.dll "$PORTABLE_DIR/"
  cp -L dll/*.dll "$PORTABLE_DIR/"
  cp doc/*.html "$PORTABLE_DIR/"
  cp "$MINGW_INSTALL"/share/tessdata/pdf.ttf "$MINGW_INSTALL"/share/tessdata/*.jar "$PORTABLE_DIR/tessdata/"
  cp "$MINGW_INSTALL"/share/tessdata/configs/* "$PORTABLE_DIR/tessdata/configs/"
  cp "$MINGW_INSTALL"/share/tessdata/tessconfigs/* "$PORTABLE_DIR/tessdata/tessconfigs/"
  cp "$ROOTDIR/AUTHORS" "$ROOTDIR/LICENSE" "$ROOTDIR/README.md" "$PORTABLE_DIR/doc/"
  # The installer puts the SBOM into the same place.
  if [ -n "${SBOM:-}" ] && [ -f "$SBOM" ]; then
    cp "$SBOM" "$PORTABLE_DIR/doc/sbom.spdx.json"
  fi
  (cd nsis && zip -9 -r "$PORTABLE.zip" "$PORTABLE")
}

# First pass of the two-pass uninstaller-signing build: build the installer
# fast (NOSOLID) so that the !uninstfinalize hook copies the raw uninstaller
# into SIGN_DIR, where it is signed together with the Tesseract binaries. The
# installer built here is discarded; only the captured uninstaller is kept.
build_installer_capture() {
  make_dll_links
  make_sbom
  make -C nsis winsetup-capture prefix="$MINGW_INSTALL" SIGN_DIR="$SIGN_DIR" SBOM="$PWD/$SBOM"
}

# Embed pass of the two-pass uninstaller-signing build: the binaries in the
# installation directory are the signed ones, and the !uninstfinalize hook
# overwrites the freshly generated uninstaller with the signed one (from
# SIGN_DIR) before it is embedded.
build_installer_embed() {
  make_dll_links
  make_sbom
  make -C nsis winsetup prefix="$MINGW_INSTALL" SIGN_DIR="$SIGN_DIR" SBOM="$PWD/$SBOM"
}

case "$MODE" in
  binaries)
    build_binaries # leaves the working directory in $BUILDDIR
    install_and_stage
    ;;
  installer)
    cd "$BUILDDIR"
    resolve_tag
    build_installer
    build_portable
    ;;
  installer-capture)
    cd "$BUILDDIR"
    build_installer_capture
    ;;
  installer-embed)
    cd "$BUILDDIR"
    resolve_tag
    build_installer_embed
    build_portable
    ;;
  all)
    build_binaries # leaves the working directory in $BUILDDIR
    install_and_stage
    build_installer
    build_portable
    ;;
  *)
    echo "Unknown MODE: $MODE (expected binaries, installer, installer-capture, installer-embed, or all)" >&2
    exit 1
    ;;
esac
