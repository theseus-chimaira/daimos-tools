PDP10_PREFIX ?= /usr/local
BINDIR = ${PDP10_PREFIX}/bin
DATADIR = ${PDP10_PREFIX}/share/daimos-tools
INCLUDEDIR = ${PDP10_PREFIX}/include
MANDIR ?= ${PDP10_PREFIX}/share/man
CC = cc
CFLAGS = -O2

TOOLS = ovlpack d6lz mkdsk mkd6fs d6fsck packfs d6bad logstore d6swap mkdt dta2dtr mktsfs tsfscheck mkstream mktap words2pt dlink darc p10run p10job pdp10-objdump p10fold p10objopt mkinitfs0 mkbootbanner sixmd-check img2dpic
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
NATIVE_COMMON = \
	${NATIVE_BUILD_DIR}/crt0.dobj \
	${NATIVE_BUILD_DIR}/syscall.dobj \
	${NATIVE_BUILD_DIR}/syscall-helpers.dobj \
	${NATIVE_BUILD_DIR}/u.dobj \
	${NATIVE_BUILD_DIR}/dobj-native.dobj
NATIVE_PROGRAMS = ${NATIVE_BUILD_DIR}/darc.dxr \
	${NATIVE_BUILD_DIR}/dlink.dxr ${NATIVE_BUILD_DIR}/objdump.dxr
NATIVE_MANUALS = DARC.SIXMD DLINK.SIXMD OBJDUMP.SIXMD

all: ${TOOLS}

.PHONY: native native-check

native: native-manual-check ${NATIVE_PROGRAMS}

.PHONY: native-manual-check
native-manual-check: ${NATIVE_MANUALS}
	${SIXMD_CHECK} DARC.SIXMD DARC
	${SIXMD_CHECK} DLINK.SIXMD DLINK
	${SIXMD_CHECK} OBJDUMP.SIXMD OBJDUMP

ovlpack: ovlpack.c ovlpack-core.c ovlhash.c ovlpack-core.h ovlhash.h dobj.c dobj.h
	${CC} ${CFLAGS} -std=c99 -Wall -Wextra -Werror -o $@ ovlpack.c ovlpack-core.c ovlhash.c dobj.c

d6lz: d6lz.c
	${CC} ${CFLAGS} -std=c99 -Wall -Wextra -Werror -o $@ d6lz.c

mkdsk: mkdsk.c
	${CC} ${CFLAGS} -o $@ mkdsk.c

mkd6fs: mkd6fs.c d6maint.c d6maint.h
	${CC} ${CFLAGS} -o $@ mkd6fs.c d6maint.c

d6fsck: d6fsck.c
	${CC} ${CFLAGS} -o $@ d6fsck.c

packfs: packfs.c d6maint.c d6maint.h
	${CC} ${CFLAGS} -o $@ packfs.c d6maint.c

d6bad: d6bad.c d6maint.c d6maint.h
	${CC} ${CFLAGS} -o $@ d6bad.c d6maint.c

logstore: logstore.c d6maint.c d6maint.h
	${CC} ${CFLAGS} -o $@ logstore.c d6maint.c

d6swap: d6swap.c d6maint.c d6maint.h
	${CC} ${CFLAGS} -o $@ d6swap.c d6maint.c

mkdt: mkdt.c
	${CC} ${CFLAGS} -o $@ mkdt.c

dta2dtr: dta2dtr.c
	${CC} ${CFLAGS} -std=c99 -Wall -Wextra -Werror -o $@ dta2dtr.c

mktsfs: mktsfs.c tsfs-format.c tsfs-format.h d6block-codec.c d6block-codec.h
	${CC} ${CFLAGS} -std=c99 -o $@ mktsfs.c tsfs-format.c d6block-codec.c

tsfscheck: tsfscheck.c tsfs-format.c tsfs-format.h d6block-codec.c d6block-codec.h
	${CC} ${CFLAGS} -std=c99 -o $@ tsfscheck.c tsfs-format.c d6block-codec.c

