/* Amino - screen drawing, prompts and the help viewer.
 *
 * Layout (nano style):
 *   row 1            title bar
 *   rows 2..         text
 *   row  rows-2      status / prompt line
 *   rows rows-1,rows two lines of key help (dropped in very small windows)
 *
 * Redraw is kept minimal because the far end may be a 9600 baud serial
 * line: rows are tracked dirty individually, and vertical scrolling and
 * line insertion/removal use the terminal's insert/delete-line.
 */
#include "amino.h"

int edit_rows = 20;

static int edit_top = 2;
static int status_row = 22;
static int help_row = 23;          /* 0 = no help lines */

static uchar rowdirty[MAXROWS];
static int need_full = 1;
static int title_dirty, status_dirty, help_dirty;
static int help_mode;
static int echoed;                 /* last change was drawn by scr_echo() */

static char msg[160];

static Line *hs_line;              /* line currently drawn shifted sideways */
static long  hs;                   /* ...and by how many columns */

static char  cell[MAXCOLS];
static uchar crev[MAXCOLS];

/* ---- layout and dirty tracking ---------------------------------------- */

void scr_layout(void)
{
	if (term_rows >= 8) {
		help_row = term_rows - 1;
		status_row = term_rows - 2;
		edit_rows = term_rows - 4;
	} else {
		help_row = 0;
		status_row = term_rows;
		edit_rows = term_rows - 2;
	}
	if (edit_rows < 1)
		edit_rows = 1;
	need_full = 1;
}

void scr_full(void)        { need_full = 1; }
void scr_title_dirty(void) { title_dirty = 1; }

void scr_row_dirty(int r)
{
	if (r >= 0 && r < edit_rows)
		rowdirty[r] = 1;
}

void scr_dirty_all(void)
{
	int i;

	for (i = 0; i < edit_rows; i++)
		rowdirty[i] = 1;
}

/* A blank row appears at text row r; rows below move down one. */
void scr_insrow(int r)
{
	int i;

	if (r < 0 || r >= edit_rows || need_full)
		return;
	if (r < edit_rows - 1) {
		term_goto(edit_top + edit_rows - 1, 1);
		term_delline();
		term_goto(edit_top + r, 1);
		term_insline();
		for (i = edit_rows - 1; i > r; i--)
			rowdirty[i] = rowdirty[i - 1];
	}
	rowdirty[r] = 1;
}

/* Text row r disappears; rows below move up one. */
void scr_delrow(int r)
{
	int i;

	if (r < 0 || r >= edit_rows || need_full)
		return;
	if (r < edit_rows - 1) {
		term_goto(edit_top + r, 1);
		term_delline();
		term_goto(edit_top + edit_rows - 1, 1);
		term_insline();
		for (i = r; i < edit_rows - 1; i++)
			rowdirty[i] = rowdirty[i + 1];
	}
	rowdirty[edit_rows - 1] = 1;
}

void scr_msg(const char *s)
{
	str_copy(msg, s, sizeof msg);
	status_dirty = 1;
}

void scr_clear_msg(void)
{
	if (msg[0]) {
		msg[0] = 0;
		status_dirty = 1;
	}
}

void scr_set_help(int mode)
{
	if (mode != help_mode) {
		help_mode = mode;
		help_dirty = 1;
	}
}

/* ---- columns ---------------------------------------------------------- */

/* Display column (0-based) of byte index idx; tabs are 8 wide. */
long scr_col_of(Line *l, long idx)
{
	long i, col = 0;

	if (idx > l->len)
		idx = l->len;
	for (i = 0; i < idx; i++) {
		if (l->text[i] == '\t')
			col = (col | 7) + 1;
		else
			col++;
	}
	return col;
}

/* Byte index whose display column is the closest one not beyond col. */
long scr_idx_of(Line *l, long col)
{
	long i, c = 0;

	for (i = 0; i < l->len; i++) {
		long w = (l->text[i] == '\t') ? 8 - (c & 7) : 1;
		if (c + w > col)
			break;
		c += w;
	}
	return i;
}

/* First display column shown for the cursor line, given the cursor's
 * column: 0 until the cursor would reach the right edge, then the line
 * moves sideways in chunks. */
static long page_start(long col)
{
	long w = term_cols, chunk = w - 8;

	if (col < w - 1)
		return 0;
	return ((col - (w - 1)) / chunk + 1) * chunk;
}

/* ---- drawing ---------------------------------------------------------- */

