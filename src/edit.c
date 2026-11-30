/* Amino - editing commands and the main loop. */
#include "amino.h"

int  modified;
int  got_eof;                   /* console went away */
char filename[256];

static long want_col;           /* column the cursor tries to stay in */
static int  quit;
static int  autoindent = 1;      /* Enter keeps the line's indentation */

static char *cutbuf;
static long  cutlen, cutcap;
static int   cut_chain;         /* previous command was also a cut/copy */

static char search_str[128];
static char replace_str[128];
static char msgbuf[200];

/* ---- helpers ---------------------------------------------------------- */

static int  cur_row(void)  { return (int)(cur_no - top_no); }
static void fix_want(void) { want_col = scr_col_of(cur, cx); }
static void oom(void)      { scr_msg("Out of memory"); }

static void set_modified(void)
{
	if (!modified) {
		modified = 1;
		scr_title_dirty();
	}
}

static void goto_line(long n)
{
	if (n < 1) n = 1;
	if (n > nlines) n = nlines;
	while (cur_no < n) { cur = cur->next; cur_no++; }
	while (cur_no > n) { cur = cur->prev; cur_no--; }
}

static int lower(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c + 32;
	if (c >= 0xc0 && c <= 0xde && c != 0xd7)    /* Latin-1 capitals */
		return c + 32;
	return c;
}

static int match_at(const char *t, const char *pat, long n)
{
	while (n--) {
		if (lower((uchar)*t++) != lower((uchar)*pat++))
			return 0;
	}
	return 1;
}

static long find_in_line(Line *l, long from, const char *pat, long plen)
{
	long i;

	for (i = from; i + plen <= l->len; i++)
		if (match_at(l->text + i, pat, plen))
			return i;
	return -1;
}

/* ---- text changes ----------------------------------------------------- */

static void do_insert_char(int c)
{
	char ch = (char)c;

	if (!line_insert(cur, cx, &ch, 1)) {
		oom();
		return;
	}
	cx++;
	set_modified();
	if (!scr_echo(c))
		scr_row_dirty(cur_row());
	fix_want();
}

/* Length of the leading run of spaces and tabs. */
static long indent_len(Line *l)
{
	long n = 0;

	while (n < l->len && (l->text[n] == ' ' || l->text[n] == '\t'))
		n++;
	return n;
}

static void do_enter(void)
{
	int r = cur_row();
	Line *old = cur, *nl;
	long ind = 0;

	if (autoindent) {
		/* the new line starts with the same indentation as this one */
		ind = indent_len(cur);
		if (ind > cx)
			ind = cx;
	}
	nl = line_split(cur, cx);
	if (!nl) {
		oom();
		return;
	}
	if (ind) {
		if (!line_insert(nl, 0, old->text, ind)) {
			oom();
			ind = 0;
		} else if (old->len == ind) {
			/* nothing but indentation left behind: leave a clean
			 * empty line, not trailing white space */
			old->len = 0;
		}
	}
	cur = nl;
	cur_no++;
	cx = ind;
	set_modified();
	scr_row_dirty(r);
	scr_insrow(r + 1);
	fix_want();
}

/* Indent (dir > 0) or unindent the current line by one tab stop. */
static void do_indent(int dir)
{
	long n = 0;

	if (dir > 0) {
		if (!line_insert(cur, 0, "\t", 1)) {
			oom();
			return;
		}
		cx++;
	} else {
		/* one tab, or the spaces (and tab) that fill the first stop */
		while (n < 8 && n < cur->len && cur->text[n] == ' ')
			n++;
		if (n < 8 && n < cur->len && cur->text[n] == '\t')
			n++;
		if (!n)
			return;
		line_delete(cur, 0, n);
		cx = cx > n ? cx - n : 0;
	}
	set_modified();
	scr_row_dirty(cur_row());
	fix_want();
}

static void do_backspace(void)
{
	if (cx > 0) {
		line_delete(cur, cx - 1, 1);
		cx--;
		scr_row_dirty(cur_row());
	} else if (cur->prev) {
		Line *p = cur->prev, *old = cur;
		long pl = p->len;
		int r = cur_row();

		if (!line_join(p)) {
			oom();
			return;
		}
		if (top == old) {
			top = p;
			top_no--;
			scr_row_dirty(0);
		} else {
			scr_delrow(r);
			scr_row_dirty(r - 1);
		}
		cur = p;
		cur_no--;
		cx = pl;
	} else {
		return;
	}
	set_modified();
	fix_want();
}

