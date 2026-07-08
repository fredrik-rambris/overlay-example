; Minimal Amiga program startup, replacing libnix's crt0.o entirely.
;
; No stdio, no stdlib, no argc/argv construction: command-line parsing
; is expected to go through dos.library's ReadArgs() directly (it reads
; from the process's own CLI context on its own, so nothing needs to be
; threaded through from here). A Workbench icon launch is detected via
; pr_CLI and dispatched to a separate wbmain() entry point instead of
; main() - the convention some Amiga compilers used - handled by
; waiting for, and later replying to, the WBStartup message, exactly as
; AmigaDOS requires before such a process may exit.
;
; Layout: the OverlayHeader (see dos.tex, "The Overlay File Format",
; and main.c) is the literal first bytes of the file, so that
; LoadSeg() hands us back our own file handle. Right after it, this
; startup code runs:
;   1. stashes SysBase (already available at absolute address 4) and
;      opens dos.library into DOSBase - both as the plain global
;      symbols proto/exec.h and proto/dos.h expect;
;   2. finds out whether we were launched from a CLI or from
;      Workbench (struct Process->pr_CLI, BPTR, zero under Workbench);
;   3. if launched from Workbench, waits for the startup message on
;      our own message port, then calls wbmain(msg); otherwise calls
;      plain main() (no arguments - see main.c for why);
;   4. if a Workbench message was collected, Forbid()s and replies to
;      it, closes dos.library, and returns - exactly like any ordinary
;      hunk-loaded program invoked via JSR by the CLI/loader.
;
; Struct offsets and exec.library LVOs below were taken from this
; project's own NDK headers, cross-checked against a compiler-computed
; offsetof() and objdump of the real exec.library inline macros -
; see the project history for how each was derived. A wrong offset
; here is a Guru on real hardware, not a build error.
;
; Assembled with vasmm68k_mot (see CMakeLists.txt), not GNU as.

	SECTION	.text,CODE

	XDEF	_overlay_header
	XDEF	_SysBase
	XDEF	_DOSBase
	XREF	_main
	XREF	_wbmain

_overlay_header:
	bra.w	_start
	dc.l	$0000abcd	; oh_Magic
	dc.l	0		; oh_FileHandle, filled in by LoadSeg()
	dc.l	0		; oh_OVTab
	dc.l	0		; oh_Segments
	dc.l	0		; oh_GV

_start:
	movem.l	d2-d7/a2-a6,-(sp)

	move.l	4.w,a6
	move.l	a6,_SysBase

	lea	dosname,a1
	moveq	#0,d0
	jsr	-$228(a6)		; OpenLibrary
	move.l	d0,_DOSBase
	beq	no_dos

	; struct Process is our own Task extended by dos.library; find it
	; via FindTask(NULL), then check pr_CLI to tell CLI from Workbench.
	suba.l	a1,a1
	jsr	-$126(a6)		; FindTask(NULL) -> our Process in d0
	move.l	d0,a2
	tst.l	172(a2)			; pr_CLI: zero means Workbench-launched
	bne.s	is_cli

	lea	92(a2),a0		; pr_MsgPort
	jsr	-$180(a6)		; WaitPort
	lea	92(a2),a0		; pr_MsgPort
	jsr	-$174(a6)		; GetMsg
	move.l	d0,wbmsg

	move.l	wbmsg,-(sp)
	jsr	_wbmain
	addq.l	#4,sp
	bra.s	after_main

is_cli:
	jsr	_main

after_main:
	move.l	wbmsg,d0
	beq.s	no_wb_reply
	jsr	-$84(a6)		; Forbid
	move.l	wbmsg,a1
	jsr	-$17a(a6)		; ReplyMsg

no_wb_reply:
	move.l	_DOSBase,a1
	jsr	-$19e(a6)		; CloseLibrary(DOSBase)

done:
	movem.l	(sp)+,d2-d7/a2-a6
	rts

no_dos:
	; Without dos.library we cannot even report an error; just bail.
	movem.l	(sp)+,d2-d7/a2-a6
	rts

	SECTION	.data,DATA
dosname:
	dc.b	'dos.library',0
	even
wbmsg:
	dc.l	0

	SECTION	.bss,BSS
_SysBase:
	ds.l	1
_DOSBase:
	ds.l	1