/* The bottom-right cell of the terminal is never written: on some
 * terminals that scrolls the screen. */
static int row_width(int row)
{
	return row == term_rows ? term_cols - 1 : term_cols;
}

static void draw_text_row(Line *l, int row, long hstart)
{
	int w = row_width(row), n = 0, more = 0, i;
	long col = 0, k;

	if (l) {
		for (k = 0; k < l->len; k++) {
			uchar c = (uchar)l->text[k];
			int cnt = 1, ch = c, r = 0;

			if (c == '\t') {
				cnt = 8 - (int)(col & 7);
				ch = ' ';
			} else if (c < 0x20) {
				ch = c + '@';
				r = 1;
			} else if (c == 0x7f) {
				ch = '?';
				r = 1;
			} else if (c >= 0x80 && c < 0xa0) {
				ch = c - 0x80 + '@';
				r = 1;
			}
			while (cnt--) {
				if (col >= hstart) {
					if (n >= w) {
						more = 1;
						goto done;
					}
					cell[n] = (char)ch;
					crev[n] = (uchar)r;
					n++;
				}
				col++;
			}
		}
	}
done:
	if (hstart > 0 && n > 0) {
		cell[0] = '$';
		crev[0] = 0;
	}
	if (more) {
		cell[w - 1] = '$';
		crev[w - 1] = 0;
	}
	term_goto(row, 1);
	for (i = 0; i < n; i++) {
		term_rev(crev[i]);
		term_putc(cell[i]);
	}
	term_rev(0);
	if (n < w)
		term_clreol();
}

/* One full-width reverse-video bar: left, centre and right text. */
static void draw_bar(int row, const char *left, const char *mid,
                     const char *right)
{
	int w = row_width(row), i, n, start;

	for (i = 0; i < w; i++)
		cell[i] = ' ';
	for (i = 0; left[i] && i < w; i++)
		cell[i] = left[i];
	n = (int)strlen(mid);
	start = (w - n) / 2;
	if (start < i + 2)
		start = i + 2;
	for (i = 0; mid[i] && start + i < w; i++)
		cell[start + i] = mid[i];
	n = (int)strlen(right);
	if (n < w)
		for (i = 0; i < n; i++)
			cell[w - n + i] = right[i];
	term_goto(row, 1);
	term_rev(1);
	for (i = 0; i < w; i++) {
		uchar c = (uchar)cell[i];
		term_putc((c < 0x20 || (c >= 0x7f && c < 0xa0)) ? '?' : c);
	}
	term_rev(0);
}

static void draw_title(void)
{
	static char mid[280];

	sb_begin(mid, sizeof mid);
	if (filename[0]) {
		sb_s("File: ");
		sb_s(filename);
	} else {
		sb_s("New Buffer");
	}
	draw_bar(1, "  " AMINO_NAME " " AMINO_VERSION, mid,
	         modified ? "Modified  " : "");
}

static void draw_status(void)
{
	int w = row_width(status_row), n, start, i;

	term_goto(status_row, 1);
	term_clreol();
	if (!msg[0])
		return;
	n = (int)strlen(msg) + 4;               /* "[ " msg " ]" */
	if (n > w)
		n = w;
	start = (w - n) / 2;
	term_goto(status_row, start + 1);
	term_rev(1);
	if (n >= 4) {
		term_puts("[ ");
		for (i = 0; i < n - 4; i++) {
			uchar c = (uchar)msg[i];
			term_putc((c < 0x20 || (c >= 0x7f && c < 0xa0)) ? '?' : c);
		}
		term_puts(" ]");
	}
	term_rev(0);
}

struct helpent { const char *key, *text; };

/* Entries are listed column by column: top row, bottom row, ... */
static const struct helpent help_main[] = {
	{ "^G", "Get Help" },  { "^X", "Exit" },
	{ "^O", "Write Out" }, { "^\\", "Replace" },
	{ "^R", "Read File" }, { "^W", "Where Is" },
	{ "^Y", "Prev Page" }, { "^V", "Next Page" },
	{ "^K", "Cut Text" },  { "^U", "Paste Text" },
	{ "^C", "Cur Pos" },   { "^_", "Go To Line" },
	{ 0, 0 }
};
static const struct helpent help_prompt[] = {
	{ "Enter", "Accept" }, { "^C", "Cancel" }, { 0, 0 }
};
static const struct helpent help_yesno[] = {
	{ " Y", "Yes" }, { " N", "No" }, { "^C", "Cancel" }, { 0, 0 }
};
static const struct helpent help_yesnoall[] = {
	{ " Y", "Yes" }, { " N", "No" }, { " A", "All" }, { "^C", "Cancel" },
	{ 0, 0 }
};
static const struct helpent help_view[] = {
	{ "^Y", "Prev Page" }, { "^V", "Next Page" },
	{ "^X", "Close Help" }, { 0, 0 }
};

