AUTOMAKE_OPTIONS = subdir-objects

all:

if MINGW

gitrev="$(shell git --git-dir=${abs_top_srcdir}/.git --work-tree=${abs_top_srcdir} describe --always --tags | sed s/^v//)"

.PHONY: winsetup winsetup-capture

Plugins/x86-unicode/INetC.dll:
	curl -fsSLO --retry 5 https://nsis.sourceforge.io/mediawiki/images/c/c9/Inetc.zip
	unzip Inetc.zip $@

winpath_rc.o: $(top_srcdir)/src/tesseract.rc
	$(WINDRES) -DTESS_RC_PRODUCT_VERSION=$(PACKAGE_VERSION:v%=%) -I$(top_builddir)/include -i $(top_srcdir)/src/tesseract.rc -o $@

winpath.exe: winpath.cpp winpath_rc.o
	$(CXX) -Os -o $@ $< winpath_rc.o
	$(STRIP) --strip-unneeded $@

# Code-signing flags (see the "Code signing" block in tesseract.nsi). The
# defines are only passed when the corresponding variable is set, so that an
# empty value never ends up as an empty -Ddefine on the makensis command line
# (whether an empty -Ddefine makes !ifdef true is NSIS-version dependent).
#
# SIGNCODE, when given, is a local command that signs a PE file (classic local
# signing: !finalize signs the installer, !uninstfinalize signs the uninstaller).
#
# SIGN_DIR, when given, selects the cloud-signing (SignPath) uninstaller flow:
# on the winsetup-capture pass the !uninstfinalize hook copies the raw
# uninstaller into SIGN_DIR, and on the winsetup (embed) pass it overwrites the
# freshly generated uninstaller with the signed one from SIGN_DIR. When
# SIGN_DIR is not given (the manual build), the uninstaller is embedded unsigned.
signcodeflags = $(if $(SIGNCODE),-DSIGNCODE=$(SIGNCODE),)
uninstflags = $(if $(SIGN_DIR),-DSIGN_DIR=$(SIGN_DIR),)

# SBOM, when given, is the software bill of materials for the installer
# (see nsis/make_sbom.py). It is installed with the documentation.
sbomflags = $(if $(SBOM),-DSBOM=$(SBOM),)

# Build the installer. This is the manual build, the local signing build
# (SIGNCODE set), or the embed pass of the cloud-signing build (SIGN_DIR set).
winsetup: Plugins/x86-unicode/INetC.dll winpath.exe
	case "$(host_cpu)" in \
	aarch64) arch="-DW64 -DARM64";; \
	x86_64) arch="-DW64";; \
	*) arch="";; \
	esac; \
	makensis -DCROSSBUILD -DSHARED $(signcodeflags) $(uninstflags) $(sbomflags) -DSRCDIR=$(top_srcdir) -DPREFIX=$(prefix) -DVERSION=${gitrev} $$arch -NOCD $(top_srcdir)/nsis/tesseract.nsi

# First pass of the two-pass uninstaller-signing build (SIGN_DIR is required):
# build the installer fast (NOSOLID -> zlib) so that the !uninstfinalize hook
# copies the raw uninstaller into SIGN_DIR. The installer built here is
# discarded; the uninstaller is the only output that matters.
winsetup-capture: Plugins/x86-unicode/INetC.dll winpath.exe
	case "$(host_cpu)" in \
	aarch64) arch="-DW64 -DARM64";; \
	x86_64) arch="-DW64";; \
	*) arch="";; \
	esac; \
	makensis -DCROSSBUILD -DSHARED -DNOSOLID -DCAPTURE $(uninstflags) $(sbomflags) -DSRCDIR=$(top_srcdir) -DPREFIX=$(prefix) -DVERSION=${gitrev} $$arch -NOCD $(top_srcdir)/nsis/tesseract.nsi

endif
