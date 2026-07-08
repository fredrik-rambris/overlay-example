#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <workbench/startup.h>
#include <proto/exec.h>
#include <proto/dos.h>

#define HUNK_UNIT        0x3e7
#define HUNK_NAME        0x3e8
#define HUNK_CODE        0x3e9
#define HUNK_DATA        0x3ea
#define HUNK_BSS         0x3eb
#define HUNK_RELOC32     0x3ec
#define HUNK_SYMBOL      0x3f0
#define HUNK_DEBUG       0x3f1
#define HUNK_END         0x3f2
#define HUNK_HEADER      0x3f3
#define HUNK_OVERLAY     0x3f5
#define HUNK_BREAK       0x3f6
#define HUNK_DRELOC32    0x3f7
#define HUNK_RELOC32SHORT 0x3fc
#define HUNK_RELRELOC32  0x3fd

#define HUNKB_ADVISORY (1UL << 29)
#define HUNK_TYPE_MASK 0x1fffffffUL

/* Mirrors the struct built by hand in tools/overlay_stub.s, which is
 * placed as the literal first bytes of our first HUNK_CODE. AmigaDOS'
 * LoadSeg() fills in the four trailing fields at load time when the
 * root node is terminated by HUNK_OVERLAY instead of a bare HUNK_BREAK -
 * in particular oh_FileHandle, the BPTR to the very file handle used to
 * load us, which nothing else will ever close on our behalf. */
struct OverlayHeader {
	UWORD oh_Jump[2];
	LONG  oh_Magic;
	BPTR  oh_FileHandle;
	ULONG oh_OVTab;
	BPTR  oh_Segments;
	BPTR  oh_GV;
};

extern struct OverlayHeader overlay_header;

/* All file access below goes straight through dos.library (Open/Read/
 * Seek/Close) instead of libc's stdio. fopen()/fread()/fseek() drag in
 * libnix's generic buffered-stream layer, and printf() its full
 * locale-aware, float-capable formatting engine - tens of KB for a
 * program that only ever does fixed-size binary reads and prints a
 * couple of fixed strings plus two unsigned longs. dos.library's own
 * Printf() (RawDoFmt-based, V36+) covers %s/%ld/%lu directly out of
 * ROM, so none of that needs to live in our binary at all. */

static int read_long(BPTR fh, unsigned long *out)
{
	unsigned char b[4];
	if (Read(fh, b, 4) != 4)
		return 0;
	*out = ((unsigned long)b[0] << 24) | ((unsigned long)b[1] << 16) |
	       ((unsigned long)b[2] << 8)  | (unsigned long)b[3];
	return 1;
}

static int skip_bytes(BPTR fh, unsigned long n)
{
	return Seek(fh, (LONG)n, OFFSET_CURRENT) != -1;
}

/* Skip a HUNK_RELOC32-style hunk: repeated (count, hunk-index, offsets...)
 * terminated by a zero count. */
static int skip_reloc32(BPTR fh)
{
	unsigned long count;

	for (;;) {
		if (!read_long(fh, &count))
			return 0;
		if (count == 0)
			return 1;
		if (!skip_bytes(fh, 4)) /* hunk index this reloc is relative to */
			return 0;
		if (!skip_bytes(fh, count * 4)) /* the offsets themselves */
			return 0;
	}
}

/* Skip a HUNK_SYMBOL-style hunk: repeated (type+length, name, value)
 * terminated by a zero length. */
static int skip_symbols(BPTR fh)
{
	unsigned long header;
	unsigned long length;

	for (;;) {
		if (!read_long(fh, &header))
			return 0;
		length = header & 0x00ffffffUL;
		if (length == 0)
			return 1;
		if (!skip_bytes(fh, length * 4)) /* symbol name */
			return 0;
		if (!skip_bytes(fh, 4)) /* symbol value */
			return 0;
	}
}

/* Locate the payload tacked onto the current executable as a HUNK_DEBUG
 * hunk. AmigaDOS' LoadSeg() never interprets HUNK_DEBUG contents - it
 * just skips over them, exactly like CODE/DATA - on every version of
 * AmigaDOS, so the payload never becomes part of the running program's
 * memory image. Unlike HUNK_BREAK/HUNK_OVERLAY, this keeps the file
 * handle behaving like a regular executable: LoadSeg() closes it
 * normally once EOF is reached instead of leaving it open for later
 * overlay-node loading. */