static void draw_help(void)
{
	const struct helpent *tab;
	int count = 0, ncols, itemw, r, c;

	if (!help_row)
		return;
	switch (help_mode) {
	case HELP_PROMPT:   tab = help_prompt;   break;
	case HELP_YESNO:    tab = help_yesno;    break;
	case HELP_YESNOALL: tab = help_yesnoall; break;
	case HELP_VIEW:     tab = help_view;     break;
	default:            tab = help_main;     break;
	}
	while (tab[count].key)
		count++;
	ncols = term_cols / 13;
	if (ncols > 6) ncols = 6;
	if (ncols < 1) ncols = 1;
	itemw = term_cols / ncols;

	for (r = 0; r < 2; r++) {
		term_goto(help_row + r, 1);
		for (c = 0; c < ncols; c++) {
			int e = c * 2 + r, used, room, i;
			const char *t;

			if (e >= count)
				break;
			term_rev(1);
			term_puts(tab[e].key);
			term_rev(0);
			term_putc(' ');
			used = (int)strlen(tab[e].key) + 1;
			room = itemw - used - 1;
			t = tab[e].text;
			for (i = 0; t[i] && i < room; i++)
				term_putc(t[i]);
			used += i;
			if (c < ncols - 1 && (c + 1) * 2 + r < count)
				for (; used < itemw; used++)
					term_putc(' ');
		}
		term_clreol();
	}
}

void scr_refresh(void)
{
	long col, h;
	int i, any = 0;
	Line *l;

	if (echoed) {
		echoed = 0;
		term_flush();
		return;
	}

	/* keep the cursor line inside the window */
	if (cur_no < top_no) {
		long d = top_no - cur_no;

		if (d <= 2 && !need_full) {
			while (d--) {
				top = top->prev;
				top_no--;
				scr_insrow(0);
			}
		} else {
			goto recentre;
		}
	} else if (cur_no >= top_no + edit_rows) {
		long d = cur_no - (top_no + edit_rows - 1);

		if (d <= 2 && !need_full) {
			while (d--) {
				top = top->next;
				top_no++;
				scr_delrow(0);
			}
		} else {
recentre:
			top = cur;
			top_no = cur_no;
			for (i = 0; i < edit_rows / 2 && top->prev; i++) {
				top = top->prev;
				top_no--;
			}
			scr_dirty_all();
		}
	}

	/* sideways shift of the cursor line */
	col = scr_col_of(cur, cx);
	h = page_start(col);
	if (hs_line != cur || hs != h) {
		if (hs != 0) {
			/* un-shift wherever the old line is now */
			for (i = 0, l = top; i < edit_rows && l; i++, l = l->next)
				if (l == hs_line)
					rowdirty[i] = 1;
		}
		if (h != 0)
			scr_row_dirty((int)(cur_no - top_no));
		hs_line = cur;
		hs = h;
	}

	if (need_full) {
		term_cursor(0);
		term_goto(1, 1);
		term_clrbelow();
		scr_dirty_all();
		title_dirty = status_dirty = help_dirty = 1;
		need_full = 0;
		any = 1;
	}
	for (i = 0; i < edit_rows; i++)
		if (rowdirty[i])
			any = 1;
	if (any || title_dirty || status_dirty || help_dirty)
		term_cursor(0);

	if (title_dirty) {
		draw_title();
		title_dirty = 0;
	}
	for (i = 0, l = top; i < edit_rows; i++) {
		if (rowdirty[i]) {
			draw_text_row(l, edit_top + i, l == cur ? hs : 0);
			rowdirty[i] = 0;
		}
		if (l)
			l = l->next;
	}
	if (status_dirty) {
		draw_status();
		status_dirty = 0;
	}
	if (help_dirty) {
		draw_help();
		help_dirty = 0;
	}

	term_goto(edit_top + (int)(cur_no - top_no), (int)(col - hs) + 1);
	term_cursor(1);
	term_flush();
}

