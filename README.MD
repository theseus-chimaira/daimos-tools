# DAIMOS TOOLS

DAIMOS TOOLS IS THE HOST-SIDE SUPPORT TOOL COLLECTION FOR THE PDP-6/PDP-10
TOOLCHAIN AND FOR DAIMOS IMAGE AND STORAGE FORMATS.  THE REPOSITORY WAS
FORMERLY NAMED PDP10-TOOLS; INSTALLED COMPATIBILITY PROGRAM NAMES ARE RETAINED
WHERE THEY ARE PART OF THE TOOLCHAIN INTERFACE.

## p10objopt

`p10objopt` is a host-side PDP-10 scheduling-similarity analyzer used to
discover source-layout changes which may expose additional exact `p10fold`
opportunities. It models a conservative subset of PDP-10 register, memory,
half-word, compare and test semantics, and searches legal instruction
schedules within bounded straight-line regions.

For proven one-word peepholes, `p10objopt` emits `REWRITE` records with a
symbol-relative source location, the original and replacement assembler form,
the exact one-word saving, zero execution-cost delta, and the legality proof.
For scheduling-equivalent regions it emits `REORDER` records naming both fold
partners and the concrete old/new instruction-offset order on each side.
Reordering itself claims no direct size saving.  The record includes the
conservative exact-run span around the normalized region and any zero-cost
`p10fold` saving already provable from that surrounding object text; final
source changes must still be reassembled and verified by `p10fold`.

The tool is advisory: `SCHEDULE` results require no AC renaming. `RENAME`
results require a consistent AC renaming and are emitted only when each
renamed AC is conservatively proven local to the compared region: its incoming
value is killed before use and its outgoing value is killed before a later
read. Unknown instructions and control-flow boundaries stop that proof.
Direct unindexed effective addresses 0..17 are modeled as accumulator accesses,
not independent memory, so scheduling dependencies respect the PDP-6/PDP-10
AC-memory alias.
`CANON-ZERO` reports equal-cost normalization between an unlabelled
`MOVEI AC,0` and `SETZ AC`; labelled/alternate-entry instructions are not
rewritten.  `CANON` records show the legal common order and zero-form rewrite;
`RENAME-REWRITE` records show the proven region-local AC mapping. The peephole pass also reports strictly smaller PDP-10 forms such as
`CAIN AC,0 ; JRST` -> `JUMPE` and increment/decrement plus jump -> AOJ/SOJ.
CFG comparison also recognizes equivalent subgraphs whose terminal
JUMP/AOJ/SOJ conditions are complementary and whose successors are therefore
exchanged. Neither advisory class is folded directly; changed source must still
assemble and pass the exact relocation-aware `p10fold` checks.

After pair discovery, `p10objopt` builds a global normalization plan.  Each
candidate records the concrete final order, zero-form normalization, and any
region-local AC renaming required on both source ranges.  An exact branch-and-
bound selector rejects overlapping contradictory actions while allowing the
same normalization of one range to serve several matches.  It maximizes
pair-proven zero-cost fold saving first and relocation-aware exact-run potential
second, but exact-run potential alone never causes a source rewrite.  A plan
with zero proven fold saving is therefore empty.  `GLOBAL-PLAN` and `SELECT`
records are advisory; selected source
changes must still be reassembled and measured by `p10fold`.

`p10fold` searches exact relocation-aware duplicate text. Its zero-cost
accounting distinguishes removable unnamed donor blocks from address-stable
anchors and also considers aligned removable subruns inside longer duplicate
runs, so a non-removable maximal match does not hide a legal shorter fold.
With `-P fold.plan`, it writes the selected non-overlapping zero-cost folds as
a `P10FOLD1` plan. `dlink --fold-plan fold.plan` consumes that plan while
laying out TEXT, omits donor words, retargets references to the retained anchor,
and shifts later symbols and relocations through the compacted TEXT map.  DLINK
REVALIDATES EACH PLAN RANGE WITH THE SAME RELOCATION-AWARE EQUALITY CONTRACT
BEFORE REMOVING TEXT, SO A STALE PLAN CANNOT SILENTLY DELETE CHANGED CODE.

