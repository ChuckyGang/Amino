/* Amino - text buffer (doubly linked list of lines) and file I/O. */
#include "amino.h"

Line *first, *last, *cur, *top;
long  nlines, cur_no, top_no, cx;
char  io_err[96];

static char iobuf[4096];

/* ---- small string helpers --------------------------------------------- */

static char *sb_p, *sb_end;

void sb_begin(char *buf, int size)
{
	sb_p = buf;
	sb_end = buf + size - 1;
	*sb_p = 0;
}

void sb_s(const char *s)
{
	while (*s && sb_p < sb_end)
		*sb_p++ = *s++;
	*sb_p = 0;
}

void sb_n(long n)
{
	char t[12];
	int i = 0;

	if (n < 0) {
		sb_s("-");
		n = -n;
	}
	do {
		t[i++] = (char)('0' + n % 10);
		n /= 10;
	} while (n);
	while (i && sb_p < sb_end)
		*sb_p++ = t[--i];
	*sb_p = 0;
}

void str_copy(char *d, const char *s, int size)
{
	while (*s && size > 1) {
		*d++ = *s++;
		size--;
	}
	*d = 0;
}

int str_equal(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

/* ---- lines ------------------------------------------------------------ */

static Line *line_new(void)
{
	Line *l = (Line *)sys_alloc(sizeof(Line));

	if (l) {
		l->prev = l->next = 0;
		l->text = 0;
		l->len = l->cap = 0;
	}
	return l;
}

static int line_reserve(Line *l, long need)
{
	char *t;
	long cap;

	if (need <= l->cap)
		return 1;
	/* A line's first allocation is exact (keeps freshly loaded files
	 * compact); once it is being edited it grows with some slack. */
	cap = l->cap ? need + 32 : need;
	t = (char *)sys_alloc(cap);
	if (!t)
		return 0;
	if (l->len)
		memcpy(t, l->text, l->len);
	if (l->text)
		sys_free(l->text);
	l->text = t;
	l->cap = cap;
	return 1;
}

int line_insert(Line *l, long pos, const char *p, long n)
{
	if (n <= 0)
		return 1;
	if (!line_reserve(l, l->len + n))
		return 0;
	if (pos < l->len)
		memmove(l->text + pos + n, l->text + pos, l->len - pos);
	memcpy(l->text + pos, p, n);
	l->len += n;
	return 1;
}

void line_delete(Line *l, long pos, long n)
{
	if (pos + n > l->len)
		n = l->len - pos;
	if (n <= 0)
		return;
	if (pos + n < l->len)
		memmove(l->text + pos, l->text + pos + n, l->len - pos - n);
	l->len -= n;
}

/* Split l at pos; the tail becomes a new line after it. */
Line *line_split(Line *l, long pos)
{
	Line *n = line_new();

	if (!n)
		return 0;
	if (pos < l->len) {
		if (!line_insert(n, 0, l->text + pos, l->len - pos)) {
			sys_free(n);
			return 0;
		}
		l->len = pos;
	}
	n->prev = l;
	n->next = l->next;
	if (l->next)
		l->next->prev = n;
	else
		last = n;
	l->next = n;
	nlines++;
	return n;
}

/* Unlink and free a line. Never call it on the only line. */
void line_remove(Line *l)
{
	if (l->prev) l->prev->next = l->next; else first = l->next;
	if (l->next) l->next->prev = l->prev; else last = l->prev;
	if (l->text)
		sys_free(l->text);
	sys_free(l);
	nlines--;
}

/* Append the following line to l and remove it. */
int line_join(Line *l)
{
	Line *n = l->next;

	if (!n)
		return 1;
	if (!line_insert(l, l->len, n->text, n->len))
		return 0;
	line_remove(n);
	return 1;
}

int buf_init(void)
{
	first = last = cur = top = line_new();
	if (!first)
		return 0;
	nlines = 1;
	cur_no = top_no = 1;
	cx = 0;
	return 1;
}

void buf_free(void)
{
	Line *l = first, *n;

	while (l) {
		n = l->next;
		if (l->text)
			sys_free(l->text);
		sys_free(l);
		l = n;
	}
	first = last = cur = top = 0;
}

/* Insert text (may contain newlines) at the cursor; the cursor ends up
 * after it. Used for file loading, file insertion and paste. */
int buf_insert_text(const char *p, long n)
{
	while (n > 0) {
		long k = 0;

		while (k < n && p[k] != '\n')
			k++;
		if (k) {
			if (!line_insert(cur, cx, p, k))
				return 0;
			cx += k;
		}
		p += k;
		n -= k;
		if (n > 0) {
			Line *nl = line_split(cur, cx);
			if (!nl)
				return 0;
			cur = nl;
			cur_no++;
			cx = 0;
			p++;
			n--;
		}
	}
	return 1;
}

int buf_load(const char *name, long *added)
{
	long fh, n, before = nlines;
	int ok = 1;

	*added = 0;
	fh = sys_open(name, SYS_READ);
	if (!fh) {
		if (sys_noent())
			return LOAD_NEW;
		sys_errstr(io_err, sizeof io_err);
		return LOAD_ERR;
	}
	while ((n = sys_read(fh, iobuf, sizeof iobuf)) > 0) {
		if (!buf_insert_text(iobuf, n)) {
			ok = 0;
			break;
		}
	}
	if (ok && n < 0)
		sys_errstr(io_err, sizeof io_err);
	sys_close(fh);
	*added = nlines - before;
	if (!ok)
		return LOAD_NOMEM;
	return n < 0 ? LOAD_ERR : LOAD_OK;
}

int buf_save(const char *name, long *count)
{
	long fh, o = 0;
	Line *l;
	int ok = 1;

	fh = sys_open(name, SYS_WRITE);
	if (!fh) {
		sys_errstr(io_err, sizeof io_err);
		return 0;
	}
	for (l = first; l && ok; l = l->next) {
		long done = 0, total = l->len + (l->next ? 1 : 0);

		while (done < total) {
			long k = total - done;

			if (o == (long)sizeof iobuf) {
				if (sys_write(fh, iobuf, o) != o) {
					ok = 0;
					break;
				}
				o = 0;
			}
			if (k > (long)sizeof iobuf - o)
				k = (long)sizeof iobuf - o;
			if (done + k > l->len) {
				/* the chunk ends with this line's newline */
				if (k > 1)
					memcpy(iobuf + o, l->text + done, k - 1);
				iobuf[o + k - 1] = '\n';
			} else {
				memcpy(iobuf + o, l->text + done, k);
			}
			o += k;
			done += k;
		}
	}
	if (ok && o && sys_write(fh, iobuf, o) != o)
		ok = 0;
	if (!ok)
		sys_errstr(io_err, sizeof io_err);
	sys_close(fh);
	*count = nlines - (last->len == 0 && nlines > 1 ? 1 : 0);
	return ok;
}