/* Fast path for plain typing at the end of a line: if the screen is
 * otherwise up to date, just send the character. Returns 1 if it did. */
int scr_echo(int c)
{
	int i;

	if (need_full || title_dirty || status_dirty || help_dirty)
		return 0;
	if (hs != 0 || hs_line != cur || cx != cur->len)
		return 0;
	if (c < 0x20 || (c >= 0x7f && c < 0xa0))
		return 0;
	if (scr_col_of(cur, cx) >= term_cols - 1)
		return 0;
	for (i = 0; i < edit_rows; i++)
		if (rowdirty[i])
			return 0;
	term_putc(c);
	echoed = 1;
	return 1;
}

/* Leave the editor: clear the status/help area and park the cursor there
 * so the Shell prompt reappears right under the text. */
void scr_leave(void)
{
	term_rev(0);
	term_goto(status_row, 1);
	term_clrbelow();
}

/* ---- prompts ---------------------------------------------------------- */

static void draw_prompt(const char *label, const char *buf, int len, int pos)
{
	int w = row_width(status_row), lab = (int)strlen(label);
	int avail, start = 0, i;

	if (lab > w - 6)
		lab = w - 6;
	if (lab < 0)
		lab = 0;
	avail = w - lab - 1;
	if (pos >= avail)
		start = pos - avail + 1;
	term_cursor(0);
	term_goto(status_row, 1);
	term_rev(1);
	for (i = 0; i < lab; i++)
		term_putc(label[i]);
	for (i = start; i < len && i - start < avail; i++) {
		uchar c = (uchar)buf[i];
		term_putc((c < 0x20 || (c >= 0x7f && c < 0xa0)) ? '?' : c);
	}
	term_rev(0);
	term_clreol();
	term_goto(status_row, lab + pos - start + 1);
	term_cursor(1);
	term_flush();
}

/* Edit a line of text on the status row. buf holds the initial text.
 * Returns 1 on Enter, 0 on cancel. */
int prompt_text(const char *label, char *buf, int max)
{
	int len = (int)strlen(buf), pos = len, k, ret = -1;

	scr_set_help(HELP_PROMPT);
	scr_refresh();
	while (ret < 0) {
		draw_prompt(label, buf, len, pos);
		k = term_getkey(-1);
		switch (k) {
		case '\r': case '\n':
			ret = 1;
			break;
		case K_EOF:
			got_eof = 1;
			ret = 0;
			break;
		case CTRL('C'):
			ret = 0;
			break;
		case K_RESIZE:
			scr_layout();
			scr_refresh();
			break;
		case CTRL('L'):
			scr_full();
			scr_refresh();
			break;
		case K_LEFT: case CTRL('B'):
			if (pos > 0) pos--;
			break;
		case K_RIGHT: case CTRL('F'):
			if (pos < len) pos++;
			break;
		case K_HOME: case CTRL('A'):
			pos = 0;
			break;
		case K_END: case CTRL('E'):
			pos = len;
			break;
		case K_BS:
			if (pos > 0) {
				memmove(buf + pos - 1, buf + pos, len - pos);
				pos--;
				len--;
			}
			break;
		case K_DEL: case CTRL('D'):
			if (pos < len) {
				memmove(buf + pos, buf + pos + 1, len - pos - 1);
				len--;
			}
			break;
		default:
			if (((k >= 0x20 && k < 0x7f) || (k >= 0xa0 && k <= 0xff))
			    && len < max - 1) {
				memmove(buf + pos + 1, buf + pos, len - pos);
				buf[pos++] = (char)k;
				len++;
			}
			break;
		}
		buf[len] = 0;
	}
	scr_set_help(HELP_MAIN);
	status_dirty = 1;
	return ret;
}

/* Returns 1 = yes, 0 = no, 2 = all (only if allowed), -1 = cancel. */
int prompt_yesno(const char *label, int allow_all)
{
	int k, ret = -2;

	scr_set_help(allow_all ? HELP_YESNOALL : HELP_YESNO);
	scr_refresh();
	while (ret == -2) {
		draw_prompt(label, "", 0, 0);
		k = term_getkey(-1);
		switch (k) {
		case 'y': case 'Y': ret = 1; break;
		case 'n': case 'N': ret = 0; break;
		case 'a': case 'A':
			if (allow_all) ret = 2;
			break;
		case CTRL('C'): ret = -1; break;
		case K_EOF:
			got_eof = 1;
			ret = -1;
			break;
		case K_RESIZE:
			scr_layout();
			scr_refresh();
			break;
		case CTRL('L'):
			scr_full();
			scr_refresh();
			break;
		}
	}
	scr_set_help(HELP_MAIN);
	status_dirty = 1;
	return ret;
}

