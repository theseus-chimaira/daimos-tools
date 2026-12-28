PDP10_PREFIX ?= /usr/local
BINDIR = ${PDP10_PREFIX}/bin
DATADIR = ${PDP10_PREFIX}/share/daimos-tools
INCLUDEDIR = ${PDP10_PREFIX}/include
MANDIR ?= ${PDP10_PREFIX}/share/man
CC = cc
CFLAGS = -O2
PKG_CONFIG ?= pkg-config
MAGICKWAND_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags MagickWand)
MAGICKWAND_LIBS ?= $(shell $(PKG_CONFIG) --libs MagickWand)
# ImageMagick 6 and 7 have different Wand header and resize APIs.
MAGICKWAND_API = $(shell $(PKG_CONFIG) --atleast-version=7 MagickWand || printf "%s" -DIMG2DPIC_MAGICK6)
HOST_CFLAGS = ${CFLAGS} -std=c99 -Wall -Wextra -Werror

TOOLS = tendmp ovlpack d6lz d6block mkdsk mkd6fs d6fsck packfs d6bad logstore d6swap mkdt dta2dtr mktsfs tsfscheck mkstream mktap words2pt dlink darc p10run p10job pdp10-objdump p10fold p10objopt mkinitfs0 mkbootbanner sixmd-check img2dpic
ALIASES = pdp10-dec-none-darc pdp10-dec-none-objdump mkinitfs
SIMH_INIS = simh/pdp6.ini simh/pdp10-ka.ini simh/pdp10-ki.ini simh/pdp10-kl.ini simh/pdp10-ks.ini
SIMH_NAMES = pdp6.ini pdp10-ka.ini pdp10-ki.ini pdp10-kl.ini pdp10-ks.ini
STALE_TOOLS = p10super pdp10-dec-none-ar pdp10-dec-none-ranlib dxr2rim mkrim mkrim.py p10bare p10bare.py p10perf-source-cache-reversed p10perf-ks10-seq-dec p10perf-source-word-layout p10perf-dskfa-word-layout

DAIMOS_REPO ?= ../DAIMOS
DAIMOS_REPO_ABS := $(abspath ${DAIMOS_REPO})
NATIVE_BUILD_DIR ?= build-native
NATIVE_BUILD_ABS := $(abspath ${NATIVE_BUILD_DIR})
PDP10_KCC ?= ${PDP10_PREFIX}/bin/kcc
PDP10_DAS ?= ${PDP10_PREFIX}/bin/das
PDP10_DLINK ?= ${PDP10_PREFIX}/bin/dlink
SIXMD_CHECK ?= ${PDP10_PREFIX}/bin/sixmd-check
NATIVE_KCCFLAGS ?= -Pgnu99 -O -x=pdp6 -m=gas
NATIVE_CPPFLAGS = \
	-I${DAIMOS_REPO_ABS}/system/kernel/boot \
	-I${DAIMOS_REPO_ABS}/system/kernel/core \
	-I${DAIMOS_REPO_ABS}/system/kernel/drivers \
	-I${DAIMOS_REPO_ABS}/system/kernel/fs \
	-I${DAIMOS_REPO_ABS}/system/kernel/mm \
	-I${DAIMOS_REPO_ABS}/system/kernel/modules \
	-I${DAIMOS_REPO_ABS}/system/kernel/proc \
	-I${DAIMOS_REPO_ABS}/system/kernel/storage \
	-I${DAIMOS_REPO_ABS}/userland/libc \
	-I${PDP10_PREFIX}/include
# Native object tools have one implementation and one build graph in DAIMOS.
NATIVE_PROGRAMS = ${NATIVE_BUILD_ABS}/darc.dxr \
	${NATIVE_BUILD_ABS}/dlink.dxr ${NATIVE_BUILD_ABS}/objdump.dxr
NATIVE_MANUAL_DIR = ${DAIMOS_REPO_ABS}/userland/manual
NATIVE_MANUAL_NAMES = DARC DLINK OBJDUMP

all: ${TOOLS}

.PHONY: native native-manual-check