`P10FOLD` ALSO HAS AN ANALYSIS-ONLY CROSS-DOMAIN MODE FOR TESTING WHETHER CODE
IN AN OPTIONAL OR REMOVABLE PACKAGE COULD SHARE AN ALREADY-EXISTING PERMANENT
ANCHOR DOMAIN WITHOUT GROWING THAT DOMAIN.  `-a OBJECT.DOBJ` MARKS A READ-ONLY
ANCHOR OBJECT; POSITIONAL OBJECTS ARE DONORS.  `-x ANCHOR.FOLD` EXCLUDES ANCHOR
RANGES REMOVED BY THE ANCHOR DOMAIN'S OWN `P10FOLD1` PLAN.  `-C COLD.LIST`
NAMES A FILE CONTAINING ONE EXACT DONOR FUNCTION SYMBOL PER LINE WHICH MAY PAY
ONE EXTRA JRST.  UNLISTED OR UNNAMED FUNCTIONS DEFAULT TO NO ADDED BRANCH.
ZERO-COST ISOLATED DONORS DO NOT REQUIRE A COLD-LIST ENTRY.

THE CROSS-DOMAIN ANALYZER REQUIRES A ONE-JRST DONOR TO END IN AN
UNCONDITIONAL TRANSFER AND TO HAVE NO EXTERNALLY REACHABLE INTERIOR ENTRY.  IT
THEN COMPUTES A MAXIMUM NON-OVERLAPPING DONOR SELECTION; READ-ONLY ANCHORS MAY
BE REUSED BY MULTIPLE DONORS.  THE MODE REPORTS PROJECTED PERMANENT WORD
SAVINGS ONLY.  IT DELIBERATELY DOES NOT EMIT EXECUTABLE EXTERNAL-ANCHOR FOLD
RULES YET.

THE DAS ASSEMBLER AND THE TEST SUITES ARE MAINTAINED IN SEPARATE PROJECTS.

## BUILD

BUILD ALL HOST TOOLS WITH:

    MAKE

THE MAKEFILE USES PORTABLE MAKE SYNTAX.  MOST TOOLS ARE BUILT AS C99 HOST
PROGRAMS; IMG2DPIC IS INSTALLED FROM ITS PYTHON3 SCRIPT SOURCE.

IMG2DPIC REQUIRES PYTHON3 AND THE IMAGEMAGICK `MAGICK` COMMAND.  IT ACCEPTS
OPAQUE SINGLE-IMAGE INPUTS, REQUIRES BOTH SIDES TO EXCEED 1024 PIXELS,
REQUIRES A SQUARE OR NEAR-SQUARE SOURCE, SCALES TO 1024X1024, CONVERTS THE
RESULT TO 1 BIT INTERNALLY, MAPS WHITE INPUT TO LIT DISPLAY VECTORS AND BLACK
INPUT TO THE DARK BACKGROUND, REFLECTS RASTER Y INTO THE TYPE 340 BOTTOM-UP
COORDINATE SYSTEM, AND EMITS A RAW TYPE 340 DISPLAY-PROGRAM WORD STREAM.
TYPE 340 OUTPUT USES ONE CONTINUOUS VECTOR-MODE BEAM PATH: BLANK
VECTORS MOVE BETWEEN HORIZONTAL RUNS AND INTENSIFIED VECTORS DRAW THEM.  THIS
REMOVES THE PER-RUN PARAMETER/POINT SETUP OF THE ORIGINAL ENCODER.  OUTPUTS
LARGER THAN THE CURRENT DPYVIEW 32256-WORD FRAME LIMIT ARE REJECTED.

BUILD THE BOUNDED DAIMOS-RESIDENT DARC, DLINK, AND OBJDUMP WITH:

    MAKE NATIVE PDP10_PREFIX=/PATH/TO/PREFIX DAIMOS_REPO=/PATH/TO/DAIMOS

THE NATIVE PROGRAMS USE DAIMOS WORD-STREAM I/O AND FIXED METADATA WORKSPACES;
THEY DO NOT DEPEND ON HOST STDIO OR HEAP-GROWTH SEMANTICS.

INSTALL UNDER THE PDP-10 TOOLCHAIN PREFIX WITH:

    MAKE INSTALL PDP10_PREFIX=/PATH/TO/PREFIX

REMOVE THE INSTALLED FILES WITH:

    MAKE UNINSTALL PDP10_PREFIX=/PATH/TO/PREFIX

HOST UNIX COMMANDS AND FILE NAMES ARE PRINTED IN UPPER CASE BECAUSE THIS DOCUMENT IS SIXBIT CLEAN.  ENTER THEIR NORMAL HOST SPELLING WHEN REQUIRED.