static void do_delete(void)
{
	int r = cur_row();

	if (cx < cur->len) {
		line_delete(cur, cx, 1);
		scr_row_dirty(r);
	} else if (cur->next) {
		if (!line_join(cur)) {
			oom();
			return;
		}
		scr_row_dirty(r);
		scr_delrow(r + 1);
	} else {
		return;
	}
	set_modified();
	fix_want();
}

static int cut_append(const char *p, long n, int newline)
{
	long need = cutlen + n + 1;

	if (need > cutcap) {
		long cap = need + 512;
		char *t = (char *)sys_alloc(cap);

		if (!t)
			return 0;
		if (cutlen)
			memcpy(t, cutbuf, cutlen);
		if (cutbuf)
			sys_free(cutbuf);
		cutbuf = t;
		cutcap = cap;
	}
	if (n)
		memcpy(cutbuf + cutlen, p, n);
	cutlen += n;
	if (newline)
		cutbuf[cutlen++] = '\n';
	return 1;
}

static void do_cut(void)
{
	int r = cur_row();

	if (!cut_chain)
		cutlen = 0;
	cut_chain = 1;
	if (cur->next) {
		Line *old = cur, *n = cur->next;

		if (!cut_append(cur->text, cur->len, 1)) {
			oom();
			return;
		}
		if (top == old)
			top = n;
		line_remove(old);
		cur = n;
		scr_delrow(r);
	} else {
		if (cur->len == 0)
			return;
		if (!cut_append(cur->text, cur->len, 0)) {
			oom();
			return;
		}
		cur->len = 0;
		scr_row_dirty(r);
	}
	cx = 0;
	set_modified();
	fix_want();
}

static void do_copy(void)
{
	if (!cut_chain)
		cutlen = 0;
	cut_chain = 1;
	if (!cut_append(cur->text, cur->len, cur->next != 0)) {
		oom();
		return;
	}
	if (cur->next) {
		cur = cur->next;
		cur_no++;
		cx = scr_idx_of(cur, want_col);
	}
	scr_msg("Copied 1 line");
}

static void do_paste(void)
{
	if (!cutlen) {
		scr_msg("Cut buffer is empty");
		return;
	}
	if (!buf_insert_text(cutbuf, cutlen))
		oom();
	set_modified();
	scr_dirty_all();
	fix_want();
}

/* ---- movement --------------------------------------------------------- */

static void do_up(void)
{
	if (cur->prev) {
		cur = cur->prev;
		cur_no--;
		cx = scr_idx_of(cur, want_col);
	}
}

static void do_down(void)
{
	if (cur->next) {
		cur = cur->next;
		cur_no++;
		cx = scr_idx_of(cur, want_col);
	}
}

static void do_left(void)
{
	if (cx > 0) {
		cx--;
	} else if (cur->prev) {
		cur = cur->prev;
		cur_no--;
		cx = cur->len;
	}
	fix_want();
}

static void do_right(void)
{
	if (cx < cur->len) {
		cx++;
	} else if (cur->next) {
		cur = cur->next;
		cur_no++;
		cx = 0;
	}
	fix_want();
}

static void do_page(int dir)
{
	long n = edit_rows - 2, i;
	long old_top = top_no, old_cur = cur_no;

	if (n < 1)
		n = 1;
	for (i = 0; i < n; i++) {
		if (dir > 0) {
			if (cur->next) { cur = cur->next; cur_no++; }
			if (top->next) { top = top->next; top_no++; }
		} else {
			if (cur->prev) { cur = cur->prev; cur_no--; }
			if (top->prev) { top = top->prev; top_no--; }
		}
	}
	if (top_no != old_top)
		scr_dirty_all();
	if (cur_no != old_cur)
		cx = scr_idx_of(cur, want_col);
}

/* ---- search / replace / goto ------------------------------------------ */

/* Ask for the search text. Returns 0 if cancelled. */
static int ask_search(const char *what)
{
	static char in[128];

	sb_begin(msgbuf, sizeof msgbuf);
	sb_s(what);
	if (search_str[0]) {
		sb_s(" [");
		sb_s(search_str);
		sb_s("]");
	}
	sb_s(": ");
	in[0] = 0;
	if (!prompt_text(msgbuf, in, sizeof in) ||
	    (!in[0] && !search_str[0])) {
		scr_msg("Cancelled");
		return 0;
	}
	if (in[0])
		str_copy(search_str, in, sizeof search_str);
	return 1;
}