native: native-manual-check
	${MAKE} -C "${DAIMOS_REPO_ABS}/userland" COMPILER=kcc \
		USERLAND_BUILD="${NATIVE_BUILD_ABS}" PDP10_PREFIX="${PDP10_PREFIX}" \
		KCC="${PDP10_KCC}" KCCFLAGS="${NATIVE_KCCFLAGS}" \
		DAS="${PDP10_DAS}" DLINK="${PDP10_DLINK}" ${NATIVE_PROGRAMS}

native-manual-check:
	@set -e; for name in ${NATIVE_MANUAL_NAMES}; do \
	    "${SIXMD_CHECK}" "${NATIVE_MANUAL_DIR}/$$name.SIXMD" "$$name"; \
	done

ovlpack: ovlpack.c ovlpack-core.c ovlhash.c ovlpack-core.h ovlhash.h dobj.c dobj.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ ovlpack.c ovlpack-core.c ovlhash.c dobj.c

d6lz: d6lz.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ d6lz.c

d6block: d6block.c d6block-codec.c d6block-codec.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ d6block.c d6block-codec.c

mkdsk: mkdsk.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ mkdsk.c

mkd6fs: mkd6fs.c d6maint.c d6maint.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ mkd6fs.c d6maint.c

d6fsck: d6fsck.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ d6fsck.c

packfs: packfs.c d6maint.c d6maint.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ packfs.c d6maint.c

d6bad: d6bad.c d6maint.c d6maint.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ d6bad.c d6maint.c

logstore: logstore.c d6maint.c d6maint.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ logstore.c d6maint.c

d6swap: d6swap.c d6maint.c d6maint.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ d6swap.c d6maint.c

mkdt: mkdt.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ mkdt.c

dta2dtr: dta2dtr.c
	${CC} ${HOST_CFLAGS} -o $@ dta2dtr.c

mktsfs: mktsfs.c tsfs-format.c tsfs-format.h d6block-codec.c d6block-codec.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ mktsfs.c tsfs-format.c d6block-codec.c

tsfscheck: tsfscheck.c tsfs-format.c tsfs-format.h d6block-codec.c d6block-codec.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ tsfscheck.c tsfs-format.c d6block-codec.c

mkstream: mkstream.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ mkstream.c

mktap: mktap.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ mktap.c

words2pt: words2pt.c
	${CC} ${HOST_CFLAGS} -o $@ words2pt.c

dlink: dlink.c dobj.c dobj.h p10stack-policy.inc dlink-strip.inc p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ dlink.c dobj.c

darc: darc.c dobj.c dobj.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ darc.c dobj.c

p10run: p10run.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ p10run.c

p10job: p10job.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ p10job.c

pdp10-objdump: pdp10-objdump.c dobj.c dobj.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ pdp10-objdump.c dobj.c

# Use the canonical DAIMOS object/word I/O interface for OVLPACK.
OVLPACK_NATIVE_FLAGS = ${NATIVE_CPPFLAGS} -I${DAIMOS_REPO_ABS}/userland/toolchain -I. -DOVLPACK_NATIVE

.PHONY: native-ovlpack-core
native-ovlpack-core: ${NATIVE_BUILD_DIR}/ovlpack-core.dobj ${NATIVE_BUILD_DIR}/ovlpack_io.dobj ${NATIVE_BUILD_DIR}/ovlhash.dobj

${NATIVE_BUILD_DIR}/ovlpack-core.s: ovlpack-core.c ovlpack-core.h ovlhash.h
	mkdir -p ${NATIVE_BUILD_DIR}
	${PDP10_KCC} ${NATIVE_KCCFLAGS} ${OVLPACK_NATIVE_FLAGS} -S $< -o $@

${NATIVE_BUILD_DIR}/ovlpack_io.s: native/ovlpack_io.c ovlpack-core.h ovlhash.h ${DAIMOS_REPO}/userland/toolchain/dobj.h
	mkdir -p ${NATIVE_BUILD_DIR}
	${PDP10_KCC} ${NATIVE_KCCFLAGS} ${OVLPACK_NATIVE_FLAGS} -S $< -o $@

${NATIVE_BUILD_DIR}/ovlhash.s: ovlhash.c ovlhash.h
	mkdir -p ${NATIVE_BUILD_DIR}
	${PDP10_KCC} ${NATIVE_KCCFLAGS} ${OVLPACK_NATIVE_FLAGS} -S $< -o $@