static int find_payload(BPTR fh, unsigned long *out_offset, unsigned long *out_size)
{
	unsigned long word;
	unsigned long reserved, tsize, tnum, tmax, j;
	unsigned long size_word;

	if (!read_long(fh, &word) || word != HUNK_HEADER)
		return 0;
	if (!read_long(fh, &reserved) || reserved != 0)
		return 0;
	if (!read_long(fh, &tsize))
		return 0;
	if (!read_long(fh, &tnum))
		return 0;
	if (!read_long(fh, &tmax))
		return 0;

	for (j = tnum; j <= tmax; j++) {
		unsigned long memtype;

		if (!read_long(fh, &size_word))
			return 0;
		memtype = size_word >> 30;
		if (memtype == 3) {
			unsigned long explicit_type;
			if (!read_long(fh, &explicit_type))
				return 0;
		}
	}

	for (;;) {
		unsigned long type, length;
		LONG payload_offset;

		if (!read_long(fh, &word))
			return 0; /* clean EOF: no payload present */

		type = word & HUNK_TYPE_MASK;

		switch (type) {
		case HUNK_END:
			break;
		case HUNK_OVERLAY:
			/* AmigaDOS' own LoadSeg() stops scanning here, but we
			 * are not LoadSeg(): tools/append_payload.py places a
			 * minimal HUNK_OVERLAY table right before the
			 * HUNK_DEBUG hunk that carries our payload, precisely
			 * so that LoadSeg() never has to seek over it. We
			 * continue past it, skipping its (l+1)-long-word
			 * payload as described in dos.tex, table:hunk_overlay. */
			if (!read_long(fh, &length))
				return 0;
			if (!skip_bytes(fh, (length + 1) * 4))
				return 0;
			break;
		case HUNK_NAME:
		case HUNK_CODE:
		case HUNK_DATA:
			if (!read_long(fh, &length))
				return 0;
			if (!skip_bytes(fh, length * 4))
				return 0;
			break;
		case HUNK_BSS:
			if (!read_long(fh, &length))
				return 0;
			break;
		case HUNK_RELOC32:
			if (!skip_reloc32(fh))
				return 0;
			break;
		case HUNK_SYMBOL:
			if (!skip_symbols(fh))
				return 0;
			break;
		case HUNK_DEBUG:
			/* This is where tools/append_payload.py hides the
			 * tacked-on payload: a length (in long words)
			 * followed by the raw data. */
			if (!read_long(fh, &length))
				return 0;
			payload_offset = Seek(fh, 0, OFFSET_CURRENT);
			if (payload_offset < 0)
				return 0;
			*out_offset = (unsigned long)payload_offset;
			*out_size = length * 4;
			return 1;
		default:
			/* Unrecognized hunk type: give up, matching
			 * ERROR_BAD_HUNK behaviour of the real loader. */
			return 0;
		}
	}
}

/* LoadSeg() filled in overlay_header.oh_FileHandle when it loaded us,
 * since our root node ends in HUNK_OVERLAY rather than a plain
 * HUNK_BREAK - see tools/crt0.s. That BPTR is our own already-open
 * file: there is no need to go looking for our own path (via pr_CLI or
 * a Workbench WBArg lock+name) and Open() it a second time - we can
 * just reuse the handle the loader already has. Its file position is
 * documented as undefined once LoadSeg() returns, so we Seek() back to
 * the start before handing it to find_payload().
 *
 * We are not really using overlays, so nothing else in the system will
 * ever close this handle for us; report_payload() does that itself
 * once done, and zeroes the field out afterwards - oh_Magic marks this
 * as an OverlayHeader, so UnLoadSeg() would otherwise also try to
 * Close() it when the shell unloads us on exit, closing an
 * already-closed handle. */
static void report_payload(void)
{
	BPTR fh = overlay_header.oh_FileHandle;
	unsigned long offset, size;

	if (!fh) {
		Printf((CONST_STRPTR)"No loader file handle available.\n");
		return;
	}

	Seek(fh, 0, OFFSET_BEGINNING);

	if (find_payload(fh, &offset, &size)) {
		Printf((CONST_STRPTR)"Payload found at offset %lu, size %lu bytes.\n", offset, size);
	} else {
		Printf((CONST_STRPTR)"No tacked-on payload found.\n");
	}

	Close(fh);
	overlay_header.oh_FileHandle = 0;
}

/* Launched from a CLI/Shell: some Amiga compilers dispatch to a
 * separate wbmain() when started from Workbench instead (see below)
 * and reserve plain main() for this case, so argc/argv (or, here,
 * ReadArgs() against the CLI's command line) are always meaningful. */
int main(void)
{
	Printf((CONST_STRPTR)"Hello, Amiga!\n");
	report_payload();
	return 0;
}

/* Launched by double-clicking our icon on Workbench. There is no CON:
 * window opened for us here on purpose - libnix/SAS-C startup code
 * does that automatically before calling wbmain(), redirecting
 * Output() to it, but we deliberately don't: a Workbench-launched
 * process normally has no attached console at all, so Printf() below
 * has nowhere to go (best case, silently) and is not a substitute for
 * real UI. This is a placeholder until output is reworked to use a
 * requester (e.g. via intuition.library's AutoRequest()) instead. */
void wbmain(struct WBStartup *wbmsg)
{
	(void)wbmsg;

	Printf((CONST_STRPTR)"Hello, Amiga!\n");
	report_payload();
}