/* ---- help viewer ------------------------------------------------------ */

static const char *const help_text[] = {
	AMINO_NAME " " AMINO_VERSION " - a small nano-style editor for the Amiga Shell",
	AMINO_URL,
	"",
	"^X means: hold Ctrl and press X.  \"Esc X\" means: press Esc, let",
	"go, then press X.",
	"",
	"  ^G  F1  Help    This help text",
	"  ^X  F2          Exit (asks to save a modified buffer)",
	"  ^O  F3          Write the buffer to a file",
	"  ^R  F5          Insert another file at the cursor",
	"",
	"  ^W  F6          Search (not case sensitive)",
	"  Esc W           Search again",
	"  ^\\  Esc R       Search and replace",
	"  ^_  Esc G       Go to line (line or line,column)",
	"  ^C  F11         Show cursor position",
	"",
	"  ^K  F9          Cut the current line into the cut buffer",
	"  Esc 6           Copy the current line into the cut buffer",
	"  ^U  F10         Paste the cut buffer at the cursor",
	"                  (several ^K or Esc 6 in a row collect lines)",
	"",
	"  ^Y  F7   Shift-Up      Previous page",
	"  ^V  F8   Shift-Down    Next page",
	"  ^A       Shift-Left    Start of line",
	"  ^E       Shift-Right   End of line",
	"  ^P ^N ^B ^F            Up, down, back, forward (as cursor keys)",
	"  Esc \\                  First line of the file",
	"  Esc /                  Last line of the file",
	"",
	"  ^D  Del         Delete the character under the cursor",
	"  ^H  Backspace   Delete the character before the cursor",
	"  ^L              Redraw the screen and re-read the window size",
	"",
	"  Enter           New line, indented like the current one",
	"  Esc I           Auto indent on/off (turn it off before pasting",
	"                  indented text into the terminal)",
	"  Esc }           Indent the current line by one tab",
	"  Esc {  Shift-Tab       Unindent the current line by one tab stop",
	"",
	"A \"$\" at the edge of a row means the line continues off screen.",
	"",
	"Text is ISO Latin-1. The window size is detected automatically and",
	"followed when a Shell window is resized. On a serial terminal the",
	"size is asked once at startup; press ^L after resizing it, or fix",
	"the size with the ROWS and COLS arguments or the AMINOSIZE",
	"environment variable (for example: setenv AMINOSIZE 80x24).",
	0
};

void scr_help_viewer(void)
{
	int total = 0, topl = 0, i, k, done = 0, redraw = 1, page;
	static Line fake;

	while (help_text[total])
		total++;
	help_mode = HELP_VIEW;
	while (!done) {
		page = edit_rows + 1;       /* the status row shows text too */
		if (topl > total - page) topl = total - page;
		if (topl < 0) topl = 0;
		if (redraw) {
			term_cursor(0);
			term_goto(1, 1);
			term_clrbelow();
			draw_bar(1, "  " AMINO_NAME " " AMINO_VERSION, "Help", "");
			for (i = 0; i < page && topl + i < total; i++) {
				fake.text = (char *)help_text[topl + i];
				fake.len = (long)strlen(fake.text);
				draw_text_row(&fake, edit_top + i, 0);
			}
			draw_help();
			term_goto(status_row, 1);
			term_cursor(1);
			term_flush();
			redraw = 0;
		}
		k = term_getkey(-1);
		redraw = 1;
		switch (k) {
		case K_UP: case CTRL('P'):   topl--; break;
		case K_DOWN: case CTRL('N'): topl++; break;
		case K_PGUP: case CTRL('Y'): case K_F7: topl -= page - 1; break;
		case K_PGDN: case CTRL('V'): case K_F8: case ' ':
			topl += page - 1;
			break;
		case K_RESIZE: scr_layout(); break;
		case CTRL('L'): break;
		case K_EOF:
			got_eof = 1;
			done = 1;
			break;
		case CTRL('X'): case CTRL('C'): case CTRL('G'): case K_F2:
		case 'q': case 'Q': case '\r': case '\n':
			done = 1;
			break;
		default:
			redraw = 0;
			break;
		}
	}
	help_mode = HELP_MAIN;
	scr_full();
}