static void do_search(int ask)
{
	long plen, pos, ln, k, at;
	Line *l;
	int wrapped = 0;

	if (ask || !search_str[0])
		if (!ask_search("Search"))
			return;
	plen = (long)strlen(search_str);

	l = cur;
	ln = cur_no;
	pos = cx + 1;
	for (k = 0; k <= nlines; k++) {
		at = find_in_line(l, pos, search_str, plen);
		if (at >= 0) {
			if (l == cur && at == cx) {
				scr_msg("This is the only occurrence");
				return;
			}
			cur = l;
			cur_no = ln;
			cx = at;
			fix_want();
			if (wrapped)
				scr_msg("Search Wrapped");
			return;
		}
		pos = 0;
		if (l->next) {
			l = l->next;
			ln++;
		} else {
			l = first;
			ln = 1;
			wrapped = 1;
		}
	}
	sb_begin(msgbuf, sizeof msgbuf);
	sb_s("\"");
	sb_s(search_str);
	sb_s("\" not found");
	scr_msg(msgbuf);
}

static void do_replace(void)
{
	Line *origin = cur, *l;
	long origin_no = cur_no, origin_cx = cx;
	long plen, rlen, ln, pos, at, count = 0;
	int all = 0, stop = 0, pass2 = 0;

	if (!ask_search("Search (to replace)"))
		return;
	replace_str[0] = 0;
	if (!prompt_text("Replace with: ", replace_str, sizeof replace_str)) {
		scr_msg("Cancelled");
		return;
	}
	plen = (long)strlen(search_str);
	rlen = (long)strlen(replace_str);

	/* From the cursor to the end of the buffer, then from the top down
	 * to the line the cursor started on. */
	l = cur;
	ln = cur_no;
	pos = cx;
	while (!stop) {
		while (!stop && (at = find_in_line(l, pos, search_str, plen)) >= 0) {
			int r = 2;

			if (!all) {
				cur = l;
				cur_no = ln;
				cx = at;
				r = prompt_yesno("Replace this instance?", 1);
				if (r == 2)
					all = 1;
			}
			if (r < 0) {
				stop = 1;
			} else if (r == 0) {
				pos = at + 1;
			} else {
				line_delete(l, at, plen);
				if (!line_insert(l, at, replace_str, rlen)) {
					oom();
					stop = 1;
				}
				pos = at + rlen;
				count++;
				set_modified();
				if (!all)
					scr_row_dirty(cur_row());
			}
		}
		pos = 0;
		if (l->next) {
			l = l->next;
			ln++;
		} else {
			if (pass2)
				break;
			l = first;
			ln = 1;
			pass2 = 1;
		}
		if (pass2 && l == origin)
			break;
		if (!pass2 && l == origin)      /* cannot happen; safety */
			break;
	}

	cur = origin;
	cur_no = origin_no;
	cx = origin_cx > cur->len ? cur->len : origin_cx;
	fix_want();
	scr_dirty_all();
	if (!stop || count) {
		sb_begin(msgbuf, sizeof msgbuf);
		sb_s("Replaced ");
		sb_n(count);
		sb_s(count == 1 ? " occurrence" : " occurrences");
		scr_msg(msgbuf);
	} else {
		scr_msg("Cancelled");
	}
}

static void do_gotoline(void)
{
	static char in[32];
	long n = 0, c = 0;
	const char *p = in;

	in[0] = 0;
	if (!prompt_text("Enter line number, column number: ", in, sizeof in)
	    || !in[0]) {
		scr_msg("Cancelled");
		return;
	}
	while (*p == ' ') p++;
	while (*p >= '0' && *p <= '9' && n < 100000000L)
		n = n * 10 + (*p++ - '0');
	while (*p == ' ' || *p == ',') p++;
	while (*p >= '0' && *p <= '9' && c < 100000000L)
		c = c * 10 + (*p++ - '0');
	if (n < 1 && c < 1) {
		scr_msg("Invalid line or column number");
		return;
	}
	if (n >= 1)
		goto_line(n);
	cx = c >= 1 ? scr_idx_of(cur, c - 1) : 0;
	fix_want();
}

static long percent(long a, long b)
{
	if (b <= 0)
		return 0;
	if (a > 20000000L)
		return a / (b / 100 ? b / 100 : 1);
	return a * 100 / b;
}