## TOOLS

- P10RUN - SIMH BARE METAL TEST RUNNER FOR PDP-6 AND PDP-10 SYSTEMS.
- P10JOB - DETACHED HOST JOB SUPERVISOR WITH DURABLE LOG/STATE ARTIFACTS.
- DLINK - STATIC LINKER FOR DOBJ1 OBJECTS AND DARC1 ARCHIVES.
- DARC - DARC1 STATIC ARCHIVE BUILDER.
- PDP10-OBJDUMP - DOBJ1 OBJECT INSPECTION TOOL.
- P10FOLD - RELOCATION-AWARE DOBJ1 DUPLICATE TEXT ANALYZER.
- MKDSK - DSK270 DBOOT DISKSET BUILDER.
- MKD6FS - D6FS FILESYSTEM BUILDER.
- D6FSCK - D6FS CHECK AND REPAIR TOOL.
- PACKFS - D6FS PACKING AND COMPACTION TOOL.
- D6BAD - D6FS STORAGE-SET PHYSICAL SOURCE->SPARE BADMAP TOOL.
- LOGSTORE - D6FS LOGSTORE MAINTENANCE TOOL.
- D6SWAP - D6FS SWAP AREA INSPECTION AND MAINTENANCE TOOL.
- MKDT - SIMH DECTAPE IMAGE BUILDER.
- DTA2DTR - STREAMING SIMH DECTAPE TO AAP RAW MARK-TRACK CONVERTER.
- MKTSFS - TSFS DECTAPE SET AND MANIFEST IMAGE BUILDER.
- TSFSCHECK - TSFS MEMBER/DESCRIPTOR AND TABLE-DIRECTORY VERIFIER.
- MKSTREAM - STAGE1 STREAM BUILDER.
- MKTAP - SIMH 7 TRACK MAGNETIC TAPE RECORD BUILDER.
- WORDS2PT - PDP-6 PAPER TAPE ENCODER.
- MKINITFS0 - DAIMOS INITFS0 IMAGE BUILDER.
- MKBOOTBANNER - DAIMOS BOOT BANNER GENERATOR.
- IMG2DPIC - IMAGE TO TYPE 340 1-BIT DISPLAY-PROGRAM CONVERTER.

INSTALLED COMPATIBILITY NAMES ARE PDP10-DEC-NONE-DARC, PDP10-DEC-NONE-OBJDUMP, AND MKINITFS.

## FORMATS

DOBJ1 IS THE RELOCATABLE OBJECT FORMAT USED BY DAS AND DLINK.

DARC1 IS THE STATIC ARCHIVE FORMAT USED BY DLINK.

DXR V1 IS THE EXECUTABLE OUTPUT FORMAT USED BY THE CURRENT TOOLCHAIN.

D6FS, TSFS, INITFS0, DSK270 DBOOT, SIMH DECTAPE, SIMH MAGNETIC TAPE, PDP-6
PAPER TAPE, AND TYPE 340 DISPLAY-PROGRAM SUPPORT ARE PROVIDED BY THE
CORRESPONDING HOST TOOLS.

## TESTS

THIS REPOSITORY CONTAINS NO TESTS.

GENERIC TOOLCHAIN REGRESSIONS LIVE IN PDP10-TESTKIT.

DAIMOS-SPECIFIC TOOL REGRESSIONS LIVE IN DAIMOS-TESTKIT.

## DOCUMENTATION

STATUS.MD IS THE SOLE CURRENT STATE DOCUMENT.

TODO.MD CONTAINS ONLY OPEN DAIMOS TOOLS WORK.

## LICENSE

THE PROJECT IS DISTRIBUTED UNDER THE MIT LICENSE.  SEE LICENCE.

DXR EXECUTABLES USE PURE AS A ONE-BIT TEXT POLICY.  DLINK --RT-REQUIRED SETS THE 0400000 EXECUTABLE ADMISSION FLAG; THE FORMER IMPURE FLAG/--impure OPTION IS REMOVED.


OPTIONAL EMULATOR BACKENDS: SEE PDP10-DOC/TOOLCHAIN/P10RUN-EMULATOR-BACKENDS-20261201-V1.MD.
THE INSTALLED BACKEND REGRESSION IS OWNED BY PDP10-TESTKIT (P10RUN-BACKENDS-V1).
