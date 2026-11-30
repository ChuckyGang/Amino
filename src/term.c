/* Amino - terminal layer.
 *
 * All screen output and key input goes through here. Output uses 7-bit
 * "ESC [" sequences that both the Amiga console.device and VT100/ANSI
 * terminals understand. Input accepts the Amiga console's 8-bit CSI
 * ($9B) sequences as well as "ESC [" / "ESC O" ones from a remote
 * terminal, so the same binary works in a Shell window and over AUX:.
 */
#include "amino.h"

int term_rows = 24, term_cols = 80;
int term_amiga = 0;

static int  forced_rows, forced_cols;
static int  probe_pending;      /* a cursor-position size probe is out */
static int  size_replies;       /* count of size answers received */
static int  rev_state;
static char obuf[1024];
static int  olen;

#define SEQ_TIMEOUT 250000L     /* max gap inside an escape sequence */

void term_flush(void)
{
	if (olen) {
		sys_con_write(obuf, olen);
		olen = 0;
	}
}

void term_putc(int c)
{
	if (olen == (int)sizeof obuf)
		term_flush();
	obuf[olen++] = (char)c;
}

void term_puts(const char *s)
{
	while (*s)
		term_putc(*s++);
}

static void term_num(long n)
{
	char t[12];
	int i = 0;

	if (n < 0)
		n = 0;
	do {
		t[i++] = (char)('0' + n % 10);
		n /= 10;
	} while (n);
	while (i)
		term_putc(t[--i]);
}

void term_goto(int row, int col)
{
	term_puts("\033[");
	term_num(row);
	term_putc(';');
	term_num(col);
	term_putc('H');
}

void term_clreol(void)   { term_puts("\033[K"); }
void term_clrbelow(void) { term_puts("\033[J"); }
void term_insline(void)  { term_puts("\033[L"); }
void term_delline(void)  { term_puts("\033[M"); }

void term_rev(int on)
{
	if (on != rev_state) {
		term_puts(on ? "\033[7m" : "\033[0m");
		rev_state = on;
	}
}

void term_cursor(int on)
{
	if (term_amiga)
		term_puts(on ? "\033[ p" : "\033[0 p");
	else
		term_puts(on ? "\033[?25h" : "\033[?25l");
}

/* Returns 1 if the usable size changed. */
static int set_size(long r, long c)
{
	int oldr = term_rows, oldc = term_cols;

	if (forced_rows > 0) r = forced_rows;
	if (forced_cols > 0) c = forced_cols;
	if (r < 3) r = 3;
	if (r > MAXROWS) r = MAXROWS;
	if (c < 10) c = 10;
	if (c > MAXCOLS) c = MAXCOLS;
	term_rows = (int)r;
	term_cols = (int)c;
	return term_rows != oldr || term_cols != oldc;
}

static int rdbyte(long timeout)
{
	term_flush();
	return sys_con_read(timeout);
}

/* Parse the rest of a control sequence. amiga_intro is 1 when it was
 * introduced by the single byte $9B (only the Amiga console does that),
 * which is how the two conflicting "CSI n ~" key tables are told apart. */
static int parse_csi(int amiga_intro)
{
	long p[8];
	int idx = 0, priv = 0, inter = 0, c, i;

	for (i = 0; i < 8; i++)
		p[i] = 0;
	for (;;) {
		c = rdbyte(SEQ_TIMEOUT);
		if (c == -2) return K_EOF;
		if (c < 0)   return K_NONE;
		if (c >= '0' && c <= '9') {
			if (idx < 8 && p[idx] < 100000)
				p[idx] = p[idx] * 10 + (c - '0');
		} else if (c == ';') {
			idx++;
		} else if (c >= 0x3c && c <= 0x3f) {
			priv = c;
		} else if (c >= 0x20 && c <= 0x2f) {
			inter = c;
		} else {
			break;
		}
	}

	switch (c) {
	case 'A':
		return inter == ' ' ? K_HOME : K_UP;    /* CSI SP A = shift-left */
	case 'B': return K_DOWN;
	case 'C': return K_RIGHT;
	case 'D': return K_LEFT;
	case '@':
		return inter == ' ' ? K_END : K_NONE;   /* CSI SP @ = shift-right */
	case 'T': return K_PGUP;                    /* shift-up */
	case 'S': return K_PGDN;                    /* shift-down */
	case 'H': return K_HOME;
	case 'F': return K_END;
	case 'Z': return K_BTAB;                   /* shift-tab */
	case '~':
		if (priv == '?')
			return K_HELP;
		if (amiga_intro) {
			if (p[0] <= 9)  return K_F1 + (int)p[0];
			if (p[0] <= 19) return K_F1 + (int)p[0] - 10;
			switch (p[0]) {
			case 20: return K_F11;
			case 21: return K_F12;
			case 40: return K_INS;
			case 41: return K_PGUP;
			case 42: return K_PGDN;
			case 44: return K_HOME;
			case 45: return K_END;
			}
			return K_NONE;
		}
		switch (p[0]) {
		case 1: case 7: return K_HOME;
		case 2:         return K_INS;
		case 3:         return K_DEL;
		case 4: case 8: return K_END;
		case 5:         return K_PGUP;
		case 6:         return K_PGDN;
		case 11: case 12: case 13: case 14: case 15:
			return K_F1 + (int)p[0] - 11;
		case 17: case 18: case 19: case 20: case 21:
			return K_F6 + (int)p[0] - 17;
		case 23: return K_F11;
		case 24: return K_F12;
		}
		return K_NONE;
	case 'r':
		/* Amiga window bounds report: CSI 1;1;rows;cols SP r */
		if (inter == ' ' && p[2] > 0 && p[3] > 0) {
			term_amiga = 1;
			size_replies++;
			return set_size(p[2], p[3]) ? K_RESIZE : K_NONE;
		}
		return K_NONE;
	case 'R':
		/* cursor position report answering our 999;999 probe */
		if (probe_pending && p[0] >= 3 && p[1] >= 10) {
			probe_pending = 0;
			size_replies++;
			return set_size(p[0], p[1]) ? K_RESIZE : K_NONE;
		}
		return K_NONE;
	case '|':
		/* Amiga raw input event; class 12 = window was resized */
		if (p[0] == 12) {
			term_puts("\033[0 q");
			term_flush();
		}
		return K_NONE;
	}
	return K_NONE;
}