${NATIVE_BUILD_DIR}/%.dobj: ${NATIVE_BUILD_DIR}/%.s
	${PDP10_DAS} -F -C -O $@ $<

p10fold: p10fold.c dobj.c dobj.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ p10fold.c dobj.c

p10objopt: p10objopt.c dobj.c dobj.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ p10objopt.c dobj.c

mkinitfs0: mkinitfs0.c p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ mkinitfs0.c

mkbootbanner: mkbootbanner.c
	${CC} ${HOST_CFLAGS} -o $@ mkbootbanner.c

img2dpic: img2dpic.c
	${CC} ${HOST_CFLAGS} ${MAGICKWAND_CFLAGS} ${MAGICKWAND_API} -o $@ img2dpic.c ${MAGICKWAND_LIBS}

sixmd-check: sixmd-check.c sixmd-desc.c sixmd-desc.h sixmd-bundle.h p10-host.h
	${CC} ${HOST_CFLAGS} -o $@ sixmd-check.c sixmd-desc.c

tendmp: $(wildcard third-party/tendmp/*.c third-party/tendmp/*.h third-party/tendmp/libword/*.c third-party/tendmp/libword/*.h third-party/tendmp/opcode/*.h) third-party/tendmp/Makefile third-party/tendmp/libword/Makefile
	${MAKE} -C third-party/tendmp -B tendmp CC="${CC}" CFLAGS="${CFLAGS} -std=c99 -D_DEFAULT_SOURCE -Ilibword"
	cp third-party/tendmp/tendmp $@

clean:
	${MAKE} -C third-party/tendmp clean
	rm -f third-party/tendmp/*-file.o third-party/tendmp/file.o third-party/tendmp/dec.o
	rm -f ${TOOLS} *.o
	rm -rf ${NATIVE_BUILD_DIR}

# daimos-tools is the sole owner of the common installed host tools.
install: all
	$(MAKE) install-built

.PHONY: install-built
install-built:
	mkdir -p "${DESTDIR}${BINDIR}" "${DESTDIR}${DATADIR}/simh" "${DESTDIR}${INCLUDEDIR}"
	for f in ${STALE_TOOLS}; do rm -f "${DESTDIR}${BINDIR}/$$f"; done
	@for f in ${TOOLS}; do install -m 755 "$$f" "${DESTDIR}${BINDIR}/$$f" || exit 1; done
	install -m 755 p10run-js.cjs "${DESTDIR}${BINDIR}/p10run-js"
	install -m 644 p10perf-ka10-float-byte.cjs "${DESTDIR}${BINDIR}/p10perf-ka10-float-byte.cjs"
	install -m 644 p10perf-ka10-control.cjs "${DESTDIR}${BINDIR}/p10perf-ka10-control.cjs"
	install -m 644 p10perf-ka10-indexed-byte.cjs "${DESTDIR}${BINDIR}/p10perf-ka10-indexed-byte.cjs"
	install -m 644 p10perf-ka10-zero-shift.cjs "${DESTDIR}${BINDIR}/p10perf-ka10-zero-shift.cjs"
	install -m 644 p10perf-ka10.cjs "${DESTDIR}${BINDIR}/p10perf-ka10.cjs"
	install -m 644 p10perf-ka10-float-positive.cjs "${DESTDIR}${BINDIR}/p10perf-ka10-float-positive.cjs"
	install -m 644 p10perf-ka10-float.cjs "${DESTDIR}${BINDIR}/p10perf-ka10-float.cjs"
	install -m 644 p10perf-ki10-integer.cjs "${DESTDIR}${BINDIR}/p10perf-ki10-integer.cjs"
	install -m 644 p10perf-ki10-float.cjs "${DESTDIR}${BINDIR}/p10perf-ki10-float.cjs"
	install -m 644 p10perf-ki10-divide-zero.cjs "${DESTDIR}${BINDIR}/p10perf-ki10-divide-zero.cjs"
	install -m 644 p10perf-ki10-shift-range.cjs "${DESTDIR}${BINDIR}/p10perf-ki10-shift-range.cjs"
	install -m 644 p10perf-ki10-fetch-overlap.cjs "${DESTDIR}${BINDIR}/p10perf-ki10-fetch-overlap.cjs"
	install -m 644 p10perf-ki10.cjs "${DESTDIR}${BINDIR}/p10perf-ki10.cjs"
	install -m 755 p10perf.py "${DESTDIR}${BINDIR}/p10perf"
	install -m 755 p10perf-ka10-rtl-batch.py "${DESTDIR}${BINDIR}/p10perf-ka10-rtl-batch"
	install -m 755 p10perf-pdp6-rtl-batch.py "${DESTDIR}${BINDIR}/p10perf-pdp6-rtl-batch"
	install -m 755 p10perf-ks10-rtl-batch.py "${DESTDIR}${BINDIR}/p10perf-ks10-rtl-batch"
	install -m 755 p10perf-source.py "${DESTDIR}${BINDIR}/p10perf-source"
	install -m 755 p10perf-dskfa.py "${DESTDIR}${BINDIR}/p10perf-dskfa"
	install -m 755 p10perf-ks10-seq.py "${DESTDIR}${BINDIR}/p10perf-ks10-seq"
	mkdir -p "${DESTDIR}${DATADIR}/p10perf-reference"
	install -m 644 p10perf-reference/*.tsv "${DESTDIR}${DATADIR}/p10perf-reference/"
	# Remove obsolete ownership markers from the former dual installation.
	rm -f "${DESTDIR}${PDP10_PREFIX}/share/daimos/p10run-bootstrap-owner.txt" \
	    "${DESTDIR}${PDP10_PREFIX}/share/daimos/host-tools-owner.txt" \
	    "${DESTDIR}${PDP10_PREFIX}/share/daimos/host-tools-owner-v1.txt"
	@for f in ${SIMH_NAMES}; do rm -f "${DESTDIR}${PDP10_PREFIX}/share/daimos/simh/$$f"; done
	ln -sf darc "${DESTDIR}${BINDIR}/pdp10-dec-none-darc"
	ln -sf pdp10-objdump "${DESTDIR}${BINDIR}/pdp10-dec-none-objdump"
	ln -sf mkinitfs0 "${DESTDIR}${BINDIR}/mkinitfs"
	cp ${SIMH_INIS} "${DESTDIR}${DATADIR}/simh/"
	chmod 644 "${DESTDIR}${DATADIR}"/simh/*
	install -m 644 pdp10-sixbit.h tsfs-format.h "${DESTDIR}${INCLUDEDIR}/"
	# The same descriptor implementation is compiled by the native DSH build.
	mkdir -p "${DESTDIR}${DATADIR}/libhelp"
	install -m 644 sixmd-desc.c sixmd-desc.h sixmd-bundle.h "${DESTDIR}${DATADIR}/libhelp/"
	install -m 644 p10run-batch.h "${DESTDIR}${INCLUDEDIR}/"
	mkdir -p "${DESTDIR}${MANDIR}/man1"
	install -m 644 ovlpack.1 "${DESTDIR}${MANDIR}/man1/"

# Optional native RTL model installation. Build first with
# build-p10perf-ka10-rtl.py; ordinary host-tool builds need no Verilator.
.PHONY: install-ka10-rtl-model
install-ka10-rtl-model:
	@set -eu; build="${KA10_RTL_BUILD}"; \
	    test -n "$$build"; \
	    memory=$$(cat "$$build/memory"); \
	    case "$$memory" in 161c|ma10) ;; *) echo "Invalid KA10 RTL memory" >&2; exit 1;; esac; \
	    for f in model memory verilator obj/Vka10_batch; do test -f "$$build/$$f"; done; \
	    dest="${DESTDIR}${DATADIR}/ka10-rtl/$$memory"; \
	    install -d "$$dest/obj"; \
	    install -m 755 "$$build/obj/Vka10_batch" "$$dest/obj/"; \
	    install -m 644 "$$build/model" "$$build/memory" "$$build/verilator" "$$dest/"

.PHONY: install-pdp6-rtl-model
install-pdp6-rtl-model:
	@set -eu; build="${PDP6_RTL_BUILD}"; \
	    test -n "$$build"; \
	    test "$$(cat "$$build/cpu")" = pdp6; \
	    test "$$(cat "$$build/memory")" = 161c; \
	    for f in model cpu memory verilator obj/Vpdp6_batch; do test -f "$$build/$$f"; done; \
	    dest="${DESTDIR}${DATADIR}/pdp6-rtl/161c"; \
	    install -d "$$dest/obj"; \
	    install -m 755 "$$build/obj/Vpdp6_batch" "$$dest/obj/"; \
	    install -m 644 "$$build/model" "$$build/cpu" "$$build/memory" "$$build/verilator" "$$dest/"

uninstall:
	for f in ${TOOLS} ${ALIASES} ${STALE_TOOLS} p10run-js p10perf-ka10-integer.cjs p10perf-ka10-float-byte.cjs p10perf-ka10-control.cjs p10perf-ka10-indexed-byte.cjs p10perf-ka10-zero-shift.cjs p10perf-ka10.cjs p10perf-ka10-float-positive.cjs p10perf-ka10-float.cjs p10perf-ki10-integer.cjs p10perf-ki10-float.cjs p10perf-ki10-divide-zero.cjs p10perf-ki10-shift-range.cjs p10perf-ki10-fetch-overlap.cjs p10perf-ki10.cjs p10perf p10perf-source-cache-reversed p10perf-source-word-layout p10perf-source p10perf-dskfa-word-layout p10perf-dskfa p10perf-ks10-seq-dec p10perf-ks10-seq p10perf-ks10-rtl-batch p10perf-ka10-rtl-batch p10perf-pdp6-rtl-batch; do rm -f "${DESTDIR}${BINDIR}/$$f"; done
	for f in pdp6 pdp6-instructions pdp6-traps pdp6-faults pdp6-pi pdp6-pi-sequences pdp6-pi-user pdp6-pi-devices pdp6-pi-transfers pdp6-pi-block pdp6-io pdp6-io-traps pdp6-io-user pdp6-io-attached-traps pdp6-pi-contention ka10 ki10 kl10 ks10 kl10-dfkfb kl10b-zotz; do rm -f "${DESTDIR}${DATADIR}/p10perf-reference/$$f.tsv"; done
	for f in ${SIMH_NAMES}; do rm -f "${DESTDIR}${DATADIR}/simh/$$f"; done
	rm -f "${DESTDIR}${INCLUDEDIR}/pdp10-sixbit.h" "${DESTDIR}${INCLUDEDIR}/tsfs-format.h"
	@for f in sixmd-desc.c sixmd-desc.h sixmd-bundle.h; do rm -f "${DESTDIR}${DATADIR}/libhelp/$$f"; done
	rm -f "${DESTDIR}${INCLUDEDIR}/p10run-batch.h"
	rm -f "${DESTDIR}${MANDIR}/man1/ovlpack.1"

help:
	@echo "DAIMOS TOOLS"
	@echo "  MAKE"
	@echo "  MAKE INSTALL PDP10_PREFIX=/PATH"
	@echo "  MAKE UNINSTALL PDP10_PREFIX=/PATH"
	@echo "  MAKE CLEAN"

# Optional adapter: reads AAP sources without changing that checkout.
AAP_PDP6_SOURCE ?= ../pdp6
.PHONY: aap-batch install-aap-batch
aap-batch: pdp6-aap-batch

pdp6-aap-batch: pdp6-aap-batch.c build-pdp6-aap-batch.py p10run-batch.h p10-host.h \
	${AAP_PDP6_SOURCE}/emu/apr.c ${AAP_PDP6_SOURCE}/emu/mem.c \
	${AAP_PDP6_SOURCE}/emu/pdp6.h ${AAP_PDP6_SOURCE}/emu/threading.c \
	${AAP_PDP6_SOURCE}/emu/threading.h ${AAP_PDP6_SOURCE}/tools/pdp6common.c \
	${AAP_PDP6_SOURCE}/tools/pdp6common.h
	AAP_PDP6_SOURCE="${AAP_PDP6_SOURCE}" CC="${CC}" python3 build-pdp6-aap-batch.py "$@"

install-aap-batch: aap-batch
	install -d "${DESTDIR}${BINDIR}"
	install -m 755 pdp6-aap-batch "${DESTDIR}${BINDIR}/pdp6-aap-batch"