mkstream: mkstream.c
	${CC} ${CFLAGS} -o $@ mkstream.c

mktap: mktap.c
	${CC} ${CFLAGS} -o $@ mktap.c

words2pt: words2pt.c
	${CC} ${CFLAGS} -o $@ words2pt.c

dlink: dlink.c dobj.c dobj.h p10stack-policy.inc dlink-strip.inc
	${CC} ${CFLAGS} -o $@ dlink.c dobj.c

darc: darc.c dobj.c dobj.h
	${CC} ${CFLAGS} -o $@ darc.c dobj.c

p10run: p10run.c
	${CC} ${CFLAGS} -o $@ p10run.c

p10job: p10job.c
	${CC} ${CFLAGS} -std=c99 -Wall -Wextra -Werror -o $@ p10job.c

pdp10-objdump: pdp10-objdump.c dobj.c dobj.h
	${CC} ${CFLAGS} -o $@ pdp10-objdump.c dobj.c

${NATIVE_BUILD_DIR}/%.s: native/%.c native/dobj_native.h
	mkdir -p ${NATIVE_BUILD_DIR}
	${PDP10_KCC} ${NATIVE_KCCFLAGS} ${NATIVE_CPPFLAGS} -S $< -o $@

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

${NATIVE_BUILD_DIR}/dobj-native.s: native/dobj_native.c native/dobj_native.h
	mkdir -p ${NATIVE_BUILD_DIR}
	${PDP10_KCC} ${NATIVE_KCCFLAGS} ${NATIVE_CPPFLAGS} -S $< -o $@

${NATIVE_BUILD_DIR}/u.s: ${DAIMOS_REPO}/userland/libc/u.c
	mkdir -p ${NATIVE_BUILD_DIR}
	cd ${DAIMOS_REPO_ABS}/userland && ${PDP10_KCC} ${NATIVE_KCCFLAGS} \
		${NATIVE_CPPFLAGS} -S libc/u.c -o ${NATIVE_BUILD_ABS}/u.s

${NATIVE_BUILD_DIR}/%.dobj: ${NATIVE_BUILD_DIR}/%.s
	${PDP10_DAS} -F -C -O $@ $<

${NATIVE_BUILD_DIR}/crt0.dobj: ${DAIMOS_REPO}/userland/libc/crt0.s
	mkdir -p ${NATIVE_BUILD_DIR}
	${PDP10_DAS} -F -C -O $@ $<

${NATIVE_BUILD_DIR}/syscall.dobj: ${DAIMOS_REPO}/userland/libc/syscall.s
	mkdir -p ${NATIVE_BUILD_DIR}
	${PDP10_DAS} -F -C -O $@ $<

${NATIVE_BUILD_DIR}/syscall-helpers.dobj: ${DAIMOS_REPO}/userland/libc/syscall_helpers.s
	mkdir -p ${NATIVE_BUILD_DIR}
	${PDP10_DAS} -F -C -O $@ $<

${NATIVE_BUILD_DIR}/darc.dxr: ${NATIVE_COMMON} ${NATIVE_BUILD_DIR}/darc_native.dobj
	${PDP10_DLINK} --daimos-uuo-relax -b 020 -o $@ -M ${NATIVE_BUILD_DIR}/darc.map \
		${NATIVE_COMMON} ${NATIVE_BUILD_DIR}/darc_native.dobj

${NATIVE_BUILD_DIR}/dlink.dxr: ${NATIVE_COMMON} ${NATIVE_BUILD_DIR}/dlink_native.dobj
	${PDP10_DLINK} --daimos-uuo-relax -b 020 -o $@ -M ${NATIVE_BUILD_DIR}/dlink.map \
		${NATIVE_COMMON} ${NATIVE_BUILD_DIR}/dlink_native.dobj

${NATIVE_BUILD_DIR}/objdump.dxr: ${NATIVE_COMMON} ${NATIVE_BUILD_DIR}/objdump_native.dobj
	${PDP10_DLINK} --daimos-uuo-relax -b 020 -o $@ -M ${NATIVE_BUILD_DIR}/objdump.map \
		${NATIVE_COMMON} ${NATIVE_BUILD_DIR}/objdump_native.dobj