static int parse_ss3(void)
{
	int c = rdbyte(SEQ_TIMEOUT);

	switch (c) {
	case -2:  return K_EOF;
	case 'A': return K_UP;
	case 'B': return K_DOWN;
	case 'C': return K_RIGHT;
	case 'D': return K_LEFT;
	case 'H': return K_HOME;
	case 'F': return K_END;
	case 'M': return '\r';
	case 'P': return K_F1;
	case 'Q': return K_F2;
	case 'R': return K_F3;
	case 'S': return K_F4;
	}
	return K_NONE;
}

static int getkey1(long timeout)
{
	int c = rdbyte(timeout);

	if (c == -1) return K_TIMEOUT;
	if (c == -2) return K_EOF;
	if (c == 0x9b)
		return parse_csi(1);
	if (c == 0x1b) {
		c = rdbyte(SEQ_TIMEOUT);
		if (c == -2)  return K_EOF;
		if (c == '[') return parse_csi(0);
		if (c == 'O') return parse_ss3();
		if (c == -1) {
			/* Esc on its own: the next key is a Meta key */
			c = term_getkey(-1);
			if (c >= 0x100)
				return c;
		}
		if (c == 0x1b)
			return K_NONE;
		if (c >= 'A' && c <= 'Z')
			c += 32;
		return K_META | c;
	}
	if (c == 0x7f)
		return term_amiga ? K_DEL : K_BS;
	if (c == 0x08)
		return K_BS;
	if (c >= 0x80 && c < 0xa0)
		return K_NONE;
	return c;
}

/* timeout_us < 0: block until a real key. Otherwise may return
 * K_TIMEOUT, or K_NONE for input that was consumed but means nothing. */
int term_getkey(long timeout_us)
{
	for (;;) {
		int k = getkey1(timeout_us);
		if (k != K_NONE || timeout_us >= 0)
			return k;
	}
}

static int wait_size(long timeout)
{
	int before = size_replies;

	for (;;) {
		int k = getkey1(timeout);
		if (size_replies != before)
			return 1;
		if (k == K_TIMEOUT || k == K_EOF)
			return 0;
	}
}

/* Ask the terminal for its size again (answer arrives as K_RESIZE). */
void term_requery(void)
{
	if (term_amiga) {
		term_puts("\033[0 q");
	} else if (!(forced_rows > 0 && forced_cols > 0)) {
		probe_pending = 1;
		term_puts("\033[999;999H\033[6n");
	}
	term_flush();
}

void term_init(int force_rows, int force_cols)
{
	forced_rows = force_rows;
	forced_cols = force_cols;
	set_size(24, 80);

	/* 1: Amiga console "window status request". Also tells us whether
	 *    we are on a real console window at all. */
	term_puts("\033[0 q");
	if (!wait_size(400000L) && !(forced_rows > 0 && forced_cols > 0)) {
		/* 2: generic terminal - park the cursor far bottom-right and
		 *    ask where it ended up. */
		probe_pending = 1;
		term_puts("\033[999;999H\033[6n");
		wait_size(1000000L);
		probe_pending = 0;
	}
	if (term_amiga)
		term_puts("\033[12{");      /* report window resizes */
	term_puts("\033[?7l");          /* no auto-wrap */
	rev_state = 1;
	term_rev(0);
}

void term_exit(void)
{
	if (term_amiga)
		term_puts("\033[12}");
	term_puts("\033[?7h");
	rev_state = 1;
	term_rev(0);
	term_cursor(1);
	term_flush();
}
