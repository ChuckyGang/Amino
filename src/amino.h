/* Amino - a small nano-style text editor for the AmigaOS Shell.
 *
 * Shared declarations. Everything except sys_amiga.c is plain portable C
 * with no AmigaOS includes, so the same editor core also builds as a host
 * binary (host/sys_posix.c) for testing.
 */
#ifndef AMINO_H
#define AMINO_H

#define AMINO_NAME    "Amino"
#define AMINO_VERSION "0.3"
#define AMINO_DATE    "24.12.2026"
#define AMINO_URL     "https://github.com/ChuckyGang/Amino"

#ifdef AMINO_HOST
#include <string.h>
#else
unsigned long strlen(const char *);
void *memcpy(void *, const void *, unsigned long);
void *memmove(void *, const void *, unsigned long);
void *memset(void *, int, unsigned long);
#endif

typedef unsigned char uchar;

/* ---- platform layer (sys_amiga.c / host/sys_posix.c) ------------------ */

#define SYS_READ  0
#define SYS_WRITE 1

void *sys_alloc(unsigned long n);
void  sys_free(void *p);
/* Read one byte from the console. timeout_us < 0 blocks.
 * Returns 0..255, -1 on timeout, -2 on end of file / error. */
int   sys_con_read(long timeout_us);
void  sys_con_write(const char *p, long n);
long  sys_open(const char *name, int mode);     /* 0 = failed */
long  sys_read(long fh, void *buf, long n);
long  sys_write(long fh, const void *buf, long n);
void  sys_close(long fh);
int   sys_noent(void);                 /* last sys_open failed: no such file */
void  sys_errstr(char *buf, int n);    /* text for the last I/O error */
int   sys_exists(const char *name);
int   sys_getenv(const char *name, char *buf, int n);  /* 1 = found */

/* ---- keys ------------------------------------------------------------- */

#undef CTRL
#define CTRL(c) ((c) & 0x1f)
#define K_META  0x2000          /* Esc prefix; OR'ed with a lower-case char */

enum {
	K_NONE = 0x1000, K_TIMEOUT, K_EOF, K_RESIZE,
	K_UP, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN,
	K_DEL, K_BS, K_INS, K_HELP, K_BTAB,
	K_F1, K_F2, K_F3, K_F4, K_F5, K_F6, K_F7, K_F8, K_F9, K_F10,
	K_F11, K_F12
};

/* ---- term.c ----------------------------------------------------------- */

#define MAXROWS 250
#define MAXCOLS 500

extern int term_rows, term_cols;
extern int term_amiga;          /* 1 = talking to an Amiga console window */

void term_init(int force_rows, int force_cols);
void term_exit(void);
int  term_getkey(long timeout_us);
void term_requery(void);
void term_flush(void);
void term_putc(int c);
void term_puts(const char *s);
void term_goto(int row, int col);       /* 1-based */
void term_clreol(void);
void term_clrbelow(void);
void term_rev(int on);
void term_cursor(int on);
void term_insline(void);
void term_delline(void);

/* ---- buf.c ------------------------------------------------------------ */

typedef struct Line {
	struct Line *prev, *next;
	char *text;                 /* not NUL-terminated; NULL when cap == 0 */
	long  len, cap;
} Line;

extern Line *first, *last, *cur, *top;
extern long  nlines, cur_no, top_no, cx;
extern char  io_err[];

#define LOAD_OK    0
#define LOAD_NEW   1
#define LOAD_ERR   2
#define LOAD_NOMEM 3

int   buf_init(void);
void  buf_free(void);
int   line_insert(Line *l, long pos, const char *p, long n);
void  line_delete(Line *l, long pos, long n);
Line *line_split(Line *l, long pos);
int   line_join(Line *l);
void  line_remove(Line *l);
int   buf_insert_text(const char *p, long n);
int   buf_load(const char *name, long *added);
int   buf_save(const char *name, long *count);

/* bounded string builder */
void  sb_begin(char *buf, int size);
void  sb_s(const char *s);
void  sb_n(long n);
void  str_copy(char *d, const char *s, int size);
int   str_equal(const char *a, const char *b);

/* ---- screen.c --------------------------------------------------------- */

#define HELP_MAIN     0
#define HELP_PROMPT   1
#define HELP_YESNO    2
#define HELP_YESNOALL 3
#define HELP_VIEW     4

extern int edit_rows;

void scr_layout(void);
void scr_full(void);
void scr_refresh(void);
void scr_leave(void);
void scr_row_dirty(int r);
void scr_dirty_all(void);
void scr_title_dirty(void);
void scr_insrow(int r);
void scr_delrow(int r);
int  scr_echo(int c);
void scr_msg(const char *s);
void scr_clear_msg(void);
void scr_set_help(int mode);
long scr_col_of(Line *l, long idx);
long scr_idx_of(Line *l, long col);
int  prompt_text(const char *label, char *buf, int max);
int  prompt_yesno(const char *label, int allow_all);
void scr_help_viewer(void);

/* ---- edit.c ----------------------------------------------------------- */

extern int  modified;
extern int  got_eof;
extern char filename[256];

int amino_main(const char *file, int rows, int cols);

#endif