p10fold: p10fold.c dobj.c dobj.h
	${CC} ${CFLAGS} -std=c99 -Wall -Wextra -Werror -o $@ p10fold.c dobj.c

p10objopt: p10objopt.c dobj.c dobj.h
	${CC} ${CFLAGS} -std=c99 -Wall -Wextra -Werror -o $@ p10objopt.c dobj.c

mkinitfs0: mkinitfs0.c
	${CC} ${CFLAGS} -o $@ mkinitfs0.c

mkbootbanner: mkbootbanner.c
	${CC} ${CFLAGS} -o $@ mkbootbanner.c

img2dpic: img2dpic.py
	cp img2dpic.py img2dpic
	chmod 755 img2dpic

sixmd-check: sixmd-check.c sixmd-desc.c sixmd-desc.h sixmd-bundle.h
	${CC} ${CFLAGS} -std=c99 -Wall -Wextra -Werror -o $@ sixmd-check.c sixmd-desc.c

clean:
	rm -f ${TOOLS} *.o
	rm -rf ${NATIVE_BUILD_DIR}

# Bootstrap the integrated tools if absent; never replace the newer
# DAIMOS-owned implementation by default. Explicit all is for standalone
# prefixes or controlled historical tests.
SHARED_INSTALL ?= auto
install: all
	$(MAKE) install-built