static void do_curpos(void)
{
	long chars = 0, at = 0, col, cols;
	Line *l;

	for (l = first; l; l = l->next) {
		if (l == cur)
			at = chars + cx;
		chars += l->len + (l->next ? 1 : 0);
	}
	col = scr_col_of(cur, cx) + 1;
	cols = scr_col_of(cur, cur->len) + 1;
	sb_begin(msgbuf, sizeof msgbuf);
	sb_s("line "); sb_n(cur_no); sb_s("/"); sb_n(nlines);
	sb_s(" ("); sb_n(percent(cur_no, nlines)); sb_s("%), col ");
	sb_n(col); sb_s("/"); sb_n(cols);
	sb_s(" ("); sb_n(percent(col, cols)); sb_s("%), char ");
	sb_n(at); sb_s("/"); sb_n(chars);
	sb_s(" ("); sb_n(percent(at, chars)); sb_s("%)");
	scr_msg(msgbuf);
}

/* ---- files ------------------------------------------------------------ */

static void io_error_msg(const char *what, const char *name)
{
	sb_begin(msgbuf, sizeof msgbuf);
	sb_s(what);
	sb_s(name);
	sb_s(": ");
	sb_s(io_err);
	scr_msg(msgbuf);
}

/* Returns 1 if the buffer was written. */
static int do_writeout(void)
{
	static char name[256];
	long n;

	str_copy(name, filename, sizeof name);
	if (!prompt_text("File Name to Write: ", name, sizeof name) || !name[0]) {
		scr_msg("Cancelled");
		return 0;
	}
	if (!str_equal(name, filename) && sys_exists(name)) {
		if (prompt_yesno("File exists, OVERWRITE ?", 0) != 1) {
			scr_msg("Cancelled");
			return 0;
		}
	}
	if (!buf_save(name, &n)) {
		io_error_msg("Error writing ", name);
		return 0;
	}
	str_copy(filename, name, sizeof filename);
	modified = 0;
	scr_title_dirty();
	sb_begin(msgbuf, sizeof msgbuf);
	sb_s("Wrote ");
	sb_n(n);
	sb_s(n == 1 ? " line" : " lines");
	scr_msg(msgbuf);
	return 1;
}

static void do_readfile(void)
{
	static char name[256];
	long n;
	int r;

	name[0] = 0;
	if (!prompt_text("File to insert: ", name, sizeof name) || !name[0]) {
		scr_msg("Cancelled");
		return;
	}
	r = buf_load(name, &n);
	if (r == LOAD_NEW) {
		sb_begin(msgbuf, sizeof msgbuf);
		sb_s("\"");
		sb_s(name);
		sb_s("\" not found");
		scr_msg(msgbuf);
		return;
	}
	if (r == LOAD_ERR && n == 0) {
		io_error_msg("Error reading ", name);
		return;
	}
	set_modified();
	scr_dirty_all();
	fix_want();
	if (r == LOAD_NOMEM) {
		oom();
	} else if (r == LOAD_ERR) {
		io_error_msg("Error reading ", name);
	} else {
		sb_begin(msgbuf, sizeof msgbuf);
		sb_s("Inserted ");
		sb_n(n);
		sb_s(n == 1 ? " line" : " lines");
		scr_msg(msgbuf);
	}
}

static void do_exit(void)
{
	if (modified) {
		int r = prompt_yesno("Save modified buffer? ", 0);

		if (r < 0) {
			scr_msg("Cancelled");
			return;
		}
		if (r == 1 && !do_writeout())
			return;
	}
	quit = 1;
}

/* The console disappeared (window closed, line dropped). Do not lose
 * the text: write it next to the original as <name>.save. */
static void emergency_save(void)
{
	static char name[256];
	long n;

	if (!modified)
		return;
	sb_begin(name, sizeof name);
	sb_s(filename[0] ? filename : "amino");
	sb_s(".save");
	buf_save(name, &n);
}

/* ---- main loop -------------------------------------------------------- */

