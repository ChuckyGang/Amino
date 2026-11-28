/* Amino - POSIX platform layer, for building the editor core as a host
 * binary (make host). Used for testing on the development machine. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include "amino.h"

static struct termios saved;
static int saved_errno;

void *sys_alloc(unsigned long n) { return malloc(n ? n : 1); }
void  sys_free(void *p)          { free(p); }

int sys_con_read(long timeout_us)
{
	unsigned char c;

	if (timeout_us >= 0) {
		fd_set fds;
		struct timeval tv;

		FD_ZERO(&fds);
		FD_SET(0, &fds);
		tv.tv_sec = timeout_us / 1000000;
		tv.tv_usec = timeout_us % 1000000;
		if (select(1, &fds, NULL, NULL, &tv) <= 0)
			return -1;
	}
	if (read(0, &c, 1) <= 0)
		return -2;
	return c;
}

void sys_con_write(const char *p, long n)
{
	while (n > 0) {
		long k = write(1, p, n);
		if (k <= 0)
			return;
		p += k;
		n -= k;
	}
}

long sys_open(const char *name, int mode)
{
	int fd = open(name, mode == SYS_READ ? O_RDONLY
	                                     : O_WRONLY | O_CREAT | O_TRUNC, 0644);
	saved_errno = errno;
	return fd < 0 ? 0 : fd + 1;
}

long sys_read(long fh, void *buf, long n)
{
	long r = read((int)fh - 1, buf, n);
	saved_errno = errno;
	return r;
}

long sys_write(long fh, const void *buf, long n)
{
	long r = write((int)fh - 1, buf, n);
	saved_errno = errno;
	return r;
}

void sys_close(long fh)      { close((int)fh - 1); }
int  sys_noent(void)         { return saved_errno == ENOENT; }

void sys_errstr(char *buf, int n)
{
	snprintf(buf, n, "%s", strerror(saved_errno));
}

int sys_exists(const char *name)
{
	struct stat st;
	return stat(name, &st) == 0;
}

int sys_getenv(const char *name, char *buf, int n)
{
	const char *v = getenv(name);

	if (!v || !*v)
		return 0;
	snprintf(buf, n, "%s", v);
	return 1;
}

int main(int argc, char **argv)
{
	struct termios raw;
	const char *file = NULL;
	int rows = 0, cols = 0, i, rc;

	for (i = 1; i < argc; i++) {
		if (!strncmp(argv[i], "ROWS=", 5))      rows = atoi(argv[i] + 5);
		else if (!strncmp(argv[i], "COLS=", 5)) cols = atoi(argv[i] + 5);
		else file = argv[i];
	}
	if (tcgetattr(0, &saved) < 0) {
		fprintf(stderr, "amino: needs an interactive terminal\n");
		return 10;
	}
	raw = saved;
	cfmakeraw(&raw);
	tcsetattr(0, TCSANOW, &raw);
	rc = amino_main(file, rows, cols);
	tcsetattr(0, TCSANOW, &saved);
	return rc;
}
