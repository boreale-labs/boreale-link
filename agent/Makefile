# The shared agent — the remote link's background sysmodule (see source/main.c).
# Produces out/boreale-link.nsp, which an app's release zip places at
# atmosphere/contents/4200000000504741/exefs.nsp and which the apps bundle in
# their romfs. It links PlayGuard's module (../modules/playguard: the C service
# layer and the remote link's documents and orders), this library (../source) and
# the kit's console helpers (boreale-kit's source/core).
#
# Built with boreale-kit beside this library: from inside an app it is the sibling of this library there
# (library/boreale-kit next to library/boreale-link). The library does not
# carry the kit, so a build of its own (ci.yml, a release) fetches it at agent/KIT_REF; dist.sh makes the release's files.
#
# AGENT_VERSION: the version the app shows for it (the app passes its own).
# AGENT_BUILD: the full build, what tells two builds of one version apart: a
# dev suffix, a commit (the app passes its own; "1.4.0-dev.5+a1b2c3d"). Without
# it, the commit of this library's checkout, "" when there is none (an archive).
# AGENT_SOURCE: whose numbers AGENT_VERSION follows: boreale-link for a build of
# this repository, the app's module id (playguard, playshelf, pulka) for one an app
# compiles with its own version. AGENT_CHANNEL: release, main, pr or commit. Both
# are the words of version.txt (boreale-kit), published in the system document;
# left out, they are unknown (null) and nobody compares the version.

# TOPDIR: this folder, in both passes (the second runs from build/).
TOPDIR      ?= $(CURDIR)
TARGET      := boreale-link
LINK        := ..
PG          := ../modules/playguard
KIT         := ../../boreale-kit/source
SOURCES     := source $(PG)/core $(PG)/sync $(PG)/util $(KIT)/core $(LINK)/source \
               $(LINK)/modules/lantern $(LINK)/third_party/monocypher
INCLUDES    := source $(KIT) $(KIT)/core $(PG) $(PG)/core $(PG)/sync $(LINK)/source $(LINK)/modules/lantern
APP_JSON    := $(TOPDIR)/boreale-link.json

AGENT_VERSION ?= 0.0.0
AGENT_BUILD ?= $(shell git -C $(TOPDIR)/.. rev-parse --short=9 HEAD 2>/dev/null)
AGENT_SOURCE ?=
AGENT_CHANNEL ?=
EXTRA_CFLAGS := -DAGENT_VERSION=\"$(AGENT_VERSION)\" -DAGENT_BUILD=\"$(AGENT_BUILD)\" \
                -DAGENT_SOURCE=\"$(AGENT_SOURCE)\" -DAGENT_CHANNEL=\"$(AGENT_CHANNEL)\"

include $(TOPDIR)/files.mk
# nacp.c reads compressed game titles (zlib); lantern_pin.c checks a pinned
# server's key (devkitPro's switch-mbedtls).
EXTRA_LIBS  := -lmbedtls -lmbedx509 -lmbedcrypto -lz

include $(TOPDIR)/common.mk