static void dispatch(int k)
{
	if (k != CTRL('K') && k != K_F9 && k != (K_META | '6') && k != K_RESIZE)
		cut_chain = 0;

	switch (k) {
	case K_EOF:
		got_eof = 1;
		break;
	case K_RESIZE:
		scr_layout();
		break;
	case CTRL('L'):
		scr_full();
		term_requery();
		break;
	case CTRL('G'): case K_F1: case K_HELP:
		scr_help_viewer();
		break;
	case CTRL('X'): case K_F2:
		do_exit();
		break;
	case CTRL('O'): case K_F3:
		do_writeout();
		break;
	case CTRL('R'): case K_F5: case K_INS:
		do_readfile();
		break;
	case CTRL('W'): case K_F6:
		do_search(1);
		break;
	case K_META | 'w':
		do_search(0);
		break;
	case CTRL('\\'): case K_META | 'r':
		do_replace();
		break;
	case CTRL('_'): case K_META | 'g':
		do_gotoline();
		break;
	case CTRL('C'): case K_F11:
		do_curpos();
		break;
	case CTRL('K'): case K_F9:
		do_cut();
		break;
	case K_META | '6':
		do_copy();
		break;
	case CTRL('U'): case K_F10:
		do_paste();
		break;
	case CTRL('Y'): case K_F7: case K_PGUP:
		do_page(-1);
		break;
	case CTRL('V'): case K_F8: case K_PGDN:
		do_page(1);
		break;
	case K_UP: case CTRL('P'):
		do_up();
		break;
	case K_DOWN: case CTRL('N'):
		do_down();
		break;
	case K_LEFT: case CTRL('B'):
		do_left();
		break;
	case K_RIGHT: case CTRL('F'):
		do_right();
		break;
	case K_HOME: case CTRL('A'):
		cx = 0;
		fix_want();
		break;
	case K_END: case CTRL('E'):
		cx = cur->len;
		fix_want();
		break;
	case K_META | '\\':
		goto_line(1);
		cx = 0;
		fix_want();
		break;
	case K_META | '/':
		goto_line(nlines);
		cx = cur->len;
		fix_want();
		break;
	case K_BS:
		do_backspace();
		break;
	case K_DEL: case CTRL('D'):
		do_delete();
		break;
	case '\r': case '\n':
		do_enter();
		break;
	case '\t':
		do_insert_char('\t');
		break;
	case K_BTAB: case K_META | '{':
		do_indent(-1);
		break;
	case K_META | '}':
		do_indent(1);
		break;
	case K_META | 'i':
		autoindent = !autoindent;
		scr_msg(autoindent ? "Auto indent enabled" : "Auto indent disabled");
		break;
	default:
		if ((k >= 0x20 && k < 0x7f) || (k >= 0xa0 && k <= 0xff))
			do_insert_char(k);
		break;
	}
}

/* AMINOSIZE=<cols>x<rows>, e.g. 80x24 */
static void env_size(int *rows, int *cols)
{
	char v[24];
	const char *p = v;
	long c = 0, r = 0;

	if (!sys_getenv("AMINOSIZE", v, sizeof v))
		return;
	while (*p >= '0' && *p <= '9' && c < 10000)
		c = c * 10 + (*p++ - '0');
	if (*p == 'x' || *p == 'X' || *p == ',' || *p == ' ')
		p++;
	while (*p >= '0' && *p <= '9' && r < 10000)
		r = r * 10 + (*p++ - '0');
	if (*rows <= 0 && r > 0) *rows = (int)r;
	if (*cols <= 0 && c > 0) *cols = (int)c;
}

int amino_main(const char *file, int rows, int cols)
{
	if (!buf_init())
		return 20;
	env_size(&rows, &cols);
	term_init(rows, cols);
	scr_layout();

	if (file && file[0]) {
		long n;
		int r;

		str_copy(filename, file, sizeof filename);
		r = buf_load(file, &n);
		cur = top = first;
		cur_no = top_no = 1;
		cx = 0;
		if (r == LOAD_NEW) {
			scr_msg("New File");
		} else if (r == LOAD_NOMEM) {
			filename[0] = 0;
			scr_msg("Out of memory - file only partly loaded");
		} else if (r == LOAD_ERR) {
			io_error_msg("Error reading ", file);
			filename[0] = 0;
		} else {
			/* count a last line that has no newline, as nano does */
			n = nlines - (last->len == 0 ? 1 : 0);
			sb_begin(msgbuf, sizeof msgbuf);
			sb_s("Read ");
			sb_n(n);
			sb_s(n == 1 ? " line" : " lines");
			scr_msg(msgbuf);
		}
	}
	modified = 0;

	while (!quit && !got_eof) {
		int k;

		scr_refresh();
		k = term_getkey(-1);
		scr_clear_msg();
		dispatch(k);
	}

	if (got_eof)
		emergency_save();
	scr_leave();
	term_exit();
	buf_free();
	if (cutbuf)
		sys_free(cutbuf);
	return 0;
}
