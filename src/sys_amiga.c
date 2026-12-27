/* Amino - AmigaOS platform layer and program entry.
 *
 * Built with the Bartman/Abyss ELF toolchain (-nostdlib): only exec and
 * dos.library are used, nothing has to be installed alongside the
 * executable.
 */
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/rdargs.h>
#include <dos/var.h>
#include <workbench/startup.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "amino.h"

struct ExecBase *SysBase;
struct DosLibrary *DOSBase;

/* Set by _start() in support/gcc8_c_support.c on a Workbench launch. */
struct WBStartup *WBStartupMsg;

__attribute__((used)) static const char version[] =
	"$VER: " AMINO_NAME " " AMINO_VERSION " (" AMINO_DATE ")";

static BPTR con_in, con_out;

void *sys_alloc(unsigned long n)
{
	return AllocVec(n ? n : 1, MEMF_ANY);
}

void sys_free(void *p)
{
	FreeVec(p);
}

int sys_con_read(long timeout_us)
{
	UBYTE c;

	if (timeout_us >= 0 && !WaitForChar(con_in, timeout_us ? timeout_us : 1))
		return -1;
	if (Read(con_in, &c, 1) <= 0)
		return -2;
	return c;
}

void sys_con_write(const char *p, long n)
{
	Write(con_out, (APTR)p, n);
}

long sys_open(const char *name, int mode)
{
	return (long)Open((CONST_STRPTR)name,
	                  mode == SYS_READ ? MODE_OLDFILE : MODE_NEWFILE);
}

long sys_read(long fh, void *buf, long n)
{
	return Read((BPTR)fh, buf, n);
}

long sys_write(long fh, const void *buf, long n)
{
	return Write((BPTR)fh, (APTR)buf, n);
}

void sys_close(long fh)
{
	Close((BPTR)fh);
}

int sys_noent(void)
{
	return IoErr() == ERROR_OBJECT_NOT_FOUND;
}

void sys_errstr(char *buf, int n)
{
	LONG err = IoErr();
	int len;

	buf[0] = 0;
	if (!err || !Fault(err, NULL, (STRPTR)buf, n))
		str_copy(buf, "I/O error", n);
	/* some Fault() texts end in a newline */
	len = (int)strlen(buf);
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
		buf[--len] = 0;
}

int sys_exists(const char *name)
{
	BPTR l = Lock((CONST_STRPTR)name, ACCESS_READ);

	if (!l)
		return 0;
	UnLock(l);
	return 1;
}

int sys_getenv(const char *name, char *buf, int n)
{
	/* Booted without Startup-Sequence there is no ENV: - do not ask for
	 * a disk of that name, the variable is simply not set. */
	struct Process *me = (struct Process *)FindTask(NULL);
	APTR win = me->pr_WindowPtr;
	int found;

	me->pr_WindowPtr = (APTR)-1;
	found = GetVar((CONST_STRPTR)name, (STRPTR)buf, n, 0) > 0;
	me->pr_WindowPtr = win;
	return found;
}

int main(void)
{
	static const char template[] = "FILE,ROWS/K/N,COLS/K/N";
	LONG args[3] = { 0, 0, 0 };
	struct RDArgs *rd;
	int rc = RETURN_OK;
	/* referenced so the linker's section GC keeps the version string */
	const char *volatile keep_version = version;

	(void)keep_version;
	SysBase = *(struct ExecBase **)4UL;
	if (WBStartupMsg)
		return RETURN_FAIL;             /* Shell only: no console */

	DOSBase = (struct DosLibrary *)OpenLibrary("dos.library", 37);
	if (!DOSBase)
		return RETURN_FAIL;

	rd = ReadArgs((CONST_STRPTR)template, args, NULL);
	if (!rd) {
		PrintFault(IoErr(), (CONST_STRPTR)AMINO_NAME);
		CloseLibrary((struct Library *)DOSBase);
		return RETURN_ERROR;
	}

	con_in = Input();
	con_out = Output();
	if (!con_in || !con_out ||
	    !IsInteractive(con_in) || !IsInteractive(con_out)) {
		PutStr((CONST_STRPTR)AMINO_NAME
		       ": needs an interactive console (no redirection)\n");
		rc = RETURN_ERROR;
	} else {
		SetMode(con_in, 1);             /* raw: single keys, no echo */
		rc = amino_main((const char *)args[0],
		                args[1] ? (int)*(LONG *)args[1] : 0,
		                args[2] ? (int)*(LONG *)args[2] : 0);
		SetMode(con_in, 0);
		/* a ^C typed while editing must not break the Shell afterwards */
		SetSignal(0, SIGBREAKF_CTRL_C | SIGBREAKF_CTRL_D |
		             SIGBREAKF_CTRL_E | SIGBREAKF_CTRL_F);
	}

	FreeArgs(rd);
	CloseLibrary((struct Library *)DOSBase);
	return rc;
}