.PHONY: install-built
install-built:
	mkdir -p "${DESTDIR}${BINDIR}" "${DESTDIR}${DATADIR}/simh" "${DESTDIR}${INCLUDEDIR}"
	for f in ${STALE_TOOLS}; do rm -f "${DESTDIR}${BINDIR}/$$f"; done
	@case "${SHARED_INSTALL}" in all|auto) ;; *) echo "invalid SHARED_INSTALL" >&2; exit 2;; esac
	@for f in ${TOOLS}; do \
	    if [ "$$f" = p10run ] || [ "$$f" = d6lz ] || [ "$$f" = ovlpack ] || \
	       [ "${SHARED_INSTALL}" = all ] || \
	       [ ! -f "${DESTDIR}${PDP10_PREFIX}/share/daimos/host-tools-owner.txt" ]; then \
	        install -m 755 "$$f" "${DESTDIR}${BINDIR}/$$f" || exit 1; \
	    fi; \
	done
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
	install -m 755 p10perf-ks10-rtl-batch.py "${DESTDIR}${BINDIR}/p10perf-ks10-rtl-batch"
	install -m 755 p10perf-source.py "${DESTDIR}${BINDIR}/p10perf-source"
	install -m 755 p10perf-dskfa.py "${DESTDIR}${BINDIR}/p10perf-dskfa"
	install -m 755 p10perf-ks10-seq.py "${DESTDIR}${BINDIR}/p10perf-ks10-seq"
	mkdir -p "${DESTDIR}${DATADIR}/p10perf-reference"
	install -m 644 p10perf-reference/*.tsv "${DESTDIR}${DATADIR}/p10perf-reference/"
	rm -f "${DESTDIR}${PDP10_PREFIX}/share/daimos/p10run-bootstrap-owner.txt"
	ln -sf darc "${DESTDIR}${BINDIR}/pdp10-dec-none-darc"
	ln -sf pdp10-objdump "${DESTDIR}${BINDIR}/pdp10-dec-none-objdump"
	ln -sf mkinitfs0 "${DESTDIR}${BINDIR}/mkinitfs"
	cp ${SIMH_INIS} "${DESTDIR}${DATADIR}/simh/"
	chmod 644 "${DESTDIR}${DATADIR}"/simh/*
	@if [ "${SHARED_INSTALL}" = all ] || [ ! -f "${DESTDIR}${PDP10_PREFIX}/share/daimos/host-tools-owner.txt" ]; then \
	    install -m 644 pdp10-sixbit.h tsfs-format.h "${DESTDIR}${INCLUDEDIR}/"; \
	fi
	install -m 644 p10run-batch.h "${DESTDIR}${INCLUDEDIR}/"
	mkdir -p "${DESTDIR}${MANDIR}/man1"
	install -m 644 ovlpack.1 "${DESTDIR}${MANDIR}/man1/"

uninstall:
	@if [ -f "${DESTDIR}${PDP10_PREFIX}/share/daimos/host-tools-owner.txt" ]; then \
	    for f in p10run p10run-js p10perf-ka10-integer.cjs p10perf-ka10-float-byte.cjs p10perf-ka10-control.cjs p10perf-ka10-indexed-byte.cjs p10perf-ka10-zero-shift.cjs p10perf-ka10.cjs p10perf-ka10-float-positive.cjs p10perf-ka10-float.cjs p10perf-ki10-integer.cjs p10perf-ki10-float.cjs p10perf-ki10-divide-zero.cjs p10perf-ki10-shift-range.cjs p10perf-ki10-fetch-overlap.cjs p10perf-ki10.cjs p10perf p10perf-source-cache-reversed p10perf-source-word-layout p10perf-source p10perf-dskfa-word-layout p10perf-dskfa p10perf-ks10-seq-dec p10perf-ks10-seq p10perf-ks10-rtl-batch d6lz ovlpack; do rm -f "${DESTDIR}${BINDIR}/$$f"; done; \
	else \
	    for f in ${TOOLS} ${ALIASES} ${STALE_TOOLS} p10run-js p10perf-ka10-integer.cjs p10perf-ka10-float-byte.cjs p10perf-ka10-control.cjs p10perf-ka10-indexed-byte.cjs p10perf-ka10-zero-shift.cjs p10perf-ka10.cjs p10perf-ka10-float-positive.cjs p10perf-ka10-float.cjs p10perf-ki10-integer.cjs p10perf-ki10-float.cjs p10perf-ki10-divide-zero.cjs p10perf-ki10-shift-range.cjs p10perf-ki10-fetch-overlap.cjs p10perf-ki10.cjs p10perf p10perf-source-cache-reversed p10perf-source-word-layout p10perf-source p10perf-dskfa-word-layout p10perf-dskfa p10perf-ks10-seq-dec p10perf-ks10-seq p10perf-ks10-rtl-batch; do rm -f "${DESTDIR}${BINDIR}/$$f"; done; \
	fi
	for f in pdp6 ka10 ki10 kl10 ks10 kl10-dfkfb kl10b-zotz; do rm -f "${DESTDIR}${DATADIR}/p10perf-reference/$$f.tsv"; done
	for f in ${SIMH_NAMES}; do rm -f "${DESTDIR}${DATADIR}/simh/$$f"; done
	@if [ ! -f "${DESTDIR}${PDP10_PREFIX}/share/daimos/host-tools-owner.txt" ]; then \
	    rm -f "${DESTDIR}${INCLUDEDIR}/pdp10-sixbit.h" "${DESTDIR}${INCLUDEDIR}/tsfs-format.h"; \
	fi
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

pdp6-aap-batch: pdp6-aap-batch.c build-pdp6-aap-batch.py p10run-batch.h \
	${AAP_PDP6_SOURCE}/emu/apr.c ${AAP_PDP6_SOURCE}/emu/mem.c \
	${AAP_PDP6_SOURCE}/emu/pdp6.h ${AAP_PDP6_SOURCE}/emu/threading.c \
	${AAP_PDP6_SOURCE}/emu/threading.h ${AAP_PDP6_SOURCE}/tools/pdp6common.c \
	${AAP_PDP6_SOURCE}/tools/pdp6common.h
	AAP_PDP6_SOURCE="${AAP_PDP6_SOURCE}" CC="${CC}" python3 build-pdp6-aap-batch.py "$@"

install-aap-batch: aap-batch
	install -d "${DESTDIR}${BINDIR}"
	install -m 755 pdp6-aap-batch "${DESTDIR}${BINDIR}/pdp6-aap-batch"
