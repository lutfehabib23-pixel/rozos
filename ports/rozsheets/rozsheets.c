/* rozsheets - a spreadsheet for rozOS (phase 3)
 *
 * Author: Abu Hurairah
 *
 * An Excel-like grid of 1000 rows x 52 columns (A..AZ) per worksheet, stored sparsely (an empty
 * cell costs only one NULL pointer). Cells hold numbers, text, TRUE/FALSE or formulas.
 *
 * Phase 1 features (all kept):
 *   - grid with column letters, row numbers, scrolling, mouse and keyboard selection
 *   - cell editing in the cell and in the formula bar, name box ("Go to")
 *   - formula engine: + - * / ^ & % = <> < > <= >=, cell refs ($A$1), ranges (A1:B9),
 *     SUM AVERAGE MIN MAX COUNT COUNTA IF AND OR NOT ROUND ABS SQRT POWER MOD INT LEN
 *     UPPER LOWER CONCAT LEFT RIGHT MID TODAY NOW SUMIF COUNTIF VLOOKUP
 *     (+ IFERROR TRIM CONCATENATE PI), errors #DIV/0! #REF! #NAME? #VALUE! #NUM! #N/A #CIRC!
 *   - recalculation with dependency handling (each cell is computed once, after the cells it
 *     uses) and circular-reference detection
 *   - cut / copy / paste (relative references move with the formula), fill down / right,
 *     undo / redo, insert / delete rows and columns (formulas are fixed up), column width
 *     and row height (mouse drag, double-click to autofit, or the Sheet menu)
 *   - files: .rsh (rozsheets own text format, below), CSV import and export
 *
 * Phase 2 features:
 *   - workbook with up to 64 worksheets: create, switch, rename, delete, move, tab colour;
 *     references to other sheets (Sheet2!A1, 'My data'!A1:B9) that follow renames
 *   - ribbon with tabs (File Home Insert Formulas Data View Help) and grouped tools with icons,
 *     quick access bar with AutoSave, formula bar with name box, cancel / enter / fx and expand
 *   - cell formatting: font, size, bold, italic, underline, text and fill colour, borders,
 *     alignment, wrap, number formats (number, comma, currency, percent, scientific, date,
 *     time, text), decimals, cell styles, format as table, conditional formatting, format painter
 *   - right-click menus for cells, row / column headers and sheet tabs
 *   - sheet bar with tab navigation, status bar with mode, Sum / Average / Count and zoom
 *   - fill handle, AutoSum, sort, remove duplicates, find / replace, hide / unhide rows and
 *     columns, freeze panes, gridlines / headings / formula bar on or off, zoom 50..200 %
 *   - opening .xlsx workbooks (sheets, values, formulas incl. shared formulas, basic styles,
 *     column widths, row heights, freeze panes); formulas that use functions rozsheets does
 *     not have keep the value Excel saved
 *
 * Phase 3 features:
 *   - functions HLOOKUP, INDEX, MATCH, XLOOKUP, COUNTIFS, SUMIFS, AVERAGEIFS, FILTER; VLOOKUP,
 *     HLOOKUP and MATCH take * and ? wildcards in exact text lookups
 *   - spilled results (as in Excel 365): a formula whose result is a block of values (FILTER,
 *     INDEX with row or column 0, XLOOKUP returning several cells) fills the cells right and below
 *     it; other formulas can use those cells. #SPILL! when something is in the way, #CALC! when
 *     FILTER finds nothing. Only the formula is saved, so .rsh files keep their format.
 *   - FILTER conditions work value by value over ranges: B2:B9>10, (C2:C9="East")*(B2:B9>5)
 *     (* = and, + = or)
 *   - wrap text: Alt+Enter line breaks, long words broken to fit, row height fitted to wrapped
 *     text (rows sized by hand stay), double-click a row border to fit the row
 *   - .xlsx: dynamic-array formulas (_xlfn._xlws.FILTER ...) are calculated, not just kept
 *
 * .rsh format (UTF-8, line by line):

 *   rozsheets 2          (version 1 files - one sheet, no "s" lines - still open)
 *   s NAME               starts a worksheet; the lines below belong to it
 *   w COL WIDTH          column width in pixels (only non-default), COL starts at 0
 *   h ROW HEIGHT [a]     row height in pixels (only non-default), ROW starts at 0; "a" (phase 3):
 *                        the height was fitted to wrapped text (else set by hand, kept as it is)
 *   c ROW COL TEXT       a cell, TEXT exactly as typed (\\ and \n are escaped)
 *   f ROW COL B I U HA VA WR NF DEC BRD FONT SIZE FG BG   cell format (FG/BG hex, 0 = default)
 *   x r ROW | x c COL    hidden row / column
 *   v CR CC AR AC ER EC SR SC FR FC ZOOM GRID   view of the sheet (cursor, scroll, frozen panes)
 *   t RRGGBB             tab colour
 *   k R1 C1 R2 C2 OP A B FG BG BOLD TEXT   conditional formatting rule
 *   a N                  the active sheet
 *
 * rozOS package (rozsheets 2.0.1): icons, arrows, circles and the AutoSave switch are drawn smooth
 * (anti-aliased, like rozMail) and letters in icons use a font of the icon's size.
 *
 * Build (rozOS):  tcc rozsheets.c -lrozui -lrozgfx -lz -lm -o rozsheets     (or gcc, same)
 * Headless:       rozsheets -c IN OUT       convert .rsh / .csv / .xlsx -> .rsh / .csv, no window
 *                 rozsheets -T              engine self-test, no window */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <rozui.h>
#include <zlib.h>

#define RS_VERSION "0.3 (phase 3)"
#define RS_AUTHOR "Abu Hurairah"

#define MAXR 1000
#define MAXC 52
#define DEF_CW 84
#define DEF_RH 22
#define EBUF 1000

/* ================= small utilities ================= */

static void oom(void)
{
    fprintf(stderr, "rozsheets: out of memory\n");
    exit(1);
}

typedef struct { char *s; size_t n, cap; } SB;

static void sb_add(SB *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2 + 256;
        b->s = (char *)realloc(b->s, b->cap);
        if (!b->s) oom();
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = '\0';
}

static void sb_str(SB *b, const char *s) { sb_add(b, s, strlen(s)); }
static void sb_chr(SB *b, char c) { sb_add(b, &c, 1); }

static void sb_fmt(SB *b, const char *fmt, ...)
{
    char t[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof(t), fmt, ap);
    va_end(ap);
    sb_str(b, t);
}

static char *xstrdup(const char *s)
{
    char *d = strdup(s ? s : "");
    if (!d) oom();
    return d;
}

static int has_ext(const char *n, const char *e)
{
    size_t a = strlen(n), b = strlen(e);
    return a > b && !strcasecmp(n + a - b, e);
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static char *read_file(const char *p, size_t *len)
{
    FILE *f = fopen(p, "rb");
    char *b;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 64L * 1024 * 1024) { fclose(f); return NULL; }
    b = (char *)malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[n] = '\0'; *len = (size_t)n; }
    return b;
}

static int cli_mode;
static void report_error(const char *msg);

/* ================= values ================= */

/* V_ARR (phase 3): a block of values made while calculating (FILTER, INDEX, XLOOKUP, conditions
 * over ranges); a cell never keeps one - a formula whose result is a block spills it */
enum { V_EMPTY, V_NUM, V_STR, V_BOOL, V_ERR, V_ARR };
enum { E_NONE, E_DIV0, E_REF, E_NAME, E_VALUE, E_NUM, E_NA, E_CIRC, E_SPILL, E_CALC };
static const char *const err_names[] = { "", "#DIV/0!", "#REF!", "#NAME?", "#VALUE!", "#NUM!", "#N/A", "#CIRC!", "#SPILL!", "#CALC!" };
#define NERR 10

struct VArr;
/* fmt: 0 plain number, 1 date, 2 date and time (TODAY, NOW) */
typedef struct { int t, err, fmt; double n; const char *s; const struct VArr *a; } Val;
typedef struct VArr { int rows, cols; Val *v; } VArr;

static Val v_empty(void) { Val v; memset(&v, 0, sizeof(v)); return v; }
static Val v_num(double n) { Val v = v_empty(); v.t = V_NUM; v.n = n; return v; }
static Val v_bool(int b) { Val v = v_empty(); v.t = V_BOOL; v.n = b ? 1 : 0; return v; }
static Val v_str(const char *s) { Val v = v_empty(); v.t = V_STR; v.s = s; return v; }
static Val v_err(int e) { Val v = v_empty(); v.t = V_ERR; v.err = e; return v; }

/* scratch memory for strings made while calculating; emptied after every full recalculation
 * (cells copy the strings they keep) */
typedef struct ABlk { struct ABlk *next; size_t used, cap; char d[1]; } ABlk;
static ABlk *arena;

static char *a_alloc(size_t n)
{
    char *p;
    n = (n + 7) & ~(size_t)7;
    if (!arena || arena->used + n > arena->cap) {
        size_t cap = n > 65536 ? n : 65536;
        ABlk *b = (ABlk *)malloc(sizeof(ABlk) + cap);
        if (!b) oom();
        b->next = arena;
        b->used = 0;
        b->cap = cap;
        arena = b;
    }
    p = arena->d + arena->used;
    arena->used += n;
    return p;
}

static const char *a_str(const char *s, size_t n)
{
    char *p = a_alloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static void arena_reset(void)
{
    while (arena) {
        ABlk *n = arena->next;
        free(arena);
        arena = n;
    }
}

/* ================= column / cell names, references ================= */

static void col_name(int c, char *out)
{
    if (c < 26) { out[0] = (char)('A' + c); out[1] = 0; }
    else { out[0] = (char)('A' + c / 26 - 1); out[1] = (char)('A' + c % 26); out[2] = 0; }
}

static void cell_name(int r, int c, char *out)
{
    col_name(c, out);
    sprintf(out + strlen(out), "%d", r + 1);
}

typedef struct { int r, c, rabs, cabs; } Ref;

/* "[$]COL[$]ROW" at s. 0 = not a reference, 1 = good, 2 = looks like one but outside the sheet.
 * A name followed by '(' or more letters/digits is not a reference. */
static int parse_ref_at(const char *s, Ref *rf, int *len)
{
    const char *p = s;
    int cabs = 0, rabs = 0, col = 0, nl = 0;
    long row = 0;
    if (*p == '$') { cabs = 1; p++; }
    while (isalpha((unsigned char)*p)) {
        col = col * 26 + (toupper((unsigned char)*p) - 'A' + 1);
        nl++;
        p++;
        if (nl > 3) return 0;
    }
    if (nl == 0) return 0;
    if (*p == '$') { rabs = 1; p++; }
    if (!isdigit((unsigned char)*p)) return 0;
    while (isdigit((unsigned char)*p)) {
        row = row * 10 + (*p - '0');
        if (row > 99999) row = 99999;
        p++;
    }
    if (isalnum((unsigned char)*p) || *p == '_' || *p == '.' || *p == '(') return 0;
    rf->c = col - 1;
    rf->r = (int)row - 1;
    rf->cabs = cabs;
    rf->rabs = rabs;
    *len = (int)(p - s);
    return (col >= 1 && col <= MAXC && row >= 1 && row <= MAXR) ? 1 : 2;
}

/* ================= syntax tree ================= */

enum { N_NUM, N_STR, N_BOOL, N_REF, N_RANGE, N_NEG, N_PCT, N_BIN, N_FUN, N_ERR };

typedef struct Node {
    int k;
    double num;
    char *str;
    int r1, c1, r2, c2;
    int op, fn, err;
    int sh;                     /* N_REF / N_RANGE: index of another sheet, -1 = the formula's own sheet */
    struct Node **a;
    int na;
} Node;

static void node_free(Node *n)
{
    int i;
    if (!n) return;
    for (i = 0; i < n->na; i++) node_free(n->a[i]);
    free(n->a);
    free(n->str);
    free(n);
}

static Node *node_new(int k)
{
    Node *n = (Node *)calloc(1, sizeof(Node));
    if (!n) oom();
    n->k = k;
    n->sh = -1;
    return n;
}

static void node_add(Node *n, Node *kid)
{
    Node **na = (Node **)realloc(n->a, sizeof(Node *) * (size_t)(n->na + 1));
    if (!na) oom();
    n->a = na;
    n->a[n->na++] = kid;
}

enum {
    F_SUM, F_AVERAGE, F_MIN, F_MAX, F_COUNT, F_COUNTA, F_IF, F_AND, F_OR, F_NOT, F_ROUND, F_ABS, F_SQRT,
    F_POWER, F_MOD, F_INT, F_LEN, F_UPPER, F_LOWER, F_TRIM, F_CONCAT, F_LEFT, F_RIGHT, F_MID, F_TODAY, F_NOW,
    F_PI, F_SUMIF, F_COUNTIF, F_VLOOKUP, F_IFERROR,
    /* phase 3 */
    F_HLOOKUP, F_INDEX, F_MATCH, F_XLOOKUP, F_COUNTIFS, F_SUMIFS, F_AVERAGEIFS, F_FILTER
};

static const struct { const char *name; int id, min, max; } fdefs[] = {
    { "SUM", F_SUM, 1, 255 }, { "AVERAGE", F_AVERAGE, 1, 255 }, { "MIN", F_MIN, 1, 255 }, { "MAX", F_MAX, 1, 255 },
    { "COUNT", F_COUNT, 1, 255 }, { "COUNTA", F_COUNTA, 1, 255 }, { "IF", F_IF, 2, 3 }, { "AND", F_AND, 1, 255 },
    { "OR", F_OR, 1, 255 }, { "NOT", F_NOT, 1, 1 }, { "ROUND", F_ROUND, 2, 2 }, { "ABS", F_ABS, 1, 1 },
    { "SQRT", F_SQRT, 1, 1 }, { "POWER", F_POWER, 2, 2 }, { "MOD", F_MOD, 2, 2 }, { "INT", F_INT, 1, 1 },
    { "LEN", F_LEN, 1, 1 }, { "UPPER", F_UPPER, 1, 1 }, { "LOWER", F_LOWER, 1, 1 }, { "TRIM", F_TRIM, 1, 1 },
    { "CONCAT", F_CONCAT, 1, 255 }, { "CONCATENATE", F_CONCAT, 1, 255 }, { "LEFT", F_LEFT, 1, 2 },
    { "RIGHT", F_RIGHT, 1, 2 }, { "MID", F_MID, 3, 3 }, { "TODAY", F_TODAY, 0, 0 }, { "NOW", F_NOW, 0, 0 },
    { "PI", F_PI, 0, 0 }, { "SUMIF", F_SUMIF, 2, 3 }, { "COUNTIF", F_COUNTIF, 2, 2 },
    { "VLOOKUP", F_VLOOKUP, 3, 4 }, { "IFERROR", F_IFERROR, 2, 2 },
    { "HLOOKUP", F_HLOOKUP, 3, 4 }, { "INDEX", F_INDEX, 2, 3 }, { "MATCH", F_MATCH, 2, 3 },
    { "XLOOKUP", F_XLOOKUP, 3, 6 }, { "COUNTIFS", F_COUNTIFS, 2, 254 }, { "SUMIFS", F_SUMIFS, 3, 255 },
    { "AVERAGEIFS", F_AVERAGEIFS, 3, 255 }, { "FILTER", F_FILTER, 2, 3 },
};
#define NFDEFS ((int)(sizeof(fdefs) / sizeof(fdefs[0])))

/* ---------- parser ---------- */

typedef struct { const char *s; int bad; } Par;

/* 2.1.0: a line break (Alt+Enter inside a formula) is space too - before, such a formula failed */
static void skipws(Par *p) { while (*p->s == ' ' || *p->s == '\t' || *p->s == '\n' || *p->s == '\r') p->s++; }

static Node *parse_expr(Par *p);

static int sheet_find(const char *name);
static int parse_unknown_sheet;

/* "Name!" or "'My name'!" at s: the sheet name goes to out; returns the length up to and
 * including the '!', or 0 when s does not start with a sheet prefix */
static int parse_sheet_prefix(const char *s, char *out, int outn)
{
    int k = 0, i = 0;
    if (s[0] == '\'') {
        i = 1;
        for (;;) {
            if (!s[i]) return 0;
            if (s[i] == '\'') {
                if (s[i + 1] == '\'') { if (k < outn - 1) out[k++] = '\''; i += 2; continue; }
                break;
            }
            if (k < outn - 1) out[k++] = s[i];
            i++;
        }
        i++;
        if (s[i] != '!' || k == 0) return 0;
        out[k] = 0;
        return i + 1;
    }
    if (!(isalpha((unsigned char)s[0]) || s[0] == '_' || ((unsigned char)s[0] >= 0x80))) return 0;
    while (isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '.' || (unsigned char)s[i] >= 0x80) {
        if (k < outn - 1) out[k++] = s[i];
        i++;
    }
    if (s[i] != '!') return 0;
    out[k] = 0;
    return i + 1;
}

static Node *parse_primary(Par *p)
{
    Node *n;
    skipws(p);
    {
        char sname[64];
        int pl = parse_sheet_prefix(p->s, sname, sizeof sname);
        if (pl) {
            int si = sheet_find(sname);
            p->s += pl;
            n = parse_primary(p);
            if (n->k == N_REF || n->k == N_RANGE) {
                if (si < 0) {                       /* no such sheet */
                    parse_unknown_sheet++;
                    node_free(n);
                    n = node_new(N_ERR);
                    n->err = E_REF;
                } else {
                    n->sh = si;
                }
            } else if (n->k != N_ERR) {
                p->bad = 1;
            }
            return n;
        }
    }
    if (isdigit((unsigned char)*p->s) || *p->s == '.') {
        char *e;
        double d = strtod(p->s, &e);
        if (e == p->s) { p->bad = 1; return node_new(N_ERR); }
        n = node_new(N_NUM);
        n->num = d;
        p->s = e;
        return n;
    }
    if (*p->s == '"') {
        SB b = { 0, 0, 0 };
        p->s++;
        for (;;) {
            if (!*p->s) { p->bad = 1; break; }
            if (*p->s == '"') {
                if (p->s[1] == '"') { sb_chr(&b, '"'); p->s += 2; continue; }
                p->s++;
                break;
            }
            sb_chr(&b, *p->s++);
        }
        n = node_new(N_STR);
        n->str = b.s ? b.s : xstrdup("");
        return n;
    }
    if (*p->s == '(') {
        p->s++;
        n = parse_expr(p);
        skipws(p);
        if (*p->s == ')') p->s++;
        else p->bad = 1;
        return n;
    }
    if (*p->s == '#') {
        int i;
        for (i = 1; i < NERR; i++)
            if (!strncasecmp(p->s, err_names[i], strlen(err_names[i]))) {
                n = node_new(N_ERR);
                n->err = i;
                p->s += strlen(err_names[i]);
                return n;
            }
        p->bad = 1;
        return node_new(N_ERR);
    }
    if (*p->s == '$' || isalpha((unsigned char)*p->s) || *p->s == '_') {
        Ref r1, r2;
        int l1 = 0, l2 = 0, st = parse_ref_at(p->s, &r1, &l1);
        if (st) {
            int st2 = 0;
            p->s += l1;
            if (*p->s == ':') {
                st2 = parse_ref_at(p->s + 1, &r2, &l2);
                if (st2) p->s += 1 + l2;
            }
            if (st == 2 || st2 == 2) {
                n = node_new(N_ERR);
                n->err = E_REF;
                return n;
            }
            if (st2) {
                n = node_new(N_RANGE);
                n->r1 = r1.r < r2.r ? r1.r : r2.r;
                n->r2 = r1.r < r2.r ? r2.r : r1.r;
                n->c1 = r1.c < r2.c ? r1.c : r2.c;
                n->c2 = r1.c < r2.c ? r2.c : r1.c;
            } else {
                n = node_new(N_REF);
                n->r1 = n->r2 = r1.r;
                n->c1 = n->c2 = r1.c;
            }
            return n;
        } else {
            char name[64];
            int k = 0, i;
            while ((isalnum((unsigned char)*p->s) || *p->s == '_' || *p->s == '.') && k < 63) name[k++] = *p->s++;
            name[k] = 0;
            if (k == 0) { p->bad = 1; p->s++; return node_new(N_ERR); }
            skipws(p);
            if (*p->s == '(') {
                int fi = -1;
                for (i = 0; i < NFDEFS; i++) if (!strcasecmp(name, fdefs[i].name)) { fi = i; break; }
                p->s++;
                n = node_new(fi >= 0 ? N_FUN : N_ERR);
                n->fn = fi;
                if (fi < 0) n->err = E_NAME;
                skipws(p);
                if (*p->s == ')') {
                    p->s++;
                } else {
                    for (;;) {
                        Node *arg = parse_expr(p);
                        if (n->k == N_FUN) node_add(n, arg); else node_free(arg);
                        skipws(p);
                        if (*p->s == ',') { p->s++; continue; }
                        if (*p->s == ')') { p->s++; break; }
                        p->bad = 1;
                        break;
                    }
                }
                return n;
            }
            if (!strcasecmp(name, "TRUE") || !strcasecmp(name, "FALSE")) {
                n = node_new(N_BOOL);
                n->num = !strcasecmp(name, "TRUE");
                return n;
            }
            n = node_new(N_ERR);
            n->err = E_NAME;
            return n;
        }
    }
    p->bad = 1;
    if (*p->s) p->s++;
    return node_new(N_ERR);
}

static Node *parse_postfix(Par *p)
{
    Node *n = parse_primary(p), *w;
    for (;;) {
        skipws(p);
        if (*p->s != '%') break;
        p->s++;
        w = node_new(N_PCT);
        node_add(w, n);
        n = w;
    }
    return n;
}

static Node *parse_unary(Par *p)
{
    skipws(p);
    if (*p->s == '-') {
        Node *w = node_new(N_NEG);
        p->s++;
        node_add(w, parse_unary(p));
        return w;
    }
    if (*p->s == '+') { p->s++; return parse_unary(p); }
    return parse_postfix(p);
}

static Node *bin_node(int op, Node *l, Node *r)
{
    Node *n = node_new(N_BIN);
    n->op = op;
    node_add(n, l);
    node_add(n, r);
    return n;
}

static Node *parse_pow(Par *p)
{
    Node *l = parse_unary(p);
    for (;;) {
        skipws(p);
        if (*p->s != '^') break;
        p->s++;
        l = bin_node('^', l, parse_unary(p));
    }
    return l;
}

static Node *parse_mul(Par *p)
{
    Node *l = parse_pow(p);
    for (;;) {
        skipws(p);
        if (*p->s != '*' && *p->s != '/') break;
        {
            int op = *p->s++;
            l = bin_node(op, l, parse_pow(p));
        }
    }
    return l;
}

static Node *parse_add(Par *p)
{
    Node *l = parse_mul(p);
    for (;;) {
        skipws(p);
        if (*p->s != '+' && *p->s != '-') break;
        {
            int op = *p->s++;
            l = bin_node(op, l, parse_mul(p));
        }
    }
    return l;
}

static Node *parse_cat(Par *p)
{
    Node *l = parse_add(p);
    for (;;) {
        skipws(p);
        if (*p->s != '&') break;
        p->s++;
        l = bin_node('&', l, parse_add(p));
    }
    return l;
}

static Node *parse_expr(Par *p)
{
    Node *l = parse_cat(p);
    for (;;) {
        int op = 0;
        skipws(p);
        if (!strncmp(p->s, "<=", 2)) { op = 'l'; p->s += 2; }
        else if (!strncmp(p->s, ">=", 2)) { op = 'g'; p->s += 2; }
        else if (!strncmp(p->s, "<>", 2)) { op = 'n'; p->s += 2; }
        else if (*p->s == '<') { op = '<'; p->s++; }
        else if (*p->s == '>') { op = '>'; p->s++; }
        else if (*p->s == '=') { op = '='; p->s++; }
        if (!op) break;
        l = bin_node(op, l, parse_cat(p));
    }
    return l;
}

/* formula text (without the leading '=') -> tree; NULL on a syntax error */
static Node *parse_formula(const char *s)
{
    Par p;
    Node *n;
    p.s = s;
    p.bad = 0;
    n = parse_expr(&p);
    skipws(&p);
    if (*p.s || p.bad) { node_free(n); return NULL; }
    return n;
}

/* ================= number <-> text ================= */

/* whole text (spaces around allowed) is a number; a trailing % divides by 100 */
static int parse_number(const char *s, double *out)
{
    char *e;
    double d;
    int pct = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (!(isdigit((unsigned char)*s) || *s == '.' || *s == '-' || *s == '+')) return 0;
    if (strpbrk(s, "xXnN")) return 0;                 /* hex, nan, inf */
    d = strtod(s, &e);
    if (e == s) return 0;
    while (*e == ' ') e++;
    if (*e == '%') { pct = 1; e++; while (*e == ' ') e++; }
    if (*e) return 0;
    if (!isfinite(d)) return 0;
    *out = pct ? d / 100.0 : d;
    return 1;
}

static long days_from_civil(long y, unsigned m, unsigned d)
{
    long era;
    unsigned yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}

static void civil_from_days(long z, long *y, unsigned *m, unsigned *d)
{
    long era, yy;
    unsigned doe, yoe, doy, mp;
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = (unsigned)(z - era * 146097);
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    yy = (long)yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yy + (*m <= 2);
}

#define EXCEL_EPOCH_SHIFT 25569L        /* days_from_civil(1970,1,1) - days_from_civil(1899,12,30) */

static void fmt_number(double v, int fmt, char *buf, size_t n)
{
    if (fmt == 1 || fmt == 2) {
        long y, days = (long)floor(v) - EXCEL_EPOCH_SHIFT;
        unsigned m, d;
        civil_from_days(days, &y, &m, &d);
        if (fmt == 2) {
            int secs = (int)((v - floor(v)) * 86400.0 + 0.5), hh = secs / 3600 % 24, mm = secs / 60 % 60;
            snprintf(buf, n, "%04ld-%02u-%02u %02d:%02d", y, m, d, hh, mm);
        } else {
            snprintf(buf, n, "%04ld-%02u-%02u", y, m, d);
        }
        return;
    }
    if (v == 0) v = 0;                                  /* no "-0" */
    if (v == floor(v) && fabs(v) < 1e15) snprintf(buf, n, "%.0f", v);
    else snprintf(buf, n, "%.10g", v);
}

/* a block used where one value is wanted: its first value (phase 3) */
static Val scalar_of(Val v)
{
    if (v.t != V_ARR) return v;
    if (!v.a || v.a->rows < 1 || v.a->cols < 1) return v_err(E_VALUE);
    v = v.a->v[0];
    return v.t == V_ARR ? v_err(E_VALUE) : v;
}

/* text of a value the way & and LEN see it */
static const char *str_of(Val v, char *buf, size_t n)
{
    v = scalar_of(v);
    switch (v.t) {
    case V_STR: return v.s ? v.s : "";
    case V_NUM: fmt_number(v.n, 0, buf, n); return buf;
    case V_BOOL: return v.n != 0 ? "TRUE" : "FALSE";
    case V_ERR: return err_names[v.err];
    default: return "";
    }
}

/* ================= cells ================= */

/* cell format (phase 2). All zero = the default look of phase 1. */
enum { HA_GENERAL, HA_LEFT, HA_CENTER, HA_RIGHT };
enum { VA_BOTTOM, VA_MIDDLE, VA_TOP };
enum { NF_GENERAL, NF_NUMBER, NF_COMMA, NF_CURRENCY, NF_PERCENT, NF_SCI, NF_DATE, NF_TIME, NF_DATETIME, NF_TEXT, NF_COUNT };
enum { BD_LEFT = 1, BD_TOP = 2, BD_RIGHT = 4, BD_BOTTOM = 8, BD_THICK = 16 };
#define COLSET 0x1000000u        /* a colour value with this bit is set; 0 = default */
typedef struct {
    unsigned char bold, ital, und, halign, valign, wrap, nfmt, dec, border, font, size;
    unsigned fg, bg;            /* COLSET | 0xRRGGBB, or 0 */
} Fmt;

static int fmt_is_default(const Fmt *f)
{
    static const Fmt z;
    return !memcmp(f, &z, sizeof(Fmt));
}

typedef struct {
    char *raw;                  /* exactly as typed ("" for a cell that only has a format) */
    Node *ast;                  /* parsed formula (NULL for a constant or a syntax error) */
    int isf;                    /* formula */
    Val v;                      /* value (constant, or last result) */
    char *vs;                   /* owns v.s */
    int state;                  /* 0 not calculated, 1 being calculated, 2 done */
    Fmt f;                      /* format (phase 2) */
    int sp_rows, sp_cols;       /* phase 3: the block this formula spills (0 = none) */
    Val *sp;                    /* its values, row by row; strings owned (freed by sp_free) */
} Cell;

/* conditional formatting rule */
enum { CF_GT = 1, CF_LT, CF_BETWEEN, CF_EQ, CF_CONTAINS };
#define MAXRULES 32
typedef struct { int r1, c1, r2, c2, op; double a, b; char text[64]; unsigned fg, bg; int bold; } CRule;

/* ================= workbook: worksheets ================= */

#define MAXSH 64
#define SHNAME 32
typedef struct {
    char name[SHNAME];
    Cell *cells_[MAXR][MAXC];
    int cw_[MAXC], rh_[MAXR];
    unsigned char hidc[MAXC], hidr[MAXR];
    int cr, cc, ar, ac, er, ec, scroll_r, scroll_c;   /* view, kept while another sheet is shown */
    int frz_r, frz_c;           /* frozen rows / columns at the top / left */
    int zoom;                   /* percent */
    int nogrid;                 /* gridlines hidden */
    unsigned tabcol;            /* COLSET | rgb or 0 */
    CRule rules[MAXRULES];
    int nrules;
    unsigned char rowman[MAXR]; /* phase 3: row height set by hand (wrapped text does not refit it) */
    int *anch, nanch, capanch;  /* phase 3: cells (r * MAXC + c) whose formula spills */
} Sheet;

static Sheet *SH[MAXSH];
static int nsheets, cur_sh;
static Sheet *ES;               /* the sheet the engine works on: the active sheet, or (while a
                                 * formula uses another sheet) that sheet */
#define G (ES->cells_)
#define colw (ES->cw_)
#define rowh (ES->rh_)

static int circ_found, calc_depth;

static Val cell_val(int r, int c);
static Val eval(Node *n);

/* ---------- spilled results (phase 3) ---------- */

static int spill_changed;       /* a spill block appeared, went or changed size in this pass */

static void sp_free(Cell *x)
{
    int i;
    if (!x->sp) return;
    for (i = 0; i < x->sp_rows * x->sp_cols; i++) if (x->sp[i].t == V_STR) free((char *)x->sp[i].s);
    free(x->sp);
    x->sp = NULL;
    x->sp_rows = x->sp_cols = 0;
}

static void anch_add(Sheet *s, int r, int c)
{
    int i, k = r * MAXC + c;
    for (i = 0; i < s->nanch; i++) if (s->anch[i] == k) return;
    if (s->nanch >= s->capanch) {
        int *na = (int *)realloc(s->anch, sizeof(int) * (size_t)(s->capanch * 2 + 16));
        if (!na) oom();
        s->anch = na;
        s->capanch = s->capanch * 2 + 16;
    }
    s->anch[s->nanch++] = k;
}

/* the anchor (formula cell) whose spill block covers (r, c) on ES, not (r, c) itself; force:
 * calculate the anchor first. 1 and the value in *out when there is one. */
static int spill_lookup(int r, int c, Val *out, int force, int *anr, int *anc)
{
    int i;
    for (i = 0; i < ES->nanch; i++) {
        int ar = ES->anch[i] / MAXC, ac = ES->anch[i] % MAXC;
        Cell *a;
        if (ar > r || ac > c || (ar == r && ac == c)) continue;
        a = ES->cells_[ar][ac];
        if (!a || !a->isf) continue;
        if (force && a->state == 0) cell_val(ar, ac);
        else if (force && a->state == 1) {          /* the anchor needs this cell: circular */
            if (a->sp && r < ar + a->sp_rows && c < ac + a->sp_cols) { circ_found = 1; *out = v_err(E_CIRC); return 1; }
            continue;
        }
        if (!a->sp || r >= ar + a->sp_rows || c >= ac + a->sp_cols) continue;
        *out = a->sp[(r - ar) * a->sp_cols + (c - ac)];
        if (anr) *anr = ar;
        if (anc) *anc = ac;
        return 1;
    }
    return 0;
}

static void cell_free(Cell *x)
{
    if (!x) return;
    sp_free(x);
    free(x->raw);
    free(x->vs);
    node_free(x->ast);
    free(x);
}

static void cell_clear(int r, int c)
{
    cell_free(G[r][c]);
    G[r][c] = NULL;
}

static int has_content(const Cell *x) { return x && x->raw[0]; }

/* remove what the cell holds but keep its format (Delete key, "Clear contents") */
static void cell_clear_content(int r, int c)
{
    Cell *x = G[r][c];
    if (!x) return;
    if (fmt_is_default(&x->f)) { cell_clear(r, c); return; }
    if (x->sp) spill_changed = 1;
    sp_free(x);
    free(x->raw);
    free(x->vs);
    node_free(x->ast);
    x->raw = xstrdup("");
    x->vs = NULL;
    x->ast = NULL;
    x->isf = 0;
    x->state = 0;
    x->v = v_empty();
}

/* the cell, made if needed (for setting a format on an empty cell) */
static Cell *cell_get(int r, int c)
{
    Cell *x = G[r][c];
    if (!x) {
        x = (Cell *)calloc(1, sizeof(Cell));
        if (!x) oom();
        x->raw = xstrdup("");
        G[r][c] = x;
    }
    return x;
}

/* drop a format-only cell whose format went back to the default */
static void cell_tidy(int r, int c)
{
    Cell *x = G[r][c];
    if (x && !x->raw[0] && fmt_is_default(&x->f)) cell_clear(r, c);
}

static void cell_store(Cell *x, Val v)
{
    free(x->vs);
    x->vs = NULL;
    if (v.t == V_EMPTY) v = v_num(0);
    if (v.t == V_STR) { x->vs = xstrdup(v.s); v.s = x->vs; }
    x->v = v;
}

/* the text a user typed -> constant or formula */
static void cell_set(int r, int c, const char *text)
{
    Cell *x;
    double d;
    if (!text || !*text) { cell_clear_content(r, c); return; }
    x = G[r][c];
    if (!x) {
        x = (Cell *)calloc(1, sizeof(Cell));
        if (!x) oom();
        G[r][c] = x;
    }
    if (x->sp) spill_changed = 1;
    sp_free(x);
    free(x->raw);
    free(x->vs);
    node_free(x->ast);
    x->raw = xstrdup(text);
    x->vs = NULL;
    x->ast = NULL;
    x->state = 0;
    x->isf = 0;
    x->v = v_empty();
    if (text[0] == '=' && text[1]) {
        x->isf = 1;
        x->ast = parse_formula(text + 1);
    } else if (text[0] == '\'') {
        cell_store(x, v_str(text + 1));
    } else if (x->f.nfmt == NF_TEXT) {          /* Text format: kept exactly as typed */
        cell_store(x, v_str(text));
    } else if (parse_number(text, &d)) {
        x->v = v_num(d);
    } else if (!strcasecmp(text, "TRUE")) {
        x->v = v_bool(1);
    } else if (!strcasecmp(text, "FALSE")) {
        x->v = v_bool(0);
    } else {
        cell_store(x, v_str(text));
    }
}

/* a formula's result is a block: spill it into the cells right and below (r, c), or #SPILL!
 * when one of them has something in it, another block is there, or it leaves the sheet */
static Val spill_store(int r, int c, Cell *x, Val v)
{
    const VArr *A = v.a;
    int R = A->rows, C = A->cols, i, j, k, oldr = x->sp_rows, oldc = x->sp_cols;
    sp_free(x);
    if (R < 1 || C < 1) { if (oldr) spill_changed = 1; return v_err(E_CALC); }
    if (R == 1 && C == 1) { if (oldr) spill_changed = 1; return A->v[0].t == V_ARR ? v_err(E_VALUE) : A->v[0]; }
    if (r + R > MAXR || c + C > MAXC) { if (oldr) spill_changed = 1; return v_err(E_SPILL); }
    for (i = 0; i < R; i++)
        for (j = 0; j < C; j++) {
            Val o;
            int br = -1, bc = -1;
            if (!i && !j) continue;
            if (has_content(G[r + i][c + j])) { if (oldr) spill_changed = 1; return v_err(E_SPILL); }
            if (spill_lookup(r + i, c + j, &o, 0, &br, &bc) && !(br == r && bc == c)) { if (oldr) spill_changed = 1; return v_err(E_SPILL); }
        }
    x->sp = (Val *)calloc((size_t)R * (size_t)C, sizeof(Val));
    if (!x->sp) oom();
    for (k = 0; k < R * C; k++) {
        Val e = A->v[k];
        if (e.t == V_EMPTY) e = v_num(0);
        if (e.t == V_ARR) e = v_err(E_VALUE);
        if (e.t == V_STR) e.s = xstrdup(e.s);
        x->sp[k] = e;
    }
    x->sp_rows = R;
    x->sp_cols = C;
    anch_add(ES, r, c);
    if (R != oldr || C != oldc) spill_changed = 1;
    return A->v[0].t == V_EMPTY ? v_num(0) : A->v[0];
}

static Val cell_val(int r, int c)
{
    Cell *x;
    Val v;
    if (r < 0 || r >= MAXR || c < 0 || c >= MAXC) return v_err(E_REF);
    x = G[r][c];
    if (!x || !x->raw[0]) {
        if (ES->nanch && spill_lookup(r, c, &v, 1, NULL, NULL)) return v;
        return x ? x->v : v_empty();
    }
    if (!x->isf || x->state == 2) return x->v;
    if (x->state == 1) { circ_found = 1; return v_err(E_CIRC); }
    if (calc_depth > 6000) return v_err(E_VALUE);
    x->state = 1;
    calc_depth++;
    v = x->ast ? eval(x->ast) : v_err(E_NAME);
    calc_depth--;
    if (v.t == V_ARR) v = spill_store(r, c, x, v);
    else if (x->sp) { sp_free(x); spill_changed = 1; }
    cell_store(x, v);
    x->state = 2;
    return x->v;
}

/* a cell of the sheet a reference node points to */
static Val cell_val_at(const Node *n, int r, int c)
{
    Sheet *save;
    Val v;
    if (n->sh < 0) return cell_val(r, c);
    if (n->sh >= nsheets) return v_err(E_REF);
    save = ES;
    ES = SH[n->sh];
    v = cell_val(r, c);
    ES = save;
    return v;
}

/* every sheet of the workbook. Phase 3: when a spill block appeared or changed size, cells that
 * read the block before it was there are calculated again (one more pass, at most three) */
static void recalc_all(void)
{
    int r, c, i, pass;
    Sheet *save = ES;
    for (pass = 0; pass < 3; pass++) {
        circ_found = 0;
        calc_depth = 0;
        spill_changed = 0;
        for (i = 0; i < nsheets; i++) {
            ES = SH[i];
            ES->nanch = 0;
            for (r = 0; r < MAXR; r++)
                for (c = 0; c < MAXC; c++)
                    if (G[r][c] && G[r][c]->isf) {
                        G[r][c]->state = 0;
                        if (G[r][c]->sp) anch_add(ES, r, c);
                    }
        }
        for (i = 0; i < nsheets; i++) {
            ES = SH[i];
            for (r = 0; r < MAXR; r++)
                for (c = 0; c < MAXC; c++)
                    if (G[r][c] && G[r][c]->isf) cell_val(r, c);
        }
        if (!spill_changed) break;
    }
    ES = save;
    arena_reset();
}


/* fixed decimals, optional thousands separators */
static void fmt_fixed(double v, int dec, int sep, const char *pre, const char *post, char *buf, size_t n)
{
    char t[96], g[128];
    char *dot;
    int neg, i, k = 0, il;
    if (dec < 0) dec = 0;
    if (dec > 15) dec = 15;
    if (!isfinite(v) || fabs(v) >= 1e15) { snprintf(buf, n, "%s%.10g%s", pre, v, post); return; }
    snprintf(t, sizeof t, "%.*f", dec, fabs(v));
    neg = v < 0 && strspn(t, "0.") != strlen(t);
    dot = strchr(t, '.');
    il = dot ? (int)(dot - t) : (int)strlen(t);
    for (i = 0; i < il; i++) {
        if (sep && i > 0 && (il - i) % 3 == 0) g[k++] = ',';
        g[k++] = t[i];
    }
    g[k] = 0;
    snprintf(buf, n, "%s%s%s%s%s", neg ? "-" : "", pre, g, dot ? dot : "", post);
}

/* a number shown with a cell format (f NULL = General) */
static void fmt_num_as(double v, int vfmt, const Fmt *f, char *buf, size_t n)
{
    int nf = f ? f->nfmt : NF_GENERAL, dec = f ? f->dec : 0;
    switch (nf) {
    case NF_NUMBER: fmt_fixed(v, dec, 0, "", "", buf, n); return;
    case NF_COMMA: fmt_fixed(v, dec, 1, "", "", buf, n); return;
    case NF_CURRENCY: fmt_fixed(v, dec, 1, "$", "", buf, n); return;
    case NF_PERCENT: fmt_fixed(v * 100.0, dec, 0, "", "%", buf, n); return;
    case NF_SCI: snprintf(buf, n, "%.*E", dec > 15 ? 15 : dec, v); return;
    case NF_DATE: fmt_number(v, 1, buf, n); return;
    case NF_DATETIME: fmt_number(v, 2, buf, n); return;
    case NF_TIME: {
        long secs = (long)floor((v - floor(v)) * 86400.0 + 0.5);
        snprintf(buf, n, "%02ld:%02ld:%02ld", secs / 3600 % 24, secs / 60 % 60, secs % 60);
        return;
    }
    default: fmt_number(v, vfmt, buf, n); return;
    }
}

/* what the grid shows for a cell */
/* the value a cell shows: its own, or (phase 3) the one spilled into it. 0 when it shows nothing. */
static int disp_val(int r, int c, Val *out)
{
    Cell *x = G[r][c];
    if (has_content(x)) { *out = x->v; return 1; }
    if (ES->nanch && spill_lookup(r, c, out, 0, NULL, NULL)) return 1;
    return 0;
}

/* a cell that has something in it or shows a spilled value */
static int occupied(int r, int c)
{
    Val v;
    return has_content(G[r][c]) || disp_val(r, c, &v);
}

static const char *cell_text(int r, int c, char *buf, size_t n)
{
    Cell *x = G[r][c];
    Val v;
    if (!disp_val(r, c, &v)) return "";
    switch (v.t) {
    case V_NUM: fmt_num_as(v.n, v.fmt, x ? &x->f : NULL, buf, n); return buf;
    case V_STR: return v.s ? v.s : "";
    case V_BOOL: return v.n != 0 ? "TRUE" : "FALSE";
    case V_ERR: return err_names[v.err];
    default: return "";
    }
}


/* empties the sheet the engine works on (ES) */
static void book_reset(void);

static void sheet_reset(void)
{
    int r, c;
    if (!ES) { book_reset(); return; }
    for (r = 0; r < MAXR; r++) {
        for (c = 0; c < MAXC; c++) cell_clear(r, c);
        rowh[r] = DEF_RH;
        ES->hidr[r] = 0;
    }
    for (c = 0; c < MAXC; c++) { colw[c] = DEF_CW; ES->hidc[c] = 0; }
    ES->frz_r = ES->frz_c = 0;
    ES->nrules = 0;
    ES->nanch = 0;
    memset(ES->rowman, 0, sizeof ES->rowman);
    ES->cr = ES->cc = ES->ar = ES->ac = ES->er = ES->ec = ES->scroll_r = ES->scroll_c = 0;
    arena_reset();
}

static Sheet *sheet_new(const char *name)
{
    Sheet *s = (Sheet *)calloc(1, sizeof(Sheet));
    int i;
    if (!s) oom();
    snprintf(s->name, sizeof s->name, "%s", name);
    for (i = 0; i < MAXC; i++) s->cw_[i] = DEF_CW;
    for (i = 0; i < MAXR; i++) s->rh_[i] = DEF_RH;
    s->zoom = 100;
    return s;
}

static void sheet_free(Sheet *s)
{
    int r, c;
    if (!s) return;
    for (r = 0; r < MAXR; r++)
        for (c = 0; c < MAXC; c++) cell_free(s->cells_[r][c]);
    free(s->anch);
    free(s);

}

static int sheet_find(const char *name)
{
    int i;
    for (i = 0; i < nsheets; i++) if (!strcasecmp(SH[i]->name, name)) return i;
    return -1;
}

/* "Sheet1", "Sheet2" ... the first one not taken */
static void sheet_unique_name(char *out, size_t n)
{
    int k;
    for (k = 1; k < 10000; k++) {
        snprintf(out, n, "Sheet%d", k);
        if (sheet_find(out) < 0) return;
    }
}

/* Excel's rules: 1..31 characters, none of : \ / ? * [ ], not starting or ending with ',
 * unique (case does not matter). Returns 1 when good, else 0 with the reason in why. */
static int sheet_name_ok(const char *name, int except, char *why, size_t wn)
{
    size_t l = strlen(name);
    int i;
    if (l == 0) { snprintf(why, wn, "The name cannot be empty."); return 0; }
    if (l > SHNAME - 1) { snprintf(why, wn, "The name can have at most %d characters.", SHNAME - 1); return 0; }
    if (strpbrk(name, ":\\/?*[]")) { snprintf(why, wn, "The name cannot contain : \\ / ? * [ or ]."); return 0; }
    if (name[0] == '\'' || name[l - 1] == '\'') { snprintf(why, wn, "The name cannot start or end with '."); return 0; }
    for (i = 0; i < nsheets; i++)
        if (i != except && !strcasecmp(SH[i]->name, name)) { snprintf(why, wn, "There is already a sheet called \"%s\".", SH[i]->name); return 0; }
    return 1;
}

/* formulas hold sheet numbers: parse them again after sheets were added, moved or removed */
static void reparse_all(void)
{
    int i, r, c;
    Sheet *save = ES;
    for (i = 0; i < nsheets; i++) {
        ES = SH[i];
        for (r = 0; r < MAXR; r++)
            for (c = 0; c < MAXC; c++) {
                Cell *x = G[r][c];
                if (x && x->isf) {
                    node_free(x->ast);
                    x->ast = parse_formula(x->raw + 1);
                    x->state = 0;
                }
            }
    }
    ES = save;
}

/* a new empty sheet at position at; returns its index or -1 (too many sheets) */
static int sheet_insert(int at, const char *name)
{
    char nm[SHNAME];
    int i;
    if (nsheets >= MAXSH) return -1;
    if (at < 0 || at > nsheets) at = nsheets;
    if (!name || !*name) { sheet_unique_name(nm, sizeof nm); name = nm; }
    for (i = nsheets; i > at; i--) SH[i] = SH[i - 1];
    SH[at] = sheet_new(name);
    nsheets++;
    if (at <= cur_sh && nsheets > 1) cur_sh++;
    if (at < nsheets - 1) reparse_all();
    return at;
}

/* a workbook with one empty sheet "Sheet1" */
static void book_reset(void)
{
    int i;
    for (i = 0; i < nsheets; i++) sheet_free(SH[i]);
    nsheets = 0;
    cur_sh = 0;
    SH[0] = sheet_new("Sheet1");
    nsheets = 1;
    ES = SH[0];
    arena_reset();
}

static int max_used(int *mr, int *mc)
{
    int r, c, any = 0;
    *mr = *mc = 0;
    for (r = 0; r < MAXR; r++)
        for (c = 0; c < MAXC; c++)
            if (has_content(G[r][c])) {
                any = 1;
                if (r > *mr) *mr = r;
                if (c > *mc) *mc = c;
                /* 2.1.0: a spilled block counts too (CSV export, Ctrl+End) - before, rows of a block
                 * below / right of the last typed cell were left out */
                if (G[r][c]->sp) {
                    int er = r + G[r][c]->sp_rows - 1, ec = c + G[r][c]->sp_cols - 1;
                    if (er > *mr) *mr = er < MAXR ? er : MAXR - 1;
                    if (ec > *mc) *mc = ec < MAXC ? ec : MAXC - 1;
                }
            }
    return any;
}

/* ================= evaluation ================= */

static Val num_of(Val v)
{
    double d;
    v = scalar_of(v);
    switch (v.t) {
    case V_NUM: return v;
    case V_EMPTY: return v_num(0);
    case V_BOOL: return v_num(v.n);
    case V_STR:
        if (parse_number(v.s, &d)) return v_num(d);
        return v_err(E_VALUE);
    default: return v;
    }
}

static int truth(Val v, int *t)
{
    v = scalar_of(v);
    switch (v.t) {
    case V_NUM: case V_BOOL: *t = v.n != 0; return 1;
    case V_EMPTY: *t = 0; return 1;
    case V_STR:
        if (!strcasecmp(v.s, "TRUE")) { *t = 1; return 1; }
        if (!strcasecmp(v.s, "FALSE")) { *t = 0; return 1; }
        return 0;
    default: return 0;
    }
}

static int rank_of(Val v) { return v.t == V_STR ? 1 : v.t == V_BOOL ? 2 : 0; }

/* numbers < text < booleans; an empty cell acts like 0, "" or FALSE */
static int cmp_vals(Val a, Val b)
{
    int ra, rb;
    if (a.t == V_EMPTY) a = b.t == V_STR ? v_str("") : b.t == V_BOOL ? v_bool(0) : v_num(0);
    if (b.t == V_EMPTY) b = a.t == V_STR ? v_str("") : a.t == V_BOOL ? v_bool(0) : v_num(0);
    ra = rank_of(a);
    rb = rank_of(b);
    if (ra != rb) return ra < rb ? -1 : 1;
    if (a.t == V_STR) {
        int c = strcasecmp(a.s, b.s);
        return c < 0 ? -1 : c > 0 ? 1 : 0;
    }
    return a.n < b.n ? -1 : a.n > b.n ? 1 : 0;
}

static int wild_match(const char *p, const char *s)
{
    while (*p) {
        if (*p == '*') {
            while (*p == '*') p++;
            if (!*p) return 1;
            for (; *s; s++) if (wild_match(p, s)) return 1;
            return wild_match(p, s);
        }
        if (!*s) return 0;
        if (*p != '?' && tolower((unsigned char)*p) != tolower((unsigned char)*s)) return 0;
        p++;
        s++;
    }
    return !*s;
}

static long u8_len(const char *s)
{
    long n = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}

static size_t u8_off(const char *s, long n)
{
    size_t i = 0;
    while (s[i] && n > 0) {
        i++;
        while (((unsigned char)s[i] & 0xC0) == 0x80) i++;
        n--;
    }
    return i;
}

static int arg_str(Node *x, char *buf, size_t bn, const char **s, Val *err)
{
    Val v = eval(x);
    if (v.t == V_ERR) { *err = v; return 0; }
    *s = str_of(v, buf, bn);
    return 1;
}

static int arg_dbl(Node *x, double *d, Val *err)
{
    Val v = num_of(eval(x));
    if (v.t == V_ERR) { *err = v; return 0; }
    *d = v.n;
    return 1;
}

static int is_area(const Node *x) { return x->k == N_RANGE || x->k == N_REF; }

typedef struct { double sum, mn, mx; long cnt, cnta; int any, lenient; } Agg;

static void agg_num(Agg *g, double d)
{
    g->sum += d;
    g->cnt++;
    if (!g->any || d < g->mn) g->mn = d;
    if (!g->any || d > g->mx) g->mx = d;
    g->any = 1;
}

/* collect the numbers of all arguments; returns an error value or V_EMPTY when fine */
static Val agg_run(Node **a, int na, Agg *g)
{
    int i, r, c;
    for (i = 0; i < na; i++) {
        Node *x = a[i];
        if (is_area(x)) {
            for (r = x->r1; r <= x->r2; r++)
                for (c = x->c1; c <= x->c2; c++) {
                    Val v = cell_val_at(x, r, c);
                    if (v.t == V_ERR) {
                        if (g->lenient) { g->cnta++; continue; }
                        return v;
                    }
                    if (v.t != V_EMPTY) g->cnta++;
                    if (v.t == V_NUM) agg_num(g, v.n);
                }
        } else {
            Val v = eval(x);
            double d;
            if (v.t == V_ARR) {                  /* phase 3: a block (FILTER ...) counts like a range */
                int k;
                for (k = 0; k < v.a->rows * v.a->cols; k++) {
                    Val e = v.a->v[k];
                    if (e.t == V_ERR) {
                        if (g->lenient) { g->cnta++; continue; }
                        return e;
                    }
                    if (e.t != V_EMPTY) g->cnta++;
                    if (e.t == V_NUM) agg_num(g, e.n);
                }
                continue;
            }
            if (v.t == V_ERR) {
                if (g->lenient) { g->cnta++; continue; }
                return v;
            }
            if (v.t != V_EMPTY) g->cnta++;
            if (v.t == V_NUM || v.t == V_BOOL) agg_num(g, v.n);
            else if (v.t == V_STR) {
                if (parse_number(v.s, &d)) agg_num(g, d);
                else if (!g->lenient) return v_err(E_VALUE);
            }
        }
    }
    return v_empty();
}

typedef struct { int op, isnum; double n; char s[256]; } Crit;

static void crit_parse(Val cv, Crit *c)
{
    const char *s;
    memset(c, 0, sizeof(*c));
    c->op = '=';
    cv = scalar_of(cv);

    if (cv.t == V_NUM || cv.t == V_BOOL) { c->isnum = 1; c->n = cv.n; return; }
    s = cv.t == V_STR ? cv.s : "";
    if (!strncmp(s, "<=", 2)) { c->op = 'l'; s += 2; }
    else if (!strncmp(s, ">=", 2)) { c->op = 'g'; s += 2; }
    else if (!strncmp(s, "<>", 2)) { c->op = 'n'; s += 2; }
    else if (*s == '<') { c->op = '<'; s++; }
    else if (*s == '>') { c->op = '>'; s++; }
    else if (*s == '=') { s++; }
    snprintf(c->s, sizeof(c->s), "%s", s);
    if (c->s[0] && parse_number(c->s, &c->n)) c->isnum = 1;
}

static int op_holds(int op, int cmp)
{
    switch (op) {
    case '=': return cmp == 0;
    case 'n': return cmp != 0;
    case '<': return cmp < 0;
    case '>': return cmp > 0;
    case 'l': return cmp <= 0;
    case 'g': return cmp >= 0;
    }
    return 0;
}

static int crit_match(const Crit *c, Val v)
{
    if (c->isnum) {
        if (v.t == V_NUM) return op_holds(c->op, v.n < c->n ? -1 : v.n > c->n ? 1 : 0);
        return c->op == 'n';
    }
    if (c->op == '=' && !c->s[0]) return v.t == V_EMPTY || (v.t == V_STR && !v.s[0]);
    if (v.t != V_STR) return c->op == 'n';
    if (c->op == '=') return wild_match(c->s, v.s);
    if (c->op == 'n') return !wild_match(c->s, v.s);
    {
        int k = strcasecmp(v.s, c->s);
        return op_holds(c->op, k < 0 ? -1 : k > 0 ? 1 : 0);
    }
}

/* ---------- phase 3: blocks of values, ranges as sources, lookups ---------- */

static int arr_ctx;             /* > 0: a range in an expression gives a block (FILTER's condition) */

static Val arr_new(int rows, int cols)
{
    VArr *A = (VArr *)a_alloc(sizeof(VArr));
    Val v = v_empty();
    A->rows = rows;
    A->cols = cols;
    A->v = (Val *)a_alloc(sizeof(Val) * (size_t)(rows * cols > 0 ? rows * cols : 1));
    memset(A->v, 0, sizeof(Val) * (size_t)(rows * cols > 0 ? rows * cols : 1));
    v.t = V_ARR;
    v.a = A;
    return v;
}

/* where a function reads a table from: a range, a block, or one value */
typedef struct { const Node *n; const VArr *a; Val one; int rows, cols; } Src;

static int src_of(Node *x, Src *s, Val *err)
{
    memset(s, 0, sizeof *s);
    if (is_area(x)) {
        s->n = x;
        s->rows = x->r2 - x->r1 + 1;
        s->cols = x->c2 - x->c1 + 1;
        return 1;
    }
    {
        Val v = eval(x);
        if (v.t == V_ERR) { *err = v; return 0; }
        if (v.t == V_ARR) { s->a = v.a; s->rows = v.a->rows; s->cols = v.a->cols; return 1; }
        s->one = v;
        s->rows = s->cols = 1;
        return 1;
    }
}

static Val src_get(const Src *s, int i, int j)
{
    if (s->n) return cell_val_at(s->n, s->n->r1 + i, s->n->c1 + j);
    if (s->a) return s->a->v[i * s->cols + j];
    return s->one;
}

/* rows i0.. (n of them) and columns j0.. of a source as a block (one value when 1 x 1) */
static Val src_block(const Src *s, int i0, int n, int j0, int m)
{
    Val o;
    int i, j;
    if (n == 1 && m == 1) return src_get(s, i0, j0);
    o = arr_new(n, m);
    for (i = 0; i < n; i++)
        for (j = 0; j < m; j++) ((VArr *)o.a)->v[i * m + j] = src_get(s, i0 + i, j0 + j);
    return o;
}

static int has_wild(const char *s) { return strpbrk(s, "*?") != NULL; }

/* exact match of a lookup (wild: * and ? in a text key are wildcards) */
static int lk_exact(Val key, Val v, int wild)
{
    if (v.t == V_ERR || v.t == V_EMPTY || v.t == V_ARR) return 0;
    if (wild && key.t == V_STR && v.t == V_STR && has_wild(key.s)) return wild_match(key.s, v.s);
    return rank_of(v) == rank_of(key) && cmp_vals(v, key) == 0;
}

/* comparable with the key for an approximate match (same kind: numbers with numbers ...) */
static int lk_kind(Val key, Val v)
{
    return v.t != V_ERR && v.t != V_EMPTY && v.t != V_ARR && rank_of(v) == rank_of(key);
}

/* one operator on two single values (the arithmetic of phase 1/2) */
static Val bin_scalar(int op, Val a, Val b)
{
    char b1[64], b2[64];
    if (a.t == V_ERR) return a;
    if (b.t == V_ERR) return b;
    switch (op) {
    case '&': {
        const char *s1 = str_of(a, b1, sizeof b1), *s2 = str_of(b, b2, sizeof b2);
        size_t l1 = strlen(s1), l2 = strlen(s2);
        char *p = a_alloc(l1 + l2 + 1);
        memcpy(p, s1, l1);
        memcpy(p + l1, s2, l2 + 1);
        return v_str(p);
    }
    case '=': case 'n': case '<': case '>': case 'l': case 'g':
        return v_bool(op_holds(op, cmp_vals(a, b)));
    default: {
        double x, y, z;
        a = num_of(a);
        if (a.t == V_ERR) return a;
        b = num_of(b);
        if (b.t == V_ERR) return b;
        x = a.n;
        y = b.n;
        switch (op) {
        case '+': z = x + y; break;
        case '-': z = x - y; break;
        case '*': z = x * y; break;
        case '/': if (y == 0) return v_err(E_DIV0); z = x / y; break;
        default:
            if (x == 0 && y < 0) return v_err(E_DIV0);
            z = pow(x, y);
            break;
        }
        return isfinite(z) ? v_num(z) : v_err(E_NUM);
    }
    }
}

/* an operator between blocks (and single values), value by value. A side with one row or one
 * column is repeated to fit; places outside both get #N/A (as in Excel). */
static Val bin_arr(int op, Val a, Val b)
{
    int ar = a.t == V_ARR ? a.a->rows : 1, ac = a.t == V_ARR ? a.a->cols : 1;
    int br = b.t == V_ARR ? b.a->rows : 1, bc = b.t == V_ARR ? b.a->cols : 1;
    int R = ar > br ? ar : br, C = ac > bc ? ac : bc, i, j;
    Val o = arr_new(R, C);
    for (i = 0; i < R; i++)
        for (j = 0; j < C; j++) {
            Val x, y;
            int ai = ar == 1 ? 0 : i, aj = ac == 1 ? 0 : j, bi = br == 1 ? 0 : i, bj = bc == 1 ? 0 : j;
            if (ai >= ar || aj >= ac || bi >= br || bj >= bc) { ((VArr *)o.a)->v[i * C + j] = v_err(E_NA); continue; }
            x = a.t == V_ARR ? a.a->v[ai * ac + aj] : a;
            y = b.t == V_ARR ? b.a->v[bi * bc + bj] : b;
            ((VArr *)o.a)->v[i * C + j] = bin_scalar(op, x, y);
        }
    return o;
}

/* a range read as a block (inside FILTER's condition) */
static Val range_block(Node *n)
{
    int R = n->r2 - n->r1 + 1, C = n->c2 - n->c1 + 1, i, j;
    Val o = arr_new(R, C);
    for (i = 0; i < R; i++)
        for (j = 0; j < C; j++) ((VArr *)o.a)->v[i * C + j] = cell_val_at(n, n->r1 + i, n->c1 + j);
    return o;
}

/* COUNTIFS / SUMIFS / AVERAGEIFS: the cells where every criterion holds */
static Val ifs_run(Node *n, int id)
{
    int off = id == F_COUNTIFS ? 0 : 1, np, k, i, j, R, C;
    Node *sr = off ? n->a[0] : NULL;
    Crit *cr;
    double sum = 0;
    long cnt = 0, nn = 0;
    if ((n->na - off) % 2 || n->na - off < 2) return v_err(E_VALUE);
    np = (n->na - off) / 2;
    if (!is_area(n->a[off])) return v_err(E_VALUE);
    R = n->a[off]->r2 - n->a[off]->r1 + 1;
    C = n->a[off]->c2 - n->a[off]->c1 + 1;
    if (sr && (!is_area(sr) || sr->r2 - sr->r1 + 1 != R || sr->c2 - sr->c1 + 1 != C)) return v_err(E_VALUE);
    for (k = 0; k < np; k++) {
        Node *x = n->a[off + 2 * k];
        if (!is_area(x) || x->r2 - x->r1 + 1 != R || x->c2 - x->c1 + 1 != C) return v_err(E_VALUE);
    }
    cr = (Crit *)malloc(sizeof(Crit) * (size_t)np);
    if (!cr) oom();
    for (k = 0; k < np; k++) {
        Val cv = eval(n->a[off + 2 * k + 1]);
        if (cv.t == V_ERR) { free(cr); return cv; }
        crit_parse(cv, &cr[k]);
    }
    for (i = 0; i < R; i++)
        for (j = 0; j < C; j++) {
            int ok = 1;
            for (k = 0; k < np && ok; k++) {
                Node *x = n->a[off + 2 * k];
                Val v = cell_val_at(x, x->r1 + i, x->c1 + j);
                if (v.t == V_ERR && !(cr[k].op == '=' && !cr[k].isnum)) ok = 0;
                else if (!crit_match(&cr[k], v)) ok = 0;
            }
            if (!ok) continue;
            cnt++;
            if (sr) {
                Val sv = cell_val_at(sr, sr->r1 + i, sr->c1 + j);
                if (sv.t == V_ERR) { free(cr); return sv; }
                if (sv.t == V_NUM) { sum += sv.n; nn++; }
            }
        }
    free(cr);
    if (id == F_COUNTIFS) return v_num((double)cnt);
    if (id == F_SUMIFS) return v_num(sum);
    return nn ? v_num(sum / (double)nn) : v_err(E_DIV0);
}

/* VLOOKUP (vert 1) and HLOOKUP (vert 0) */
static Val vh_lookup(Node *n, int vert)
{
    Src S;
    Val err = v_empty(), key = scalar_of(eval(n->a[0]));
    double d;
    int approx = 1, hit = -1, len, idx, k, cmp;
    if (key.t == V_ERR) return key;
    if (!src_of(n->a[1], &S, &err)) return err;
    if (!arg_dbl(n->a[2], &d, &err)) return err;
    if (n->na > 3) {
        Val av = eval(n->a[3]);
        if (av.t == V_ERR) return av;
        if (!truth(av, &approx)) return v_err(E_VALUE);
    }
    len = vert ? S.rows : S.cols;
    idx = (int)d;
    if (idx < 1) return v_err(E_VALUE);
    if (idx > (vert ? S.cols : S.rows)) return v_err(E_REF);
    for (k = 0; k < len; k++) {
        Val v = vert ? src_get(&S, k, 0) : src_get(&S, 0, k);
        if (!approx) { if (lk_exact(key, v, 1)) { hit = k; break; } continue; }
        if (!lk_kind(key, v)) continue;
        cmp = cmp_vals(v, key);
        if (cmp <= 0) hit = k;
        else break;
    }
    if (hit < 0) return v_err(E_NA);
    {
        Val v = vert ? src_get(&S, hit, idx - 1) : src_get(&S, idx - 1, hit);
        return v.t == V_EMPTY ? v_num(0) : v;
    }
}

/* the position (from 0) of key in a one-row or one-column source, -1 when not found.
 * mode: 0 exact, -1 exact or next smaller, 1 exact or next larger, 2 wildcards (XLOOKUP);
 * 10 / -10: MATCH types 1 / -1 (sorted, stop at the first value past the key).
 * rev: search from the end. */
static int lk_find(Val key, const Src *S, int mode, int rev)
{
    int len = S->rows == 1 ? S->cols : S->rows, k, step = rev ? -1 : 1, best = -1;
    Val bv = v_empty();
    for (k = rev ? len - 1 : 0; k >= 0 && k < len; k += step) {
        Val v = S->rows == 1 ? src_get(S, 0, k) : src_get(S, k, 0);
        int cmp;
        if (mode == 0 || mode == 2) { if (lk_exact(key, v, mode == 2)) return k; continue; }
        if (!lk_kind(key, v)) continue;
        cmp = cmp_vals(v, key);
        if (mode == 10) { if (cmp <= 0) best = k; else break; continue; }
        if (mode == -10) { if (cmp >= 0) best = k; else break; continue; }
        if (cmp == 0) return k;
        if ((mode == -1 && cmp < 0) || (mode == 1 && cmp > 0))
            if (best < 0 || (mode == -1 ? cmp_vals(v, bv) > 0 : cmp_vals(v, bv) < 0)) { best = k; bv = v; }
    }
    return best;
}

/* FILTER(array, include, [if_empty]) */
static Val filter_fn(Node *n)
{
    Src S;
    Val err = v_empty(), inc, o;
    int ir, ic, byrow, len, k, keep = 0, i, j, *pick;
    if (!src_of(n->a[0], &S, &err)) return err;
    arr_ctx++;
    inc = eval(n->a[1]);
    arr_ctx--;
    if (inc.t == V_ERR) return inc;
    ir = inc.t == V_ARR ? inc.a->rows : 1;
    ic = inc.t == V_ARR ? inc.a->cols : 1;
    if (ic == 1 && ir == S.rows) byrow = 1;
    else if (ir == 1 && ic == S.cols) byrow = 0;
    else return v_err(E_VALUE);
    len = byrow ? S.rows : S.cols;
    pick = (int *)a_alloc(sizeof(int) * (size_t)(len > 0 ? len : 1));
    for (k = 0; k < len; k++) {
        Val e = inc.t == V_ARR ? inc.a->v[k] : inc;
        int t;
        if (e.t == V_ERR) return e;
        if (!truth(e, &t)) return v_err(E_VALUE);
        if (t) pick[keep++] = k;
    }
    if (!keep) return n->na > 2 ? eval(n->a[2]) : v_err(E_CALC);
    o = arr_new(byrow ? keep : S.rows, byrow ? S.cols : keep);
    for (k = 0; k < keep; k++) {
        if (byrow) for (j = 0; j < S.cols; j++) ((VArr *)o.a)->v[k * S.cols + j] = src_get(&S, pick[k], j);
        else for (i = 0; i < S.rows; i++) ((VArr *)o.a)->v[i * keep + k] = src_get(&S, i, pick[k]);
    }
    return o.a->rows * o.a->cols == 1 ? o.a->v[0] : o;
}

static double round_half_away(double x, int digits)

{
    double p = pow(10.0, digits), y = x * p, t = trunc(y), f = fabs(y - t);
    if (fabs(f - 0.5) < 1e-9 * (fabs(y) > 1 ? fabs(y) : 1)) y = t + (y < 0 ? -1 : 1);
    else y = round(y);
    return y / p;
}

static Val today_now(int with_time)
{
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    Val v;
    double serial;
    if (!tm) return v_err(E_VALUE);
    serial = (double)(days_from_civil(tm->tm_year + 1900, (unsigned)tm->tm_mon + 1, (unsigned)tm->tm_mday) + EXCEL_EPOCH_SHIFT);
    if (with_time) serial += (tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec) / 86400.0;
    v = v_num(serial);
    v.fmt = with_time ? 2 : 1;
    return v;
}

static Val call_fn(Node *n)
{
    int id = fdefs[n->fn].id, i, r, c;
    Val err = v_empty();
    char b0[64];
    const char *s;
    double d, e;
    if (n->na < fdefs[n->fn].min || n->na > fdefs[n->fn].max) return v_err(E_VALUE);
    switch (id) {
    case F_SUM: case F_AVERAGE: case F_MIN: case F_MAX: case F_COUNT: case F_COUNTA: {
        Agg g;
        Val ev;
        memset(&g, 0, sizeof(g));
        g.lenient = id == F_COUNT || id == F_COUNTA;
        ev = agg_run(n->a, n->na, &g);
        if (ev.t == V_ERR) return ev;
        switch (id) {
        case F_SUM: return v_num(g.sum);
        case F_AVERAGE: return g.cnt ? v_num(g.sum / (double)g.cnt) : v_err(E_DIV0);
        case F_MIN: return v_num(g.any ? g.mn : 0);
        case F_MAX: return v_num(g.any ? g.mx : 0);
        case F_COUNT: return v_num((double)g.cnt);
        default: return v_num((double)g.cnta);
        }
    }
    case F_IF: {
        Val cv = eval(n->a[0]);
        int t;
        if (cv.t == V_ERR) return cv;
        if (!truth(cv, &t)) return v_err(E_VALUE);
        if (t) return eval(n->a[1]);
        return n->na > 2 ? eval(n->a[2]) : v_bool(0);
    }
    case F_IFERROR: {
        Val v = eval(n->a[0]);
        return v.t == V_ERR ? eval(n->a[1]) : v;
    }
    case F_AND: case F_OR: {
        int any = 0, res = id == F_AND;
        for (i = 0; i < n->na; i++) {
            Node *x = n->a[i];
            if (is_area(x)) {
                for (r = x->r1; r <= x->r2; r++)
                    for (c = x->c1; c <= x->c2; c++) {
                        Val v = cell_val_at(x, r, c);
                        if (v.t == V_ERR) return v;
                        if (v.t == V_NUM || v.t == V_BOOL) {
                            any = 1;
                            res = id == F_AND ? (res && v.n != 0) : (res || v.n != 0);
                        }
                    }
            } else {
                Val v = eval(x);
                int t;
                if (v.t == V_ERR) return v;
                if (!truth(v, &t)) return v_err(E_VALUE);
                any = 1;
                res = id == F_AND ? (res && t) : (res || t);
            }
        }
        return any ? v_bool(res) : v_err(E_VALUE);
    }
    case F_NOT: {
        Val v = eval(n->a[0]);
        int t;
        if (v.t == V_ERR) return v;
        if (!truth(v, &t)) return v_err(E_VALUE);
        return v_bool(!t);
    }
    case F_ROUND:
        if (!arg_dbl(n->a[0], &d, &err) || !arg_dbl(n->a[1], &e, &err)) return err;
        return v_num(round_half_away(d, (int)e));
    case F_ABS:
        if (!arg_dbl(n->a[0], &d, &err)) return err;
        return v_num(fabs(d));
    case F_SQRT:
        if (!arg_dbl(n->a[0], &d, &err)) return err;
        return d < 0 ? v_err(E_NUM) : v_num(sqrt(d));
    case F_POWER:
        if (!arg_dbl(n->a[0], &d, &err) || !arg_dbl(n->a[1], &e, &err)) return err;
        if (d == 0 && e < 0) return v_err(E_DIV0);
        d = pow(d, e);
        return isfinite(d) ? v_num(d) : v_err(E_NUM);
    case F_MOD:
        if (!arg_dbl(n->a[0], &d, &err) || !arg_dbl(n->a[1], &e, &err)) return err;
        if (e == 0) return v_err(E_DIV0);
        return v_num(d - e * floor(d / e));
    case F_INT:
        if (!arg_dbl(n->a[0], &d, &err)) return err;
        return v_num(floor(d));
    case F_PI: return v_num(3.14159265358979323846);
    case F_TODAY: return today_now(0);
    case F_NOW: return today_now(1);
    case F_LEN:
        if (!arg_str(n->a[0], b0, sizeof b0, &s, &err)) return err;
        return v_num((double)u8_len(s));
    case F_UPPER: case F_LOWER: case F_TRIM: {
        size_t l, k;
        char *o;
        if (!arg_str(n->a[0], b0, sizeof b0, &s, &err)) return err;
        l = strlen(s);
        o = a_alloc(l + 1);
        if (id == F_TRIM) {
            size_t w = 0;
            int sp = 1;
            for (k = 0; k < l; k++) {
                if (s[k] == ' ') { if (!sp) { o[w++] = ' '; sp = 1; } }
                else { o[w++] = s[k]; sp = 0; }
            }
            if (w > 0 && o[w - 1] == ' ') w--;
            o[w] = 0;
        } else {
            for (k = 0; k < l; k++) {
                unsigned char ch = (unsigned char)s[k];
                o[k] = (char)(id == F_UPPER ? (ch < 128 ? toupper(ch) : ch) : (ch < 128 ? tolower(ch) : ch));
            }
            o[l] = 0;
        }
        return v_str(o);
    }
    case F_CONCAT: {
        SB sb = { 0, 0, 0 };
        for (i = 0; i < n->na; i++) {
            Node *x = n->a[i];
            if (is_area(x)) {
                for (r = x->r1; r <= x->r2; r++)
                    for (c = x->c1; c <= x->c2; c++) {
                        Val v = cell_val_at(x, r, c);
                        if (v.t == V_ERR) { free(sb.s); return v; }
                        sb_str(&sb, str_of(v, b0, sizeof b0));
                    }
            } else {
                Val v = eval(x);
                if (v.t == V_ARR) {              /* phase 3: every value of a block */
                    int k;
                    for (k = 0; k < v.a->rows * v.a->cols; k++) {
                        if (v.a->v[k].t == V_ERR) { free(sb.s); return v.a->v[k]; }
                        sb_str(&sb, str_of(v.a->v[k], b0, sizeof b0));
                    }
                    continue;
                }
                if (v.t == V_ERR) { free(sb.s); return v; }
                sb_str(&sb, str_of(v, b0, sizeof b0));
            }
        }
        s = a_str(sb.s ? sb.s : "", sb.n);
        free(sb.s);
        return v_str(s);
    }
    case F_LEFT: case F_RIGHT: {
        long cnt = 1, len;
        if (!arg_str(n->a[0], b0, sizeof b0, &s, &err)) return err;
        if (n->na > 1) {
            if (!arg_dbl(n->a[1], &d, &err)) return err;
            if (d < 0) return v_err(E_VALUE);
            cnt = (long)d;
        }
        len = u8_len(s);
        if (id == F_LEFT) return v_str(a_str(s, u8_off(s, cnt)));
        if (cnt >= len) return v_str(a_str(s, strlen(s)));
        s += u8_off(s, len - cnt);
        return v_str(a_str(s, strlen(s)));
    }
    case F_MID: {
        long start, cnt, len;
        size_t from, bytes;
        if (!arg_str(n->a[0], b0, sizeof b0, &s, &err)) return err;
        if (!arg_dbl(n->a[1], &d, &err) || !arg_dbl(n->a[2], &e, &err)) return err;
        if (d < 1 || e < 0) return v_err(E_VALUE);
        start = (long)d;
        cnt = (long)e;
        len = u8_len(s);
        if (start - 1 >= len) return v_str("");
        from = u8_off(s, start - 1);
        bytes = u8_off(s + from, cnt);
        return v_str(a_str(s + from, bytes));
    }
    case F_SUMIF: case F_COUNTIF: {
        Node *rg = n->a[0], *sr = (id == F_SUMIF && n->na > 2) ? n->a[2] : n->a[0];
        Val cv;
        Crit cr;
        double sum = 0;
        long cnt = 0;
        if (!is_area(rg) || !is_area(sr)) return v_err(E_VALUE);
        cv = eval(n->a[1]);
        if (cv.t == V_ERR) return cv;
        crit_parse(cv, &cr);
        for (r = rg->r1; r <= rg->r2; r++)
            for (c = rg->c1; c <= rg->c2; c++) {
                Val v = cell_val_at(rg, r, c);
                if (v.t == V_ERR && !(cr.op == '=' && !cr.isnum)) continue;
                if (!crit_match(&cr, v)) continue;
                cnt++;
                if (id == F_SUMIF) {
                    int sr_r = sr->r1 + (r - rg->r1), sr_c = sr->c1 + (c - rg->c1);
                    Val sv = cell_val_at(sr, sr_r, sr_c);
                    if (sv.t == V_ERR) return sv;
                    if (sv.t == V_NUM) sum += sv.n;
                }
            }
        return id == F_SUMIF ? v_num(sum) : v_num((double)cnt);
    }
    case F_VLOOKUP: return vh_lookup(n, 1);
    /* ---------- phase 3 ---------- */
    case F_HLOOKUP: return vh_lookup(n, 0);
    case F_COUNTIFS: case F_SUMIFS: case F_AVERAGEIFS: return ifs_run(n, id);
    case F_FILTER: return filter_fn(n);
    case F_MATCH: {
        Src S;
        Val key = scalar_of(eval(n->a[0]));
        int mode = 1, k;
        if (key.t == V_ERR) return key;
        if (!src_of(n->a[1], &S, &err)) return err;
        if (n->na > 2) {
            if (!arg_dbl(n->a[2], &d, &err)) return err;
            mode = d > 0 ? 1 : d < 0 ? -1 : 0;
        }
        if (S.rows != 1 && S.cols != 1) return v_err(E_NA);
        k = lk_find(key, &S, mode == 0 ? 2 : mode * 10, 0);
        return k < 0 ? v_err(E_NA) : v_num((double)(k + 1));
    }
    case F_INDEX: {
        Src S;
        int ri, ci;
        if (!src_of(n->a[0], &S, &err)) return err;
        if (!arg_dbl(n->a[1], &d, &err)) return err;
        if (n->na > 2) {
            if (!arg_dbl(n->a[2], &e, &err)) return err;
            ri = (int)d;
            ci = (int)e;
        } else if (S.rows == 1 && S.cols > 1) {     /* one row: the number picks a column */
            ri = 1;
            ci = (int)d;
        } else {
            ri = (int)d;
            ci = S.cols == 1 ? 1 : 0;
        }
        if (d < 0 || (n->na > 2 && e < 0)) return v_err(E_VALUE);
        if (ri > S.rows || ci > S.cols) return v_err(E_REF);
        if (ri == 0 && ci == 0) return src_block(&S, 0, S.rows, 0, S.cols);
        if (ri == 0) return src_block(&S, 0, S.rows, ci - 1, 1);
        if (ci == 0) return src_block(&S, ri - 1, 1, 0, S.cols);
        return src_get(&S, ri - 1, ci - 1);
    }
    case F_XLOOKUP: {
        Src L, RS;
        Val key = scalar_of(eval(n->a[0]));
        int mode = 0, search = 1, k, vert;
        if (key.t == V_ERR) return key;
        if (!src_of(n->a[1], &L, &err) || !src_of(n->a[2], &RS, &err)) return err;
        if (n->na > 4) {
            if (!arg_dbl(n->a[4], &d, &err)) return err;
            mode = (int)d;
            if (mode < -1 || mode > 2 || d != floor(d)) return v_err(E_VALUE);
        }
        if (n->na > 5) {
            if (!arg_dbl(n->a[5], &e, &err)) return err;
            search = (int)e;
            if (e != floor(e) || !(search == 1 || search == -1 || search == 2 || search == -2)) return v_err(E_VALUE);
        }
        if (L.rows != 1 && L.cols != 1) return v_err(E_VALUE);
        vert = L.cols == 1;
        if (vert ? RS.rows != L.rows : RS.cols != L.cols) return v_err(E_VALUE);
        k = lk_find(key, &L, mode, search < 0);
        if (k < 0) return n->na > 3 ? eval(n->a[3]) : v_err(E_NA);
        {
            Val v = vert ? src_block(&RS, k, 1, 0, RS.cols) : src_block(&RS, 0, RS.rows, k, 1);
            return v.t == V_EMPTY ? v_num(0) : v;
        }
    }
    }
    return v_err(E_NAME);
}

static Val eval(Node *n)
{
    Val a, b;
    switch (n->k) {
    case N_NUM: return v_num(n->num);
    case N_STR: return v_str(n->str);
    case N_BOOL: return v_bool((int)n->num);
    case N_ERR: return v_err(n->err);
    case N_REF: return cell_val_at(n, n->r1, n->c1);
    case N_RANGE: return arr_ctx ? range_block(n) : v_err(E_VALUE);
    case N_NEG: case N_PCT:
        a = eval(n->a[0]);
        if (a.t == V_ARR) return bin_arr(n->k == N_NEG ? '*' : '/', a, v_num(n->k == N_NEG ? -1 : 100));
        a = num_of(a);
        if (a.t == V_ERR) return a;
        return v_num(n->k == N_NEG ? -a.n : a.n / 100.0);
    case N_FUN: return call_fn(n);
    case N_BIN:
        a = eval(n->a[0]);
        if (a.t == V_ERR) return a;
        b = eval(n->a[1]);
        if (a.t == V_ARR || b.t == V_ARR) return bin_arr(n->op, a, b);
        return bin_scalar(n->op, a, b);
    }
    return v_err(E_VALUE);
}

/* ================= rewriting references in formula text =================
 * used to move a formula (copy, fill: shift) and to fix formulas after rows or columns are
 * inserted or deleted */

enum { RW_SHIFT, RW_INSROW, RW_DELROW, RW_INSCOL, RW_DELCOL, RW_RENAME, RW_DELSHEET };

/* phase 2: for RW_INSROW..RW_DELCOL only references to sheet rw_target change; rw_home is the
 * sheet that holds the formula (unqualified references point there). RW_RENAME (a = sheet)
 * writes rw_newname into the references to that sheet, RW_DELSHEET (a = sheet) turns them into
 * #REF!. */
static int rw_home, rw_target;
static const char *rw_newname = "";

static void emit_sheet_prefix(SB *o, const char *name)
{
    int plain = isalpha((unsigned char)name[0]) || name[0] == '_', l;
    const char *p;
    Ref t;
    for (p = name; *p && plain; p++) if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '.')) plain = 0;
    if (plain && parse_ref_at(name, &t, &l) && !name[l]) plain = 0;      /* "AB1" looks like a cell */
    if (plain) { sb_str(o, name); sb_chr(o, '!'); return; }
    sb_chr(o, '\'');
    for (p = name; *p; p++) { if (*p == '\'') sb_chr(o, '\''); sb_chr(o, *p); }
    sb_str(o, "'!");
}

/* length of the reference or range at s, 0 when there is none */
static int ref_token_len(const char *s)
{
    Ref a, b;
    int l1 = 0, l2 = 0;
    if (!parse_ref_at(s, &a, &l1)) return 0;
    if (s[l1] == ':' && parse_ref_at(s + l1 + 1, &b, &l2)) return l1 + 1 + l2;
    return l1;
}

static void emit_ref(SB *o, int r, int c, int rabs, int cabs)
{
    char nm[8];
    col_name(c, nm);
    if (cabs) sb_chr(o, '$');
    sb_str(o, nm);
    if (rabs) sb_chr(o, '$');
    sb_fmt(o, "%d", r + 1);
}

/* new lo..hi after inserting/deleting n items at 'at'; 0 = the reference is gone */
static int rw_axis(int del, int at, int n, int *lo, int *hi, int range)
{
    if (!del) {
        if (*lo >= at) *lo += n;
        if (*hi >= at) *hi += n;
        return 1;
    }
    if (!range) {
        if (*lo >= at && *lo < at + n) return 0;
        if (*lo >= at + n) *lo -= n;
        *hi = *lo;
        return 1;
    }
    {
        int nl = *lo < at ? *lo : (*lo < at + n ? at : *lo - n);
        int nh = *hi < at ? *hi : (*hi < at + n ? at - 1 : *hi - n);
        if (nh < nl) return 0;
        *lo = nl;
        *hi = nh;
        return 1;
    }
}

static void rewrite_formula(const char *src, int mode, int a, int b, SB *o)
{
    int i = 0, n = (int)strlen(src), qual = -3;     /* qual: sheet named just before the next reference */
    while (i < n) {
        char ch = src[i];
        int prevok;
        if (ch == '"') {
            int j = i + 1;
            while (j < n) {
                if (src[j] == '"') {
                    if (j + 1 < n && src[j + 1] == '"') { j += 2; continue; }
                    break;
                }
                j++;
            }
            j = j < n ? j + 1 : n;
            sb_add(o, src + i, (size_t)(j - i));
            i = j;
            continue;
        }
        prevok = i == 0 || !(isalnum((unsigned char)src[i - 1]) || src[i - 1] == '_' || src[i - 1] == '.');
        if ((ch == '\'' || isalpha((unsigned char)ch) || ch == '_' || (unsigned char)ch >= 0x80) && prevok && qual == -3) {
            char sn[64];
            int pl = parse_sheet_prefix(src + i, sn, sizeof sn);
            if (pl) {
                int si = sheet_find(sn);
                if (mode == RW_DELSHEET && si == a) {
                    sb_str(o, "#REF!");
                    i += pl + ref_token_len(src + i + pl);
                    continue;
                }
                if (mode == RW_RENAME && si == a) emit_sheet_prefix(o, rw_newname);
                else sb_add(o, src + i, (size_t)pl);
                i += pl;
                qual = si >= 0 ? si : -2;
                continue;
            }
        }
        if ((ch == '$' || isalpha((unsigned char)ch)) && (prevok || qual != -3)) {
            int eff = qual != -3 ? qual : rw_home;
            Ref r1, r2;
            qual = -3;
            int l1 = 0, l2 = 0, st = parse_ref_at(src + i, &r1, &l1), st2 = 0, isr = 0, total;
            if (st) {
                if (src[i + l1] == ':') {
                    st2 = parse_ref_at(src + i + l1 + 1, &r2, &l2);
                    isr = st2 != 0;
                }
                total = l1 + (isr ? 1 + l2 : 0);
                if (mode == RW_RENAME || mode == RW_DELSHEET || (mode != RW_SHIFT && eff != rw_target)) {
                    sb_add(o, src + i, (size_t)total);       /* not affected */
                } else if (st == 1 && (!isr || st2 == 1)) {
                    int ok = 1;
                    if (isr) {
                        if ((mode == RW_INSROW || mode == RW_DELROW) ? r2.r < r1.r : (mode == RW_INSCOL || mode == RW_DELCOL) ? r2.c < r1.c : 0) {
                            Ref t = r1; r1 = r2; r2 = t;
                        }
                    }
                    if (mode == RW_SHIFT) {
                        if (!r1.rabs) r1.r += a;
                        if (!r1.cabs) r1.c += b;
                        if (r1.r < 0 || r1.r >= MAXR || r1.c < 0 || r1.c >= MAXC) ok = 0;
                        if (isr) {
                            if (!r2.rabs) r2.r += a;
                            if (!r2.cabs) r2.c += b;
                            if (r2.r < 0 || r2.r >= MAXR || r2.c < 0 || r2.c >= MAXC) ok = 0;
                        }
                    } else if (mode == RW_INSROW || mode == RW_DELROW) {
                        int lo = r1.r, hi = isr ? r2.r : r1.r;
                        ok = rw_axis(mode == RW_DELROW, a, b, &lo, &hi, isr);
                        r1.r = lo;
                        r2.r = hi;
                        if (ok && (r1.r >= MAXR || r2.r >= MAXR)) ok = 0;
                    } else {
                        int lo = r1.c, hi = isr ? r2.c : r1.c;
                        ok = rw_axis(mode == RW_DELCOL, a, b, &lo, &hi, isr);
                        r1.c = lo;
                        r2.c = hi;
                        if (ok && (r1.c >= MAXC || r2.c >= MAXC)) ok = 0;
                    }
                    if (!ok) sb_str(o, "#REF!");
                    else {
                        emit_ref(o, r1.r, r1.c, r1.rabs, r1.cabs);
                        if (isr) { sb_chr(o, ':'); emit_ref(o, r2.r, r2.c, r2.rabs, r2.cabs); }
                    }
                } else {
                    sb_add(o, src + i, (size_t)total);
                }
                i += total;
                continue;
            }
            {
                int j = i;
                while (j < n && (isalnum((unsigned char)src[j]) || src[j] == '_' || src[j] == '.')) j++;
                if (j == i) j = i + 1;
                sb_add(o, src + i, (size_t)(j - i));
                i = j;
                continue;
            }
        }
        qual = -3;
        sb_chr(o, ch);
        i++;
    }
}

/* raw text of a cell moved by (dr, dc); only formulas change. Caller frees. */
static char *shifted_raw(const char *raw, int dr, int dc)
{
    SB o = { 0, 0, 0 };
    if (raw[0] != '=' || !raw[1] || (!dr && !dc)) return xstrdup(raw);
    rewrite_formula(raw, RW_SHIFT, dr, dc, &o);
    return o.s ? o.s : xstrdup("");
}

/* ================= .rsh and CSV ================= */

static void ser_text(SB *b, const char *t)
{
    for (; *t; t++) {
        if (*t == '\\') sb_str(b, "\\\\");
        else if (*t == '\n') sb_str(b, "\\n");
        else if (*t == '\r') sb_str(b, "\\r");
        else sb_chr(b, *t);
    }
}

static void unescape(char *s)
{
    char *d = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1] == 'n') { *d++ = '\n'; s++; }
        else if (*s == '\\' && s[1] == 'r') { *d++ = '\r'; s++; }
        else if (*s == '\\' && s[1] == '\\') { *d++ = '\\'; s++; }
        else *d++ = *s;
    }
    *d = 0;
}

static void view_save(void);

/* a workbook that phase 1 could hold too (one sheet called Sheet1, no phase 2 settings) is
 * written as version 1, so older rozsheets builds still open it */
static int needs_v2(void)
{
    Sheet *s = SH[0];
    int r, c;
    if (nsheets != 1 || strcmp(s->name, "Sheet1") || s->frz_r || s->frz_c || s->nrules || s->tabcol || s->nogrid || s->zoom != 100)
        return 1;
    for (r = 0; r < MAXR; r++) if (s->hidr[r]) return 1;
    for (c = 0; c < MAXC; c++) if (s->hidc[c]) return 1;
    for (r = 0; r < MAXR; r++)
        for (c = 0; c < MAXC; c++)
            if (s->cells_[r][c] && (!s->cells_[r][c]->raw[0] || !fmt_is_default(&s->cells_[r][c]->f))) return 1;
    return 0;
}

static void serialize(SB *b)
{
    int r, c, i, k, v2;
    Sheet *save = ES;
    view_save();
    v2 = needs_v2();
    sb_str(b, v2 ? "rozsheets 2\n" : "rozsheets 1\n");
    for (i = 0; i < nsheets; i++) {
        ES = SH[i];
        if (v2) {
            sb_str(b, "s ");
            ser_text(b, ES->name);
            sb_chr(b, '\n');
            if (ES->tabcol) sb_fmt(b, "t %06x\n", ES->tabcol & 0xFFFFFF);
            sb_fmt(b, "v %d %d %d %d %d %d %d %d %d %d %d %d\n", ES->cr, ES->cc, ES->ar, ES->ac, ES->er, ES->ec,
                   ES->scroll_r, ES->scroll_c, ES->frz_r, ES->frz_c, ES->zoom, !ES->nogrid);
            for (r = 0; r < MAXR; r++) if (ES->hidr[r]) sb_fmt(b, "x r %d\n", r);
            for (c = 0; c < MAXC; c++) if (ES->hidc[c]) sb_fmt(b, "x c %d\n", c);
            for (k = 0; k < ES->nrules; k++) {
                CRule *q = &ES->rules[k];
                sb_fmt(b, "k %d %d %d %d %d %.17g %.17g %x %x %d ", q->r1, q->c1, q->r2, q->c2, q->op, q->a, q->b, q->fg, q->bg, q->bold);
                ser_text(b, q->text);
                sb_chr(b, '\n');
            }
        }
        for (c = 0; c < MAXC; c++) if (colw[c] != DEF_CW) sb_fmt(b, "w %d %d\n", c, colw[c]);
        for (r = 0; r < MAXR; r++) if (rowh[r] != DEF_RH) sb_fmt(b, ES->rowman[r] ? "h %d %d\n" : "h %d %d a\n", r, rowh[r]);
        for (r = 0; r < MAXR; r++)
            for (c = 0; c < MAXC; c++)
                if (G[r][c]) {
                    Cell *x = G[r][c];
                    if (x->raw[0]) {
                        sb_fmt(b, "c %d %d ", r, c);
                        ser_text(b, x->raw);
                        sb_chr(b, '\n');
                    }
                    if (!fmt_is_default(&x->f)) {
                        Fmt *f = &x->f;
                        sb_fmt(b, "f %d %d %d %d %d %d %d %d %d %d %d %d %d %x %x\n", r, c, f->bold, f->ital, f->und, f->halign,
                               f->valign, f->wrap, f->nfmt, f->dec, f->border, f->font, f->size, f->fg, f->bg);
                    }
                }
    }
    ES = save;
    if (v2) sb_fmt(b, "a %d\n", cur_sh);
}

/* replaces the whole workbook; returns 0, or -1 when the text is not a rozsheets file (workbook
 * untouched) */
static int load_rsh(const char *text)
{
    char *buf, *line, *next;
    int ok = 0, named = 0, skip = 0, active = 0;
    if (strncmp(text, "rozsheets ", 10)) return -1;
    buf = xstrdup(text);
    book_reset();
    for (line = buf; line && *line; line = next) {
        int a, b, off = 0;
        next = strchr(line, '\n');
        if (next) *next++ = '\0';
        if (line[0] && line[strlen(line) - 1] == '\r') line[strlen(line) - 1] = '\0';
        if (!ok) { ok = 1; continue; }
        if (line[0] == 's' && line[1] == ' ') {
            char why[128], nm[SHNAME];
            unescape(line + 2);
            snprintf(nm, sizeof nm, "%s", line + 2);
            if (!named) {
                named = 1;
                if (sheet_name_ok(nm, 0, why, sizeof why)) snprintf(SH[0]->name, sizeof SH[0]->name, "%s", nm);
                skip = 0;
            } else {
                int idx = sheet_insert(nsheets, sheet_name_ok(nm, -1, why, sizeof why) ? nm : NULL);
                skip = idx < 0;
                if (!skip) ES = SH[idx];
            }
            continue;
        }
        if (skip) continue;
        if (line[0] == 'w' && sscanf(line + 1, "%d %d", &a, &b) == 2) {
            if (a >= 0 && a < MAXC && b >= 12 && b <= 800) colw[a] = b;
        } else if (line[0] == 'h' && sscanf(line + 1, "%d %d", &a, &b) == 2) {
            /* phase 3: " a" at the end = height made by wrapped text, else set by hand */
            size_t ll = strlen(line);
            while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' ')) ll--;
            if (a >= 0 && a < MAXR && b >= 8 && b <= 400) { rowh[a] = b; ES->rowman[a] = !(ll > 2 && line[ll - 1] == 'a' && line[ll - 2] == ' '); }
        } else if (line[0] == 'c' && sscanf(line + 1, "%d %d %n", &a, &b, &off) >= 2 && off > 0) {
            char *t = line + 1 + off;
            if (a >= 0 && a < MAXR && b >= 0 && b < MAXC) {
                unescape(t);
                cell_set(a, b, t);
            }
        } else if (line[0] == 'f') {
            int v[13];
            unsigned fg = 0, bg = 0;
            if (sscanf(line + 1, "%d %d %d %d %d %d %d %d %d %d %d %d %d %x %x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7],
                       &v[8], &v[9], &v[10], &v[11], &v[12], &fg, &bg) == 15 && v[0] >= 0 && v[0] < MAXR && v[1] >= 0 && v[1] < MAXC) {
                Cell *x = cell_get(v[0], v[1]);
                Fmt *f = &x->f;
                f->bold = (unsigned char)(v[2] != 0); f->ital = (unsigned char)(v[3] != 0); f->und = (unsigned char)(v[4] != 0);
                f->halign = (unsigned char)(v[5] & 3); f->valign = (unsigned char)(v[6] % 3); f->wrap = (unsigned char)(v[7] != 0);
                f->nfmt = (unsigned char)(v[8] >= 0 && v[8] < NF_COUNT ? v[8] : 0); f->dec = (unsigned char)(v[9] & 15);
                f->border = (unsigned char)(v[10] & 31); f->font = (unsigned char)(v[11] & 3);
                f->size = (unsigned char)(v[12] >= 0 && v[12] <= 72 ? v[12] : 0);
                f->fg = fg ? (fg | COLSET) : 0;
                f->bg = bg ? (bg | COLSET) : 0;
                if (x->raw[0] && f->nfmt == NF_TEXT) { char *t = xstrdup(x->raw); cell_set(v[0], v[1], t); free(t); }
                cell_tidy(v[0], v[1]);
            }
        } else if (line[0] == 'x' && sscanf(line + 3, "%d", &a) == 1) {
            if (line[2] == 'r' && a >= 0 && a < MAXR) ES->hidr[a] = 1;
            if (line[2] == 'c' && a >= 0 && a < MAXC) ES->hidc[a] = 1;
        } else if (line[0] == 'v') {
            int v[12];
            if (sscanf(line + 1, "%d %d %d %d %d %d %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8],
                       &v[9], &v[10], &v[11]) == 12) {
                int k;
                for (k = 0; k < 8; k++) if (v[k] < 0) v[k] = 0;
                ES->cr = v[0] < MAXR ? v[0] : 0; ES->cc = v[1] < MAXC ? v[1] : 0;
                ES->ar = v[2] < MAXR ? v[2] : 0; ES->ac = v[3] < MAXC ? v[3] : 0;
                ES->er = v[4] < MAXR ? v[4] : 0; ES->ec = v[5] < MAXC ? v[5] : 0;
                ES->scroll_r = v[6] < MAXR ? v[6] : 0; ES->scroll_c = v[7] < MAXC ? v[7] : 0;
                ES->frz_r = v[8] >= 0 && v[8] < MAXR ? v[8] : 0; ES->frz_c = v[9] >= 0 && v[9] < MAXC ? v[9] : 0;
                ES->zoom = v[10] >= 50 && v[10] <= 200 ? v[10] : 100;
                ES->nogrid = !v[11];
            }
        } else if (line[0] == 't' && sscanf(line + 1, "%x", (unsigned *)&a) == 1) {
            ES->tabcol = ((unsigned)a & 0xFFFFFF) | COLSET;
        } else if (line[0] == 'k' && ES->nrules < MAXRULES) {
            CRule q;
            memset(&q, 0, sizeof q);
            if (sscanf(line + 1, "%d %d %d %d %d %lf %lf %x %x %d %n", &q.r1, &q.c1, &q.r2, &q.c2, &q.op, &q.a, &q.b, &q.fg, &q.bg, &q.bold, &off) >= 10 &&
                q.r1 >= 0 && q.r2 < MAXR && q.c1 >= 0 && q.c2 < MAXC && q.r1 <= q.r2 && q.c1 <= q.c2) {
                if (off > 0) { unescape(line + 1 + off); snprintf(q.text, sizeof q.text, "%s", line + 1 + off); }
                ES->rules[ES->nrules++] = q;
            }
        } else if (line[0] == 'a' && sscanf(line + 1, "%d", &a) == 1) {
            active = a;
        }
    }
    free(buf);
    if (active < 0 || active >= nsheets) active = 0;
    cur_sh = active;
    ES = SH[cur_sh];
    reparse_all();
    recalc_all();
    return 0;
}

static void csv_field(SB *o, const char *t)
{
    int q = 0;
    const char *p;
    for (p = t; *p; p++) if (*p == ',' || *p == '"' || *p == '\n' || *p == '\r') q = 1;
    if (t[0] == ' ' || (*t && t[strlen(t) - 1] == ' ')) q = 1;
    if (!q) { sb_str(o, t); return; }
    sb_chr(o, '"');
    for (p = t; *p; p++) {
        if (*p == '"') sb_chr(o, '"');
        sb_chr(o, *p);
    }
    sb_chr(o, '"');
}

/* the values as shown, comma separated */
static void export_csv(SB *o)
{
    int r, c, mr, mc;
    char buf[64];
    if (!max_used(&mr, &mc)) return;
    for (r = 0; r <= mr; r++) {
        for (c = 0; c <= mc; c++) {
            if (c) sb_chr(o, ',');
            csv_field(o, cell_text(r, c, buf, sizeof buf));
        }
        sb_chr(o, '\n');
    }
}

/* CSV or tab separated text -> cells starting at (r0, c0); returns the number of cells set */
static void put_field(SB *f, int r, int c, int *count, int *cut)
{
    if (r < MAXR && c < MAXC) {
        if (f->n) { cell_set(r, c, f->s); (*count)++; }
        else cell_set(r, c, "");
    } else {
        *cut = 1;
    }
    f->n = 0;
    if (f->s) f->s[0] = 0;
}

static int import_delimited(const char *t, size_t len, int r0, int c0, char delim, int *cut)
{
    SB f = { 0, 0, 0 };
    size_t i = 0;
    int r = r0, c = c0, inq = 0, count = 0, started = 0;
    *cut = 0;
    for (;;) {
        int end = i >= len;
        char ch = end ? '\0' : t[i];
        if (inq) {
            if (end) { put_field(&f, r, c, &count, cut); break; }
            if (ch == '"') {
                if (i + 1 < len && t[i + 1] == '"') { sb_chr(&f, '"'); i += 2; continue; }
                inq = 0;
            } else {
                sb_chr(&f, ch);
            }
            i++;
            continue;
        }
        if (ch == '"' && f.n == 0 && !started) { inq = 1; started = 1; i++; continue; }
        if (end || ch == delim || ch == '\n' || ch == '\r') {
            if (end && !started && f.n == 0 && c == c0) break;       /* nothing pending */
            put_field(&f, r, c, &count, cut);
            started = 0;
            if (end) break;
            if (ch == delim) c++;
            else {
                if (ch == '\r' && i + 1 < len && t[i + 1] == '\n') i++;
                r++;
                c = c0;
            }
            i++;
            continue;
        }
        sb_chr(&f, ch);
        started = 1;
        i++;
    }
    free(f.s);
    return count;
}

/* ================= selection, files, undo ================= */

static int cr, cc;                  /* active cell */
static int ar, ac, er, ec;          /* selection: anchor and the far corner */
static int scroll_r, scroll_c;
static char path[512];
static int untitled = 1, modified;
static char status_msg[600];

static void sel_range(int *r1, int *c1, int *r2, int *c2)
{
    *r1 = ar < er ? ar : er;
    *r2 = ar < er ? er : ar;
    *c1 = ac < ec ? ac : ec;
    *c2 = ac < ec ? ec : ac;
}

static void set_active(int r, int c)
{
    if (r < 0) r = 0;
    if (r >= MAXR) r = MAXR - 1;
    if (c < 0) c = 0;
    if (c >= MAXC) c = MAXC - 1;
    cr = ar = er = r;
    cc = ac = ec = c;
}

/* the cursor / selection / scroll globals belong to the active sheet; each sheet keeps its own */
static void view_save(void)
{
    Sheet *s;
    if (!nsheets) return;
    s = SH[cur_sh];
    s->cr = cr; s->cc = cc; s->ar = ar; s->ac = ac; s->er = er; s->ec = ec;
    s->scroll_r = scroll_r; s->scroll_c = scroll_c;
}

static void view_load(void)
{
    Sheet *s = SH[cur_sh];
    ES = s;
    cr = s->cr; cc = s->cc; ar = s->ar; ac = s->ac; er = s->er; ec = s->ec;
    scroll_r = s->scroll_r; scroll_c = s->scroll_c;
}

static void sheet_activate(int i)
{
    if (i < 0 || i >= nsheets) return;
    view_save();
    cur_sh = i;
    view_load();
}

#define UNDO_MAX 100
#define UNDO_BYTES (96L * 1024 * 1024)       /* all snapshots together */
typedef struct { char *doc; long len; int cr, cc, ar, ac, er, ec, sh; } Snap;
static Snap undo_s[UNDO_MAX], redo_s[UNDO_MAX];
static int nundo, nredo;

static void snap_take(Snap *s)
{
    SB b = { 0, 0, 0 };
    serialize(&b);
    s->doc = b.s;
    s->len = (long)b.n;
    s->cr = cr; s->cc = cc; s->ar = ar; s->ac = ac; s->er = er; s->ec = ec;
    s->sh = cur_sh;
}

static void snap_restore(const Snap *s)
{
    load_rsh(s->doc);
    cur_sh = s->sh >= 0 && s->sh < nsheets ? s->sh : 0;
    view_load();
    cr = s->cr; cc = s->cc; ar = s->ar; ac = s->ac; er = s->er; ec = s->ec;
}

static long stack_bytes(const Snap *st, int n)
{
    long t = 0;
    int i;
    for (i = 0; i < n; i++) t += st[i].len;
    return t;
}

static void stack_push(Snap *st, int *n, Snap s)
{
    if (*n == UNDO_MAX) {
        free(st[0].doc);
        memmove(st, st + 1, (UNDO_MAX - 1) * sizeof(Snap));
        (*n)--;
    }
    st[(*n)++] = s;
    while (*n > 1 && stack_bytes(st, *n) > UNDO_BYTES) {   /* big workbooks: keep fewer steps */
        free(st[0].doc);
        memmove(st, st + 1, (size_t)(*n - 1) * sizeof(Snap));
        (*n)--;
    }
}

/* call before every change */
static void undo_point(void)
{
    Snap s;
    modified = 1;
    snap_take(&s);
    stack_push(undo_s, &nundo, s);
    while (nredo > 0) free(redo_s[--nredo].doc);
}

static void do_undo(int redo)
{
    Snap cur, s;
    Snap *from = redo ? redo_s : undo_s, *to = redo ? undo_s : redo_s;
    int *nf = redo ? &nredo : &nundo, *nt = redo ? &nundo : &nredo;
    if (*nf == 0) { snprintf(status_msg, sizeof(status_msg), redo ? "Nothing to redo" : "Nothing to undo"); return; }
    snap_take(&cur);
    stack_push(to, nt, cur);
    s = from[--(*nf)];
    snap_restore(&s);
    free(s.doc);
    modified = 1;
}

static void reset_undo(void)
{
    while (nundo > 0) free(undo_s[--nundo].doc);
    while (nredo > 0) free(redo_s[--nredo].doc);
}

static void report_error(const char *msg)
{
    if (cli_mode) fprintf(stderr, "rozsheets: %s\n", msg);
    else ui_msgbox("rozsheets", msg, UI_MB_OK | UI_MB_ERROR);
}

static int load_xlsx(const char *data, size_t len, char *note, size_t nn);

static int load_doc(const char *p)
{
    size_t len = 0;
    char note[400] = "";
    char *b = read_file(p, &len);
    if (!b) return -1;
    status_msg[0] = 0;
    if (!strncmp(b, "rozsheets ", 10)) {
        if (load_rsh(b) < 0) { free(b); return -1; }
    } else if (len >= 4 && !memcmp(b, "PK\003\004", 4)) {          /* .xlsx is a ZIP file */
        if (load_xlsx(b, len, note, sizeof note) < 0) {
            free(b);
            if (note[0]) {
                char msg[600];
                snprintf(msg, sizeof msg, "Cannot open %s: %s", base_name(p), note);
                if (cli_mode) fprintf(stderr, "rozsheets: %s\n", msg);
                else snprintf(status_msg, sizeof(status_msg), "%s", msg);
            }
            return -1;
        }
    } else if (has_ext(p, ".csv") || has_ext(p, ".tsv") || has_ext(p, ".txt")) {
        int cut = 0;
        char delim = ',';
        const char *nl = strchr(b, '\n');
        size_t first = nl ? (size_t)(nl - b) : len, k;
        int commas = 0, tabs = 0;
        for (k = 0; k < first; k++) { if (b[k] == ',') commas++; if (b[k] == '\t') tabs++; }
        if (tabs > commas) delim = '\t';
        book_reset();
        import_delimited(b, len, 0, 0, delim, &cut);
        recalc_all();
        if (cut) snprintf(status_msg, sizeof(status_msg), "Opened %s - data beyond row %d / column AZ was left out", base_name(p), MAXR);
    } else {
        free(b);
        return -1;
    }
    free(b);
    view_load();                         /* the active sheet's saved view (A1 for CSV) */
    snprintf(path, sizeof(path), "%s", p);
    untitled = 0;
    modified = 0;
    reset_undo();
    if (note[0]) snprintf(status_msg, sizeof(status_msg), "Opened %s - %s", base_name(p), note);
    else if (!strstr(status_msg, "left out")) snprintf(status_msg, sizeof(status_msg), "Opened %s", base_name(p));
    return 0;
}

static int write_file(const char *p, SB *b)
{
    FILE *f = fopen(p, "wb");
    if (!f || fwrite(b->s ? b->s : "", 1, b->n, f) != b->n) {
        if (f) fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static int save_doc(const char *p)
{
    SB b = { 0, 0, 0 };
    int csv = has_ext(p, ".csv");
    if (csv) export_csv(&b); else serialize(&b);
    if (write_file(p, &b) < 0) {
        char msg[700];
        free(b.s);
        snprintf(msg, sizeof(msg), "Cannot save %s", p);
        report_error(msg);
        return -1;
    }
    free(b.s);
    if (!csv) { snprintf(path, sizeof(path), "%s", p); untitled = 0; modified = 0; }
    snprintf(status_msg, sizeof(status_msg), csv ? "Exported as CSV: %s" : "Saved %s", base_name(p));
    return 0;
}

static int save_as(int csv)
{
    char p[512];
    char *dot;
    snprintf(p, sizeof(p), "%s", path);
    dot = strrchr(p, '.');
    if (dot && dot > strrchr(p, '/')) *dot = '\0';
    strncat(p, csv ? ".csv" : ".rsh", sizeof(p) - strlen(p) - 1);
    if (!ui_filedlg(csv ? "Export as CSV" : "Save sheet", p, sizeof(p), 1)) return -1;
    if (csv && !has_ext(p, ".csv")) strncat(p, ".csv", sizeof(p) - strlen(p) - 1);
    if (!csv && !has_ext(p, ".rsh") && !has_ext(p, ".csv")) strncat(p, ".rsh", sizeof(p) - strlen(p) - 1);
    return save_doc(p);
}

static int do_save(void)
{
    if (untitled || !has_ext(path, ".rsh")) return save_as(0);
    return save_doc(path);
}

static int confirm_discard(void)
{
    int r;
    if (!modified) return 1;
    r = ui_msgbox("rozsheets", "Save the changes to this workbook?", UI_MB_YESNOCANCEL | UI_MB_QUESTION);
    if (r == UI_YES) return do_save() == 0;
    return r == UI_NO;
}

static void new_doc(void)
{
    char cwd[256];
    book_reset();
    reset_undo();
    view_load();
    set_active(0, 0);
    scroll_r = scroll_c = 0;
    if (!getcwd(cwd, sizeof(cwd)) || !strcmp(cwd, "/")) strcpy(cwd, "/home");
    snprintf(path, sizeof(path), "%s/Book1.rsh", cwd);
    untitled = 1;
    modified = 0;
}

/* ================= editing operations ================= */

static const char *raw_of(int r, int c) { return G[r][c] ? G[r][c]->raw : ""; }

static void set_text(int r, int c, const char *t)
{
    cell_set(r, c, t);
}

/* Delete key / "Clear contents": the values go, formats stay */
static void clear_selection(void)
{
    int r1, c1, r2, c2, r, c;
    sel_range(&r1, &c1, &r2, &c2);
    undo_point();
    for (r = r1; r <= r2; r++)
        for (c = c1; c <= c2; c++) cell_clear_content(r, c);
    recalc_all();
}

/* what = 1 formats only, 2 everything */
static void clear_more(int what)
{
    int r1, c1, r2, c2, r, c;
    sel_range(&r1, &c1, &r2, &c2);
    undo_point();
    for (r = r1; r <= r2; r++)
        for (c = c1; c <= c2; c++) {
            if (what == 2) cell_clear(r, c);
            else if (G[r][c]) {
                Cell *x = G[r][c];
                int wastext = x->f.nfmt == NF_TEXT;
                memset(&x->f, 0, sizeof(Fmt));
                if (wastext && x->raw[0]) { char *t = xstrdup(x->raw); cell_set(r, c, t); free(t); }
                cell_tidy(r, c);
            }
        }
    recalc_all();
}

/* internal clipboard */
static struct {
    int rows, cols, r0, c0, cut;
    char **cells;
    char **vals;                /* the values as constants (Paste values) */
    Fmt *fmts;
    Sheet *sh;                  /* the sheet copied from */
    char *tsv;
} clip;

static void clip_free(void)
{
    int i;
    if (clip.cells) {
        for (i = 0; i < clip.rows * clip.cols; i++) { free(clip.cells[i]); free(clip.vals[i]); }
        free(clip.cells);
        free(clip.vals);
    }
    free(clip.fmts);
    free(clip.tsv);
    memset(&clip, 0, sizeof(clip));
}

/* a cell's value written so that typing it gives the same constant back */
static char *value_as_raw(int r, int c)
{
    Cell *x = G[r][c];
    char buf[64];
    double d;
    if (!x || x->v.t == V_EMPTY) return NULL;
    switch (x->v.t) {
    case V_NUM: snprintf(buf, sizeof buf, "%.15g", x->v.n); return xstrdup(buf);
    case V_BOOL: return xstrdup(x->v.n != 0 ? "TRUE" : "FALSE");
    case V_ERR: return xstrdup(err_names[x->v.err]);
    case V_STR: {
        const char *t = x->v.s ? x->v.s : "";
        if (t[0] == '=' || t[0] == '\'' || parse_number(t, &d) || !strcasecmp(t, "TRUE") || !strcasecmp(t, "FALSE")) {
            char *o = (char *)malloc(strlen(t) + 2);
            if (!o) oom();
            o[0] = '\'';
            strcpy(o + 1, t);
            return o;
        }
        return xstrdup(t);
    }
    }
    return NULL;
}

static void do_copy(int cut)
{
    int r1, c1, r2, c2, r, c, i = 0;
    SB t = { 0, 0, 0 };
    char buf[64];
    sel_range(&r1, &c1, &r2, &c2);
    clip_free();
    clip.rows = r2 - r1 + 1;
    clip.cols = c2 - c1 + 1;
    clip.r0 = r1;
    clip.c0 = c1;
    clip.cut = cut;
    clip.sh = ES;
    clip.cells = (char **)calloc((size_t)clip.rows * (size_t)clip.cols, sizeof(char *));
    clip.vals = (char **)calloc((size_t)clip.rows * (size_t)clip.cols, sizeof(char *));
    clip.fmts = (Fmt *)calloc((size_t)clip.rows * (size_t)clip.cols, sizeof(Fmt));
    if (!clip.cells || !clip.vals || !clip.fmts) oom();
    for (r = r1; r <= r2; r++) {
        for (c = c1; c <= c2; c++) {
            if (G[r][c]) {
                clip.cells[i] = xstrdup(G[r][c]->raw);
                clip.vals[i] = value_as_raw(r, c);
                clip.fmts[i] = G[r][c]->f;
            }
            i++;
            if (c > c1) sb_chr(&t, '\t');
            sb_str(&t, cell_text(r, c, buf, sizeof buf));
        }
        sb_chr(&t, '\n');
    }
    clip.tsv = t.s ? t.s : xstrdup("");
    ui_clip_set(clip.tsv, (int)strlen(clip.tsv));
    snprintf(status_msg, sizeof(status_msg), cut ? "Cut - select a cell and paste" : "Copied %d x %d cells", clip.rows, clip.cols);
}

static void set_fmt(int r, int c, const Fmt *f)
{
    if (fmt_is_default(f)) {
        if (G[r][c]) { memset(&G[r][c]->f, 0, sizeof(Fmt)); cell_tidy(r, c); }
        return;
    }
    cell_get(r, c)->f = *f;
}

/* mode 0 everything (phase 1 paste), 1 values only, 2 formats only */
static void do_paste_mode(int mode)
{
    int len = 0, r1, c1, r2, c2, r, c;
    char *os = ui_clip_get(&len);
    int internal = clip.cells && (!os || (clip.tsv && (int)strlen(clip.tsv) == len && !memcmp(os, clip.tsv, (size_t)len)));
    sel_range(&r1, &c1, &r2, &c2);
    if (!internal && (!os || mode == 2)) { free(os); return; }
    undo_point();
    if (internal) {
        int tr = clip.rows, tc = clip.cols, i, j, cut = clip.cut && mode == 0;
        if (clip.rows == 1 && clip.cols == 1) { tr = r2 - r1 + 1; tc = c2 - c1 + 1; }
        if (cut) {
            int k;
            Sheet *save = ES;
            for (k = 0; k < nsheets; k++) if (SH[k] == clip.sh) ES = clip.sh;
            for (i = 0; i < clip.rows; i++)
                for (j = 0; j < clip.cols; j++) cell_clear(clip.r0 + i, clip.c0 + j);
            ES = save;
        }
        for (i = 0; i < tr; i++)
            for (j = 0; j < tc; j++) {
                int si = i % clip.rows, sj = j % clip.cols, k = si * clip.cols + sj;
                const char *raw = mode == 1 ? clip.vals[k] : clip.cells[k];
                r = r1 + i;
                c = c1 + j;
                if (r >= MAXR || c >= MAXC) continue;
                if (mode == 2) { set_fmt(r, c, &clip.fmts[k]); continue; }
                if (mode == 0) {
                    if (!clip.cells[k]) { cell_clear(r, c); continue; }
                    cell_clear(r, c);
                    set_fmt(r, c, &clip.fmts[k]);
                }
                if (!raw || !raw[0]) cell_clear_content(r, c);
                else {
                    char *adj = (cut || mode == 1) ? xstrdup(raw) : shifted_raw(raw, r - (clip.r0 + si), c - (clip.c0 + sj));
                    set_text(r, c, adj);
                    free(adj);
                }
            }
        if (cut) clip.cut = 0;
        er = r1 + tr - 1 < MAXR ? r1 + tr - 1 : MAXR - 1;
        ec = c1 + tc - 1 < MAXC ? c1 + tc - 1 : MAXC - 1;
        ar = r1;
        ac = c1;
    } else {
        int cut = 0;
        char *tmp = (char *)malloc((size_t)len + 1);
        if (!tmp) oom();
        memcpy(tmp, os, (size_t)len);
        tmp[len] = 0;
        import_delimited(tmp, (size_t)len, r1, c1, '\t', &cut);
        free(tmp);
    }
    free(os);
    recalc_all();
}

static void do_paste(void) { do_paste_mode(0); }

/* copy one cell (formula moved by its offset, and its format) */
static void copy_cell(int sr, int sc, int r, int c)
{
    Cell *x = G[sr][sc];
    if (!x) { cell_clear(r, c); return; }
    {
        Fmt f = x->f;
        char *a = x->raw[0] ? shifted_raw(x->raw, r - sr, c - sc) : xstrdup("");
        cell_clear(r, c);
        set_fmt(r, c, &f);
        set_text(r, c, a);
        free(a);
    }
}

/* Ctrl+D / Ctrl+R: copy the first row (column) of the selection down (right); a one-row
 * (one-column) selection copies from the cell above (left) */
static void fill(int down)
{
    int r1, c1, r2, c2, r, c;
    sel_range(&r1, &c1, &r2, &c2);
    if (down && r1 == r2 && r1 == 0) return;
    if (!down && c1 == c2 && c1 == 0) return;
    undo_point();
    if (down) {
        int sr = r1 == r2 ? r1 - 1 : r1;
        for (c = c1; c <= c2; c++)
            for (r = (r1 == r2 ? r1 : r1 + 1); r <= r2; r++) copy_cell(sr, c, r, c);
    } else {
        int sc = c1 == c2 ? c1 - 1 : c1;
        for (r = r1; r <= r2; r++)
            for (c = (c1 == c2 ? c1 : c1 + 1); c <= c2; c++) copy_cell(r, sc, r, c);
    }
    recalc_all();
}

/* fill handle: the selection r1..r2 x c1..c2 is stretched to tr2 (down) or tc2 (right).
 * Numbers in a column (row) that step evenly continue the series; anything else repeats. */
static void fill_series(int r1, int c1, int r2, int c2, int tr2, int tc2)
{
    int r, c, down = tr2 > r2;
    if (tr2 <= r2 && tc2 <= c2) return;
    undo_point();
    if (down) {
        int n = r2 - r1 + 1;
        for (c = c1; c <= c2; c++) {
            int series = n >= 2, k;
            double first = 0, step = 0;
            for (k = 0; k < n && series; k++) {
                Cell *x = G[r1 + k][c];
                if (!x || x->isf || x->v.t != V_NUM) series = 0;
            }
            if (series) {
                first = G[r1][c]->v.n;
                step = G[r1 + 1][c]->v.n - first;
                for (k = 2; k < n && series; k++) if (fabs(G[r1 + k][c]->v.n - (first + step * k)) > 1e-9 * (1 + fabs(first))) series = 0;
            }
            for (r = r2 + 1; r <= tr2 && r < MAXR; r++) {
                int src = r1 + (r - r1) % n;
                copy_cell(src, c, r, c);
                if (series) { char b[64]; snprintf(b, sizeof b, "%.15g", first + step * (r - r1)); set_text(r, c, b); }
            }
        }
    } else {
        int n = c2 - c1 + 1;
        for (r = r1; r <= r2; r++) {
            int series = n >= 2, k;
            double first = 0, step = 0;
            for (k = 0; k < n && series; k++) {
                Cell *x = G[r][c1 + k];
                if (!x || x->isf || x->v.t != V_NUM) series = 0;
            }
            if (series) {
                first = G[r][c1]->v.n;
                step = G[r][c1 + 1]->v.n - first;
                for (k = 2; k < n && series; k++) if (fabs(G[r][c1 + k]->v.n - (first + step * k)) > 1e-9 * (1 + fabs(first))) series = 0;
            }
            for (c = c2 + 1; c <= tc2 && c < MAXC; c++) {
                int src = c1 + (c - c1) % n;
                copy_cell(r, src, r, c);
                if (series) { char b[64]; snprintf(b, sizeof b, "%.15g", first + step * (c - c1)); set_text(r, c, b); }
            }
        }
    }
    recalc_all();
}

/* ---------- phase 2: formats, sort, duplicates, find / replace, conditional formats ---------- */

enum { FA_BOLD, FA_ITAL, FA_UND, FA_HALIGN, FA_VALIGN, FA_WRAP, FA_NFMT, FA_DEC, FA_FONT, FA_SIZE, FA_SIZEDELTA, FA_FG, FA_BG, FA_BORDER };
enum { BM_NONE, BM_ALL, BM_OUTSIDE, BM_THICKBOX, BM_BOTTOM, BM_TOP, BM_LEFT, BM_RIGHT };

static int fmt_size_pt(const Fmt *f) { return f->size ? f->size : 11; }

/* decimals a General number shows now (for "more / fewer decimals" on a General cell) */
static int shown_decimals(const Cell *x)
{
    char b[64];
    const char *d;
    if (!x || x->v.t != V_NUM) return 0;
    fmt_number(x->v.n, 0, b, sizeof b);
    d = strchr(b, '.');
    return d ? (int)strlen(d + 1) : 0;
}

/* change one format setting on r1..r2 x c1..c2. For on/off settings val < 0 means "the opposite
 * of the active cell". The caller makes the undo point. */
static void format_range(int r1, int c1, int r2, int c2, int field, int val, int ar0, int ac0)
{
    int r, c;
    Fmt ref;
    memset(&ref, 0, sizeof ref);
    if (G[ar0][ac0]) ref = G[ar0][ac0]->f;
    if (val < 0) {
        if (field == FA_BOLD) val = !ref.bold;
        else if (field == FA_ITAL) val = !ref.ital;
        else if (field == FA_UND) val = !ref.und;
        else if (field == FA_WRAP) val = !ref.wrap;
    }
    for (r = r1; r <= r2; r++)
        for (c = c1; c <= c2; c++) {
            Cell *x;
            Fmt f;
            int oldtext;
            if (field == FA_BORDER) {
                int bits = 0;
                switch (val) {
                case BM_ALL: bits = BD_LEFT | BD_TOP | BD_RIGHT | BD_BOTTOM; break;
                case BM_OUTSIDE: case BM_THICKBOX:
                    if (r == r1) bits |= BD_TOP;
                    if (r == r2) bits |= BD_BOTTOM;
                    if (c == c1) bits |= BD_LEFT;
                    if (c == c2) bits |= BD_RIGHT;
                    if (bits && val == BM_THICKBOX) bits |= BD_THICK;
                    break;
                case BM_BOTTOM: if (r == r2) bits = BD_BOTTOM; break;
                case BM_TOP: if (r == r1) bits = BD_TOP; break;
                case BM_LEFT: if (c == c1) bits = BD_LEFT; break;
                case BM_RIGHT: if (c == c2) bits = BD_RIGHT; break;
                }
                if (val == BM_NONE) { if (G[r][c]) { G[r][c]->f.border = 0; cell_tidy(r, c); } continue; }
                if (!bits) continue;
                x = cell_get(r, c);
                if (val == BM_ALL || val == BM_OUTSIDE || val == BM_THICKBOX) x->f.border = (unsigned char)((x->f.border & ~BD_THICK) | bits);
                else x->f.border |= (unsigned char)bits;
                continue;
            }
            x = cell_get(r, c);
            f = x->f;
            oldtext = f.nfmt == NF_TEXT;
            switch (field) {
            case FA_BOLD: f.bold = (unsigned char)(val != 0); break;
            case FA_ITAL: f.ital = (unsigned char)(val != 0); break;
            case FA_UND: f.und = (unsigned char)(val != 0); break;
            case FA_WRAP: f.wrap = (unsigned char)(val != 0); break;
            case FA_HALIGN: f.halign = (unsigned char)val; break;
            case FA_VALIGN: f.valign = (unsigned char)val; break;
            case FA_FONT: f.font = (unsigned char)val; break;
            case FA_SIZE: f.size = (unsigned char)(val == 11 ? 0 : val); break;
            case FA_SIZEDELTA: {
                static const int sizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72 };
                int cur = fmt_size_pt(&f), i, ns = cur;
                if (val > 0) { for (i = 0; i < 16; i++) if (sizes[i] > cur) { ns = sizes[i]; break; } }
                else { for (i = 15; i >= 0; i--) if (sizes[i] < cur) { ns = sizes[i]; break; } }
                f.size = (unsigned char)(ns == 11 ? 0 : ns);
                break;
            }
            case FA_FG: f.fg = (unsigned)val; break;
            case FA_BG: f.bg = (unsigned)val; break;
            case FA_NFMT:
                f.nfmt = (unsigned char)val;
                f.dec = (unsigned char)((val == NF_NUMBER || val == NF_COMMA || val == NF_CURRENCY || val == NF_SCI) ? 2 : 0);
                break;
            case FA_DEC:
                if (f.nfmt == NF_GENERAL) { f.nfmt = NF_NUMBER; f.dec = (unsigned char)shown_decimals(x); }
                if (f.nfmt == NF_DATE || f.nfmt == NF_TIME || f.nfmt == NF_DATETIME || f.nfmt == NF_TEXT) break;
                {
                    int d = f.dec + val;
                    f.dec = (unsigned char)(d < 0 ? 0 : d > 15 ? 15 : d);
                }
                break;
            }
            x->f = f;
            if ((field == FA_SIZE || field == FA_SIZEDELTA)) {          /* make room for bigger text */
                int need = fmt_size_pt(&f) * 4 / 3 + 8;
                if (rowh[r] < need) rowh[r] = need > 300 ? 300 : need;
            }
            if (field == FA_NFMT && (oldtext || f.nfmt == NF_TEXT) && x->raw[0]) {
                char *t = xstrdup(x->raw);
                cell_set(r, c, t);                      /* typed text <-> number */
                free(t);
            }
            cell_tidy(r, c);
        }
}

/* the block of filled cells around (r, c): Excel's "current region" */
static void current_region(int *r1, int *c1, int *r2, int *c2)
{
    int changed = 1, k;
    while (changed) {
        changed = 0;
        if (*r1 > 0) for (k = *c1 > 0 ? *c1 - 1 : 0; k <= *c2 + 1 && k < MAXC; k++) if (has_content(G[*r1 - 1][k])) { (*r1)--; changed = 1; break; }
        if (*r2 < MAXR - 1) for (k = *c1 > 0 ? *c1 - 1 : 0; k <= *c2 + 1 && k < MAXC; k++) if (has_content(G[*r2 + 1][k])) { (*r2)++; changed = 1; break; }
        if (*c1 > 0) for (k = *r1 > 0 ? *r1 - 1 : 0; k <= *r2 + 1 && k < MAXR; k++) if (has_content(G[k][*c1 - 1])) { (*c1)--; changed = 1; break; }
        if (*c2 < MAXC - 1) for (k = *r1 > 0 ? *r1 - 1 : 0; k <= *r2 + 1 && k < MAXR; k++) if (has_content(G[k][*c2 + 1])) { (*c2)++; changed = 1; break; }
    }
}

/* a first row of text over a column that has numbers looks like a header */
static int looks_like_header(int r1, int c1, int r2, int c2)
{
    int c, text = 0, nums = 0;
    if (r2 <= r1) return 0;
    for (c = c1; c <= c2; c++) {
        Cell *h = G[r1][c], *b = G[r1 + 1][c];
        if (h && h->v.t == V_STR) text++;
        else if (h && h->v.t != V_EMPTY) return 0;
        if (b && (b->v.t == V_NUM || b->v.t == V_BOOL)) nums++;
    }
    return text > 0 && (nums > 0 || text == c2 - c1 + 1);
}

/* empty cells sort last, whatever the direction */
static int sort_cmp(Val a, Val b, int desc)
{
    int ea = a.t == V_EMPTY, eb = b.t == V_EMPTY, k;
    if (ea || eb) return ea - eb;
    if (a.t == V_ERR || b.t == V_ERR) return (a.t == V_ERR) - (b.t == V_ERR);
    k = cmp_vals(a, b);
    return desc ? -k : k;
}

/* sort rows r1..r2 of columns c1..c2 by column keyc (stable). Formulas in moved rows are
 * adjusted like a copy. Returns the number of rows sorted. */
static int sort_range(int r1, int c1, int r2, int c2, int keyc, int desc)
{
    int n = r2 - r1 + 1, i, j, c;
    int *idx;
    Cell **tmp;
    if (n < 2) return 0;
    idx = (int *)malloc(sizeof(int) * (size_t)n);
    tmp = (Cell **)malloc(sizeof(Cell *) * (size_t)n * (size_t)(c2 - c1 + 1));
    if (!idx || !tmp) oom();
    for (i = 0; i < n; i++) idx[i] = r1 + i;
    for (i = 1; i < n; i++) {                          /* insertion sort: stable */
        int v = idx[i];
        Val kv = G[v][keyc] ? G[v][keyc]->v : v_empty();
        for (j = i - 1; j >= 0; j--) {
            Val ov = G[idx[j]][keyc] ? G[idx[j]][keyc]->v : v_empty();
            if (sort_cmp(ov, kv, desc) <= 0) break;
            idx[j + 1] = idx[j];
        }
        idx[j + 1] = v;
    }
    for (i = 0; i < n; i++)
        for (c = c1; c <= c2; c++) { tmp[i * (c2 - c1 + 1) + (c - c1)] = G[idx[i]][c]; }
    for (i = 0; i < n; i++)
        for (c = c1; c <= c2; c++) G[r1 + i][c] = tmp[i * (c2 - c1 + 1) + (c - c1)];
    for (i = 0; i < n; i++)
        for (c = c1; c <= c2; c++) {
            Cell *x = G[r1 + i][c];
            if (x && x->isf && idx[i] != r1 + i) {
                char *a = shifted_raw(x->raw, r1 + i - idx[i], 0);
                cell_set(r1 + i, c, a);
                free(a);
            }
        }
    free(idx);
    free(tmp);
    recalc_all();
    return n;
}

/* removes rows of r1..r2 (columns c1..c2) that show the same as an earlier row; the rows
 * below move up inside the range. Returns how many were removed. */
static int remove_duplicates(int r1, int c1, int r2, int c2)
{
    int r, k, c, w = r1, removed = 0;
    char b1[64], b2[64];
    for (r = r1; r <= r2; r++) {
        int dup = 0;
        for (k = r1; k < w && !dup; k++) {
            int same = 1;
            for (c = c1; c <= c2 && same; c++) {
                const char *s1 = cell_text(r, c, b1, sizeof b1), *s2 = cell_text(k, c, b2, sizeof b2);
                if (strcasecmp(s1, s2)) same = 0;
            }
            dup = same;
        }
        if (dup) { for (c = c1; c <= c2; c++) cell_clear(r, c); removed++; continue; }
        if (w != r) for (c = c1; c <= c2; c++) { cell_clear(w, c); G[w][c] = G[r][c]; G[r][c] = NULL; }
        w++;
    }
    if (removed) recalc_all();
    return removed;
}

static const char *ci_strstr(const char *h, const char *n)
{
    size_t ln = strlen(n);
    if (!ln) return h;
    for (; *h; h++) if (!strncasecmp(h, n, ln)) return h;
    return NULL;
}

/* next cell after (r, c), row by row and wrapping, whose shown text or formula contains what */
static int find_next(const char *what, int *r, int *c)
{
    int i, total = MAXR * MAXC, start = *r * MAXC + *c;
    char b[64];
    if (!what[0]) return 0;
    for (i = 1; i <= total; i++) {
        int k = (start + i) % total, rr = k / MAXC, cc2 = k % MAXC;
        Cell *x = G[rr][cc2];
        if (!has_content(x)) continue;
        if (ci_strstr(cell_text(rr, cc2, b, sizeof b), what) || ci_strstr(x->raw, what)) { *r = rr; *c = cc2; return 1; }
    }
    return 0;
}

/* replaces what with with in the typed text of r1..r2 x c1..c2; returns the number of cells */
static int replace_all(const char *what, const char *with, int r1, int c1, int r2, int c2)
{
    int r, c, count = 0;
    size_t lw = strlen(what);
    if (!lw) return 0;
    for (r = r1; r <= r2; r++)
        for (c = c1; c <= c2; c++) {
            Cell *x = G[r][c];
            const char *p, *q;
            SB o = { 0, 0, 0 };
            if (!has_content(x) || !ci_strstr(x->raw, what)) continue;
            for (p = x->raw; (q = ci_strstr(p, what)) != NULL; p = q + lw) {
                sb_add(&o, p, (size_t)(q - p));
                sb_str(&o, with);
            }
            sb_str(&o, p);
            cell_set(r, c, o.s ? o.s : "");
            free(o.s);
            count++;
        }
    if (count) recalc_all();
    return count;
}

/* the format a cell is drawn with: its own, changed by the first conditional rule that holds */
static void effective_fmt(int r, int c, Fmt *out)
{
    Cell *x = G[r][c];
    Val xv;
    int k, shown = disp_val(r, c, &xv);    /* phase 3: spilled values take part too */
    if (x) *out = x->f; else memset(out, 0, sizeof *out);
    for (k = 0; k < ES->nrules; k++) {
        const CRule *q = &ES->rules[k];
        int hit = 0;
        if (r < q->r1 || r > q->r2 || c < q->c1 || c > q->c2 || !shown) continue;
        if (q->op == CF_CONTAINS) {
            char b[64];
            hit = q->text[0] && ci_strstr(cell_text(r, c, b, sizeof b), q->text) != NULL;
        } else if (q->op == CF_EQ && q->text[0]) {
            char b[64];
            hit = !strcasecmp(cell_text(r, c, b, sizeof b), q->text);
        } else if (xv.t == V_NUM) {
            double v = xv.n;
            hit = q->op == CF_GT ? v > q->a : q->op == CF_LT ? v < q->a : q->op == CF_EQ ? v == q->a :
                  q->op == CF_BETWEEN ? (v >= (q->a < q->b ? q->a : q->b) && v <= (q->a < q->b ? q->b : q->a)) : 0;
        }
        if (hit) {
            if (q->fg) out->fg = q->fg;
            if (q->bg) out->bg = q->bg;
            if (q->bold) out->bold = 1;
            return;
        }
    }
}

static int add_rule(int r1, int c1, int r2, int c2, int op, double a, double b, const char *text, unsigned fg, unsigned bg)
{
    CRule *q;
    if (ES->nrules >= MAXRULES) return 0;
    q = &ES->rules[ES->nrules++];
    memset(q, 0, sizeof *q);
    q->r1 = r1; q->c1 = c1; q->r2 = r2; q->c2 = c2; q->op = op; q->a = a; q->b = b;
    snprintf(q->text, sizeof q->text, "%s", text ? text : "");
    q->fg = fg;
    q->bg = bg;
    return 1;
}

/* rules that touch r1..r2 x c1..c2 are removed (all of them when r1 < 0) */
static int clear_rules(int r1, int c1, int r2, int c2)
{
    int k, n = 0;
    for (k = 0; k < ES->nrules; k++) {
        CRule *q = &ES->rules[k];
        if (r1 < 0 || !(q->r2 < r1 || q->r1 > r2 || q->c2 < c1 || q->c1 > c2)) {
            memmove(q, q + 1, sizeof(CRule) * (size_t)(ES->nrules - k - 1));
            ES->nrules--;
            k--;
            n++;
        }
    }
    return n;
}

static int sheet_index(const Sheet *s)
{
    int i;
    for (i = 0; i < nsheets; i++) if (SH[i] == s) return i;
    return 0;
}

/* rewrite every formula after rows or columns of the sheet ES moved (formulas on all sheets
 * that point to it are fixed) */
static void fix_formulas(int mode, int at, int n)
{
    int r, c, i, k;
    Sheet *save = ES;
    rw_target = sheet_index(ES);
    for (i = 0; i < nsheets; i++) {
        ES = SH[i];
        rw_home = i;
        for (r = 0; r < MAXR; r++)
            for (c = 0; c < MAXC; c++) {
                Cell *x = G[r][c];
                if (x && x->raw[0] == '=' && x->raw[1]) {
                    SB o = { 0, 0, 0 };
                    rewrite_formula(x->raw, mode, at, n, &o);
                    if (o.s && strcmp(o.s, x->raw)) cell_set(r, c, o.s);
                    free(o.s);
                }
            }
    }
    ES = save;
    rw_home = rw_target = sheet_index(ES);
    /* conditional formatting ranges follow the rows / columns */
    for (k = 0; k < ES->nrules; k++) {
        CRule *q = &ES->rules[k];
        int ok = 1;
        if (mode == RW_INSROW || mode == RW_DELROW) ok = rw_axis(mode == RW_DELROW, at, n, &q->r1, &q->r2, 1);
        else if (mode == RW_INSCOL || mode == RW_DELCOL) ok = rw_axis(mode == RW_DELCOL, at, n, &q->c1, &q->c2, 1);
        if (q->r2 >= MAXR) q->r2 = MAXR - 1;
        if (q->c2 >= MAXC) q->c2 = MAXC - 1;
        if (!ok || q->r1 > q->r2 || q->c1 > q->c2) {
            memmove(q, q + 1, sizeof(CRule) * (size_t)(ES->nrules - k - 1));
            ES->nrules--;
            k--;
        }
    }
}

/* RW_RENAME / RW_DELSHEET over every formula of the workbook (text only; reparse_all after) */
static void book_rewrite(int mode, int a)
{
    int i, r, c;
    Sheet *save = ES;
    for (i = 0; i < nsheets; i++) {
        ES = SH[i];
        rw_home = i;
        for (r = 0; r < MAXR; r++)
            for (c = 0; c < MAXC; c++) {
                Cell *x = G[r][c];
                if (x && x->isf) {
                    SB o = { 0, 0, 0 };
                    rewrite_formula(x->raw, mode, a, 0, &o);
                    if (o.s && strcmp(o.s, x->raw)) { free(x->raw); x->raw = o.s; o.s = NULL; }
                    free(o.s);
                }
            }
    }
    ES = save;
}

/* the engine side of the sheet commands; the caller keeps ES / the view right */
static int sheet_rename(int i, const char *name)
{
    char why[128];
    if (i < 0 || i >= nsheets || !sheet_name_ok(name, i, why, sizeof why)) return 0;
    rw_newname = name;
    book_rewrite(RW_RENAME, i);
    snprintf(SH[i]->name, sizeof SH[i]->name, "%s", name);
    reparse_all();
    recalc_all();
    return 1;
}

static int sheet_delete(int i)
{
    int k;
    if (nsheets <= 1 || i < 0 || i >= nsheets) return 0;
    book_rewrite(RW_DELSHEET, i);
    if (ES == SH[i]) ES = SH[i ? i - 1 : 1];
    sheet_free(SH[i]);
    for (k = i; k < nsheets - 1; k++) SH[k] = SH[k + 1];
    nsheets--;
    if (cur_sh > i || cur_sh >= nsheets) cur_sh--;
    if (cur_sh < 0) cur_sh = 0;
    reparse_all();
    recalc_all();
    return 1;
}

static void sheet_move(int i, int to)
{
    Sheet *s;
    Sheet *act;
    int k;
    if (i < 0 || i >= nsheets || to < 0 || to >= nsheets || i == to) return;
    act = SH[cur_sh];
    s = SH[i];
    if (to > i) for (k = i; k < to; k++) SH[k] = SH[k + 1];
    else for (k = i; k > to; k--) SH[k] = SH[k - 1];
    SH[to] = s;
    cur_sh = sheet_index(act);
    reparse_all();
    recalc_all();
}

static int row_empty(int r) { int c; for (c = 0; c < MAXC; c++) if (has_content(G[r][c])) return 0; return 1; }
static int col_empty(int c) { int r; for (r = 0; r < MAXR; r++) if (has_content(G[r][c])) return 0; return 1; }

static void insert_rows(int at, int n)
{
    int r, c, k;
    if (n > MAXR - at) n = MAXR - at;
    for (k = 0; k < n; k++)
        if (!row_empty(MAXR - 1 - k)) {
            snprintf(status_msg, sizeof(status_msg), "Cannot insert: the last rows of the sheet are not empty");
            return;
        }
    undo_point();
    for (r = MAXR - 1; r >= at + n; r--) {
        for (c = 0; c < MAXC; c++) { cell_clear(r, c); G[r][c] = G[r - n][c]; G[r - n][c] = NULL; }
        rowh[r] = rowh[r - n];
        ES->hidr[r] = ES->hidr[r - n];
        ES->rowman[r] = ES->rowman[r - n];
    }
    for (r = at; r < at + n; r++) { rowh[r] = DEF_RH; ES->hidr[r] = 0; ES->rowman[r] = 0; }
    fix_formulas(RW_INSROW, at, n);
    recalc_all();
}

static void delete_rows(int at, int n)
{
    int r, c;
    if (at + n > MAXR) n = MAXR - at;
    undo_point();
    for (r = at; r < at + n; r++) for (c = 0; c < MAXC; c++) cell_clear(r, c);
    for (r = at; r + n < MAXR; r++) {
        for (c = 0; c < MAXC; c++) { G[r][c] = G[r + n][c]; G[r + n][c] = NULL; }
        rowh[r] = rowh[r + n];
        ES->hidr[r] = ES->hidr[r + n];
        ES->rowman[r] = ES->rowman[r + n];
    }
    for (r = MAXR - n; r < MAXR; r++) { rowh[r] = DEF_RH; ES->hidr[r] = 0; ES->rowman[r] = 0; }
    fix_formulas(RW_DELROW, at, n);
    recalc_all();
}

static void insert_cols(int at, int n)
{
    int r, c, k;
    if (n > MAXC - at) n = MAXC - at;
    for (k = 0; k < n; k++)
        if (!col_empty(MAXC - 1 - k)) {
            snprintf(status_msg, sizeof(status_msg), "Cannot insert: the last columns of the sheet are not empty");
            return;
        }
    undo_point();
    for (c = MAXC - 1; c >= at + n; c--) {
        for (r = 0; r < MAXR; r++) { cell_clear(r, c); G[r][c] = G[r][c - n]; G[r][c - n] = NULL; }
        colw[c] = colw[c - n];
        ES->hidc[c] = ES->hidc[c - n];
    }
    for (c = at; c < at + n; c++) { colw[c] = DEF_CW; ES->hidc[c] = 0; }
    fix_formulas(RW_INSCOL, at, n);
    recalc_all();
}

static void delete_cols(int at, int n)
{
    int r, c;
    if (at + n > MAXC) n = MAXC - at;
    undo_point();
    for (c = at; c < at + n; c++) for (r = 0; r < MAXR; r++) cell_clear(r, c);
    for (c = at; c + n < MAXC; c++) {
        for (r = 0; r < MAXR; r++) { G[r][c] = G[r][c + n]; G[r][c + n] = NULL; }
        colw[c] = colw[c + n];
        ES->hidc[c] = ES->hidc[c + n];
    }
    for (c = MAXC - n; c < MAXC; c++) { colw[c] = DEF_CW; ES->hidc[c] = 0; }
    fix_formulas(RW_DELCOL, at, n);
    recalc_all();
}

/* ================= .xlsx import (phase 2) =================
 * An .xlsx file is a ZIP archive of XML files. rozsheets reads it with a small ZIP reader
 * (stored and deflated entries; zlib's inflate unpacks them) and a minimal XML scanner.
 * Read: the sheet list, shared strings, values, formulas (shared formulas are expanded),
 * basic cell styles, column widths, row heights, hidden rows / columns, frozen panes, zoom,
 * gridlines, the active sheet and cell. Not read: charts, pictures, merged cells, tables,
 * defined names, comments, conditional formats, links to other workbooks. */


typedef struct { const unsigned char *d; size_t n; size_t cd; unsigned long cnt; } Zip;

static unsigned rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned long rd32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static int zip_open(Zip *z, const char *data, size_t n)
{
    size_t i;
    z->d = (const unsigned char *)data;
    z->n = n;
    if (n < 22) return -1;
    for (i = n - 22;; i--) {
        if (rd32(z->d + i) == 0x06054b50UL) {
            z->cnt = rd16(z->d + i + 10);
            z->cd = rd32(z->d + i + 16);
            if (z->cd == 0xFFFFFFFFUL || z->cd >= n) return -1;           /* ZIP64 or broken */
            return 0;
        }
        if (i == 0 || n - i > 65557) break;
    }
    return -1;
}

/* the unpacked entry (NUL-terminated, caller frees) or NULL */
static char *zip_get(const Zip *z, const char *name, size_t *outlen)
{
    size_t p = z->cd, nl0;
    unsigned long k;
    if (name[0] == '/') name++;
    nl0 = strlen(name);
    for (k = 0; k < z->cnt; k++) {
        unsigned method, flags, nl, xl, cl;
        unsigned long csize, usize, lho;
        if (p + 46 > z->n || rd32(z->d + p) != 0x02014b50UL) return NULL;
        flags = rd16(z->d + p + 8);
        method = rd16(z->d + p + 10);
        csize = rd32(z->d + p + 20);
        usize = rd32(z->d + p + 24);
        nl = rd16(z->d + p + 28);
        xl = rd16(z->d + p + 30);
        cl = rd16(z->d + p + 32);
        lho = rd32(z->d + p + 42);
        if (nl == nl0 && p + 46 + nl <= z->n && !strncasecmp((const char *)z->d + p + 46, name, nl)) {
            size_t data;
            char *out;
            if ((flags & 1) || csize == 0xFFFFFFFFUL || usize == 0xFFFFFFFFUL) return NULL;   /* encrypted / ZIP64 */
            if (lho + 30 > z->n || rd32(z->d + lho) != 0x04034b50UL) return NULL;
            data = lho + 30 + rd16(z->d + lho + 26) + rd16(z->d + lho + 28);
            if (data > z->n || csize > z->n - data || usize > 200UL * 1024 * 1024) return NULL;
            out = (char *)malloc(usize + 1);
            if (!out) return NULL;
            if (method == 0) {
                if (csize != usize) { free(out); return NULL; }
                memcpy(out, z->d + data, usize);
            } else if (method == 8) {
                z_stream s;
                int r;
                memset(&s, 0, sizeof s);
                if (inflateInit2(&s, -MAX_WBITS) != Z_OK) { free(out); return NULL; }
                s.next_in = (unsigned char *)(z->d + data);
                s.avail_in = (unsigned)csize;
                s.next_out = (unsigned char *)out;
                s.avail_out = (unsigned)usize;
                r = inflate(&s, Z_FINISH);
                inflateEnd(&s);
                if (r != Z_STREAM_END && s.total_out != usize) { free(out); return NULL; }
                usize = s.total_out;
            } else {
                free(out);
                return NULL;
            }
            out[usize] = 0;
            if (outlen) *outlen = usize;
            return out;
        }
        p += 46 + nl + xl + cl;
    }
    return NULL;
}

/* ---------- a minimal XML scanner ---------- */

typedef struct { const char *name; int nlen; const char *attrs; int alen; int close, empty; } XTag;

static int xml_next(const char **pp, XTag *t)
{
    const char *p = *pp, *n, *colon;
    char q = 0;
    for (;;) {
        p = strchr(p, '<');
        if (!p) return 0;
        if (p[1] == '?') { p = strstr(p, "?>"); if (!p) return 0; p += 2; continue; }
        if (!strncmp(p, "<!--", 4)) { p = strstr(p, "-->"); if (!p) return 0; p += 3; continue; }
        if (!strncmp(p, "<![CDATA[", 9)) { p = strstr(p, "]]>"); if (!p) return 0; p += 3; continue; }
        if (p[1] == '!') { p = strchr(p, '>'); if (!p) return 0; p++; continue; }
        break;
    }
    p++;
    t->close = 0;
    if (*p == '/') { t->close = 1; p++; }
    n = p;
    while (*p && !isspace((unsigned char)*p) && *p != '>' && *p != '/') p++;
    colon = (const char *)memchr(n, ':', (size_t)(p - n));
    if (colon) n = colon + 1;
    t->name = n;
    t->nlen = (int)(p - n);
    t->attrs = p;
    while (*p && (q || *p != '>')) {
        if (q) { if (*p == q) q = 0; }
        else if (*p == '"' || *p == '\'') q = *p;
        p++;
    }
    if (!*p) return 0;
    t->alen = (int)(p - t->attrs);
    t->empty = p > t->attrs && p[-1] == '/';
    *pp = p + 1;
    return 1;
}

static int xml_is(const XTag *t, const char *nm) { return t->nlen == (int)strlen(nm) && !strncmp(t->name, nm, (size_t)t->nlen); }

static void utf8_put(SB *b, unsigned long cp)
{
    char o[4];
    if (cp < 0x80) { o[0] = (char)cp; sb_add(b, o, 1); }
    else if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 63)); sb_add(b, o, 2); }
    else if (cp < 0x10000) { o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 63)); o[2] = (char)(0x80 | (cp & 63)); sb_add(b, o, 3); }
    else { o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 63)); o[2] = (char)(0x80 | ((cp >> 6) & 63)); o[3] = (char)(0x80 | (cp & 63)); sb_add(b, o, 4); }
}

/* XML entities and Excel's _xHHHH_ escapes -> plain UTF-8 (caller frees) */
static char *xml_decode(const char *s, size_t n)
{
    SB b = { 0, 0, 0 };
    size_t i = 0;
    while (i < n) {
        if (s[i] == '&') {
            const char *e = (const char *)memchr(s + i, ';', n - i);
            if (e && e - (s + i) < 12) {
                size_t l = (size_t)(e - (s + i));
                if (!strncmp(s + i, "&lt;", 4)) sb_chr(&b, '<');
                else if (!strncmp(s + i, "&gt;", 4)) sb_chr(&b, '>');
                else if (!strncmp(s + i, "&amp;", 5)) sb_chr(&b, '&');
                else if (!strncmp(s + i, "&quot;", 6)) sb_chr(&b, '"');
                else if (!strncmp(s + i, "&apos;", 6)) sb_chr(&b, '\'');
                else if (s[i + 1] == '#') utf8_put(&b, strtoul(s + i + (s[i + 2] == 'x' ? 3 : 2), NULL, s[i + 2] == 'x' ? 16 : 10));
                else sb_add(&b, s + i, l + 1);
                i += l + 1;
                continue;
            }
        }
        if (s[i] == '_' && i + 6 < n && s[i + 1] == 'x' && s[i + 6] == '_' && isxdigit((unsigned char)s[i + 2]) && isxdigit((unsigned char)s[i + 3]) &&
            isxdigit((unsigned char)s[i + 4]) && isxdigit((unsigned char)s[i + 5])) {
            char hx[5];
            unsigned long cp;
            memcpy(hx, s + i + 2, 4);
            hx[4] = 0;
            cp = strtoul(hx, NULL, 16);
            if (cp == 0x0D) cp = 0;                     /* drop carriage returns */
            if (cp) utf8_put(&b, cp);
            i += 7;
            continue;
        }
        sb_chr(&b, s[i]);
        i++;
    }
    return b.s ? b.s : xstrdup("");
}

/* an attribute, decoded (caller frees) or NULL. "r:id" matches any prefix before "id". */
static char *xml_attr(const XTag *t, const char *nm)
{
    const char *p = t->attrs, *end = t->attrs + t->alen;
    const char *want = strchr(nm, ':');
    while (p < end) {
        const char *an, *ae, *local, *v;
        char q;
        while (p < end && (isspace((unsigned char)*p) || *p == '/')) p++;
        an = p;
        while (p < end && *p != '=' && !isspace((unsigned char)*p)) p++;
        ae = p;
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end || *p != '=') break;
        p++;
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end || (*p != '"' && *p != '\'')) break;
        q = *p++;
        v = p;
        while (p < end && *p != q) p++;
        local = (const char *)memchr(an, ':', (size_t)(ae - an));
        if (((size_t)(ae - an) == strlen(nm) && !strncmp(an, nm, (size_t)(ae - an))) ||
            (want && local && (size_t)(ae - local - 1) == strlen(want + 1) && !strncmp(local + 1, want + 1, strlen(want + 1))))
            return xml_decode(v, (size_t)(p - v));
        p++;
    }
    return NULL;
}

static int xml_attr_int(const XTag *t, const char *nm, int def)
{
    char *v = xml_attr(t, nm);
    int r = def;
    if (v) { r = !strcasecmp(v, "true") ? 1 : !strcasecmp(v, "false") ? 0 : atoi(v); free(v); }
    return r;
}

static double xml_attr_dbl(const XTag *t, const char *nm, double def)
{
    char *v = xml_attr(t, nm);
    double r = def;
    if (v) { r = atof(v); free(v); }
    return r;
}

/* text of the element whose start tag t was just read; moves past its end tag */
static char *xml_text(const char **pp, const XTag *t)
{
    const char *p = *pp, *e;
    char *r;
    XTag x;
    if (t->empty) return xstrdup("");
    e = strchr(p, '<');
    if (!e) return xstrdup("");
    r = xml_decode(p, (size_t)(e - p));
    *pp = e;
    if (!strncmp(e, "</", 2)) xml_next(pp, &x);
    return r;
}

/* skip to the end tag of the element t (for elements with children) */
static void xml_skip(const char **pp, const XTag *t)
{
    XTag x;
    int depth = 1;
    if (t->empty) return;
    while (depth > 0 && xml_next(pp, &x)) {
        if (x.close) depth--;
        else if (!x.empty) depth++;
    }
}

/* ---------- colours, styles, number formats ---------- */

static const unsigned xl_indexed[64] = {
    0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF,
    0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF,
    0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080,
    0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF,
    0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000, 0x008080, 0x0000FF,
    0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99,
    0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696,
    0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333,
};
/* the usual Office theme: lt1 dk1 lt2 dk2 accent1..6 */
static const unsigned xl_theme[10] = { 0xFFFFFF, 0x000000, 0xE7E6E6, 0x44546A, 0x4472C4, 0xED7D31, 0xA5A5A5, 0xFFC000, 0x5B9BD5, 0x70AD47 };

/* a <color>/<fgColor> tag -> COLSET | rgb, or 0 */
static unsigned xl_color(const XTag *t)
{
    char *v;
    unsigned rgb;
    int found = 0, k;
    double tint;
    if ((v = xml_attr(t, "rgb")) != NULL) {
        size_t l = strlen(v);
        rgb = (unsigned)strtoul(l > 6 ? v + l - 6 : v, NULL, 16) & 0xFFFFFF;
        free(v);
        found = 1;
    } else if ((k = xml_attr_int(t, "theme", -1)) >= 0) {
        rgb = xl_theme[k % 10];
        found = 1;
    } else if ((k = xml_attr_int(t, "indexed", -1)) >= 0 && k < 64) {
        rgb = xl_indexed[k];
        found = 1;
    } else {
        rgb = 0;
    }
    if (!found) return 0;
    tint = xml_attr_dbl(t, "tint", 0);
    if (tint != 0) {
        int ch[3], i;
        ch[0] = (int)((rgb >> 16) & 255); ch[1] = (int)((rgb >> 8) & 255); ch[2] = (int)(rgb & 255);
        for (i = 0; i < 3; i++) ch[i] = tint < 0 ? (int)(ch[i] * (1 + tint)) : (int)(ch[i] + (255 - ch[i]) * tint);
        rgb = ((unsigned)ch[0] << 16) | ((unsigned)ch[1] << 8) | (unsigned)ch[2];
    }
    return rgb | COLSET;
}

/* an Excel number format (built-in id, or its format code) -> rozsheets format */
static void xl_numfmt(int id, const char *code, unsigned char *nf, unsigned char *dec)
{
    char sec[128];
    int i, k = 0, q = 0, br = 0, hasd = 0, hast = 0, cur = 0;
    const char *dot;
    *nf = NF_GENERAL;
    *dec = 0;
    if (!code) {
        switch (id) {
        case 1: *nf = NF_NUMBER; return;
        case 2: *nf = NF_NUMBER; *dec = 2; return;
        case 3: case 37: case 38: *nf = NF_COMMA; return;
        case 4: case 39: case 40: *nf = NF_COMMA; *dec = 2; return;
        case 5: case 6: case 42: *nf = NF_CURRENCY; return;
        case 7: case 8: case 44: *nf = NF_CURRENCY; *dec = 2; return;
        case 41: *nf = NF_COMMA; return;
        case 43: *nf = NF_COMMA; *dec = 2; return;
        case 9: *nf = NF_PERCENT; return;
        case 10: *nf = NF_PERCENT; *dec = 2; return;
        case 11: case 48: *nf = NF_SCI; *dec = 2; return;
        case 14: case 15: case 16: case 17: *nf = NF_DATE; return;
        case 18: case 19: case 20: case 21: case 45: case 46: case 47: *nf = NF_TIME; return;
        case 22: *nf = NF_DATETIME; return;
        case 49: *nf = NF_TEXT; return;
        default: return;
        }
    }
    for (i = 0; code[i] && code[i] != ';' && k < (int)sizeof sec - 1; i++) {
        char ch = code[i];
        if (q) { if (ch == '"') q = 0; else if (ch == '$' || (unsigned char)ch == 0xE2 || (unsigned char)ch == 0xC2) cur = 1; continue; }
        if (ch == '"') { q = 1; continue; }
        if (ch == '\\' && code[i + 1]) { i++; continue; }
        if (br) { if (ch == '$' || ch == '\xE2' || ch == '\xC2') cur = 1; if (ch == 'h' || ch == 'H' || ch == 's' || ch == 'S') hast = 1; if (ch == ']') br = 0; continue; }
        if (ch == '[') { br = 1; continue; }
        if (ch == '$' || (unsigned char)ch == 0xE2 || (unsigned char)ch == 0xC2) cur = 1;
        sec[k++] = (char)tolower((unsigned char)ch);
    }
    sec[k] = 0;
    if (!strcasecmp(sec, "general") || !sec[0]) return;
    if (strchr(sec, '@')) { *nf = NF_TEXT; return; }
    if (strchr(sec, 'y') || strchr(sec, 'd')) hasd = 1;
    if (strchr(sec, 'h') || strchr(sec, 's')) hast = 1;
    if (!hasd && !hast && strchr(sec, 'm') && !strchr(sec, '0') && !strchr(sec, '#')) hasd = 1;
    if (hasd) { *nf = hast ? NF_DATETIME : NF_DATE; return; }
    if (hast) { *nf = NF_TIME; return; }
    dot = strchr(sec, '.');
    if (dot) for (dot++; *dot == '0' || *dot == '#'; dot++) (*dec)++;
    if (strstr(sec, "e+") || strstr(sec, "e-")) *nf = NF_SCI;
    else if (strchr(sec, '%')) *nf = NF_PERCENT;
    else if (cur) *nf = NF_CURRENCY;
    else if (strchr(sec, ',')) *nf = NF_COMMA;
    else if (strchr(sec, '0') || strchr(sec, '#')) *nf = NF_NUMBER;
}

typedef struct { int b, i, u, size, mono; unsigned col; } XFont;
typedef struct { int id; char *code; } XNumFmt;

typedef struct {
    char **ss; int nss;                  /* shared strings */
    Fmt *xf; int nxf;                    /* cell styles (cellXfs) */
    int date1904;
    long unsupported, cut, merged;
    struct { Sheet *s; int r1, c1, r2, c2; } *arr; int narr;   /* phase 3: dynamic-array formulas */
} XCtx;

static void xl_styles(const char *xml, XCtx *cx)
{
    const char *p = xml;
    XTag t;
    XNumFmt *nfs = NULL;
    XFont *fonts = NULL, cf;
    unsigned *fills = NULL;
    int *borders = NULL;
    int nnf = 0, nfo = 0, nfi = 0, nbo = 0, sect = 0, i;    /* sect: 1 fonts 2 fills 3 borders 4 cellXfs */
    unsigned curfill = 0;
    int curbord = 0, inpat = 0;
    memset(&cf, 0, sizeof cf);
    while (xml_next(&p, &t)) {
        if (xml_is(&t, "numFmt") && !t.close) {
            XNumFmt *n2 = (XNumFmt *)realloc(nfs, sizeof(XNumFmt) * (size_t)(nnf + 1));
            if (!n2) break;
            nfs = n2;
            nfs[nnf].id = xml_attr_int(&t, "numFmtId", -1);
            nfs[nnf].code = xml_attr(&t, "formatCode");
            nnf++;
        } else if (xml_is(&t, "fonts")) sect = t.close ? 0 : 1;
        else if (xml_is(&t, "fills")) sect = t.close ? 0 : 2;
        else if (xml_is(&t, "borders")) sect = t.close ? 0 : 3;
        else if (xml_is(&t, "cellXfs")) sect = t.close ? 0 : 4;
        else if (xml_is(&t, "cellStyleXfs") || xml_is(&t, "dxfs") || xml_is(&t, "cellStyles")) { if (!t.close) xml_skip(&p, &t); }
        else if (sect == 1) {
            if (xml_is(&t, "font")) {
                if (!t.close) { memset(&cf, 0, sizeof cf); if (t.empty) goto addfont; }
                else {
                    XFont *f2;
                addfont:
                    f2 = (XFont *)realloc(fonts, sizeof(XFont) * (size_t)(nfo + 1));
                    if (!f2) break;
                    fonts = f2;
                    fonts[nfo++] = cf;
                }
            } else if (xml_is(&t, "b")) cf.b = xml_attr_int(&t, "val", 1);
            else if (xml_is(&t, "i")) cf.i = xml_attr_int(&t, "val", 1);
            else if (xml_is(&t, "u")) { char *v = xml_attr(&t, "val"); cf.u = !v || strcmp(v, "none"); free(v); }
            else if (xml_is(&t, "sz")) cf.size = (int)(xml_attr_dbl(&t, "val", 11) + 0.5);
            else if (xml_is(&t, "color")) cf.col = xl_color(&t);
            else if (xml_is(&t, "name")) {
                char *v = xml_attr(&t, "val");
                cf.mono = v && (strstr(v, "Mono") || strstr(v, "Courier") || strstr(v, "Consolas") || strstr(v, "Lucida Console"));
                free(v);
            }
        } else if (sect == 2) {
            if (xml_is(&t, "fill")) {
                if (!t.close) { curfill = 0; inpat = 0; if (t.empty) goto addfill; }
                else {
                    unsigned *f2;
                addfill:
                    f2 = (unsigned *)realloc(fills, sizeof(unsigned) * (size_t)(nfi + 1));
                    if (!f2) break;
                    fills = f2;
                    fills[nfi++] = curfill;
                }
            } else if (xml_is(&t, "patternFill") && !t.close) {
                char *v = xml_attr(&t, "patternType");
                inpat = v && strcmp(v, "none") && strcmp(v, "gray125");
                free(v);
            } else if (xml_is(&t, "fgColor") && inpat) curfill = xl_color(&t);
        } else if (sect == 3) {
            if (xml_is(&t, "border")) {
                if (!t.close) { curbord = 0; if (t.empty) goto addbord; }
                else {
                    int *b2;
                addbord:
                    b2 = (int *)realloc(borders, sizeof(int) * (size_t)(nbo + 1));
                    if (!b2) break;
                    borders = b2;
                    borders[nbo++] = curbord;
                }
            } else if (!t.close && (xml_is(&t, "left") || xml_is(&t, "right") || xml_is(&t, "top") || xml_is(&t, "bottom") ||
                                    xml_is(&t, "start") || xml_is(&t, "end"))) {
                char *v = xml_attr(&t, "style");
                if (v && strcmp(v, "none")) {
                    curbord |= (xml_is(&t, "left") || xml_is(&t, "start")) ? BD_LEFT : (xml_is(&t, "right") || xml_is(&t, "end")) ? BD_RIGHT : xml_is(&t, "top") ? BD_TOP : BD_BOTTOM;
                    if (!strcmp(v, "medium") || !strcmp(v, "thick") || !strcmp(v, "double")) curbord |= BD_THICK;
                }
                free(v);
            }
        } else if (sect == 4 && xml_is(&t, "xf") && !t.close) {
            Fmt f, *x2;
            int nid = xml_attr_int(&t, "numFmtId", 0), fo = xml_attr_int(&t, "fontId", 0), fi = xml_attr_int(&t, "fillId", 0), bo = xml_attr_int(&t, "borderId", 0);
            const char *code = NULL;
            memset(&f, 0, sizeof f);
            for (i = 0; i < nnf; i++) if (nfs[i].id == nid) code = nfs[i].code;
            xl_numfmt(nid, code, &f.nfmt, &f.dec);
            if (fo >= 0 && fo < nfo) {
                f.bold = (unsigned char)(fonts[fo].b != 0);
                f.ital = (unsigned char)(fonts[fo].i != 0);
                f.und = (unsigned char)(fonts[fo].u != 0);
                f.font = (unsigned char)(fonts[fo].mono ? 1 : 0);
                f.size = (unsigned char)(fonts[fo].size > 0 && fonts[fo].size != 11 && fonts[fo].size <= 72 ? fonts[fo].size : 0);
                f.fg = (fonts[fo].col & 0xFFFFFF) ? fonts[fo].col : 0;          /* black = default */
            }
            if (fi >= 0 && fi < nfi) f.bg = fills[fi];
            if (bo >= 0 && bo < nbo) f.border = (unsigned char)borders[bo];
            if (!t.empty) {
                const char *q = p;
                XTag a;
                while (xml_next(&q, &a)) {
                    if (xml_is(&a, "xf") && a.close) break;
                    if (xml_is(&a, "alignment")) {
                        char *h = xml_attr(&a, "horizontal"), *v = xml_attr(&a, "vertical");
                        if (h) f.halign = (unsigned char)(!strcmp(h, "left") ? HA_LEFT : !strcmp(h, "center") || !strcmp(h, "centerContinuous") ? HA_CENTER : !strcmp(h, "right") ? HA_RIGHT : HA_GENERAL);
                        if (v) f.valign = (unsigned char)(!strcmp(v, "top") ? VA_TOP : !strcmp(v, "center") ? VA_MIDDLE : VA_BOTTOM);
                        f.wrap = (unsigned char)(xml_attr_int(&a, "wrapText", 0) != 0);
                        free(h);
                        free(v);
                    }
                }
                p = q;
            }
            x2 = (Fmt *)realloc(cx->xf, sizeof(Fmt) * (size_t)(cx->nxf + 1));
            if (!x2) break;
            cx->xf = x2;
            cx->xf[cx->nxf++] = f;
        }
    }
    for (i = 0; i < nnf; i++) free(nfs[i].code);
    free(nfs);
    free(fonts);
    free(fills);
    free(borders);
}

static void xl_shared_strings(const char *xml, XCtx *cx)
{
    const char *p = xml;
    XTag t;
    SB cur = { 0, 0, 0 };
    int in = 0;
    while (xml_next(&p, &t)) {
        if (xml_is(&t, "si")) {
            if (!t.close) { in = 1; cur.n = 0; if (cur.s) cur.s[0] = 0; if (!t.empty) continue; }
            {
                char **s2 = (char **)realloc(cx->ss, sizeof(char *) * (size_t)(cx->nss + 1));
                if (!s2) break;
                cx->ss = s2;
                cx->ss[cx->nss++] = xstrdup(cur.s ? cur.s : "");
                in = 0;
            }
        } else if (in && xml_is(&t, "rPh") && !t.close) {
            xml_skip(&p, &t);
        } else if (in && xml_is(&t, "t") && !t.close) {
            char *x = xml_text(&p, &t);
            sb_str(&cur, x);
            free(x);
        }
    }
    free(cur.s);
}

/* Excel formula text -> rozsheets formula text (caller frees): drops _xlfn. prefixes and
 * turns whole columns / rows (A:A, 3:5) into ranges inside the 1000 x 52 grid */
static char *xl_formula_fix(const char *f)
{
    SB o = { 0, 0, 0 };
    size_t i = 0, n = strlen(f);
    while (i < n) {
        char ch = f[i];
        int prevok = i == 0 || !(isalnum((unsigned char)f[i - 1]) || f[i - 1] == '_' || f[i - 1] == '.' || f[i - 1] == '$');
        if (ch == '"') {
            size_t j = i + 1;
            while (j < n) { if (f[j] == '"') { if (j + 1 < n && f[j + 1] == '"') { j += 2; continue; } break; } j++; }
            j = j < n ? j + 1 : n;
            sb_add(&o, f + i, j - i);
            i = j;
            continue;
        }
        /* phase 3: "_xlfn._xlws.FILTER" has two prefixes in a row */
        if ((prevok || (i >= 6 && !strncmp(f + i - 6, "_xlfn.", 6))) && (!strncmp(f + i, "_xlfn.", 6) || !strncmp(f + i, "_xlws.", 6))) { i += 6; continue; }
        if (prevok && (ch == '$' || isalpha((unsigned char)ch) || isdigit((unsigned char)ch))) {
            /* [$]X:[$]Y with X, Y both column letters or both row numbers */
            size_t j = i, a0, a1, b0, b1;
            int aabs = 0, babs = 0, alpha;
            if (f[j] == '$') { aabs = 1; j++; }
            a0 = j;
            alpha = isalpha((unsigned char)f[j]);
            while (j < n && (alpha ? isalpha((unsigned char)f[j]) : isdigit((unsigned char)f[j]))) j++;
            a1 = j;
            if (a1 > a0 && a1 - a0 <= (alpha ? 3u : 7u) && j < n && f[j] == ':') {
                j++;
                if (f[j] == '$') { babs = 1; j++; }
                b0 = j;
                while (j < n && (alpha ? isalpha((unsigned char)f[j]) : isdigit((unsigned char)f[j]))) j++;
                b1 = j;
                if (b1 > b0 && b1 - b0 <= (alpha ? 3u : 7u) && !(j < n && (isalnum((unsigned char)f[j]) || f[j] == '(' || f[j] == '_'))) {
                    if (alpha) {
                        sb_fmt(&o, "%s%.*s$1:%s%.*s$%d", aabs ? "$" : "", (int)(a1 - a0), f + a0, babs ? "$" : "", (int)(b1 - b0), f + b0, MAXR);
                    } else {
                        char cz[4];
                        col_name(MAXC - 1, cz);
                        sb_fmt(&o, "$A%s%.*s:$%s%s%.*s", aabs ? "$" : "", (int)(a1 - a0), f + a0, cz, babs ? "$" : "", (int)(b1 - b0), f + b0);
                    }
                    i = j;
                    continue;
                }
            }
            /* not a whole column / row: copy the word */
            j = i;
            if (f[j] == '$') j++;
            while (j < n && (isalnum((unsigned char)f[j]) || f[j] == '_' || f[j] == '.' || f[j] == '$')) j++;
            if (j == i) j = i + 1;
            sb_add(&o, f + i, j - i);
            i = j;
            continue;
        }
        sb_chr(&o, ch);
        i++;
    }
    return o.s ? o.s : xstrdup("");
}

/* a formula rozsheets can calculate (all functions known, all sheets found) */
static int formula_supported(const char *raw)
{
    int before = parse_unknown_sheet, ok;
    Node *n = parse_formula(raw + 1);
    if (!n) return 0;
    ok = parse_unknown_sheet == before;
    {
        /* look for #NAME? nodes (unknown function or name) */
        Node *stack[512];
        int sp = 0, i;
        stack[sp++] = n;
        while (sp > 0 && ok) {
            Node *x = stack[--sp];
            if (x->k == N_ERR && x->err == E_NAME) ok = 0;
            for (i = 0; i < x->na && sp < 512; i++) stack[sp++] = x->a[i];
        }
    }
    node_free(n);
    return ok;
}

/* text typed this way stays text */
static char *text_as_raw(const char *t)
{
    double d;
    if (t[0] == '=' || t[0] == '\'' || parse_number(t, &d) || !strcasecmp(t, "TRUE") || !strcasecmp(t, "FALSE")) {
        char *o = (char *)malloc(strlen(t) + 2);
        if (!o) oom();
        o[0] = '\'';
        strcpy(o + 1, t);
        return o;
    }
    return xstrdup(t);
}

typedef struct { char *f; int r, c; } XShared;

static void xl_sheet(const char *xml, XCtx *cx)
{
    const char *p = xml;
    XTag t;
    XShared *sh = NULL;
    int nsh = 0, row = -1, col = -1, i;
    while (xml_next(&p, &t)) {
        if (t.close) continue;
        if (xml_is(&t, "sheetView")) {
            int z = xml_attr_int(&t, "zoomScale", 100);
            ES->zoom = z < 50 ? 50 : z > 200 ? 200 : z;
            ES->nogrid = !xml_attr_int(&t, "showGridLines", 1);
        } else if (xml_is(&t, "pane")) {
            char *st = xml_attr(&t, "state"), *tl = xml_attr(&t, "topLeftCell");
            if (st && (!strcmp(st, "frozen") || !strcmp(st, "frozenSplit"))) {
                int xs = (int)xml_attr_dbl(&t, "xSplit", 0), ys = (int)xml_attr_dbl(&t, "ySplit", 0);
                ES->frz_c = xs > 0 && xs < MAXC ? xs : 0;
                ES->frz_r = ys > 0 && ys < MAXR ? ys : 0;
                if (tl) { Ref rf; int l; if (parse_ref_at(tl, &rf, &l) == 1) { ES->scroll_r = rf.r; ES->scroll_c = rf.c; } }
            }
            free(st);
            free(tl);
        } else if (xml_is(&t, "selection")) {
            char *ac = xml_attr(&t, "activeCell");
            Ref rf;
            int l;
            if (ac && parse_ref_at(ac, &rf, &l) == 1) { ES->cr = ES->ar = ES->er = rf.r; ES->cc = ES->ac = ES->ec = rf.c; }
            free(ac);
        } else if (xml_is(&t, "col")) {
            int a = xml_attr_int(&t, "min", 1) - 1, b = xml_attr_int(&t, "max", 1) - 1, k;
            int custom = xml_attr_int(&t, "customWidth", 0), hid = xml_attr_int(&t, "hidden", 0);
            double w = xml_attr_dbl(&t, "width", 0);
            for (k = a < 0 ? 0 : a; k <= b && k < MAXC; k++) {
                if (custom && w > 0) { int px = (int)(w * 7 + 5 + 0.5); colw[k] = px < 12 ? 12 : px > 800 ? 800 : px; }
                if (hid) ES->hidc[k] = 1;
            }
        } else if (xml_is(&t, "row")) {
            int r = xml_attr_int(&t, "r", row + 2) - 1;
            row = r;
            col = -1;
            if (r >= 0 && r < MAXR) {
                if (xml_attr_int(&t, "customHeight", 0)) {
                    int px = (int)(xml_attr_dbl(&t, "ht", 15) * 4.0 / 3.0 + 0.5);
                    rowh[r] = px < 8 ? 8 : px > 400 ? 400 : px;
                    ES->rowman[r] = 1;
                }
                if (xml_attr_int(&t, "hidden", 0)) ES->hidr[r] = 1;
            }
        } else if (xml_is(&t, "mergeCell")) {
            cx->merged++;
        } else if (xml_is(&t, "c")) {
            char *ref = xml_attr(&t, "r"), *ty = xml_attr(&t, "t");
            char *val = NULL, *ftext = NULL, *istr = NULL;
            int sidx = xml_attr_int(&t, "s", 0), r, c, inside = 1, hasf = 0;
            Ref rf;
            int l;
            if (ref && parse_ref_at(ref, &rf, &l)) { r = rf.r; c = rf.c; }
            else { r = row; c = col + 1; }
            if (ref) {
                /* a cell outside the grid: parse_ref_at says 2 */
                int st = parse_ref_at(ref, &rf, &l);
                if (st != 1) inside = 0;
            }
            if (r < 0 || r >= MAXR || c < 0 || c >= MAXC) inside = 0;
            col = c;
            if (!t.empty) {
                XTag x;
                while (xml_next(&p, &x)) {
                    if (xml_is(&x, "c") && x.close) break;
                    if (x.close) continue;
                    if (xml_is(&x, "v")) { free(val); val = xml_text(&p, &x); }
                    else if (xml_is(&x, "f")) {
                        char *ft = xml_attr(&x, "t"), *si = xml_attr(&x, "si"), *txt = xml_text(&p, &x);
                        hasf = 1;
                        if (ft && !strcmp(ft, "shared") && si) {
                            int k = atoi(si);
                            if (txt[0]) {
                                char *fx = xl_formula_fix(txt);
                                if (k >= 0 && k < 1000000) {
                                    if (k >= nsh) {
                                        XShared *s2 = (XShared *)realloc(sh, sizeof(XShared) * (size_t)(k + 1));
                                        if (s2) { memset(s2 + nsh, 0, sizeof(XShared) * (size_t)(k + 1 - nsh)); sh = s2; nsh = k + 1; }
                                    }
                                    if (k < nsh) { free(sh[k].f); sh[k].f = NULL; }
                                    if (k < nsh) { SB b = { 0, 0, 0 }; sb_chr(&b, '='); sb_str(&b, fx); sh[k].f = b.s; sh[k].r = r; sh[k].c = c; }
                                }
                                ftext = fx;
                            } else if (k >= 0 && k < nsh && sh[k].f) {
                                char *m = shifted_raw(sh[k].f, r - sh[k].r, c - sh[k].c);
                                ftext = xstrdup(m + 1);
                                free(m);
                            }
                            free(txt);
                        } else if (txt[0]) {
                            char *aref = ft && !strcmp(ft, "array") ? xml_attr(&x, "ref") : NULL;
                            Ref a1, a2;
                            int l1, l2;
                            /* phase 3: an array formula over several cells (FILTER ...): Excel saved
                             * the spilled values as plain cells; remember the block (see load_xlsx) */
                            if (aref && parse_ref_at(aref, &a1, &l1) == 1 && aref[l1] == ':' && parse_ref_at(aref + l1 + 1, &a2, &l2) == 1) {
                                void *na = realloc(cx->arr, sizeof(*cx->arr) * (size_t)(cx->narr + 1));
                                if (na) {
                                    cx->arr = na;
                                    cx->arr[cx->narr].s = ES;
                                    cx->arr[cx->narr].r1 = a1.r; cx->arr[cx->narr].c1 = a1.c;
                                    cx->arr[cx->narr].r2 = a2.r; cx->arr[cx->narr].c2 = a2.c;
                                    cx->narr++;
                                }
                            }
                            free(aref);
                            ftext = xl_formula_fix(txt);
                            free(txt);
                        } else {
                            free(txt);
                        }
                        free(ft);
                        free(si);
                    } else if (xml_is(&x, "is")) {
                        SB b = { 0, 0, 0 };
                        XTag y;
                        if (!x.empty)
                            while (xml_next(&p, &y)) {
                                if (xml_is(&y, "is") && y.close) break;
                                if (xml_is(&y, "rPh") && !y.close) { xml_skip(&p, &y); continue; }
                                if (xml_is(&y, "t") && !y.close) { char *tx = xml_text(&p, &y); sb_str(&b, tx); free(tx); }
                            }
                        free(istr);
                        istr = b.s ? b.s : xstrdup("");
                    }
                }
            }
            if (!inside) {
                if (val || ftext || istr) cx->cut++;
            } else {
                char *raw = NULL;
                char *cached = NULL;                 /* the value Excel saved, as typed text */
                if (sidx > 0 && sidx < cx->nxf && !fmt_is_default(&cx->xf[sidx])) cell_get(r, c)->f = cx->xf[sidx];
                if (ty && !strcmp(ty, "s")) { int k = val ? atoi(val) : -1; if (k >= 0 && k < cx->nss) cached = text_as_raw(cx->ss[k]); }
                else if (ty && (!strcmp(ty, "str") || !strcmp(ty, "inlineStr"))) cached = text_as_raw(istr ? istr : val ? val : "");
                else if (ty && !strcmp(ty, "b")) cached = xstrdup(val && atoi(val) ? "TRUE" : "FALSE");
                else if (ty && !strcmp(ty, "e")) { SB b = { 0, 0, 0 }; sb_chr(&b, '='); sb_str(&b, val ? val : "#N/A"); cached = b.s; }
                else if (ty && !strcmp(ty, "d") && val) {
                    int y = 0, mo = 0, d = 0, hh = 0, mi = 0;
                    double sec = 0;
                    char b[64];
                    sscanf(val, "%d-%d-%dT%d:%d:%lf", &y, &mo, &d, &hh, &mi, &sec);
                    snprintf(b, sizeof b, "%.10g", (double)(days_from_civil(y, (unsigned)mo, (unsigned)d) + EXCEL_EPOCH_SHIFT) + (hh * 3600 + mi * 60 + sec) / 86400.0);
                    cached = xstrdup(b);
                } else if (val && val[0]) cached = xstrdup(val);
                if (ftext) {
                    SB b = { 0, 0, 0 };
                    sb_chr(&b, '=');
                    sb_str(&b, ftext);
                    if (formula_supported(b.s) || !cached) { raw = b.s; b.s = NULL; }
                    else { cx->unsupported++; raw = cached; cached = NULL; }
                    free(b.s);
                } else if (cached) {
                    raw = cached;
                    cached = NULL;
                }
                (void)hasf;
                if (raw) {
                    /* dates in 1904 workbooks: move to the 1900 system */
                    if (cx->date1904 && raw[0] != '=' && G[r][c] && (G[r][c]->f.nfmt == NF_DATE || G[r][c]->f.nfmt == NF_DATETIME)) {
                        double d;
                        if (parse_number(raw, &d)) { char b[64]; snprintf(b, sizeof b, "%.15g", d + 1462); free(raw); raw = xstrdup(b); }
                    }
                    cell_set(r, c, raw);
                }
                free(raw);
                free(cached);
            }
            free(ref);
            free(ty);
            free(val);
            free(ftext);
            free(istr);
        }
    }
    for (i = 0; i < nsh; i++) free(sh[i].f);
    free(sh);
}

/* a path inside the archive, relative to the folder of 'base' */
static void xl_path(const char *base, const char *target, char *out, size_t n)
{
    char dir[256];
    const char *sl;
    if (target[0] == '/') { snprintf(out, n, "%s", target + 1); return; }
    sl = strrchr(base, '/');
    snprintf(dir, sizeof dir, "%.*s", sl ? (int)(sl - base + 1) : 0, base);
    while (!strncmp(target, "../", 3)) {
        size_t l = strlen(dir);
        if (l > 0) dir[--l] = 0;
        sl = strrchr(dir, '/');
        if (sl) dir[sl - dir + 1] = 0; else dir[0] = 0;
        target += 3;
    }
    snprintf(out, n, "%s%s", dir, target);
}

typedef struct { char name[SHNAME * 2]; char target[256]; int idx; } XSheetRef;

/* returns 0, or -1 with the reason in note (the workbook is then untouched) */
static int load_xlsx(const char *data, size_t len, char *note, size_t nn)
{
    Zip z;
    char *rels, *wb, *wbrels, *x;
    char wbpath[256] = "xl/workbook.xml", relpath[300];
    XSheetRef *list = NULL;
    int nlist = 0, active = 0, i, skipped = 0;
    XCtx cx;
    const char *p;
    XTag t;
    memset(&cx, 0, sizeof cx);
    if (zip_open(&z, data, len) < 0) { snprintf(note, nn, "not a readable ZIP / .xlsx file"); return -1; }
    rels = zip_get(&z, "_rels/.rels", NULL);
    if (rels) {
        p = rels;
        while (xml_next(&p, &t)) {
            char *ty, *tg;
            if (!xml_is(&t, "Relationship")) continue;
            ty = xml_attr(&t, "Type");
            tg = xml_attr(&t, "Target");
            if (ty && tg && has_ext(ty, "/officeDocument")) snprintf(wbpath, sizeof wbpath, "%s", tg[0] == '/' ? tg + 1 : tg);
            free(ty);
            free(tg);
        }
        free(rels);
    }
    wb = zip_get(&z, wbpath, NULL);
    if (!wb) { snprintf(note, nn, "no workbook inside (is it an .xlsx file? .xls, .xlsb and password-protected files cannot be read)"); return -1; }
    {
        const char *sl = strrchr(wbpath, '/');
        snprintf(relpath, sizeof relpath, "%.*s_rels/%s.rels", sl ? (int)(sl - wbpath + 1) : 0, wbpath, sl ? sl + 1 : wbpath);
    }
    wbrels = zip_get(&z, relpath, NULL);
    p = wb;
    while (xml_next(&p, &t)) {
        if (t.close) continue;
        if (xml_is(&t, "workbookPr")) cx.date1904 = xml_attr_int(&t, "date1904", 0);
        else if (xml_is(&t, "workbookView")) active = xml_attr_int(&t, "activeTab", 0);
        else if (xml_is(&t, "sheet")) {
            char *nm = xml_attr(&t, "name"), *rid = xml_attr(&t, "r:id");
            XSheetRef *l2 = (XSheetRef *)realloc(list, sizeof(XSheetRef) * (size_t)(nlist + 1));
            if (l2) {
                list = l2;
                memset(&list[nlist], 0, sizeof(XSheetRef));
                snprintf(list[nlist].name, sizeof list[nlist].name, "%s", nm ? nm : "");
                /* find the target of r:id in the workbook relationships */
                if (rid && wbrels) {
                    const char *q = wbrels;
                    XTag u;
                    while (xml_next(&q, &u)) {
                        char *id, *ty, *tg;
                        if (!xml_is(&u, "Relationship")) continue;
                        id = xml_attr(&u, "Id");
                        ty = xml_attr(&u, "Type");
                        tg = xml_attr(&u, "Target");
                        if (id && tg && !strcmp(id, rid) && (!ty || has_ext(ty, "/worksheet"))) xl_path(wbpath, tg, list[nlist].target, sizeof list[nlist].target);
                        free(id);
                        free(ty);
                        free(tg);
                    }
                }
                nlist++;
            }
            free(nm);
            free(rid);
        }
    }
    free(wb);
    free(wbrels);
    for (i = 0; i < nlist; i++) if (list[i].target[0]) break;
    if (i == nlist) { free(list); snprintf(note, nn, "the workbook has no worksheets rozsheets can read"); return -1; }

    /* from here on the old workbook is replaced */
    book_reset();
    {
        int first = 1, k, newactive = 0;
        for (i = 0; i < nlist; i++) {
            char why[128];
            int idx;
            if (!list[i].target[0]) { skipped++; continue; }           /* chart sheet etc. */
            if (first) {
                if (sheet_name_ok(list[i].name, 0, why, sizeof why)) snprintf(SH[0]->name, sizeof SH[0]->name, "%s", list[i].name);
                idx = 0;
                first = 0;
            } else {
                idx = sheet_insert(nsheets, sheet_name_ok(list[i].name, -1, why, sizeof why) ? list[i].name : NULL);
                if (idx < 0) { skipped += 1; list[i].target[0] = 0; continue; }
            }
            if (i == active) newactive = idx;
            list[i].idx = idx;
        }
        x = zip_get(&z, "xl/sharedStrings.xml", NULL);
        if (x) { xl_shared_strings(x, &cx); free(x); }
        x = zip_get(&z, "xl/styles.xml", NULL);
        if (x) { xl_styles(x, &cx); free(x); }
        for (i = 0; i < nlist; i++) {
            if (!list[i].target[0]) continue;
            k = list[i].idx;
            x = zip_get(&z, list[i].target, NULL);
            if (!x) { skipped++; continue; }
            ES = SH[k];
            xl_sheet(x, &cx);
            free(x);
        }
        cur_sh = newactive < nsheets ? newactive : 0;
        ES = SH[cur_sh];
    }
    reparse_all();
    recalc_all();
    /* phase 3: the cells of a dynamic-array block hold Excel's saved values; when rozsheets spills
     * the formula itself they go, so the block is not blocked (#SPILL!) by its own old values */
    if (cx.narr) {
        int any = 0, r, c;
        Sheet *save = ES;
        for (i = 0; i < cx.narr; i++) {
            Cell *a;
            ES = cx.arr[i].s;
            a = G[cx.arr[i].r1][cx.arr[i].c1];
            if (!a || !a->isf || !a->ast || a->v.t != V_ERR || a->v.err != E_SPILL) continue;
            for (r = cx.arr[i].r1; r <= cx.arr[i].r2; r++)
                for (c = cx.arr[i].c1; c <= cx.arr[i].c2; c++)
                    if ((r != cx.arr[i].r1 || c != cx.arr[i].c1) && G[r][c] && !G[r][c]->isf) { cell_clear_content(r, c); any = 1; }
        }
        ES = save;
        if (any) recalc_all();
    }
    free(cx.arr);
    {
        char b[400];
        size_t o = 0;

        o += (size_t)snprintf(b + o, sizeof b - o, "%d sheet%s", nsheets, nsheets == 1 ? "" : "s");
        if (cx.unsupported) o += (size_t)snprintf(b + o, sizeof b - o, "; %ld formula%s use functions rozsheets does not have (Excel's saved value%s kept)",
                                                  cx.unsupported, cx.unsupported == 1 ? "" : "s", cx.unsupported == 1 ? "" : "s");
        if (cx.cut && o < sizeof b) o += (size_t)snprintf(b + o, sizeof b - o, "; data beyond row %d / column AZ was left out", MAXR);
        if (cx.merged && o < sizeof b) o += (size_t)snprintf(b + o, sizeof b - o, "; merged cells are shown unmerged");
        if (skipped && o < sizeof b) o += (size_t)snprintf(b + o, sizeof b - o, "; %d sheet%s not read", skipped, skipped == 1 ? "" : "s");
        snprintf(note, nn, "%s", b);
    }
    for (i = 0; i < cx.nss; i++) free(cx.ss[i]);
    free(cx.ss);
    free(cx.xf);
    free(list);
    return 0;
}

/* ================= engine self-test (rozsheets -T) ================= */

static int st_fail, st_count;

static void st_set(const char *ref, const char *text)
{
    Ref r;
    int l;
    if (parse_ref_at(ref, &r, &l) == 1) cell_set(r.r, r.c, text);
}

static void st_check(const char *ref, const char *expect)
{
    Ref r;
    int l;
    char buf[64];
    const char *got;
    st_count++;
    if (parse_ref_at(ref, &r, &l) != 1) { printf("FAIL bad ref %s\n", ref); st_fail++; return; }
    got = cell_text(r.r, r.c, buf, sizeof buf);
    if (strcmp(got, expect)) { printf("FAIL %s: expected \"%s\" got \"%s\"\n", ref, expect, got); st_fail++; }
}

static int self_test(void)
{
    SB s = { 0, 0, 0 };
    sheet_reset();
    st_set("A1", "10"); st_set("A2", "20"); st_set("A3", "30"); st_set("A4", "hello");
    st_set("B1", "=SUM(A1:A3)"); st_set("B2", "=AVERAGE(A1:A3)"); st_set("B3", "=MIN(A1:A3)");
    st_set("B4", "=MAX(A1:A3)"); st_set("B5", "=COUNT(A1:A4)"); st_set("B6", "=COUNTA(A1:A4)");
    st_set("C1", "=IF(A1>5,\"big\",\"small\")"); st_set("C2", "=AND(A1>5,A2>5)"); st_set("C3", "=OR(A1>50,A2>50)");
    st_set("C4", "=NOT(A1>5)"); st_set("C5", "=ROUND(2.675,2)"); st_set("C6", "=ABS(-4)+SQRT(16)");
    st_set("D1", "=POWER(2,10)"); st_set("D2", "=MOD(-7,3)"); st_set("D3", "=INT(-2.5)");
    st_set("D4", "=LEN(A4)&UPPER(A4)&LOWER(\"ABC\")"); st_set("D5", "=CONCAT(\"a\",1,\"b\")");
    st_set("D6", "=LEFT(A4,2)&RIGHT(A4,3)&MID(A4,2,3)");
    st_set("E1", "=1/0"); st_set("E2", "=A4+1"); st_set("E3", "=FOO(1)"); st_set("E4", "=ZZ1"); st_set("E5", "=IFERROR(E1,-1)");
    st_set("F1", "=F2+1"); st_set("F2", "=F1+1");
    st_set("G1", "=SUMIF(A1:A3,\">15\")"); st_set("G2", "=COUNTIF(A1:A4,\"hel*\")"); st_set("G3", "=SUMIF(A1:A3,\">=20\",A1:A3)");
    st_set("H1", "1"); st_set("H2", "apple"); st_set("H3", "2"); st_set("H4", "pear");
    st_set("I1", "=VLOOKUP(\"pear\",H1:H4,1,FALSE)"); st_set("I2", "=VLOOKUP(2,H1:I4,2,FALSE)");
    st_set("I3", "=VLOOKUP(99,H1:H4,1,FALSE)");
    st_set("J1", "=-2^2"); st_set("J2", "=2^3^2"); st_set("J3", "=50%*2"); st_set("J4", "=1+2*3-4/2"); st_set("J5", "=\"a\"=\"A\"");
    st_set("J6", "=$A$1+A$2"); st_set("K1", "=TRIM(\"  a   b  \")"); st_set("K2", "'123"); st_set("K3", "=K2&\"x\"");
    st_set("K4", "=(1+2)*(3+4)"); st_set("K5", "2.5"); st_set("K6", "=A1&\"\"");
    recalc_all();
    st_check("B1", "60"); st_check("B2", "20"); st_check("B3", "10"); st_check("B4", "30"); st_check("B5", "3"); st_check("B6", "4");
    st_check("C1", "big"); st_check("C2", "TRUE"); st_check("C3", "FALSE"); st_check("C4", "FALSE");
    st_check("C5", "2.68"); st_check("C6", "8");
    st_check("D1", "1024"); st_check("D2", "2"); st_check("D3", "-3"); st_check("D4", "5HELLOabc"); st_check("D5", "a1b");
    st_check("D6", "helloell");
    st_check("E1", "#DIV/0!"); st_check("E2", "#VALUE!"); st_check("E3", "#NAME?"); st_check("E4", "#REF!"); st_check("E5", "-1");
    st_check("F1", "#CIRC!"); st_check("F2", "#CIRC!");
    st_check("G1", "50"); st_check("G2", "1"); st_check("G3", "50");
    st_check("I1", "pear"); st_check("I3", "#N/A");
    st_check("J1", "4"); st_check("J2", "64"); st_check("J3", "1"); st_check("J4", "5"); st_check("J5", "TRUE"); st_check("J6", "30");
    st_check("K1", "a b"); st_check("K2", "123"); st_check("K3", "123x"); st_check("K4", "21"); st_check("K6", "10");
    /* round trip through .rsh */
    serialize(&s);
    load_rsh(s.s);
    st_check("B1", "60"); st_check("C1", "big"); st_check("K2", "123"); st_check("F1", "#CIRC!");
    /* copy a formula: relative refs move, absolute stay */
    {
        char *a = shifted_raw("=$A$1+A2+B$3", 2, 1);
        st_count++;
        if (strcmp(a, "=$A$1+B4+C$3")) { printf("FAIL shift: %s\n", a); st_fail++; }
        free(a);
        a = shifted_raw("=SUM(A1:B2)+\"A1\"", 1, 0);
        st_count++;
        if (strcmp(a, "=SUM(A2:B3)+\"A1\"")) { printf("FAIL shift2: %s\n", a); st_fail++; }
        free(a);
        a = shifted_raw("=A1", -1, 0);
        st_count++;
        if (strcmp(a, "=#REF!")) { printf("FAIL shift3: %s\n", a); st_fail++; }
        free(a);
    }
    /* insert / delete rows and columns */
    sheet_reset();
    st_set("A1", "1"); st_set("A2", "2"); st_set("A3", "3"); st_set("B1", "=SUM(A1:A3)"); st_set("B2", "=A3"); st_set("B3", "=A1");
    recalc_all();
    st_check("B1", "6");
    insert_rows(1, 1);                       /* new empty row 2: the old A2/A3 move to A3/A4 */
    st_check("A3", "2"); st_check("B1", "6"); st_check("B3", "3"); st_check("B4", "1");
    delete_rows(2, 1);                       /* remove row 3 (the 2): SUM(A1:A4) shrinks to A1:A3 */
    st_check("B1", "4"); st_check("A2", ""); st_check("A3", "3"); st_check("B3", "1");
    delete_rows(2, 1);                       /* remove the row with the 3: the range shrinks again */
    st_check("B1", "1");
    insert_cols(0, 1);
    st_check("B1", "1"); st_check("C1", "1");
    delete_cols(0, 1);
    st_check("A1", "1"); st_check("B1", "1");
    sheet_reset();                           /* a reference to a deleted row becomes #REF! */
    st_set("A2", "5"); st_set("B1", "=A2*2");
    recalc_all();
    st_check("B1", "10");
    delete_rows(1, 1);
    st_check("B1", "#REF!");
    /* CSV */
    {
        SB o = { 0, 0, 0 };
        int cut;
        sheet_reset();
        { const char *csv = "a,\"b,c\",3\n=A1&\"!\",\"q\"\"r\",=C1*2\n"; import_delimited(csv, strlen(csv), 0, 0, ',', &cut); }
        recalc_all();
        st_check("A1", "a"); st_check("B1", "b,c"); st_check("C1", "3"); st_check("A2", "a!"); st_check("B2", "q\"r"); st_check("C2", "6");
        export_csv(&o);
        st_count++;
        if (!o.s || strcmp(o.s, "a,\"b,c\",3\na!,\"q\"\"r\",6\n")) { printf("FAIL csv: %s\n", o.s ? o.s : "(null)"); st_fail++; }
        free(o.s);
    }
    /* ---------- phase 2 ---------- */
    {
        SB o = { 0, 0, 0 };
        Fmt f;
        int r, c;
        char *a;
        /* several sheets and references between them */
        book_reset();
        sheet_insert(1, "Data");
        sheet_insert(2, "My data");
        ES = SH[1]; st_set("A1", "5"); st_set("A2", "7");
        ES = SH[2]; st_set("A1", "100");
        ES = SH[0];
        st_set("B1", "=Data!A1+Data!A2"); st_set("B2", "=SUM(Data!A1:A2)*2"); st_set("B3", "='My data'!A1/4");
        st_set("B4", "=Nope!A1"); st_set("B5", "=data!$A$1");
        ES = SH[1]; st_set("A3", "=Sheet1!B1*10");
        ES = SH[0];
        recalc_all();
        st_check("B1", "12"); st_check("B2", "24"); st_check("B3", "25"); st_check("B4", "#REF!"); st_check("B5", "5");
        ES = SH[1]; st_check("A3", "120"); ES = SH[0];
        /* rename: references follow */
        st_count++;
        if (!sheet_rename(1, "In put") || strcmp(G[0][1]->raw, "='In put'!A1+'In put'!A2")) { printf("FAIL rename: %s\n", G[0][1]->raw); st_fail++; }
        st_check("B1", "12");
        st_count++;
        { char why[128]; if (sheet_name_ok("my DATA", -1, why, sizeof why) || sheet_name_ok("a/b", -1, why, sizeof why) || !sheet_name_ok("New", -1, why, sizeof why)) { printf("FAIL name rules\n"); st_fail++; } }
        /* rows inserted on another sheet: formulas pointing there move */
        ES = SH[1]; insert_rows(0, 1); ES = SH[0];
        st_count++;
        if (strcmp(G[0][1]->raw, "='In put'!A2+'In put'!A3")) { printf("FAIL cross-sheet insert: %s\n", G[0][1]->raw); st_fail++; }
        st_check("B1", "12");
        ES = SH[1]; delete_rows(0, 1); ES = SH[0];
        st_check("B1", "12");
        /* .rsh version 2 round trip */
        serialize(&o);
        st_count++;
        if (strncmp(o.s, "rozsheets 2\n", 12)) { printf("FAIL v2 header\n"); st_fail++; }
        load_rsh(o.s);
        free(o.s); o.s = NULL; o.n = o.cap = 0;
        st_count++;
        if (nsheets != 3 || strcmp(SH[1]->name, "In put") || strcmp(SH[2]->name, "My data")) { printf("FAIL v2 sheets\n"); st_fail++; }
        ES = SH[cur_sh];
        st_check("B1", "12"); st_check("B3", "25");
        /* move, then delete a sheet: its references become #REF! */
        sheet_move(2, 0);
        st_count++;
        if (strcmp(SH[0]->name, "My data") || strcmp(SH[1]->name, "Sheet1")) { printf("FAIL move\n"); st_fail++; }
        ES = SH[1];
        st_check("B3", "25");
        sheet_delete(0);
        ES = SH[sheet_find("Sheet1")];
        st_check("B3", "#REF!"); st_check("B1", "12");
        st_count++;
        if (strcmp(G[2][1]->raw, "=#REF!/4")) { printf("FAIL delete sheet: %s\n", G[2][1]->raw); st_fail++; }
        /* one plain sheet is still written as version 1 */
        book_reset();
        st_set("A1", "1");
        serialize(&o);
        st_count++;
        if (strcmp(o.s, "rozsheets 1\nc 0 0 1\n")) { printf("FAIL v1 output: %s\n", o.s); st_fail++; }
        free(o.s); o.s = NULL; o.n = o.cap = 0;
        /* number formats */
        book_reset();
        st_set("A1", "1234.5"); st_set("A2", "0.256"); st_set("A3", "-1234567.891"); st_set("A4", "45351"); st_set("A5", "0.5");
        st_set("A6", "3.14159"); st_set("A7", "-0.001");
        format_range(0, 0, 0, 0, FA_NFMT, NF_CURRENCY, 0, 0);
        format_range(1, 0, 1, 0, FA_NFMT, NF_PERCENT, 1, 0); format_range(1, 0, 1, 0, FA_DEC, 1, 1, 0);
        format_range(2, 0, 2, 0, FA_NFMT, NF_COMMA, 2, 0);
        format_range(3, 0, 3, 0, FA_NFMT, NF_DATE, 3, 0);
        format_range(4, 0, 4, 0, FA_NFMT, NF_TIME, 4, 0);
        format_range(5, 0, 5, 0, FA_DEC, -1, 5, 0);
        format_range(6, 0, 6, 0, FA_NFMT, NF_NUMBER, 6, 0);
        st_check("A1", "$1,234.50"); st_check("A2", "25.6%"); st_check("A3", "-1,234,567.89"); st_check("A4", "2024-02-29");
        st_check("A5", "12:00:00"); st_check("A6", "3.1416"); st_check("A7", "0.00");
        format_range(7, 0, 7, 0, FA_NFMT, NF_TEXT, 7, 0);
        st_set("A8", "0123"); st_set("B8", "=COUNT(A8)"); st_set("C8", "=A8&\"x\"");
        recalc_all();
        st_check("A8", "0123"); st_check("B8", "0"); st_check("C8", "0123x");
        /* formats: bold toggles from the active cell, survive Delete, round trip */
        format_range(0, 1, 1, 1, FA_BOLD, -1, 0, 1);
        format_range(0, 1, 1, 1, FA_BG, (int)(COLSET | 0xFFFF00), 0, 1);
        format_range(0, 1, 1, 2, FA_BORDER, BM_OUTSIDE, 0, 1);
        st_count++;
        if (!G[0][1] || !G[0][1]->f.bold || G[0][1]->f.bg != (COLSET | 0xFFFF00) || G[0][1]->f.border != (BD_TOP | BD_LEFT) || G[1][2]->f.border != (BD_BOTTOM | BD_RIGHT)) { printf("FAIL format\n"); st_fail++; }
        format_range(0, 1, 1, 1, FA_BOLD, -1, 0, 1);
        st_count++;
        if (G[0][1]->f.bold) { printf("FAIL bold toggle\n"); st_fail++; }
        st_set("B1", "x");
        ar = er = 0; ac = ec = 1; cr = 0; cc = 1;
        clear_selection();
        st_count++;
        if (!G[0][1] || G[0][1]->raw[0] || G[0][1]->f.bg != (COLSET | 0xFFFF00)) { printf("FAIL clear keeps format\n"); st_fail++; }
        { int mr, mc; st_count++; if (max_used(&mr, &mc) && (mr != 7 || mc != 2)) { printf("FAIL max_used %d %d\n", mr, mc); st_fail++; } }
        serialize(&o);
        load_rsh(o.s);
        free(o.s); o.s = NULL; o.n = o.cap = 0;
        st_check("A1", "$1,234.50"); st_check("A8", "0123"); st_check("A4", "2024-02-29");
        st_count++;
        if (!G[0][1] || G[0][1]->f.bg != (COLSET | 0xFFFF00) || G[1][2]->f.border != (BD_BOTTOM | BD_RIGHT)) { printf("FAIL format round trip\n"); st_fail++; }
        /* copy / paste keeps formats; paste values */
        book_reset();
        st_set("A1", "2"); st_set("B1", "=A1*3");
        format_range(0, 1, 0, 1, FA_ITAL, 1, 0, 1);
        recalc_all();
        ar = er = cr = 0; ac = ec = cc = 1;
        do_copy(0);
        ar = er = cr = 1; ac = ec = cc = 1;
        do_paste();
        ar = er = cr = 2; ac = ec = cc = 1;
        do_paste_mode(1);
        st_check("B2", "0"); st_check("B3", "6");
        st_count++;
        if (strcmp(G[1][1]->raw, "=A2*3") || !G[1][1]->f.ital || strcmp(G[2][1]->raw, "6")) { printf("FAIL paste: %s %s\n", G[1][1]->raw, G[2][1]->raw); st_fail++; }
        /* fill handle series */
        book_reset();
        st_set("A1", "1"); st_set("A2", "3"); st_set("B1", "x");
        fill_series(0, 0, 1, 0, 4, 0);
        fill_series(0, 1, 0, 1, 2, 1);
        st_check("A3", "5"); st_check("A5", "9"); st_check("B3", "x");
        /* sort, remove duplicates */
        book_reset();
        st_set("A1", "Name"); st_set("B1", "Qty");
        st_set("A2", "pear"); st_set("B2", "3"); st_set("A3", "apple"); st_set("B3", "1"); st_set("A4", "fig"); st_set("B4", "2");
        st_set("C2", "=B2*10"); st_set("C3", "=B3*10"); st_set("C4", "=B4*10");
        recalc_all();
        { int r1 = 1, c1 = 1, r2 = 1, c2 = 1; current_region(&r1, &c1, &r2, &c2); st_count++; if (r1 != 0 || c1 != 0 || r2 != 3 || c2 != 2) { printf("FAIL region\n"); st_fail++; }
          st_count++; if (!looks_like_header(r1, c1, r2, c2)) { printf("FAIL header guess\n"); st_fail++; } }
        sort_range(1, 0, 3, 2, 1, 0);
        st_check("A2", "apple"); st_check("A3", "fig"); st_check("A4", "pear"); st_check("C2", "10"); st_check("C4", "30");
        sort_range(1, 0, 3, 2, 0, 1);
        st_check("A2", "pear"); st_check("A4", "apple");
        st_set("A5", "PEAR"); st_set("B5", "3"); st_set("C5", "=B5*10");
        recalc_all();
        st_count++;
        if (remove_duplicates(1, 0, 4, 2) != 1) { printf("FAIL duplicates\n"); st_fail++; }
        st_check("A5", "");
        /* find / replace */
        r = 0; c = 0;
        st_count++;
        if (!find_next("fig", &r, &c) || r != 2 || c != 0) { printf("FAIL find %d %d\n", r, c); st_fail++; }
        st_count++;
        if (replace_all("B", "D", 0, 0, MAXR - 1, MAXC - 1) != 3 || strcmp(G[1][2]->raw, "=D2*10")) { printf("FAIL replace\n"); st_fail++; }
        /* conditional formatting */
        book_reset();
        st_set("A1", "5"); st_set("A2", "50"); st_set("A3", "apple pie");
        add_rule(0, 0, 2, 0, CF_GT, 10, 0, "", COLSET | 0x9C0006, COLSET | 0xFFC7CE);
        add_rule(0, 0, 2, 0, CF_CONTAINS, 0, 0, "PIE", 0, COLSET | 0xC6EFCE);
        effective_fmt(0, 0, &f); st_count++; if (f.bg) { printf("FAIL cf 1\n"); st_fail++; }
        effective_fmt(1, 0, &f); st_count++; if (f.bg != (COLSET | 0xFFC7CE)) { printf("FAIL cf 2\n"); st_fail++; }
        effective_fmt(2, 0, &f); st_count++; if (f.bg != (COLSET | 0xC6EFCE)) { printf("FAIL cf 3\n"); st_fail++; }
        insert_rows(0, 1);
        st_count++; if (ES->rules[0].r1 != 1 || ES->rules[0].r2 != 3) { printf("FAIL cf follows rows\n"); st_fail++; }
        st_count++; if (clear_rules(-1, 0, 0, 0) != 2) { printf("FAIL cf clear\n"); st_fail++; }
        /* Excel formula text */
        a = xl_formula_fix("SUM(A:A)+_xlfn.CONCAT(\"A:A\",$B:$C)+SUM(2:3)");
        st_count++;
        if (strcmp(a, "SUM(A$1:A$1000)+CONCAT(\"A:A\",$B$1:$C$1000)+SUM($A2:$AZ3)")) { printf("FAIL xl fix: %s\n", a); st_fail++; }
        free(a);
        st_count++;
        if (formula_supported("=SORT(A1:A2)") || !formula_supported("=XLOOKUP(1,A1:A2,B1:B2)") || !formula_supported("=SUM(A1:A3)") || formula_supported("=Gone!A1")) { printf("FAIL supported\n"); st_fail++; }
        {
            unsigned char nf, dec;
            st_count++;
            xl_numfmt(164, "\"$\"#,##0.00", &nf, &dec); if (nf != NF_CURRENCY || dec != 2) { printf("FAIL numfmt 1\n"); st_fail++; }
            st_count++;
            xl_numfmt(165, "dd/mm/yyyy hh:mm", &nf, &dec); if (nf != NF_DATETIME) { printf("FAIL numfmt 2\n"); st_fail++; }
            st_count++;
            xl_numfmt(166, "0.000%", &nf, &dec); if (nf != NF_PERCENT || dec != 3) { printf("FAIL numfmt 3\n"); st_fail++; }
            st_count++;
            xl_numfmt(14, NULL, &nf, &dec); if (nf != NF_DATE) { printf("FAIL numfmt 4\n"); st_fail++; }
        }
        book_reset();
    }
    /* ---------- phase 3: lookups, conditional aggregates, FILTER and spilling ---------- */
    {
        static const char *const tbl[6][3] = { { "Name", "Qty", "Region" }, { "apple", "10", "East" }, { "pear", "25", "West" },
                                               { "plum", "5", "East" }, { "kiwi", "40", "West" }, { "fig", "15", "East" } };
        SB o = { 0, 0, 0 };
        int r, c;
        book_reset();
        for (r = 0; r < 6; r++) for (c = 0; c < 3; c++) cell_set(r, c, tbl[r][c]);
        st_set("E1", "1"); st_set("F1", "2"); st_set("G1", "3"); st_set("H1", "4"); st_set("I1", "5");
        st_set("E2", "a"); st_set("F2", "b"); st_set("G2", "c"); st_set("H2", "d"); st_set("I2", "e");
        st_set("K1", "40"); st_set("K2", "30"); st_set("K3", "20"); st_set("K4", "10");
        /* HLOOKUP, MATCH, INDEX, VLOOKUP wildcards */
        st_set("E4", "=HLOOKUP(3,E1:I2,2,FALSE)"); st_set("E5", "=HLOOKUP(3.5,E1:I2,2)"); st_set("E6", "=HLOOKUP(3,E1:I2,3,FALSE)");
        st_set("E7", "=HLOOKUP(0,E1:I2,2)"); st_set("E8", "=HLOOKUP(\"c\",E1:I2,1,FALSE)"); st_set("E9", "=HLOOKUP(3,E1:I2,0)");
        st_set("F4", "=MATCH(\"plum\",A1:A6,0)"); st_set("F5", "=MATCH(\"p*\",A1:A6,0)"); st_set("F6", "=MATCH(3.7,E1:I1)");
        st_set("F7", "=MATCH(9,E1:I1,0)"); st_set("F8", "=MATCH(1,A1:C6,0)"); st_set("F9", "=MATCH(25,K1:K4,-1)");
        st_set("G4", "=INDEX(A1:C6,3,2)"); st_set("G5", "=INDEX(A2:A6,4)"); st_set("G6", "=INDEX(E1:I1,2)");
        st_set("G7", "=INDEX(A1:C6,7,1)"); st_set("G8", "=INDEX(A1:C6,-1,1)"); st_set("G9", "=INDEX(A1:C6,MATCH(\"kiwi\",A1:A6,0),2)");
        st_set("H4", "=VLOOKUP(\"ki*\",A2:B6,2,FALSE)"); st_set("H5", "=VLOOKUP(\"KIWI\",A2:B6,2,FALSE)"); st_set("H6", "=VLOOKUP(12,B2:B6,1)");
        /* XLOOKUP */
        st_set("I4", "=XLOOKUP(\"fig\",A2:A6,B2:B6)"); st_set("I5", "=XLOOKUP(\"zzz\",A2:A6,B2:B6,\"none\")");
        st_set("I6", "=XLOOKUP(\"zzz\",A2:A6,B2:B6)"); st_set("I7", "=XLOOKUP(12,B2:B6,A2:A6,\"x\",-1)");
        st_set("I8", "=XLOOKUP(12,B2:B6,A2:A6,\"x\",1)"); st_set("I9", "=XLOOKUP(\"k*\",A2:A6,B2:B6,\"x\",2)");
        st_set("I10", "=XLOOKUP(\"East\",C2:C6,A2:A6,\"x\",0,-1)"); st_set("I11", "=XLOOKUP(\"East\",C2:C6,A2:A6)");
        st_set("I12", "=XLOOKUP(1,B2:B6,A2:A6,\"x\",5)"); st_set("I13", "=XLOOKUP(1,B2:B6,A2:A5)");
        st_set("I14", "=XLOOKUP(\"k*\",A2:A6,B2:B6)"); st_set("I15", "=XLOOKUP(4,E1:I1,E2:I2)");
        st_set("M1", "=XLOOKUP(\"pear\",A2:A6,B2:C6)");
        /* COUNTIFS, SUMIFS, AVERAGEIFS */
        st_set("J4", "=COUNTIFS(C2:C6,\"East\",B2:B6,\">8\")"); st_set("J5", "=SUMIFS(B2:B6,C2:C6,\"East\")");
        st_set("J6", "=SUMIFS(B2:B6,C2:C6,\"West\",A2:A6,\"k*\")"); st_set("J7", "=AVERAGEIFS(B2:B6,C2:C6,\"East\")");
        st_set("J8", "=AVERAGEIFS(B2:B6,C2:C6,\"North\")"); st_set("J9", "=COUNTIFS(C2:C6,\"East\",B2:B5,\">1\")");
        st_set("J10", "=COUNTIFS(C2:C6)"); st_set("J11", "=SUMIFS(B2:B6,C2:C6,\"East\",B2:B6)");
        st_set("J12", "=COUNTIFS(C2:C6,\"<>East\")"); st_set("J13", "=SUMIFS(B2:B6,B2:B6,\">=15\",B2:B6,\"<=25\")");
        st_set("J14", "=IF(COUNTIFS(C2:C6,\"East\")>2,\"many\",\"few\")"); st_set("J15", "=AND(COUNTIFS(C2:C6,\"West\")=2,OR(J5>100,J5=30))");
        /* FILTER and spilling */
        st_set("P1", "=FILTER(A2:B6,C2:C6=\"East\")"); st_set("R1", "=SUM(Q1:Q3)");
        st_set("R2", "=SUM(FILTER(B2:B6,B2:B6>12))"); st_set("R3", "=FILTER(A2:A6,(C2:C6=\"West\")*(B2:B6>30))");
        st_set("R4", "=FILTER(A2:A6,B2:B6>100)"); st_set("R5", "=FILTER(A2:A6,B2:B6>100,\"none\")");
        st_set("R6", "=FILTER(A2:A6,B2:B5>1)"); st_set("R7", "=COUNT(FILTER(B2:B6,C2:C6=\"West\"))");
        st_set("R8", "=FILTER(A1:C1,A1:C1<>\"Qty\")"); st_set("R9", "=CONCAT(FILTER(A2:A6,B2:B6<12))");
        st_set("R10", "=INDEX(FILTER(A2:A6,C2:C6=\"West\"),2)"); st_set("R11", "=FILTER(A2:A6,C2:C6)");
        st_set("S1", "=FILTER(A2:A6,B2:B6>0)"); st_set("T1", "=S2&\"!\"");
        st_set("A8", "=Z21"); st_set("Z20", "=FILTER(A2:A6,-B2:B6<-1)");
        st_set("U1", "=INDEX(A2:C6,0,2)"); st_set("W10", "=INDEX(A2:C6,2,0)");
        st_set("A1000", "=FILTER(A2:A6,B2:B6>0)"); st_set("AZ30", "=INDEX(A2:C6,1,0)");
        st_set("AA1", "=#SPILL!");
        recalc_all();
        st_check("E4", "c"); st_check("E5", "c"); st_check("E6", "#REF!"); st_check("E7", "#N/A"); st_check("E8", "#N/A"); st_check("E9", "#VALUE!");
        st_check("F4", "4"); st_check("F5", "3"); st_check("F6", "3"); st_check("F7", "#N/A"); st_check("F8", "#N/A"); st_check("F9", "2");
        st_check("G4", "25"); st_check("G5", "kiwi"); st_check("G6", "2"); st_check("G7", "#REF!"); st_check("G8", "#VALUE!"); st_check("G9", "40");
        st_check("H4", "40"); st_check("H5", "40"); st_check("H6", "10");
        st_check("I4", "15"); st_check("I5", "none"); st_check("I6", "#N/A"); st_check("I7", "apple"); st_check("I8", "fig");
        st_check("I9", "40"); st_check("I10", "fig"); st_check("I11", "apple"); st_check("I12", "#VALUE!"); st_check("I13", "#VALUE!");
        st_check("I14", "#N/A"); st_check("I15", "d"); st_check("M1", "25"); st_check("N1", "West");
        st_check("J4", "2"); st_check("J5", "30"); st_check("J6", "40"); st_check("J7", "10"); st_check("J8", "#DIV/0!");
        st_check("J9", "#VALUE!"); st_check("J10", "#VALUE!"); st_check("J11", "#VALUE!"); st_check("J12", "2"); st_check("J13", "40");
        st_check("J14", "many"); st_check("J15", "TRUE");
        st_check("P1", "apple"); st_check("Q1", "10"); st_check("P2", "plum"); st_check("Q2", "5"); st_check("P3", "fig"); st_check("Q3", "15");
        st_check("P4", ""); st_check("R1", "30"); st_check("R2", "80"); st_check("R3", "kiwi"); st_check("R4", "#CALC!"); st_check("R5", "none");
        st_check("R6", "#VALUE!"); st_check("R7", "2"); st_check("R8", "Name"); st_check("S8", "Region"); st_check("R9", "appleplum");
        st_check("R10", "kiwi"); st_check("R11", "#VALUE!");
        st_check("S1", "apple"); st_check("S5", "fig"); st_check("T1", "pear!");
        st_check("A8", "pear"); st_check("Z24", "fig");
        st_check("U1", "10"); st_check("U5", "15"); st_check("W10", "pear"); st_check("X10", "25"); st_check("Y10", "West");
        st_check("A1000", "#SPILL!"); st_check("AZ30", "#SPILL!"); st_check("AA1", "#SPILL!");
        /* something typed in the way: #SPILL!, the block comes back when it is cleared */
        st_set("S3", "x");
        recalc_all();
        st_check("S1", "#SPILL!"); st_check("S2", ""); st_check("T1", "!"); st_check("S3", "x");
        st_set("S3", "");
        recalc_all();
        st_check("S1", "apple"); st_check("S3", "plum"); st_check("T1", "pear!");
        /* two blocks may not overlap */
        st_set("Q20", "=INDEX(A2:C6,0,1)"); st_set("P22", "=INDEX(A2:C6,1,0)");
        recalc_all();
        st_check("Q20", "apple"); st_check("P22", "#SPILL!");
        st_set("P22", "");
        /* recalculation: a changed value moves through lookups and blocks */
        st_set("B3", "50");
        recalc_all();
        st_check("G4", "50"); st_check("R2", "105"); st_check("J6", "40"); st_check("M1", "50"); st_check("I8", "fig");
        st_set("C3", "East");
        recalc_all();
        st_check("P2", "pear"); st_check("Q2", "50"); st_check("P4", "fig"); st_check("R1", "65"); st_check("J5", "80");
        /* .rsh keeps only the formula; the block is made again when the file is opened */
        serialize(&o);
        st_count++;
        if (strstr(o.s, "c 1 15 ") || !strstr(o.s, "c 0 15 =FILTER(A2:B6,C2:C6=\"East\")")) { printf("FAIL spill saved\n"); st_fail++; }
        load_rsh(o.s);
        free(o.s); o.s = NULL; o.n = o.cap = 0;
        st_check("P1", "apple"); st_check("P4", "fig"); st_check("Q4", "15"); st_check("A8", "pear"); st_check("U5", "15");
        /* CSV export shows spilled values */
        export_csv(&o);
        st_count++;
        if (!o.s || !strstr(o.s, ",apple,10,")) { printf("FAIL csv spill\n"); st_fail++; }
        free(o.s); o.s = NULL; o.n = o.cap = 0;
        /* rows inserted above a block: the formula moves, the block follows */
        st_set("A1000", "");
        insert_rows(0, 1);
        st_check("P2", "apple"); st_check("P5", "fig"); st_check("P1", "");
        delete_rows(0, 1);
        st_check("P1", "apple");
        /* Excel's prefixes for the new functions */
        {
            char *a = xl_formula_fix("_xlfn._xlws.FILTER(A1:A3,B1:B3>1)+_xlfn.XLOOKUP(1,A:A,B:B)");
            st_count++;
            if (strcmp(a, "FILTER(A1:A3,B1:B3>1)+XLOOKUP(1,A$1:A$1000,B$1:B$1000)")) { printf("FAIL xl fix 3: %s\n", a); st_fail++; }
            free(a);
        }
        /* 2.1.0: a block reaching past the last typed cell is still exported; a formula over two lines */
        book_reset();
        st_set("A1", "1"); st_set("A2", "2"); st_set("A3", "3"); st_set("C1", "=FILTER(A1:A3,A1:A3>0)");
        st_set("D1", "=SUM(A1,\nA2)");
        recalc_all();
        st_check("C3", "3"); st_check("D1", "3");
        export_csv(&o);
        st_count++;
        if (!o.s || !strstr(o.s, "3,,3,\n")) { printf("FAIL csv spill past data: %s\n", o.s ? o.s : "(null)"); st_fail++; }
        free(o.s); o.s = NULL; o.n = o.cap = 0;
        /* wrapped text: line breaks survive .rsh, fitted row heights are marked " a" */
        book_reset();
        st_set("A1", "one\ntwo"); G[0][0]->f.wrap = 1;
        rowh[3] = 40; ES->rowman[3] = 0;
        rowh[4] = 50; ES->rowman[4] = 1;
        serialize(&o);
        st_count++;
        if (!strstr(o.s, "\nh 3 40 a\n") || !strstr(o.s, "\nh 4 50\n") || !strstr(o.s, "one\\ntwo")) { printf("FAIL rsh rows: %s\n", o.s); st_fail++; }
        load_rsh(o.s);
        free(o.s); o.s = NULL; o.n = o.cap = 0;
        st_count++;
        if (rowh[3] != 40 || ES->rowman[3] || rowh[4] != 50 || !ES->rowman[4] || !G[0][0] || strcmp(G[0][0]->raw, "one\ntwo") || !G[0][0]->f.wrap) { printf("FAIL rsh rows load\n"); st_fail++; }
        load_rsh("rozsheets 2\ns Sheet1\nh 2 33\nc 0 0 x\n");          /* a phase 2 file: its rows count as set by hand */
        st_count++;
        if (rowh[2] != 33 || !ES->rowman[2]) { printf("FAIL rsh rows v2\n"); st_fail++; }
        insert_rows(0, 1);
        st_count++;
        if (rowh[3] != 33 || !ES->rowman[3] || ES->rowman[2]) { printf("FAIL rows move\n"); st_fail++; }

        book_reset();
    }
    free(s.s);
    sheet_reset();
    printf("rozsheets self-test: %d checks, %d failed\n", st_count, st_fail);

    return st_fail ? 1 : 0;
}

/* ================= user interface ================= */

/* layout, top to bottom (phase 2): quick access bar + ribbon tabs, ribbon, formula bar, column
 * headers, grid, sheet bar (tabs + horizontal scroll bar), status bar */
#define TOOL_H    32             /* phase 1 toolbar height (the ribbon replaces the toolbar) */
#define TABS_H    28
#define RIB_H     94
#define BAR_H     28
#define COLHDR_H  22
#define ROWHDR_W  48
#define STATUS_H  24
#define SHEETBAR_H 26
#define VS_W      16
#define HS_H      16

#define C_GRID   GFX_RGB(208, 213, 219)
#define C_HDR    GFX_RGB(232, 234, 238)
#define C_HDRSEL GFX_RGB(190, 208, 238)
#define C_CUR    GFX_RGB(33, 115, 70)
#define C_TEXT   GFX_RGB(0, 0, 0)

static ui_ctx U;
static gfx_font *UF;
static int fh;                       /* text height */

/* editing */
static int editing, ecur, bar_off;
static char ebuf[EBUF + 4];
static int follow_cursor;
static int edit_mode;                /* 1 Enter (typing replaced the cell), 2 Edit (F2 / double-click) */

/* geometry of this frame */
static int gx0, gy0, gw, gh, hdr_y, bar_y;
static int vis_c, vis_r;
static int name_x, name_w, field_x, field_w;
static int rowhdr_w = ROWHDR_W, colhdr_h = COLHDR_H, bar_h = BAR_H, rib_h = RIB_H;

/* view settings (phase 2) */
static int show_headings = 1, show_fbar = 1, ribbon_min, bar_expanded, show_formulas, autosave;
static int rib_tab = 1;              /* 1 Home 2 Insert 3 Formulas 4 Data 5 View 6 Help */
static long last_autosave;
static char tip[160];                /* what the button under the mouse does (shown in the status bar) */

static int txt_w(const char *s) { return gfx_text_width(UF, s); }

static int sub_w(const char *s, int a, int b)
{
    char t[EBUF + 4];
    int n = b - a;
    if (n <= 0) return 0;
    if (n > EBUF) n = EBUF;
    memcpy(t, s + a, (size_t)n);
    t[n] = 0;
    return txt_w(t);
}

/* ---------- geometry: zoom, hidden rows / columns, frozen panes ---------- */

static int zoom_pct(void) { return ES->zoom >= 50 && ES->zoom <= 200 ? ES->zoom : 100; }
static int CW(int c) { return ES->hidc[c] ? 0 : colw[c] * zoom_pct() / 100; }
static int RH(int r) { return ES->hidr[r] ? 0 : rowh[r] * zoom_pct() / 100; }
static int first_sc(void) { return scroll_c < ES->frz_c ? ES->frz_c : scroll_c; }
static int first_sr(void) { return scroll_r < ES->frz_r ? ES->frz_r : scroll_r; }

static int frozen_w(void) { int i, w = 0; for (i = 0; i < ES->frz_c; i++) w += CW(i); return w; }
static int frozen_h(void) { int i, h = 0; for (i = 0; i < ES->frz_r; i++) h += RH(i); return h; }

static int col_left(int c)
{
    int fc = ES->frz_c, sc = first_sc(), x = gx0, i;
    if (c < fc) { for (i = 0; i < c; i++) x += CW(i); return x; }
    x += frozen_w();
    if (c >= sc) for (i = sc; i < c; i++) x += CW(i);
    else for (i = c; i < sc; i++) x -= CW(i);
    return x;
}

static int row_top(int r)
{
    int fr = ES->frz_r, sr = first_sr(), y = gy0, i;
    if (r < fr) { for (i = 0; i < r; i++) y += RH(i); return y; }
    y += frozen_h();
    if (r >= sr) for (i = sr; i < r; i++) y += RH(i);
    else for (i = r; i < sr; i++) y -= RH(i);
    return y;
}

static void ensure_visible(int r, int c)
{
    if (c >= ES->frz_c) {
        if (c < first_sc()) scroll_c = c;
        while (c > first_sc() && col_left(c) + CW(c) > gx0 + gw) scroll_c = first_sc() + 1;
    }
    if (r >= ES->frz_r) {
        if (r < first_sr()) scroll_r = r;
        while (r > first_sr() && row_top(r) + RH(r) > gy0 + gh) scroll_r = first_sr() + 1;
    }
}

static int col_at_x(int x)
{
    int c, cx = gx0;
    if (x < gx0) return -1;
    for (c = 0; c < ES->frz_c; c++) {
        if (x < cx + CW(c)) return c;
        cx += CW(c);
    }
    for (c = first_sc(); c < MAXC; c++) {
        if (CW(c) > 0 && x < cx + CW(c)) return c;
        cx += CW(c);
    }
    return -1;
}

static int row_at_y(int y)
{
    int r, ry = gy0;
    if (y < gy0) return -1;
    for (r = 0; r < ES->frz_r; r++) {
        if (y < ry + RH(r)) return r;
        ry += RH(r);
    }
    for (r = first_sr(); r < MAXR; r++) {
        if (RH(r) > 0 && y < ry + RH(r)) return r;
        ry += RH(r);
    }
    return -1;
}

/* ---------- the cell editor ---------- */

static void edit_begin(const char *init, int at_end)
{
    snprintf(ebuf, sizeof(ebuf), "%s", init);
    ecur = at_end ? (int)strlen(ebuf) : 0;
    editing = 1;
    bar_off = 0;
    edit_mode = 2;
}

static void edit_insert(const char *s, int n)
{
    int len = (int)strlen(ebuf);
    if (len + n > EBUF) n = EBUF - len;
    if (n <= 0) return;
    memmove(ebuf + ecur + n, ebuf + ecur, (size_t)(len - ecur + 1));
    memcpy(ebuf + ecur, s, (size_t)n);
    ecur += n;
}

static int u8_prev(const char *s, int i)
{
    if (i <= 0) return 0;
    i--;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    return i;
}

static int u8_next(const char *s, int i)
{
    int n = (int)strlen(s);
    if (i >= n) return n;
    i++;
    while (i < n && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}

static void autofit_row(int r, int force);

static void edit_commit(void)
{
    if (!editing) return;
    editing = 0;
    if (strcmp(ebuf, raw_of(cr, cc))) {
        undo_point();
        set_text(cr, cc, ebuf);
        if (strchr(ebuf, '\n') && G[cr][cc]) G[cr][cc]->f.wrap = 1;     /* Alt+Enter: wrap, as in Excel */
        recalc_all();
        autofit_row(cr, 0);
        if (G[cr][cc] && G[cr][cc]->isf && !G[cr][cc]->ast)
            snprintf(status_msg, sizeof(status_msg), "That formula is not valid");
        else if (circ_found)
            snprintf(status_msg, sizeof(status_msg), "Circular reference: the cells that use each other show #CIRC!");
    }
}

static void edit_cancel(void) { editing = 0; }

/* click in the formula text: caret to the closest character */
static int caret_from_x(const char *s, int x0, int x)
{
    int i = 0, best = 0, bd = 1 << 30, n = (int)strlen(s);
    for (;;) {
        int d = x0 + sub_w(s, 0, i) - x;
        if (d < 0) d = -d;
        if (d < bd) { bd = d; best = i; }
        if (i >= n) break;
        i = u8_next(s, i);
    }
    return best;
}

static int point_mode(void)
{
    int i = ecur - 1;
    if (!editing || ebuf[0] != '=') return 0;
    while (i >= 0 && ebuf[i] == ' ') i--;
    if (i < 0) return 0;
    return strchr("=+-*/^&<>(,:;", ebuf[i]) != NULL;
}

/* ---------- movement ---------- */

static int cell_filled(int r, int c) { return has_content(G[r][c]); }

static void jump_edge(int dr, int dc, int extend)
{
    int r = extend ? er : cr, c = extend ? ec : cc, nr = r + dr, nc = c + dc;
    if (nr < 0 || nr >= MAXR || nc < 0 || nc >= MAXC) return;
    if (cell_filled(r, c) && cell_filled(nr, nc)) {
        while (nr + dr >= 0 && nr + dr < MAXR && nc + dc >= 0 && nc + dc < MAXC && cell_filled(nr + dr, nc + dc)) { nr += dr; nc += dc; }
    } else {
        while (!cell_filled(nr, nc) && nr + dr >= 0 && nr + dr < MAXR && nc + dc >= 0 && nc + dc < MAXC) { nr += dr; nc += dc; }
    }
    if (extend) { er = nr; ec = nc; ensure_visible(er, ec); }
    else { set_active(nr, nc); }
    follow_cursor = 1;
}

/* the next row / column that is not hidden, going d (-1 / +1) from k */
static int skip_hidden_r(int k, int d)
{
    int s = k;
    while (k >= 0 && k < MAXR && ES->hidr[k]) k += d;
    if (k < 0 || k >= MAXR) { k = s; while (k >= 0 && k < MAXR && ES->hidr[k]) k -= d; }
    return k < 0 ? 0 : k >= MAXR ? MAXR - 1 : k;
}

static int skip_hidden_c(int k, int d)
{
    int s = k;
    while (k >= 0 && k < MAXC && ES->hidc[k]) k += d;
    if (k < 0 || k >= MAXC) { k = s; while (k >= 0 && k < MAXC && ES->hidc[k]) k -= d; }
    return k < 0 ? 0 : k >= MAXC ? MAXC - 1 : k;
}

static void move_by(int dr, int dc, int extend)
{
    if (extend) {
        er += dr; ec += dc;
        if (er < 0) er = 0;
        if (er >= MAXR) er = MAXR - 1;
        if (ec < 0) ec = 0;
        if (ec >= MAXC) ec = MAXC - 1;
    } else {
        int r = cr + dr, c = cc + dc;
        if (r < 0) r = 0;
        if (r >= MAXR) r = MAXR - 1;
        if (c < 0) c = 0;
        if (c >= MAXC) c = MAXC - 1;
        if (dr) r = skip_hidden_r(r, dr > 0 ? 1 : -1);
        if (dc) c = skip_hidden_c(c, dc > 0 ? 1 : -1);
        set_active(r, c);
    }
    follow_cursor = 1;
}

static void sheet_go(int i);

static void edit_key(int k, int mods)
{
    int shift = (mods & GFX_MOD_SHIFT) != 0;
    switch (k) {
    case '\n': case '\r':
        if (mods & GFX_MOD_ALT) { edit_insert("\n", 1); break; }      /* phase 3: Alt+Enter = new line in the cell */
        edit_commit(); move_by(1, 0, 0); break;
    case '\t': edit_commit(); move_by(0, shift ? -1 : 1, 0); break;
    case GFX_KEY_ESC: edit_cancel(); break;
    case '\b': if (ecur > 0) { int p = u8_prev(ebuf, ecur); memmove(ebuf + p, ebuf + ecur, strlen(ebuf + ecur) + 1); ecur = p; } break;
    case GFX_KEY_DELETE: if (ebuf[ecur]) { int nx = u8_next(ebuf, ecur); memmove(ebuf + ecur, ebuf + nx, strlen(ebuf + nx) + 1); } break;
    case GFX_KEY_LEFT: ecur = u8_prev(ebuf, ecur); break;
    case GFX_KEY_RIGHT: ecur = u8_next(ebuf, ecur); break;
    case GFX_KEY_HOME: ecur = 0; break;
    case GFX_KEY_END: ecur = (int)strlen(ebuf); break;
    case GFX_KEY_UP: edit_commit(); move_by(-1, 0, 0); break;
    case GFX_KEY_DOWN: edit_commit(); move_by(1, 0, 0); break;
    default:
        if (k >= 32 && k < 127 && !(mods & GFX_MOD_CTRL)) { char ch = (char)k; edit_insert(&ch, 1); }
        break;
    }
}

static void nav_key(int k, int mods)
{
    int shift = (mods & GFX_MOD_SHIFT) != 0, ctrl = (mods & GFX_MOD_CTRL) != 0, page = vis_r > 2 ? vis_r - 1 : 1;
    switch (k) {
    case GFX_KEY_UP: if (ctrl) jump_edge(-1, 0, shift); else move_by(-1, 0, shift); break;
    case GFX_KEY_DOWN: if (ctrl) jump_edge(1, 0, shift); else move_by(1, 0, shift); break;
    case GFX_KEY_LEFT: if (ctrl) jump_edge(0, -1, shift); else move_by(0, -1, shift); break;
    case GFX_KEY_RIGHT: if (ctrl) jump_edge(0, 1, shift); else move_by(0, 1, shift); break;
    case GFX_KEY_PAGE_UP: if (ctrl) sheet_go(cur_sh - 1); else move_by(-page, 0, shift); break;      /* Ctrl+PgUp: previous sheet */
    case GFX_KEY_PAGE_DOWN: if (ctrl) sheet_go(cur_sh + 1); else move_by(page, 0, shift); break;    /* Ctrl+PgDn: next sheet */
    case GFX_KEY_HOME:
        if (ctrl) { if (shift) { er = 0; ec = 0; } else set_active(0, 0); }
        else if (shift) ec = 0;
        else set_active(cr, 0);
        follow_cursor = 1;
        break;
    case GFX_KEY_END:
        if (ctrl) {
            int mr, mc;
            max_used(&mr, &mc);
            if (shift) { er = mr; ec = mc; } else set_active(mr, mc);
            follow_cursor = 1;
        }
        break;
    case '\n': case '\r': move_by(shift ? -1 : 1, 0, 0); break;
    case '\t': move_by(0, shift ? -1 : 1, 0); break;
    case GFX_KEY_ESC: ar = er = cr; ac = ec = cc; break;
    case GFX_KEY_DELETE: case '\b': clear_selection(); break;
    default:
        if (k >= 32 && k < 127 && !ctrl) {
            char one[2];
            one[0] = (char)k;
            one[1] = 0;
            edit_begin(one, 1);
            edit_mode = 1;
        }
        break;
    }
}

static void handle_key(int k, int mods)
{
    if ((mods & GFX_MOD_CTRL) && (k == 8 || k == 9 || k == 10 || k == 13)) return;   /* Ctrl+H/I/J/M */
    if (editing) edit_key(k, mods);
    else nav_key(k, mods);
    if (editing || follow_cursor) follow_cursor = 1;
}

/* ---------- dialogs and actions ---------- */

enum {
    M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_EXPORT, M_QUIT,
    M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_CLEAR, M_FILLD, M_FILLR, M_ALL, M_GOTO, M_EDIT,
    M_INSROW, M_INSCOL, M_DELROW, M_DELCOL, M_COLW, M_ROWH, M_AUTOFIT,
    M_KEYS, M_ABOUT,
    /* phase 2 */
    M_AUTOSAVE = 100, M_IMPORTCSV, M_PASTEVAL, M_PASTEFMT, M_PAINTER,
    M_BOLD, M_ITAL, M_UND, M_GROW, M_SHRINK, M_FONTPICK, M_SIZEPICK, M_FGPICK, M_BGPICK, M_FGAPPLY, M_BGAPPLY, M_BORDERPICK,
    M_AL_LEFT, M_AL_CENTER, M_AL_RIGHT, M_AL_GENERAL, M_VA_TOP, M_VA_MID, M_VA_BOT, M_WRAP, M_ALIGNMENU,
    M_DECINC, M_DECDEC, M_PCT, M_COMMA, M_CURR, M_NUMMENU,
    M_CONDMENU, M_CF_GT, M_CF_LT, M_CF_BETWEEN, M_CF_EQ, M_CF_TEXT, M_CF_CLEARSEL, M_CF_CLEARALL,
    M_TABLEMENU, M_STYLEMENU, M_CELLSMENU, M_INSMENU, M_DELMENU, M_FMTMENU,
    M_HIDEROW, M_HIDECOL, M_UNHIDEROW, M_UNHIDECOL,
    M_AUTOSUM, M_SUMMENU, M_FILLMENU, M_CLEARMENU, M_CLEARFMT, M_CLEARALL, M_SORTASC, M_SORTDESC, M_DEDUP, M_FIND, M_REPLACE, M_EDITMENU,
    M_INSSHEET, M_INSFUNC, M_INSDATE, M_INSTIME, M_SHOWFORM, M_CALC,
    M_GRID, M_HEADINGS, M_FBAR, M_FREEZEMENU, M_FREEZE, M_FREEZEROW, M_FREEZECOL, M_UNFREEZE,
    M_ZOOMIN, M_ZOOMOUT, M_ZOOM100, M_ZOOMSEL, M_ZOOMMENU, M_RIBBON, M_FBAREXP,
    M_SH_RENAME, M_SH_DELETE, M_SH_LEFT, M_SH_RIGHT, M_SH_COLOR, M_SH_NEXT, M_SH_PREV, M_SH_MENU, M_FILEMENU, M_NAMEMENU,
    M_UNHIDEALL, M_SERIESMENU,
    M_BD_BASE = 300,                      /* + BM_* */
    M_NF_BASE = 320,                      /* + NF_* */
    M_ST_BASE = 340,                      /* cell styles */
    M_TBL_BASE = 360,                     /* table styles */
    M_AS_BASE = 380,                      /* AutoSum functions */
    M_FONT_BASE = 390,                    /* + font face */
    M_SIZE_BASE = 400,                    /* + index in font_sizes */
    M_ZOOM_BASE = 430,                    /* + index in zoom_steps */
    M_CAT_BASE = 440,                     /* function categories */
    M_SHEETSEL = 500,                     /* + sheet index */
    M_FN_BASE = 600                       /* + index in fdefs */
};

static const struct ui_menuitem file_items[] = {
    { "New", "Ctrl+N", M_NEW }, { "Open...", "Ctrl+O", M_OPEN }, { "Save", "Ctrl+S", M_SAVE },
    { "Save as...", "F12", M_SAVEAS }, { "Export as CSV...", NULL, M_EXPORT }, { "-", NULL, 0 },
    { "Quit", "Ctrl+Q", M_QUIT },
};
static const struct ui_menuitem edit_items[] = {
    { "Undo", "Ctrl+Z", M_UNDO }, { "Redo", "Ctrl+Y", M_REDO }, { "-", NULL, 0 },
    { "Cut", "Ctrl+X", M_CUT }, { "Copy", "Ctrl+C", M_COPY }, { "Paste", "Ctrl+V", M_PASTE },
    { "Clear contents", NULL, M_CLEAR }, { "-", NULL, 0 },
    { "Fill down", "Ctrl+D", M_FILLD }, { "Fill right", "Ctrl+R", M_FILLR }, { "-", NULL, 0 },
    { "Select all", "Ctrl+A", M_ALL }, { "Go to...", "Ctrl+G", M_GOTO }, { "Edit cell", "F2", M_EDIT },
};
static const struct ui_menuitem sheet_items[] = {
    { "Insert row above", NULL, M_INSROW }, { "Insert column left", NULL, M_INSCOL }, { "-", NULL, 0 },
    { "Delete row(s)", NULL, M_DELROW }, { "Delete column(s)", NULL, M_DELCOL }, { "-", NULL, 0 },
    { "Column width...", NULL, M_COLW }, { "Row height...", NULL, M_ROWH }, { "Autofit column width", NULL, M_AUTOFIT },
};
static const struct ui_menuitem help_items[] = {
    { "Keys", "F1", M_KEYS }, { "About rozsheets", NULL, M_ABOUT },
};
/* the phase 1 menu bar menus: their items now live on the File tab, the ribbon and the
 * right-click menus; the table also gives every shortcut its action */
static const struct ui_menu menus[] = {
    { "File", file_items, (int)(sizeof(file_items) / sizeof(file_items[0])) },
    { "Edit", edit_items, (int)(sizeof(edit_items) / sizeof(edit_items[0])) },
    { "Sheet", sheet_items, (int)(sizeof(sheet_items) / sizeof(sheet_items[0])) },
    { "Help", help_items, (int)(sizeof(help_items) / sizeof(help_items[0])) },
};
#define NMENUS ((int)(sizeof(menus) / sizeof(menus[0])))
#define NITEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* phase 2 shortcuts (no menu bar shows them; they work everywhere) */
static const struct ui_menuitem extra_keys[] = {
    { "Bold", "Ctrl+B", M_BOLD }, { "Underline", "Ctrl+U", M_UND }, { "Find", "Ctrl+F", M_FIND },
    { "Calculate now", "F9", M_CALC }, { "File menu", "F10", M_FILEMENU }, { "Insert sheet", "F11", M_INSSHEET },
};

static const struct ui_menuitem file_tab_items[] = {
    { "New", "Ctrl+N", M_NEW }, { "Open...", "Ctrl+O", M_OPEN }, { "Save", "Ctrl+S", M_SAVE },
    { "Save as...", "F12", M_SAVEAS }, { "-", NULL, 0 }, { "Import CSV at the cursor...", NULL, M_IMPORTCSV },
    { "Export as CSV...", NULL, M_EXPORT }, { "-", NULL, 0 }, { "AutoSave on / off", NULL, M_AUTOSAVE }, { "-", NULL, 0 },
    { "Quit", "Ctrl+Q", M_QUIT },
};
static const struct ui_menuitem cell_menu[] = {
    { "Cut", "Ctrl+X", M_CUT }, { "Copy", "Ctrl+C", M_COPY }, { "Paste", "Ctrl+V", M_PASTE },
    { "Paste values", NULL, M_PASTEVAL }, { "Paste formatting", NULL, M_PASTEFMT }, { "-", NULL, 0 },
    { "Insert row above", NULL, M_INSROW }, { "Insert column left", NULL, M_INSCOL },
    { "Delete row(s)", NULL, M_DELROW }, { "Delete column(s)", NULL, M_DELCOL }, { "-", NULL, 0 },
    { "Clear contents", "Delete", M_CLEAR }, { "Clear formats", NULL, M_CLEARFMT }, { "-", NULL, 0 },
    { "Sort A to Z", NULL, M_SORTASC }, { "Sort Z to A", NULL, M_SORTDESC }, { "-", NULL, 0 },
    { "Format cells: number...", NULL, M_NUMMENU }, { "Format cells: alignment...", NULL, M_ALIGNMENU },
    { "Fill down", "Ctrl+D", M_FILLD }, { "Fill right", "Ctrl+R", M_FILLR }, { "-", NULL, 0 },
    { "Edit cell", "F2", M_EDIT },
};
static const struct ui_menuitem col_menu[] = {
    { "Cut", "Ctrl+X", M_CUT }, { "Copy", "Ctrl+C", M_COPY }, { "Paste", "Ctrl+V", M_PASTE }, { "-", NULL, 0 },
    { "Insert column left", NULL, M_INSCOL }, { "Delete column(s)", NULL, M_DELCOL }, { "Clear contents", NULL, M_CLEAR }, { "-", NULL, 0 },
    { "Column width...", NULL, M_COLW }, { "Autofit column width", NULL, M_AUTOFIT }, { "-", NULL, 0 },
    { "Hide", NULL, M_HIDECOL }, { "Unhide", NULL, M_UNHIDECOL },
};
static const struct ui_menuitem row_menu[] = {
    { "Cut", "Ctrl+X", M_CUT }, { "Copy", "Ctrl+C", M_COPY }, { "Paste", "Ctrl+V", M_PASTE }, { "-", NULL, 0 },
    { "Insert row above", NULL, M_INSROW }, { "Delete row(s)", NULL, M_DELROW }, { "Clear contents", NULL, M_CLEAR }, { "-", NULL, 0 },
    { "Row height...", NULL, M_ROWH }, { "-", NULL, 0 }, { "Hide", NULL, M_HIDEROW }, { "Unhide", NULL, M_UNHIDEROW },
};
static const struct ui_menuitem tab_menu[] = {
    { "Insert sheet", "F11", M_INSSHEET }, { "Delete sheet", NULL, M_SH_DELETE }, { "Rename...", NULL, M_SH_RENAME }, { "-", NULL, 0 },
    { "Move left", NULL, M_SH_LEFT }, { "Move right", NULL, M_SH_RIGHT }, { "-", NULL, 0 }, { "Tab colour", NULL, M_SH_COLOR },
};
static const struct ui_menuitem align_menu[] = {
    { "Align left", NULL, M_AL_LEFT }, { "Center", NULL, M_AL_CENTER }, { "Align right", NULL, M_AL_RIGHT },
    { "General (numbers right, text left)", NULL, M_AL_GENERAL }, { "-", NULL, 0 },
    { "Top", NULL, M_VA_TOP }, { "Middle", NULL, M_VA_MID }, { "Bottom", NULL, M_VA_BOT }, { "-", NULL, 0 },
    { "Wrap text on / off", NULL, M_WRAP },
};
static const char *const nf_names[NF_COUNT] = { "General", "Number", "Comma (1,234.00)", "Currency ($)", "Percent (%)", "Scientific", "Date", "Time", "Date and time", "Text" };
static const struct ui_menuitem num_menu[] = {
    { "General", NULL, M_NF_BASE + NF_GENERAL }, { "Number", NULL, M_NF_BASE + NF_NUMBER }, { "Comma style", NULL, M_NF_BASE + NF_COMMA },
    { "Currency", NULL, M_NF_BASE + NF_CURRENCY }, { "Percent", NULL, M_NF_BASE + NF_PERCENT }, { "Scientific", NULL, M_NF_BASE + NF_SCI },
    { "Date", NULL, M_NF_BASE + NF_DATE }, { "Time", NULL, M_NF_BASE + NF_TIME }, { "Date and time", NULL, M_NF_BASE + NF_DATETIME },
    { "Text", NULL, M_NF_BASE + NF_TEXT }, { "-", NULL, 0 }, { "More decimals", NULL, M_DECINC }, { "Fewer decimals", NULL, M_DECDEC },
};
static const struct ui_menuitem border_menu[] = {
    { "Bottom border", NULL, M_BD_BASE + BM_BOTTOM }, { "Top border", NULL, M_BD_BASE + BM_TOP },
    { "Left border", NULL, M_BD_BASE + BM_LEFT }, { "Right border", NULL, M_BD_BASE + BM_RIGHT }, { "-", NULL, 0 },
    { "No border", NULL, M_BD_BASE + BM_NONE }, { "All borders", NULL, M_BD_BASE + BM_ALL },
    { "Outside borders", NULL, M_BD_BASE + BM_OUTSIDE }, { "Thick outside borders", NULL, M_BD_BASE + BM_THICKBOX },
};
static const struct ui_menuitem cond_menu[] = {
    { "Highlight cells greater than...", NULL, M_CF_GT }, { "Highlight cells less than...", NULL, M_CF_LT },
    { "Highlight cells between...", NULL, M_CF_BETWEEN }, { "Highlight cells equal to...", NULL, M_CF_EQ },
    { "Highlight text that contains...", NULL, M_CF_TEXT }, { "-", NULL, 0 },
    { "Clear rules from selected cells", NULL, M_CF_CLEARSEL }, { "Clear rules from entire sheet", NULL, M_CF_CLEARALL },
};
static const struct ui_menuitem cf_colour_menu[] = {
    { "Light red fill with dark red text", NULL, 1 }, { "Yellow fill with dark yellow text", NULL, 2 },
    { "Green fill with dark green text", NULL, 3 }, { "Light red fill", NULL, 4 }, { "Red text", NULL, 5 }, { "Bold text", NULL, 6 },
};
enum { CS_NORMAL, CS_GOOD, CS_BAD, CS_NEUTRAL, CS_TITLE, CS_H1, CS_H2, CS_TOTAL, CS_NOTE, CS_INPUT, CS_ACCENT, CS_COUNT };
static const struct ui_menuitem style_menu[] = {
    { "Normal", NULL, M_ST_BASE + CS_NORMAL }, { "Good", NULL, M_ST_BASE + CS_GOOD }, { "Bad", NULL, M_ST_BASE + CS_BAD },
    { "Neutral", NULL, M_ST_BASE + CS_NEUTRAL }, { "-", NULL, 0 }, { "Title", NULL, M_ST_BASE + CS_TITLE },
    { "Heading 1", NULL, M_ST_BASE + CS_H1 }, { "Heading 2", NULL, M_ST_BASE + CS_H2 }, { "Total", NULL, M_ST_BASE + CS_TOTAL }, { "-", NULL, 0 },
    { "Note", NULL, M_ST_BASE + CS_NOTE }, { "Input", NULL, M_ST_BASE + CS_INPUT }, { "Accent", NULL, M_ST_BASE + CS_ACCENT },
};
static const struct ui_menuitem table_menu[] = {
    { "Blue table", NULL, M_TBL_BASE + 0 }, { "Green table", NULL, M_TBL_BASE + 1 }, { "Orange table", NULL, M_TBL_BASE + 2 },
    { "Gray table", NULL, M_TBL_BASE + 3 }, { "-", NULL, 0 }, { "Remove table formatting (clear formats)", NULL, M_CLEARFMT },
};
static const struct ui_menuitem ins_menu[] = {
    { "Insert row above", NULL, M_INSROW }, { "Insert column left", NULL, M_INSCOL }, { "Insert sheet", "F11", M_INSSHEET },
};
static const struct ui_menuitem del_menu[] = {
    { "Delete row(s)", NULL, M_DELROW }, { "Delete column(s)", NULL, M_DELCOL }, { "Delete sheet", NULL, M_SH_DELETE },
};
static const struct ui_menuitem fmt_menu[] = {
    { "Row height...", NULL, M_ROWH }, { "Column width...", NULL, M_COLW }, { "Autofit column width", NULL, M_AUTOFIT }, { "-", NULL, 0 },
    { "Hide rows", NULL, M_HIDEROW }, { "Hide columns", NULL, M_HIDECOL }, { "Unhide rows", NULL, M_UNHIDEROW },
    { "Unhide columns", NULL, M_UNHIDECOL }, { "Unhide all", NULL, M_UNHIDEALL }, { "-", NULL, 0 },
    { "Rename sheet...", NULL, M_SH_RENAME }, { "Tab colour", NULL, M_SH_COLOR },
};
static const struct ui_menuitem cells_menu[] = {
    { "Insert row above", NULL, M_INSROW }, { "Insert column left", NULL, M_INSCOL }, { "Insert sheet", "F11", M_INSSHEET }, { "-", NULL, 0 },
    { "Delete row(s)", NULL, M_DELROW }, { "Delete column(s)", NULL, M_DELCOL }, { "Delete sheet", NULL, M_SH_DELETE }, { "-", NULL, 0 },
    { "Row height...", NULL, M_ROWH }, { "Column width...", NULL, M_COLW }, { "Autofit column width", NULL, M_AUTOFIT },
    { "Hide / unhide...", NULL, M_FMTMENU },
};
static const struct ui_menuitem sum_menu[] = {
    { "Sum", NULL, M_AS_BASE + 0 }, { "Average", NULL, M_AS_BASE + 1 }, { "Count numbers", NULL, M_AS_BASE + 2 },
    { "Max", NULL, M_AS_BASE + 3 }, { "Min", NULL, M_AS_BASE + 4 },
};
static const struct ui_menuitem fillm_menu[] = {
    { "Down", "Ctrl+D", M_FILLD }, { "Right", "Ctrl+R", M_FILLR }, { "Series (continue numbers down)", NULL, M_SERIESMENU },
};
static const struct ui_menuitem clear_menu[] = {
    { "Clear all", NULL, M_CLEARALL }, { "Clear formats", NULL, M_CLEARFMT }, { "Clear contents", "Delete", M_CLEAR },
    { "Clear conditional formatting", NULL, M_CF_CLEARSEL },
};
static const struct ui_menuitem editing_menu[] = {
    { "AutoSum", NULL, M_AUTOSUM }, { "Average", NULL, M_AS_BASE + 1 }, { "Count numbers", NULL, M_AS_BASE + 2 }, { "-", NULL, 0 },
    { "Fill down", "Ctrl+D", M_FILLD }, { "Fill right", "Ctrl+R", M_FILLR }, { "-", NULL, 0 },
    { "Clear all", NULL, M_CLEARALL }, { "Clear formats", NULL, M_CLEARFMT }, { "Clear contents", "Delete", M_CLEAR }, { "-", NULL, 0 },
    { "Sort A to Z", NULL, M_SORTASC }, { "Sort Z to A", NULL, M_SORTDESC }, { "-", NULL, 0 },
    { "Find...", "Ctrl+F", M_FIND }, { "Replace...", NULL, M_REPLACE }, { "Go to...", "Ctrl+G", M_GOTO }, { "Select all", "Ctrl+A", M_ALL },
};
static const struct ui_menuitem freeze_menu[] = {
    { "Freeze panes (above and left of the cursor)", NULL, M_FREEZE }, { "Freeze top row", NULL, M_FREEZEROW },
    { "Freeze first column", NULL, M_FREEZECOL }, { "Unfreeze panes", NULL, M_UNFREEZE },
};
static const int zoom_steps[] = { 50, 75, 100, 125, 150, 200 };
static const struct ui_menuitem zoom_menu[] = {
    { "50%", NULL, M_ZOOM_BASE + 0 }, { "75%", NULL, M_ZOOM_BASE + 1 }, { "100%", NULL, M_ZOOM_BASE + 2 },
    { "125%", NULL, M_ZOOM_BASE + 3 }, { "150%", NULL, M_ZOOM_BASE + 4 }, { "200%", NULL, M_ZOOM_BASE + 5 }, { "-", NULL, 0 },
    { "Zoom to selection", NULL, M_ZOOMSEL },
};
static const char *const font_names[4] = { "System UI", "System Mono", "DejaVu Sans", "DejaVu Sans Mono" };
static const int font_sizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72 };
#define NSIZES NITEMS(font_sizes)
static const char *const fn_cats[] = { "Math", "Statistical", "Logical", "Text", "Date and time", "Lookup" };
/* category of each function in fdefs (by id) */
static int fn_category(int id)
{
    switch (id) {
    case F_SUM: case F_ROUND: case F_ABS: case F_SQRT: case F_POWER: case F_MOD: case F_INT: case F_PI: case F_SUMIF: case F_SUMIFS: return 0;
    case F_AVERAGE: case F_MIN: case F_MAX: case F_COUNT: case F_COUNTA: case F_COUNTIF: case F_COUNTIFS: case F_AVERAGEIFS: return 1;
    case F_IF: case F_AND: case F_OR: case F_NOT: case F_IFERROR: return 2;
    case F_LEN: case F_UPPER: case F_LOWER: case F_TRIM: case F_CONCAT: case F_LEFT: case F_RIGHT: case F_MID: return 3;
    case F_TODAY: case F_NOW: return 4;
    default: return 5;
    }
}

/* phase 3: the arguments of a function, shown in the status bar when it is inserted */
static const char *fn_syntax(int id)
{
    switch (id) {
    case F_IF: return "IF(test, value_if_true, [value_if_false])";
    case F_AND: return "AND(test1, [test2], ...)";
    case F_OR: return "OR(test1, [test2], ...)";
    case F_SUMIF: return "SUMIF(range, criteria, [sum_range])";
    case F_COUNTIF: return "COUNTIF(range, criteria)";
    case F_VLOOKUP: return "VLOOKUP(key, table, column, [approximate TRUE/FALSE])";
    case F_HLOOKUP: return "HLOOKUP(key, table, row, [approximate TRUE/FALSE])";
    case F_INDEX: return "INDEX(range, row, [column])  - 0 gives the whole row / column";
    case F_MATCH: return "MATCH(key, range, [type 1 / 0 / -1])";
    case F_XLOOKUP: return "XLOOKUP(key, lookup_range, return_range, [if_not_found], [match 0/-1/1/2], [search 1/-1])";
    case F_COUNTIFS: return "COUNTIFS(range1, criteria1, [range2, criteria2], ...)";
    case F_SUMIFS: return "SUMIFS(sum_range, range1, criteria1, [range2, criteria2], ...)";
    case F_AVERAGEIFS: return "AVERAGEIFS(average_range, range1, criteria1, [range2, criteria2], ...)";
    case F_FILTER: return "FILTER(range, condition, [if_empty])  e.g. FILTER(A2:C9, B2:B9>10)";
    default: return NULL;
    }
}

static void show_keys(void)
{
    ui_msgbox("rozsheets - keys",
              "Type to enter a value; Enter = down, Tab = right (Shift reverses)\n"
              "F2 edit the cell, Esc cancels, Delete clears the selection\n"
              "Formulas start with =   for example =SUM(A1:A9)*2   or =Sheet2!A1\n"
              "Alt+Enter starts a new line inside a cell (the cell gets Wrap text)\n"
              "Arrows move; Shift+arrows select; Ctrl+arrows jump to the edge of data\n"
              "Ctrl+Home A1, Ctrl+End last used cell, PgUp / PgDn\n"
              "Ctrl+PgUp / Ctrl+PgDn previous / next sheet, F11 new sheet\n"
              "Click a column letter or row number to select it\n"
              "Ctrl+C / X / V copy, cut, paste   Ctrl+D / R fill down / right\n"
              "Ctrl+Z / Y undo, redo   Ctrl+G go to a cell   Ctrl+A select all\n"
              "Ctrl+B bold, Ctrl+U underline, Ctrl+F find, F9 calculate, F10 File menu\n"
              "Drag a header border to resize; double-click it to autofit\n"
              "Drag the small square at the corner of the selection to fill\n"
              "Right-click cells, headers or sheet tabs for more; Ctrl+wheel zooms",
              UI_MB_OK | UI_MB_INFO);
}

static void goto_dialog(void)
{
    char buf[64] = "";
    Ref a, b;
    int l;
    if (!ui_inputbox("Go to", "Cell or range (for example B7 or A1:C5):", buf, sizeof(buf))) return;
    if (parse_ref_at(buf, &a, &l) != 1) { snprintf(status_msg, sizeof(status_msg), "\"%s\" is not a cell", buf); return; }
    set_active(a.r, a.c);
    if (buf[l] == ':' && parse_ref_at(buf + l + 1, &b, &l) == 1) { er = b.r; ec = b.c; }
    follow_cursor = 1;
}

static int autofit_width(int c)
{
    int r, w = 30;
    char buf[64];
    for (r = 0; r < MAXR; r++)
        if (G[r][c]) {
            int t = txt_w(cell_text(r, c, buf, sizeof buf)) + 14;
            if (t > w) w = t;
        }
    return w > 600 ? 600 : w;
}

static void size_dialog(int cols)
{
    char buf[16];
    int r1, c1, r2, c2, v, i;
    sel_range(&r1, &c1, &r2, &c2);
    snprintf(buf, sizeof(buf), "%d", cols ? colw[c1] : rowh[r1]);
    if (!ui_inputbox(cols ? "Column width" : "Row height", cols ? "Width in pixels (20 to 600):" : "Height in pixels (12 to 300):",
                     buf, sizeof(buf))) return;
    v = atoi(buf);
    if (cols) { if (v < 20) v = 20; if (v > 600) v = 600; }
    else { if (v < 12) v = 12; if (v > 300) v = 300; }
    undo_point();
    if (cols) for (i = c1; i <= c2; i++) colw[i] = v;
    else for (i = r1; i <= r2; i++) { rowh[i] = v; ES->rowman[i] = 1; }
}

/* ---------- phase 2 commands ---------- */

static int pal_kind, pal_x, pal_y;          /* colour palette open: 1 font colour, 2 fill, 3 tab colour */
static unsigned last_fg = COLSET | 0xC00000, last_bg = COLSET | 0xFFFF00;
static int painter_on;
static Fmt painter_fmt;
static char find_text[128], repl_text[128];

/* switch sheet (commits a running edit first) */
static void sheet_go(int i)
{
    if (i < 0 || i >= nsheets || i == cur_sh) return;
    edit_commit();
    sheet_activate(i);
    follow_cursor = 1;
}

static void apply_format(int field, int val)
{
    int r1, c1, r2, c2;
    edit_commit();
    sel_range(&r1, &c1, &r2, &c2);
    undo_point();
    format_range(r1, c1, r2, c2, field, val, cr, cc);
    recalc_all();
    if (field == FA_WRAP || field == FA_SIZE || field == FA_SIZEDELTA || field == FA_FONT || field == FA_BOLD) {    /* phase 3 */
        int r;
        for (r = r1; r <= r2; r++) autofit_row(r, 0);
    }
}

/* the selection, or the block of data around the cursor when only one cell is selected */
static void data_range(int *r1, int *c1, int *r2, int *c2, int *guessed)
{
    sel_range(r1, c1, r2, c2);
    *guessed = 0;
    if (*r1 == *r2 && *c1 == *c2) { current_region(r1, c1, r2, c2); *guessed = 1; }
}

static void do_sort(int desc)
{
    int r1, c1, r2, c2, g, key, hdr = 0;
    edit_commit();
    data_range(&r1, &c1, &r2, &c2, &g);
    if (g) hdr = looks_like_header(r1, c1, r2, c2);
    key = cc >= c1 && cc <= c2 ? cc : c1;
    if (r2 - r1 - hdr < 1) { snprintf(status_msg, sizeof(status_msg), "Select the rows to sort (or a cell inside a table of data)"); return; }
    undo_point();
    sort_range(r1 + hdr, c1, r2, c2, key, desc);
    ar = r1; ac = c1; er = r2; ec = c2;
    { char nm[8]; col_name(key, nm); snprintf(status_msg, sizeof(status_msg), "Sorted %d rows by column %s %s%s", r2 - r1 + 1 - hdr, nm, desc ? "(Z to A)" : "(A to Z)", hdr ? ", first row kept as the header" : ""); }
}

static void do_dedup(void)
{
    int r1, c1, r2, c2, g, hdr = 0, n;
    edit_commit();
    data_range(&r1, &c1, &r2, &c2, &g);
    if (g) hdr = looks_like_header(r1, c1, r2, c2);
    undo_point();
    n = remove_duplicates(r1 + hdr, c1, r2, c2);
    snprintf(status_msg, sizeof(status_msg), n ? "Removed %d duplicate row%s" : "No duplicate rows found", n, n == 1 ? "" : "s");
}

static void do_find(void)
{
    int r = cr, c = cc;
    edit_commit();
    if (!ui_inputbox("Find", "Find what (in values and formulas):", find_text, sizeof find_text) || !find_text[0]) return;
    if (find_next(find_text, &r, &c)) { set_active(r, c); follow_cursor = 1; { char nm[16]; cell_name(r, c, nm); snprintf(status_msg, sizeof(status_msg), "Found \"%s\" in %s - Ctrl+F finds the next one", find_text, nm); } }
    else snprintf(status_msg, sizeof(status_msg), "\"%s\" was not found on this sheet", find_text);
}

static void do_replace(void)
{
    int r1, c1, r2, c2, n;
    edit_commit();
    if (!ui_inputbox("Replace", "Find what:", find_text, sizeof find_text) || !find_text[0]) return;
    if (!ui_inputbox("Replace", "Replace with:", repl_text, sizeof repl_text)) return;
    sel_range(&r1, &c1, &r2, &c2);
    if (r1 == r2 && c1 == c2) { r1 = 0; c1 = 0; r2 = MAXR - 1; c2 = MAXC - 1; }
    undo_point();
    n = replace_all(find_text, repl_text, r1, c1, r2, c2);
    snprintf(status_msg, sizeof(status_msg), "Replaced \"%s\" in %d cell%s", find_text, n, n == 1 ? "" : "s");
}

static const char *const as_fn[] = { "SUM", "AVERAGE", "COUNT", "MAX", "MIN" };

/* AutoSum: one cell -> formula over the numbers above (or left), left open for checking;
 * a selection -> a formula under each column */
static void do_autosum(int k)
{
    int r1, c1, r2, c2, r, c;
    char a[16], b[16], f[64];
    if (editing) return;
    sel_range(&r1, &c1, &r2, &c2);
    if (r1 == r2 && c1 == c2) {
        int top = cr - 1, left = cc - 1;
        while (top >= 0 && G[top][cc] && (G[top][cc]->v.t == V_NUM)) top--;
        if (top < cr - 1) {
            cell_name(top + 1, cc, a); cell_name(cr - 1, cc, b);
        } else {
            while (left >= 0 && G[cr][left] && (G[cr][left]->v.t == V_NUM)) left--;
            if (left < cc - 1) { cell_name(cr, left + 1, a); cell_name(cr, cc - 1, b); }
            else { snprintf(f, sizeof f, "=%s()", as_fn[k]); edit_begin(f, 1); ecur = (int)strlen(ebuf) - 1; return; }
        }
        snprintf(f, sizeof f, "=%s(%s:%s)", as_fn[k], a, b);
        edit_begin(f, 1);
        return;
    }
    if (r2 + 1 >= MAXR) return;
    undo_point();
    for (c = c1; c <= c2; c++) {
        cell_name(r1, c, a);
        cell_name(r2, c, b);
        snprintf(f, sizeof f, "=%s(%s:%s)", as_fn[k], a, b);
        r = r2 + 1;
        set_text(r, c, f);
    }
    recalc_all();
}

static void cell_style(int k)
{
    int r1, c1, r2, c2, r, c;
    edit_commit();
    sel_range(&r1, &c1, &r2, &c2);
    undo_point();
    for (r = r1; r <= r2; r++)
        for (c = c1; c <= c2; c++) {
            Fmt f;
            Cell *x = G[r][c];
            memset(&f, 0, sizeof f);
            if (x) { f.nfmt = x->f.nfmt; f.dec = x->f.dec; f.halign = x->f.halign; f.valign = x->f.valign; f.wrap = x->f.wrap; }
            switch (k) {
            case CS_GOOD: f.bg = COLSET | 0xC6EFCE; f.fg = COLSET | 0x006100; break;
            case CS_BAD: f.bg = COLSET | 0xFFC7CE; f.fg = COLSET | 0x9C0006; break;
            case CS_NEUTRAL: f.bg = COLSET | 0xFFEB9C; f.fg = COLSET | 0x9C5700; break;
            case CS_TITLE: f.size = 18; f.fg = COLSET | 0x44546A; break;
            case CS_H1: f.size = 15; f.bold = 1; f.fg = COLSET | 0x44546A; f.border = BD_BOTTOM | BD_THICK; break;
            case CS_H2: f.size = 13; f.bold = 1; f.fg = COLSET | 0x44546A; f.border = BD_BOTTOM; break;
            case CS_TOTAL: f.bold = 1; f.border = BD_TOP | BD_BOTTOM | BD_THICK; break;
            case CS_NOTE: f.bg = COLSET | 0xFFFFCC; f.border = BD_LEFT | BD_TOP | BD_RIGHT | BD_BOTTOM; break;
            case CS_INPUT: f.bg = COLSET | 0xFFCC99; f.fg = COLSET | 0x3F3F76; f.border = BD_LEFT | BD_TOP | BD_RIGHT | BD_BOTTOM; break;
            case CS_ACCENT: f.bg = COLSET | 0x4472C4; f.fg = COLSET | 0xFFFFFF; break;
            default: break;
            }
            if (f.size) { int need = f.size * 4 / 3 + 8; if (rowh[r] < need) rowh[r] = need; }
            set_fmt(r, c, &f);
        }
    recalc_all();
}

/* Format as table: header row dark with white bold text, banded rows below */
static void table_style(int k)
{
    static const unsigned head[4] = { 0x4472C4, 0x70AD47, 0xED7D31, 0x7F7F7F };
    static const unsigned band[4] = { 0xD9E1F2, 0xE2EFDA, 0xFCE4D6, 0xEDEDED };
    int r1, c1, r2, c2, g, r, c;
    edit_commit();
    data_range(&r1, &c1, &r2, &c2, &g);
    undo_point();
    for (r = r1; r <= r2; r++)
        for (c = c1; c <= c2; c++) {
            Cell *x = cell_get(r, c);
            if (r == r1) { x->f.bg = COLSET | head[k & 3]; x->f.fg = COLSET | 0xFFFFFF; x->f.bold = 1; }
            else { x->f.bg = (r - r1) % 2 ? (COLSET | band[k & 3]) : (COLSET | 0xFFFFFF); x->f.fg = 0; }
            x->f.border = (unsigned char)(r == r2 ? BD_BOTTOM : 0);
        }
    ar = r1; ac = c1; er = r2; ec = c2;
    recalc_all();
}

static void cond_rule(int op)
{
    char a[64] = "", b[64] = "";
    int r1, c1, r2, c2, col;
    double x = 0, y = 0;
    unsigned fg = 0, bg = 0;
    const char *prompt = op == CF_GT ? "Format cells that are GREATER THAN:" : op == CF_LT ? "Format cells that are LESS THAN:" :
                         op == CF_BETWEEN ? "Format cells that are BETWEEN (first value):" : op == CF_EQ ? "Format cells that are EQUAL TO (number or text):" :
                         "Format cells that contain the text:";
    edit_commit();
    sel_range(&r1, &c1, &r2, &c2);
    if (!ui_inputbox("Conditional formatting", prompt, a, sizeof a)) return;
    if (op == CF_BETWEEN && !ui_inputbox("Conditional formatting", "... and:", b, sizeof b)) return;
    if ((op == CF_GT || op == CF_LT || op == CF_BETWEEN) && (!parse_number(a, &x) || (op == CF_BETWEEN && !parse_number(b, &y)))) {
        ui_msgbox("Conditional formatting", "Please type a number.", UI_MB_OK | UI_MB_ERROR);
        return;
    }
    if (op == CF_EQ && parse_number(a, &x)) a[0] = 0;          /* a number: compare values */
    col = ui_popup_menu(cf_colour_menu, NITEMS(cf_colour_menu), U.mx, U.my);
    switch (col) {
    case 1: fg = COLSET | 0x9C0006; bg = COLSET | 0xFFC7CE; break;
    case 2: fg = COLSET | 0x9C5700; bg = COLSET | 0xFFEB9C; break;
    case 3: fg = COLSET | 0x006100; bg = COLSET | 0xC6EFCE; break;
    case 4: bg = COLSET | 0xFFC7CE; break;
    case 5: fg = COLSET | 0xC00000; break;
    case 6: break;
    default: return;
    }
    undo_point();
    if (!add_rule(r1, c1, r2, c2, op, x, y, (op == CF_CONTAINS || op == CF_EQ) ? a : "", fg, bg)) {
        snprintf(status_msg, sizeof(status_msg), "This sheet already has %d rules - clear some first", MAXRULES);
        return;
    }
    if (col == 6) ES->rules[ES->nrules - 1].bold = 1;
    snprintf(status_msg, sizeof(status_msg), "Conditional formatting rule added (%d on this sheet)", ES->nrules);
}

static void hide_rows_cols(int cols, int hide)
{
    int r1, c1, r2, c2, i, any = 0;
    edit_commit();
    sel_range(&r1, &c1, &r2, &c2);
    undo_point();
    if (cols) {
        if (!hide && c1 == c2) { if (c1 > 0) c1--; if (c2 < MAXC - 1) c2++; }      /* one column: unhide its neighbours */
        for (i = c1; i <= c2; i++) ES->hidc[i] = (unsigned char)hide;
        for (i = 0; i < MAXC; i++) if (!ES->hidc[i]) any = 1;
        if (!any) ES->hidc[0] = 0;
        if (hide) set_active(cr, skip_hidden_c(c2 + 1 < MAXC ? c2 + 1 : c2, 1));
    } else {
        if (!hide && r1 == r2) { if (r1 > 0) r1--; if (r2 < MAXR - 1) r2++; }
        for (i = r1; i <= r2; i++) ES->hidr[i] = (unsigned char)hide;
        for (i = 0; i < MAXR; i++) if (!ES->hidr[i]) any = 1;
        if (!any) ES->hidr[0] = 0;
        if (hide) set_active(skip_hidden_r(r2 + 1 < MAXR ? r2 + 1 : r2, 1), cc);
    }
}

static void freeze(int how)
{
    int fr = 0, fc = 0;
    edit_commit();
    if (how == M_FREEZE) {
        fr = cr; fc = cc;
        if (row_top(cr) - gy0 > gh * 3 / 4 || col_left(cc) - gx0 > gw * 3 / 4) {
            snprintf(status_msg, sizeof(status_msg), "Scroll so the cell is near the top left, then freeze");
            return;
        }
        if (cr < first_sr() || cc < first_sc()) { fr = cr; fc = cc; }
    } else if (how == M_FREEZEROW) fr = 1;
    else if (how == M_FREEZECOL) fc = 1;
    undo_point();
    ES->frz_r = fr;
    ES->frz_c = fc;
    if (fr) scroll_r = scroll_r < fr ? fr : scroll_r;
    if (fc) scroll_c = scroll_c < fc ? fc : scroll_c;
    if (how == M_FREEZE) { scroll_r = fr; scroll_c = fc; }
    snprintf(status_msg, sizeof(status_msg), fr || fc ? "Panes frozen: %d row%s, %d column%s" : "Panes unfrozen", fr, fr == 1 ? "" : "s", fc, fc == 1 ? "" : "s");
}

static void set_zoom(int z)
{
    if (z < 50) z = 50;
    if (z > 200) z = 200;
    ES->zoom = z;
    follow_cursor = 1;
}

static void zoom_to_selection(void)
{
    int r1, c1, r2, c2, i, w = 0, h = 0, z;
    sel_range(&r1, &c1, &r2, &c2);
    for (i = c1; i <= c2; i++) w += ES->hidc[i] ? 0 : colw[i];
    for (i = r1; i <= r2; i++) h += ES->hidr[i] ? 0 : rowh[i];
    if (w <= 0 || h <= 0) return;
    z = gw * 100 / w;
    if (gh * 100 / h < z) z = gh * 100 / h;
    set_zoom(z);
    scroll_r = r1;
    scroll_c = c1;
}

static void sheet_cmd(int a)
{
    char why[160], buf[SHNAME + 8];
    edit_commit();
    switch (a) {
    case M_INSSHEET: {
        int at;
        if (nsheets >= MAXSH) { snprintf(status_msg, sizeof(status_msg), "A workbook can have at most %d sheets", MAXSH); return; }
        undo_point();
        view_save();
        at = sheet_insert(cur_sh + 1, NULL);
        cur_sh = at;
        view_load();
        snprintf(status_msg, sizeof(status_msg), "Inserted %s - double-click its tab to rename it", SH[cur_sh]->name);
        break;
    }
    case M_SH_RENAME:
        snprintf(buf, sizeof buf, "%s", SH[cur_sh]->name);
        for (;;) {
            if (!ui_inputbox("Rename sheet", "New name for the sheet:", buf, sizeof buf)) return;
            if (!strcmp(buf, SH[cur_sh]->name)) return;
            if (sheet_name_ok(buf, cur_sh, why, sizeof why)) break;
            ui_msgbox("Rename sheet", why, UI_MB_OK | UI_MB_ERROR);
        }
        undo_point();
        sheet_rename(cur_sh, buf);
        break;
    case M_SH_DELETE: {
        char q[200];
        if (nsheets <= 1) { ui_msgbox("Delete sheet", "A workbook must keep at least one sheet.", UI_MB_OK | UI_MB_INFO); return; }
        snprintf(q, sizeof q, "Delete the sheet \"%s\"?\nFormulas on other sheets that use it will show #REF!.\n(Undo brings it back.)", SH[cur_sh]->name);
        if (ui_msgbox("Delete sheet", q, UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) return;
        undo_point();
        if (clip.sh == SH[cur_sh]) clip_free();
        sheet_delete(cur_sh);
        view_load();
        break;
    }
    case M_SH_LEFT: case M_SH_RIGHT: {
        int to = cur_sh + (a == M_SH_LEFT ? -1 : 1);
        if (to < 0 || to >= nsheets) return;
        undo_point();
        view_save();
        sheet_move(cur_sh, to);
        view_load();
        break;
    }
    case M_SH_NEXT: sheet_go(cur_sh + 1); break;
    case M_SH_PREV: sheet_go(cur_sh - 1); break;
    }
    follow_cursor = 1;
}

static void import_csv_here(void)
{
    char p[512];
    size_t len = 0;
    char *b;
    int cut = 0, n;
    snprintf(p, sizeof p, "%s", path);
    edit_commit();
    if (!ui_filedlg("Import CSV at the cursor", p, sizeof p, 0)) return;
    b = read_file(p, &len);
    if (!b) { report_error("Cannot read that file"); return; }
    undo_point();
    {
        const char *nl = strchr(b, '\n');
        size_t first = nl ? (size_t)(nl - b) : len, k;
        int commas = 0, tabs = 0;
        for (k = 0; k < first; k++) { if (b[k] == ',') commas++; if (b[k] == '\t') tabs++; }
        n = import_delimited(b, len, cr, cc, tabs > commas ? '\t' : ',', &cut);
    }
    free(b);
    recalc_all();
    snprintf(status_msg, sizeof(status_msg), "Imported %d cells from %s%s", n, base_name(p), cut ? " - some were outside the sheet" : "");
}

static void insert_now(int with_date)
{
    char b[64];
    Val v = today_now(!with_date);
    edit_commit();
    undo_point();
    if (with_date) snprintf(b, sizeof b, "%.0f", floor(v.n));
    else snprintf(b, sizeof b, "%.10f", v.n - floor(v.n));
    cell_get(cr, cc)->f.nfmt = (unsigned char)(with_date ? NF_DATE : NF_TIME);
    set_text(cr, cc, b);
    recalc_all();
}

/* the function picker: a category menu, then its functions; inserts NAME( into the editor */
static void insert_function(int cat)
{
    struct ui_menuitem items[NFDEFS + 8];
    int n = 0, i, id;
    if (cat < 0) {
        struct ui_menuitem cats[8];
        for (i = 0; i < NITEMS(fn_cats); i++) { cats[i].label = fn_cats[i]; cats[i].shortcut = NULL; cats[i].id = M_CAT_BASE + i; }
        id = ui_popup_menu(cats, NITEMS(fn_cats), U.mx, U.my);
        if (id < M_CAT_BASE) return;
        cat = id - M_CAT_BASE;
    }
    for (i = 0; i < NFDEFS; i++)
        if (fn_category(fdefs[i].id) == cat) { items[n].label = fdefs[i].name; items[n].shortcut = NULL; items[n].id = M_FN_BASE + i; n++; }
    id = ui_popup_menu(items, n, U.mx, U.my);
    if (id < M_FN_BASE) return;
    if (!editing) edit_begin(raw_of(cr, cc)[0] == '=' ? raw_of(cr, cc) : "=", 1);
    if (!ebuf[0]) edit_insert("=", 1);
    edit_insert(fdefs[id - M_FN_BASE].name, (int)strlen(fdefs[id - M_FN_BASE].name));
    edit_insert("(", 1);
    if (fn_syntax(fdefs[id - M_FN_BASE].id)) snprintf(status_msg, sizeof(status_msg), "%s", fn_syntax(fdefs[id - M_FN_BASE].id));
    else snprintf(status_msg, sizeof(status_msg), "%s: type the arguments, then Enter", fdefs[id - M_FN_BASE].name);

}

static void font_picker(void)
{
    struct ui_menuitem items[4];
    int i, id, cur = G[cr][cc] ? G[cr][cc]->f.font : 0;
    static char lab[4][48];
    for (i = 0; i < 4; i++) {
        snprintf(lab[i], sizeof lab[i], "%s%s", i == cur ? "* " : "  ", font_names[i]);
        items[i].label = lab[i]; items[i].shortcut = NULL; items[i].id = M_FONT_BASE + i;
    }
    id = ui_popup_menu(items, 4, U.mx, U.my);
    if (id >= M_FONT_BASE && id < M_FONT_BASE + 4) apply_format(FA_FONT, id - M_FONT_BASE);
}

static void size_picker(void)
{
    struct ui_menuitem items[NSIZES];
    static char lab[NSIZES][8];
    int i, id;
    for (i = 0; i < NSIZES; i++) {
        snprintf(lab[i], sizeof lab[i], "%d", font_sizes[i]);
        items[i].label = lab[i]; items[i].shortcut = NULL; items[i].id = M_SIZE_BASE + i;
    }
    id = ui_popup_menu(items, NSIZES, U.mx, U.my);
    if (id >= M_SIZE_BASE && id < M_SIZE_BASE + NSIZES) apply_format(FA_SIZE, font_sizes[id - M_SIZE_BASE]);
}

static void name_box_menu(void)
{
    struct ui_menuitem items[MAXSH + 2];
    static char lab[MAXSH][SHNAME + 4];
    int i, id;
    for (i = 0; i < nsheets; i++) {
        snprintf(lab[i], sizeof lab[i], "%s%s", i == cur_sh ? "* " : "  ", SH[i]->name);
        items[i].label = lab[i]; items[i].shortcut = NULL; items[i].id = M_SHEETSEL + i;
    }
    items[nsheets].label = "-"; items[nsheets].shortcut = NULL; items[nsheets].id = 0;
    items[nsheets + 1].label = "Go to..."; items[nsheets + 1].shortcut = "Ctrl+G"; items[nsheets + 1].id = M_GOTO;
    id = ui_popup_menu(items, nsheets + 2, name_x, bar_y + bar_h);
    if (id >= M_SHEETSEL && id < M_SHEETSEL + nsheets) sheet_go(id - M_SHEETSEL);
    else if (id == M_GOTO) { edit_commit(); goto_dialog(); }
}

static void toggle_autosave(void)
{
    if (!autosave && (untitled || !has_ext(path, ".rsh"))) {
        ui_msgbox("AutoSave", "AutoSave keeps an .rsh workbook saved every 2 minutes.\nSave the workbook as .rsh first.", UI_MB_OK | UI_MB_INFO);
        if (save_as(0) < 0 || !has_ext(path, ".rsh")) return;
    }
    autosave = !autosave;
    last_autosave = gfx_ticks_ms();
    snprintf(status_msg, sizeof(status_msg), autosave ? "AutoSave is on: %s is saved every 2 minutes" : "AutoSave is off", base_name(path));
}

static int popup(const struct ui_menuitem *items, int n, int x, int y) { return ui_popup_menu(items, n, x, y); }

static void do_action(int a);

/* a menu opened under a ribbon button */
static void menu_at(const struct ui_menuitem *items, int n, int x, int y)
{
    int id = popup(items, n, x, y);
    if (id > 0) do_action(id);
}

static void do_action(int a)
{
    int r1, c1, r2, c2;
    sel_range(&r1, &c1, &r2, &c2);
    switch (a) {
    case M_NEW: if (confirm_discard()) { editing = 0; new_doc(); autosave = 0; } break;
    case M_OPEN: {
        char p[512];
        if (!confirm_discard()) break;
        snprintf(p, sizeof(p), "%s", path);
        if (ui_filedlg("Open workbook (.rsh, .xlsx, .csv)", p, sizeof(p), 0)) {
            editing = 0;
            if (load_doc(p) < 0) {
                char msg[800];
                snprintf(msg, sizeof(msg), "Cannot open %s%s%s", p, status_msg[0] ? "\n" : "", status_msg);
                ui_msgbox("rozsheets", msg, UI_MB_OK | UI_MB_ERROR);
            } else {
                autosave = 0;
            }
        }
        break;
    }
    case M_SAVE: edit_commit(); do_save(); break;
    case M_SAVEAS: edit_commit(); save_as(0); break;
    case M_EXPORT: edit_commit(); save_as(1); break;
    case M_QUIT: edit_commit(); if (confirm_discard()) ui_quit(&U); break;
    case M_UNDO: edit_cancel(); do_undo(0); break;
    case M_REDO: edit_cancel(); do_undo(1); break;
    case M_CUT: if (!editing) { do_copy(1); } break;
    case M_COPY: if (!editing) do_copy(0); break;
    case M_PASTE:
        if (editing) {
            int len = 0;
            char *t = ui_clip_get(&len);
            if (t) {
                int i;
                for (i = 0; i < len; i++) if (t[i] == '\n' || t[i] == '\r' || t[i] == '\t') t[i] = ' ';
                edit_insert(t, len);
                free(t);
            }
        } else do_paste();
        break;
    case M_CLEAR: if (!editing) clear_selection(); break;
    case M_FILLD: if (!editing) fill(1); break;
    case M_FILLR: if (!editing) fill(0); break;
    case M_ALL: if (!editing) { ar = 0; ac = 0; er = MAXR - 1; ec = MAXC - 1; } break;
    case M_GOTO: edit_commit(); goto_dialog(); break;
    case M_EDIT: if (!editing) edit_begin(raw_of(cr, cc), 1); break;
    case M_INSROW: edit_commit(); insert_rows(r1, r2 - r1 + 1); break;
    case M_INSCOL: edit_commit(); insert_cols(c1, c2 - c1 + 1); break;
    case M_DELROW: edit_commit(); delete_rows(r1, r2 - r1 + 1); set_active(r1 < MAXR ? r1 : MAXR - 1, cc); break;
    case M_DELCOL: edit_commit(); delete_cols(c1, c2 - c1 + 1); set_active(cr, c1 < MAXC ? c1 : MAXC - 1); break;
    case M_COLW: edit_commit(); size_dialog(1); break;
    case M_ROWH: edit_commit(); size_dialog(0); break;
    case M_AUTOFIT: {
        int i;
        edit_commit();
        undo_point();
        for (i = c1; i <= c2; i++) colw[i] = autofit_width(i);
        break;
    }
    case M_KEYS: show_keys(); break;
    case M_ABOUT:
        ui_msgbox("About rozsheets", "rozsheets " RS_VERSION "\nA spreadsheet for rozOS.\nAuthor: " RS_AUTHOR "\n\n"
                  "Workbooks with up to 64 sheets, each 1000 rows x 52 columns (A to AZ).\n"
                  "Formulas (lookups, conditional sums, FILTER with spilled results),\n"
                  "formatting, wrapped text, copy / paste, undo, sort, find.\n"
                  "Files: .rsh (own format), .xlsx (open), CSV (import / export).",
                  UI_MB_OK | UI_MB_INFO);
        break;
    /* ----- phase 2 ----- */
    case M_AUTOSAVE: toggle_autosave(); break;
    case M_IMPORTCSV: import_csv_here(); break;
    case M_PASTEVAL: if (!editing) do_paste_mode(1); break;
    case M_PASTEFMT: if (!editing) do_paste_mode(2); break;
    case M_PAINTER:
        edit_commit();
        painter_on = !painter_on;
        memset(&painter_fmt, 0, sizeof painter_fmt);
        if (G[cr][cc]) painter_fmt = G[cr][cc]->f;
        snprintf(status_msg, sizeof(status_msg), painter_on ? "Format Painter: select the cells to paint (Esc cancels)" : "Format Painter off");
        break;
    case M_BOLD: apply_format(FA_BOLD, -1); break;
    case M_ITAL: apply_format(FA_ITAL, -1); break;
    case M_UND: apply_format(FA_UND, -1); break;
    case M_GROW: apply_format(FA_SIZEDELTA, 1); break;
    case M_SHRINK: apply_format(FA_SIZEDELTA, -1); break;
    case M_FONTPICK: font_picker(); break;
    case M_SIZEPICK: size_picker(); break;
    case M_FGAPPLY: apply_format(FA_FG, (int)last_fg); break;
    case M_BGAPPLY: apply_format(FA_BG, (int)last_bg); break;
    case M_FGPICK: pal_kind = 1; pal_x = U.mx; pal_y = U.my + 8; break;
    case M_BGPICK: pal_kind = 2; pal_x = U.mx; pal_y = U.my + 8; break;
    case M_SH_COLOR: pal_kind = 3; pal_x = U.mx; pal_y = U.my - 150; break;
    case M_BORDERPICK: menu_at(border_menu, NITEMS(border_menu), U.mx, U.my + 8); break;
    case M_AL_LEFT: apply_format(FA_HALIGN, HA_LEFT); break;
    case M_AL_CENTER: apply_format(FA_HALIGN, HA_CENTER); break;
    case M_AL_RIGHT: apply_format(FA_HALIGN, HA_RIGHT); break;
    case M_AL_GENERAL: apply_format(FA_HALIGN, HA_GENERAL); break;
    case M_VA_TOP: apply_format(FA_VALIGN, VA_TOP); break;
    case M_VA_MID: apply_format(FA_VALIGN, VA_MIDDLE); break;
    case M_VA_BOT: apply_format(FA_VALIGN, VA_BOTTOM); break;
    case M_WRAP: apply_format(FA_WRAP, -1); break;
    case M_ALIGNMENU: menu_at(align_menu, NITEMS(align_menu), U.mx, U.my + 8); break;
    case M_DECINC: apply_format(FA_DEC, 1); break;
    case M_DECDEC: apply_format(FA_DEC, -1); break;
    case M_PCT: apply_format(FA_NFMT, NF_PERCENT); break;
    case M_COMMA: apply_format(FA_NFMT, NF_COMMA); break;
    case M_CURR: apply_format(FA_NFMT, NF_CURRENCY); break;
    case M_NUMMENU: menu_at(num_menu, NITEMS(num_menu), U.mx, U.my + 8); break;
    case M_CONDMENU: menu_at(cond_menu, NITEMS(cond_menu), U.mx, U.my + 8); break;
    case M_CF_GT: cond_rule(CF_GT); break;
    case M_CF_LT: cond_rule(CF_LT); break;
    case M_CF_BETWEEN: cond_rule(CF_BETWEEN); break;
    case M_CF_EQ: cond_rule(CF_EQ); break;
    case M_CF_TEXT: cond_rule(CF_CONTAINS); break;
    case M_CF_CLEARSEL: case M_CF_CLEARALL: {
        int n;
        edit_commit();
        undo_point();
        n = a == M_CF_CLEARALL ? clear_rules(-1, 0, 0, 0) : clear_rules(r1, c1, r2, c2);
        snprintf(status_msg, sizeof(status_msg), "Removed %d conditional formatting rule%s", n, n == 1 ? "" : "s");
        break;
    }
    case M_TABLEMENU: menu_at(table_menu, NITEMS(table_menu), U.mx, U.my + 8); break;
    case M_STYLEMENU: menu_at(style_menu, NITEMS(style_menu), U.mx, U.my + 8); break;
    case M_CELLSMENU: menu_at(cells_menu, NITEMS(cells_menu), U.mx, U.my + 8); break;
    case M_INSMENU: menu_at(ins_menu, NITEMS(ins_menu), U.mx, U.my + 8); break;
    case M_DELMENU: menu_at(del_menu, NITEMS(del_menu), U.mx, U.my + 8); break;
    case M_FMTMENU: menu_at(fmt_menu, NITEMS(fmt_menu), U.mx, U.my + 8); break;
    case M_HIDEROW: hide_rows_cols(0, 1); break;
    case M_HIDECOL: hide_rows_cols(1, 1); break;
    case M_UNHIDEROW: hide_rows_cols(0, 0); break;
    case M_UNHIDECOL: hide_rows_cols(1, 0); break;
    case M_UNHIDEALL: edit_commit(); undo_point(); memset(ES->hidr, 0, sizeof ES->hidr); memset(ES->hidc, 0, sizeof ES->hidc); break;
    case M_AUTOSUM: do_autosum(0); break;
    case M_SUMMENU: menu_at(sum_menu, NITEMS(sum_menu), U.mx, U.my + 8); break;
    case M_FILLMENU: menu_at(fillm_menu, NITEMS(fillm_menu), U.mx, U.my + 8); break;
    case M_SERIESMENU: {
        char b[16] = "10";
        int n;
        edit_commit();
        if (!ui_inputbox("Fill series", "Continue the selected numbers down by how many rows?", b, sizeof b)) break;
        n = atoi(b);
        if (n > 0) fill_series(r1, c1, r2, c2, r2 + n < MAXR ? r2 + n : MAXR - 1, c2);
        break;
    }
    case M_CLEARMENU: menu_at(clear_menu, NITEMS(clear_menu), U.mx, U.my + 8); break;
    case M_CLEARFMT: if (!editing) clear_more(1); break;
    case M_CLEARALL: if (!editing) clear_more(2); break;
    case M_SORTASC: do_sort(0); break;
    case M_SORTDESC: do_sort(1); break;
    case M_DEDUP: do_dedup(); break;
    case M_FIND: do_find(); break;
    case M_REPLACE: do_replace(); break;
    case M_EDITMENU: menu_at(editing_menu, NITEMS(editing_menu), U.mx, U.my + 8); break;
    case M_INSSHEET: case M_SH_RENAME: case M_SH_DELETE: case M_SH_LEFT: case M_SH_RIGHT: case M_SH_NEXT: case M_SH_PREV: sheet_cmd(a); break;
    case M_SH_MENU: menu_at(tab_menu, NITEMS(tab_menu), U.mx, U.my); break;
    case M_INSFUNC: insert_function(-1); break;
    case M_INSDATE: insert_now(1); break;
    case M_INSTIME: insert_now(0); break;
    case M_SHOWFORM: show_formulas = !show_formulas; break;
    case M_CALC: edit_commit(); recalc_all(); snprintf(status_msg, sizeof(status_msg), "Calculated"); break;
    case M_GRID: ES->nogrid = !ES->nogrid; modified = 1; break;
    case M_HEADINGS: show_headings = !show_headings; break;
    case M_FBAR: show_fbar = !show_fbar; break;
    case M_FBAREXP: bar_expanded = !bar_expanded; break;
    case M_RIBBON: ribbon_min = !ribbon_min; break;
    case M_FREEZEMENU: menu_at(freeze_menu, NITEMS(freeze_menu), U.mx, U.my + 8); break;
    case M_FREEZE: case M_FREEZEROW: case M_FREEZECOL: case M_UNFREEZE: freeze(a); break;
    case M_ZOOMIN: set_zoom(zoom_pct() + 10); break;
    case M_ZOOMOUT: set_zoom(zoom_pct() - 10); break;
    case M_ZOOM100: set_zoom(100); break;
    case M_ZOOMSEL: zoom_to_selection(); break;
    case M_ZOOMMENU: menu_at(zoom_menu, NITEMS(zoom_menu), U.mx, U.my - 170); break;
    case M_FILEMENU: menu_at(file_tab_items, NITEMS(file_tab_items), 4, TABS_H); break;
    case M_NAMEMENU: name_box_menu(); break;
    default:
        if (a >= M_BD_BASE && a < M_BD_BASE + 8) apply_format(FA_BORDER, a - M_BD_BASE);
        else if (a >= M_NF_BASE && a < M_NF_BASE + NF_COUNT) apply_format(FA_NFMT, a - M_NF_BASE);
        else if (a >= M_ST_BASE && a < M_ST_BASE + CS_COUNT) cell_style(a - M_ST_BASE);
        else if (a >= M_TBL_BASE && a < M_TBL_BASE + 4) table_style(a - M_TBL_BASE);
        else if (a >= M_AS_BASE && a < M_AS_BASE + 5) do_autosum(a - M_AS_BASE);
        else if (a >= M_ZOOM_BASE && a < M_ZOOM_BASE + NITEMS(zoom_steps)) set_zoom(zoom_steps[a - M_ZOOM_BASE]);
        else if (a >= M_CAT_BASE && a < M_CAT_BASE + NITEMS(fn_cats)) insert_function(a - M_CAT_BASE);
        break;
    }
    follow_cursor = 1;
}

/* ---------- icons (drawn, so they need no picture files) ---------- */

enum {
    I_NONE, I_UNDO, I_REDO, I_PASTE, I_CUT, I_COPY, I_PAINTER, I_BOLD, I_ITAL, I_UND, I_GROW, I_SHRINK, I_BORDER, I_FILL, I_FONTCOL,
    I_ALIGN, I_AL_L, I_AL_C, I_AL_R, I_VA_T, I_VA_M, I_VA_B, I_WRAP, I_PCT, I_COMMA, I_CURR, I_DECINC, I_DECDEC, I_NUMBER,
    I_COND, I_TABLE, I_STYLES, I_CELLS, I_INSROW, I_INSCOL, I_DELROW, I_DELCOL, I_FORMAT, I_FIND, I_SIGMA, I_FILLDOWN, I_CLEAR,
    I_SORTAZ, I_SORTZA, I_DEDUP, I_FUNC, I_DATE, I_TIME, I_SHEET, I_NEW, I_OPEN, I_SAVE, I_CALC, I_SHOWF, I_GRID, I_HEAD,
    I_FREEZE, I_ZOOM, I_HELP, I_INFO, I_CSV, I_REPLACE, I_GOTO, I_HIDE, I_FBAR, I_EXPORT, I_RENAME, I_DELSHEET, I_COLOR
};

#define C_ICON   GFX_RGB(70, 70, 70)
#define C_GREEN  GFX_RGB(33, 115, 70)
#define C_BLUE   GFX_RGB(43, 87, 154)
#define C_RED    GFX_RGB(196, 43, 28)
#define C_PAPER  GFX_RGB(255, 255, 255)

/* ---------- smooth (anti-aliased) drawing - like rozMail: every pixel gets the part of it the shape
 * covers (signed distance), blended with gfx_blend_pixel. Icons, arrows and circles are no longer jagged. ---------- */
static uint32_t aa_col(uint32_t c, float cov)
{
    unsigned a = (c >> 24) & 255;
    if (!a) a = 255;
    if (cov <= 0.0f) return 0;
    if (cov > 1.0f) cov = 1.0f;
    return (c & 0xFFFFFFu) | ((uint32_t)(a * cov + 0.5f) << 24);
}

/* a line with round ends (capsule), w pixels wide, through pixel centres */
static void aa_seg(float x0, float y0, float x1, float y1, float w, uint32_t c)
{
    float minx = (x0 < x1 ? x0 : x1) - w - 1, maxx = (x0 > x1 ? x0 : x1) + w + 1;
    float miny = (y0 < y1 ? y0 : y1) - w - 1, maxy = (y0 > y1 ? y0 : y1) + w + 1;
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy, hw = w * 0.5f;
    int x, y;
    for (y = (int)floorf(miny); y <= (int)ceilf(maxy); y++)
        for (x = (int)floorf(minx); x <= (int)ceilf(maxx); x++) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0, t = len2 > 0 ? (px * dx + py * dy) / len2 : 0, ex, ey, d;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            ex = px - t * dx; ey = py - t * dy;
            d = sqrtf(ex * ex + ey * ey);
            if (d < hw + 0.5f) gfx_blend_pixel(U.s, x, y, aa_col(c, hw + 0.5f - d));
        }
}

/* gfx_line, gfx_circle, gfx_fill_circle with the same arguments, but smooth */
static void aa_gline(gfx_surface *s, int x0, int y0, int x1, int y1, uint32_t c)
{
    (void)s;
    aa_seg(x0 + 0.5f, y0 + 0.5f, x1 + 0.5f, y1 + 0.5f, 1.15f, c);
}

static void aa_ring(float cx, float cy, float r, float w, uint32_t c)
{
    int x, y;
    float hw = w * 0.5f;
    for (y = (int)floorf(cy - r - w - 1); y <= (int)ceilf(cy + r + w + 1); y++)
        for (x = (int)floorf(cx - r - w - 1); x <= (int)ceilf(cx + r + w + 1); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = fabsf(sqrtf(dx * dx + dy * dy) - r);
            if (d < hw + 0.5f) gfx_blend_pixel(U.s, x, y, aa_col(c, hw + 0.5f - d));
        }
}

static void aa_disc(float cx, float cy, float r, uint32_t c)
{
    int x, y;
    for (y = (int)floorf(cy - r - 1); y <= (int)ceilf(cy + r + 1); y++)
        for (x = (int)floorf(cx - r - 1); x <= (int)ceilf(cx + r + 1); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy) - r;
            if (d < 0.5f) gfx_blend_pixel(U.s, x, y, aa_col(c, 0.5f - d));
        }
}

static void aa_gcircle(gfx_surface *s, int cx, int cy, int r, uint32_t c) { (void)s; aa_ring(cx + 0.5f, cy + 0.5f, (float)r, 1.15f, c); }
static void aa_gfill_circle(gfx_surface *s, int cx, int cy, int r, uint32_t c) { (void)s; aa_disc(cx + 0.5f, cy + 0.5f, r + 0.5f, c); }

/* a filled rectangle with smooth round corners (r pixels) */
static void aa_rrect(int x, int y, int w, int h, float r, uint32_t c)
{
    int px, py;
    if (w <= 0 || h <= 0) return;
    if (r < 0.75f) { gfx_fill_rect(U.s, x, y, w, h, c); return; }
    if (r * 2 > w) r = w / 2.0f;
    if (r * 2 > h) r = h / 2.0f;
    for (py = 0; py < h; py++)
        for (px = 0; px < w; px++) {
            float qx = fabsf(px + 0.5f - w / 2.0f) - (w / 2.0f - r), qy = fabsf(py + 0.5f - h / 2.0f) - (h / 2.0f - r), d;
            float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
            d = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0 ? qx : 0) : (qy < 0 ? qy : 0)) - r;
            if (d < 0.5f) gfx_blend_pixel(U.s, x + px, y + py, aa_col(c, 0.5f - d));
        }
}

/* the icon font follows the icon size (13 px at 16, 26 px at 32), so letters in icons are sharp */
static gfx_font *icon_font(int size)
{
    static gfx_font *f16, *f32;
    gfx_font **slot = size >= 24 ? &f32 : &f16;
    if (!*slot) *slot = gfx_font_system(0, size >= 24 ? 24 : 13);
    return *slot ? *slot : UF;
}

static int ix, iy, isz;                       /* icon origin and size; drawing uses 16-unit coordinates */
#define SC(v) ((v) * isz / 16)
#define IW (isz >= 24 ? 1.9f : 1.15f)                 /* icon line width */
static void IL(int x0, int y0, int x1, int y1, uint32_t c)  /* smooth line (was gfx_line) */
{
    aa_seg(ix + x0 * isz / 16.0f + 0.5f, iy + y0 * isz / 16.0f + 0.5f, ix + x1 * isz / 16.0f + 0.5f, iy + y1 * isz / 16.0f + 0.5f, IW, c);
}
static void IR(int x, int y, int w, int h, uint32_t c)      /* smooth outline (was gfx_rect) */
{
    float x0 = ix + SC(x) + 0.5f, y0 = iy + SC(y) + 0.5f;
    float x1 = x0 + (SC(w) > 1 ? SC(w) - 1 : 0), y1 = y0 + (SC(h) > 1 ? SC(h) - 1 : 0);
    aa_seg(x0, y0, x1, y0, IW, c); aa_seg(x1, y0, x1, y1, IW, c);
    aa_seg(x1, y1, x0, y1, IW, c); aa_seg(x0, y1, x0, y0, IW, c);
}
static void IF(int x, int y, int w, int h, uint32_t c)      /* fill, softly rounded at 32 px */
{
    int pw = SC(w) > 0 ? SC(w) : 1, ph = SC(h) > 0 ? SC(h) : 1;
    aa_rrect(ix + SC(x), iy + SC(y), pw, ph, isz >= 24 && pw > 4 && ph > 4 ? 1.5f : 0.0f, c);
}
static void IT(int x, int y, const char *t, uint32_t c) { gfx_text(U.s, icon_font(isz), ix + SC(x), iy + SC(y), t, c); }
static void ITB(int x, int y, const char *t, uint32_t c) { IT(x, y, t, c); gfx_text(U.s, icon_font(isz), ix + SC(x) + 1, iy + SC(y), t, c); }

/* little sheet grid used by several icons */
static void igrid(int x, int y, int w, int h, uint32_t c)
{
    int i;
    IF(x, y, w, h, C_PAPER);
    IR(x, y, w, h, c);
    for (i = 1; i < 3; i++) { IL(x, y + h * i / 3, x + w - 1, y + h * i / 3, c); IL(x + w * i / 3, y, x + w * i / 3, y + h - 1, c); }
}

static void draw_icon(int id, int x, int y, int s)
{
    ix = x; iy = y; isz = s;
    switch (id) {
    case I_UNDO: IL(4, 8, 12, 8, C_ICON); IL(12, 8, 13, 11, C_ICON); IL(4, 8, 7, 5, C_BLUE); IL(4, 8, 7, 11, C_BLUE); IL(13, 11, 11, 13, C_ICON); break;
    case I_REDO: IL(4, 8, 12, 8, C_ICON); IL(4, 8, 3, 11, C_ICON); IL(12, 8, 9, 5, C_BLUE); IL(12, 8, 9, 11, C_BLUE); IL(3, 11, 5, 13, C_ICON); break;
    case I_PASTE: IF(3, 3, 10, 12, GFX_RGB(200, 160, 100)); IR(3, 3, 10, 12, C_ICON); IF(6, 2, 4, 3, C_ICON); IF(7, 7, 8, 8, C_PAPER); IR(7, 7, 8, 8, C_ICON); IL(9, 10, 13, 10, C_ICON); IL(9, 12, 13, 12, C_ICON); break;
    case I_CUT: aa_gcircle(U.s, ix + SC(5), iy + SC(12), SC(2) + 1, C_ICON); aa_gcircle(U.s, ix + SC(11), iy + SC(12), SC(2) + 1, C_ICON); IL(6, 10, 11, 2, C_ICON); IL(10, 10, 5, 2, C_ICON); break;
    case I_COPY: IF(2, 2, 8, 10, C_PAPER); IR(2, 2, 8, 10, C_ICON); IF(6, 5, 8, 10, C_PAPER); IR(6, 5, 8, 10, C_ICON); IL(8, 8, 12, 8, C_ICON); IL(8, 11, 12, 11, C_ICON); break;
    case I_PAINTER: IF(3, 2, 10, 5, GFX_RGB(240, 180, 60)); IR(3, 2, 10, 5, C_ICON); IL(8, 7, 8, 10, C_ICON); IF(7, 10, 3, 5, C_ICON); break;
    case I_BOLD: ITB(4, 0, "B", C_ICON); break;
    case I_ITAL: IL(9, 3, 6, 13, C_ICON); IL(10, 3, 7, 13, C_ICON); IL(7, 3, 12, 3, C_ICON); IL(4, 13, 9, 13, C_ICON); break;
    case I_UND: IT(4, -1, "U", C_ICON); IL(3, 14, 13, 14, C_ICON); break;
    case I_GROW: ITB(1, 1, "A", C_ICON); IL(11, 5, 13, 2, C_ICON); IL(13, 2, 15, 5, C_ICON); break;
    case I_SHRINK: IT(2, 3, "A", C_ICON); IL(11, 2, 13, 5, C_ICON); IL(13, 5, 15, 2, C_ICON); break;
    case I_BORDER: { int i; for (i = 2; i <= 14; i += 3) { IL(2, i, 14, i, GFX_RGB(170, 170, 170)); IL(i, 2, i, 14, GFX_RGB(170, 170, 170)); } IL(2, 14, 14, 14, C_ICON); IL(2, 15, 14, 15, C_ICON); break; }
    case I_FILL: IL(3, 8, 8, 3, C_ICON); IL(8, 3, 13, 8, C_ICON); IL(13, 8, 8, 13, C_ICON); IL(8, 13, 3, 8, C_ICON); IF(12, 9, 2, 3, C_BLUE); IF(1, 13, 14, 3, last_bg ? (GFX_RGB(0, 0, 0) | (last_bg & 0xFFFFFF)) : GFX_RGB(255, 255, 0)); break;
    case I_FONTCOL: IT(4, -2, "A", C_ICON); IF(1, 13, 14, 3, GFX_RGB(0, 0, 0) | (last_fg & 0xFFFFFF)); break;
    case I_ALIGN: case I_AL_L: IL(2, 3, 14, 3, C_ICON); IL(2, 6, 10, 6, C_ICON); IL(2, 9, 14, 9, C_ICON); IL(2, 12, 10, 12, C_ICON); break;
    case I_AL_C: IL(2, 3, 14, 3, C_ICON); IL(4, 6, 12, 6, C_ICON); IL(2, 9, 14, 9, C_ICON); IL(4, 12, 12, 12, C_ICON); break;
    case I_AL_R: IL(2, 3, 14, 3, C_ICON); IL(6, 6, 14, 6, C_ICON); IL(2, 9, 14, 9, C_ICON); IL(6, 12, 14, 12, C_ICON); break;
    case I_VA_T: IL(2, 2, 14, 2, C_ICON); IL(8, 4, 8, 13, C_BLUE); IL(5, 7, 8, 4, C_BLUE); IL(11, 7, 8, 4, C_BLUE); break;
    case I_VA_M: IL(2, 8, 14, 8, C_ICON); IL(8, 2, 8, 6, C_BLUE); IL(8, 10, 8, 14, C_BLUE); break;
    case I_VA_B: IL(2, 14, 14, 14, C_ICON); IL(8, 3, 8, 12, C_BLUE); IL(5, 9, 8, 12, C_BLUE); IL(11, 9, 8, 12, C_BLUE); break;
    case I_WRAP: IL(2, 3, 14, 3, C_ICON); IL(2, 7, 12, 7, C_ICON); IL(12, 7, 12, 11, C_BLUE); IL(12, 11, 7, 11, C_BLUE); IL(7, 11, 9, 9, C_BLUE); IL(7, 11, 9, 13, C_BLUE); IL(2, 11, 5, 11, C_ICON); break;
    case I_PCT: IT(3, 0, "%", C_ICON); break;
    case I_COMMA: IT(5, -2, ",", C_ICON); IT(1, 4, "000", C_ICON); break;
    case I_CURR: IT(4, 0, "$", C_GREEN); break;
    case I_DECINC: IT(0, 0, ".0", C_ICON); IT(6, 6, "00", C_ICON); IL(1, 13, 5, 13, C_BLUE); IL(1, 13, 3, 11, C_BLUE); break;
    case I_DECDEC: IT(0, 0, ".00", C_ICON); IT(7, 6, ".0", C_ICON); IL(1, 13, 5, 13, C_BLUE); IL(5, 13, 3, 11, C_BLUE); break;
    case I_NUMBER: IT(2, 0, "%", C_ICON); break;
    case I_COND: igrid(1, 2, 14, 12, C_ICON); IF(6, 6, 4, 3, C_RED); IF(10, 10, 4, 3, GFX_RGB(80, 160, 220)); break;
    case I_TABLE: igrid(1, 2, 14, 12, C_BLUE); IF(2, 3, 13, 3, C_BLUE); break;
    case I_STYLES: igrid(1, 2, 14, 12, C_ICON); IF(2, 3, 4, 3, GFX_RGB(198, 239, 206)); IF(6, 7, 4, 3, GFX_RGB(255, 199, 206)); IF(10, 11, 4, 2, GFX_RGB(255, 235, 156)); break;
    case I_CELLS: igrid(1, 2, 14, 12, C_ICON); IF(6, 6, 5, 4, C_BLUE); break;
    case I_INSROW: igrid(1, 1, 14, 10, C_ICON); IL(8, 11, 8, 15, C_GREEN); IL(6, 13, 10, 13, C_GREEN); break;
    case I_INSCOL: igrid(1, 1, 10, 14, C_ICON); IL(11, 8, 15, 8, C_GREEN); IL(13, 6, 13, 10, C_GREEN); break;
    case I_DELROW: igrid(1, 1, 14, 10, C_ICON); IL(5, 13, 11, 13, C_RED); break;
    case I_DELCOL: igrid(1, 1, 10, 14, C_ICON); IL(12, 6, 15, 10, C_RED); IL(15, 6, 12, 10, C_RED); break;
    case I_FORMAT: igrid(1, 2, 14, 12, C_ICON); IL(5, 15, 12, 8, C_BLUE); break;
    case I_FIND: aa_gcircle(U.s, ix + SC(7), iy + SC(6), SC(4), C_ICON); IL(10, 9, 14, 14, C_ICON); IL(11, 9, 15, 14, C_ICON); break;
    case I_SIGMA: IL(3, 2, 13, 2, C_ICON); IL(3, 2, 8, 8, C_ICON); IL(8, 8, 3, 14, C_ICON); IL(3, 14, 13, 14, C_ICON); break;
    case I_FILLDOWN: IR(3, 1, 10, 4, C_ICON); IF(4, 2, 8, 2, C_BLUE); IL(8, 6, 8, 14, C_BLUE); IL(5, 11, 8, 14, C_BLUE); IL(11, 11, 8, 14, C_BLUE); break;
    case I_CLEAR: IL(3, 10, 9, 3, C_ICON); IL(9, 3, 13, 7, C_ICON); IL(13, 7, 7, 14, C_ICON); IL(7, 14, 3, 10, C_ICON); IF(5, 10, 4, 3, GFX_RGB(240, 120, 160)); IL(7, 14, 14, 14, C_ICON); break;
    case I_SORTAZ: IT(0, -2, "A", C_ICON); IT(0, 6, "Z", C_ICON); IL(12, 2, 12, 14, C_BLUE); IL(10, 11, 12, 14, C_BLUE); IL(14, 11, 12, 14, C_BLUE); break;
    case I_SORTZA: IT(0, -2, "Z", C_ICON); IT(0, 6, "A", C_ICON); IL(12, 2, 12, 14, C_BLUE); IL(10, 11, 12, 14, C_BLUE); IL(14, 11, 12, 14, C_BLUE); break;
    case I_DEDUP: igrid(1, 2, 14, 12, C_ICON); IL(4, 7, 12, 11, C_RED); IL(12, 7, 4, 11, C_RED); break;
    case I_FUNC: IT(2, 0, "fx", C_ICON); break;
    case I_DATE: IF(2, 3, 12, 11, C_PAPER); IR(2, 3, 12, 11, C_ICON); IF(2, 3, 12, 3, C_RED); IT(5, 5, "7", C_ICON); break;
    case I_TIME: aa_gcircle(U.s, ix + SC(8), iy + SC(8), SC(6), C_ICON); IL(8, 8, 8, 4, C_ICON); IL(8, 8, 11, 9, C_ICON); break;
    case I_SHEET: igrid(2, 2, 12, 12, C_GREEN); IL(11, 12, 15, 12, C_GREEN); IL(13, 10, 13, 14, C_GREEN); break;
    case I_NEW: IF(3, 1, 10, 14, C_PAPER); IR(3, 1, 10, 14, C_ICON); IL(10, 1, 13, 4, C_ICON); break;
    case I_OPEN: IF(1, 4, 14, 10, GFX_RGB(240, 200, 100)); IR(1, 4, 14, 10, C_ICON); IF(1, 3, 6, 2, GFX_RGB(240, 200, 100)); break;
    case I_SAVE: IF(2, 2, 12, 12, C_BLUE); IF(4, 2, 8, 4, C_PAPER); IF(5, 9, 6, 5, C_PAPER); break;
    case I_CALC: IR(3, 1, 10, 14, C_ICON); IF(5, 3, 6, 3, GFX_RGB(180, 220, 180)); IF(5, 8, 2, 2, C_ICON); IF(9, 8, 2, 2, C_ICON); IF(5, 11, 2, 2, C_ICON); IF(9, 11, 2, 2, C_ICON); break;
    case I_SHOWF: igrid(1, 2, 14, 12, C_ICON); IT(3, 4, "=", C_BLUE); break;
    case I_GRID: igrid(1, 1, 14, 14, GFX_RGB(150, 150, 150)); break;
    case I_HEAD: igrid(1, 1, 14, 14, C_ICON); IF(1, 1, 14, 4, GFX_RGB(220, 220, 220)); IF(1, 1, 4, 14, GFX_RGB(220, 220, 220)); IR(1, 1, 14, 14, C_ICON); break;
    case I_FREEZE: igrid(1, 1, 14, 14, C_ICON); IL(1, 6, 15, 6, C_BLUE); IL(6, 1, 6, 15, C_BLUE); break;
    case I_ZOOM: aa_gcircle(U.s, ix + SC(7), iy + SC(6), SC(4), C_ICON); IL(10, 9, 14, 14, C_ICON); IL(5, 6, 9, 6, C_ICON); IL(7, 4, 7, 8, C_ICON); break;
    case I_HELP: aa_gcircle(U.s, ix + SC(8), iy + SC(8), SC(7), C_BLUE); IT(5, 0, "?", C_BLUE); break;
    case I_INFO: aa_gcircle(U.s, ix + SC(8), iy + SC(8), SC(7), C_BLUE); IT(6, 0, "i", C_BLUE); break;
    case I_CSV: IF(3, 1, 10, 14, C_PAPER); IR(3, 1, 10, 14, C_ICON); IT(3, 3, ",", C_GREEN); IT(8, 3, ",", C_GREEN); break;
    case I_REPLACE: IT(0, -2, "ab", C_ICON); IL(4, 10, 12, 10, C_BLUE); IL(12, 10, 10, 8, C_BLUE); IL(12, 10, 10, 12, C_BLUE); break;
    case I_GOTO: IL(2, 8, 13, 8, C_BLUE); IL(13, 8, 9, 4, C_BLUE); IL(13, 8, 9, 12, C_BLUE); break;
    case I_HIDE: igrid(1, 2, 14, 12, C_ICON); IF(6, 3, 4, 11, GFX_RGB(200, 200, 200)); break;
    case I_FBAR: IR(1, 4, 14, 8, C_ICON); IT(2, 1, "fx", C_ICON); break;
    case I_EXPORT: IF(3, 1, 10, 14, C_PAPER); IR(3, 1, 10, 14, C_ICON); IL(6, 8, 15, 8, C_GREEN); IL(15, 8, 12, 5, C_GREEN); IL(15, 8, 12, 11, C_GREEN); break;
    case I_RENAME: IR(1, 5, 14, 7, C_ICON); IL(4, 7, 4, 10, C_ICON); break;
    case I_DELSHEET: igrid(2, 2, 12, 12, C_ICON); IL(9, 9, 15, 15, C_RED); IL(15, 9, 9, 15, C_RED); break;
    case I_COLOR: IF(2, 2, 6, 6, C_RED); IF(8, 2, 6, 6, C_GREEN); IF(2, 8, 6, 6, C_BLUE); IF(8, 8, 6, 6, GFX_RGB(255, 192, 0)); break;
    default: break;
    }
}

/* ---------- ribbon ---------- */

#define C_TABBG   GFX_RGB(243, 243, 243)
#define C_RIBBG   GFX_RGB(255, 255, 255)
#define C_RIBLINE GFX_RGB(218, 218, 218)
#define C_HOVER   GFX_RGB(225, 225, 225)
#define C_ON      GFX_RGB(198, 198, 198)
#define C_LABEL   GFX_RGB(96, 96, 96)

static int rb_x, rb_y, grp_x0;

static int hit(int x, int y, int w, int h) { return U.pressed && ui_hover(&U, x, y, w, h); }

static void btn_face(int x, int y, int w, int h, int on)
{
    if (on) { gfx_fill_rect(U.s, x, y, w, h, C_ON); gfx_rect(U.s, x, y, w, h, GFX_RGB(160, 160, 160)); }
    else if (ui_hover(&U, x, y, w, h)) gfx_fill_rect(U.s, x, y, w, h, C_HOVER);
}

static void set_tip(int x, int y, int w, int h, const char *t) { if (t && ui_hover(&U, x, y, w, h)) snprintf(tip, sizeof tip, "%s", t); }

static void small_arrow(int x, int y, uint32_t c) { aa_gline(U.s, x, y, x + 3, y + 3, c); aa_gline(U.s, x + 3, y + 3, x + 6, y, c); }

/* a big button: 32 px icon, label under it, optional menu arrow */
static int rb_big(int w, int icon, const char *label, int arrow, const char *t)
{
    int x = rb_x, y = rb_y + 4, h = 62, clicked;
    btn_face(x, y, w, h, 0);
    draw_icon(icon, x + (w - 32) / 2, y + 2, 32);
    gfx_text(U.s, UF, x + (w - txt_w(label)) / 2, y + 36, label, C_TEXT);
    if (arrow) small_arrow(x + w / 2 - 3, y + 54, C_ICON);
    set_tip(x, y, w, h, t);
    clicked = hit(x, y, w, h);
    rb_x += w + 2;
    return clicked;
}

/* a small button at (x, y): 16 px icon and an optional label; returns 1 clicked */
static int rb_small(int x, int y, int w, int icon, const char *label, int on, const char *t)
{
    int h = 22;
    btn_face(x, y, w, h, on);
    if (icon) draw_icon(icon, x + 3, y + 3, 16);
    if (label) gfx_text(U.s, UF, x + (icon ? 23 : 5), y + (h - fh) / 2, label, C_TEXT);
    set_tip(x, y, w, h, t);
    return hit(x, y, w, h);
}

/* split button: the main part acts, the arrow opens a menu. Returns 1 main, 2 arrow. */
static int rb_split(int x, int y, int w, int icon, const char *label, const char *t)
{
    int r = rb_small(x, y, w - 12, icon, label, 0, t);
    btn_face(x + w - 12, y, 12, 22, 0);
    small_arrow(x + w - 10, y + 9, C_ICON);
    if (hit(x + w - 12, y, 12, 22)) return 2;
    return r ? 1 : 0;
}

/* a drop-down field (font name, size, number format) */
static int rb_combo(int x, int y, int w, const char *text, const char *t)
{
    gfx_fill_rect(U.s, x, y, w, 22, C_PAPER);
    gfx_rect(U.s, x, y, w, 22, ui_hover(&U, x, y, w, 22) ? GFX_RGB(120, 120, 120) : GFX_RGB(190, 190, 190));
    gfx_set_clip(U.s, x + 1, y + 1, w - 16, 20);
    gfx_text(U.s, UF, x + 5, y + (22 - fh) / 2, text, C_TEXT);
    gfx_reset_clip(U.s);
    small_arrow(x + w - 12, y + 9, C_ICON);
    set_tip(x, y, w, 22, t);
    return hit(x, y, w, 22);
}

static void group_begin(void) { grp_x0 = rb_x; }

static void group_end(const char *label)
{
    int w = rb_x - grp_x0;
    gfx_text(U.s, UF, grp_x0 + (w - txt_w(label)) / 2, rb_y + rib_h - fh - 6, label, C_LABEL);
    gfx_vline(U.s, rb_x + 3, rb_y + 6, rib_h - 14, C_RIBLINE);
    rb_x += 9;
}

static const Fmt *cur_fmt(void)
{
    static Fmt z;
    return G[cr][cc] ? &G[cr][cc]->f : &z;
}

static void rib_home(void)
{
    const Fmt *f = cur_fmt();
    int y1 = rb_y + 6, y2 = rb_y + 32, y3 = rb_y + 58, x, r, wide = U.w >= 1280;
    char sz[8];
    /* Undo */
    group_begin();
    if (rb_small(rb_x, y1, 34, I_UNDO, NULL, 0, "Undo (Ctrl+Z)")) do_action(M_UNDO);
    if (rb_small(rb_x, y2, 34, I_REDO, NULL, 0, "Redo (Ctrl+Y)")) do_action(M_REDO);
    rb_x += 36;
    group_end("Undo");
    /* Clipboard */
    group_begin();
    {
        int px = rb_x;
        static const struct ui_menuitem pm[] = { { "Paste", "Ctrl+V", M_PASTE }, { "Paste values", NULL, M_PASTEVAL }, { "Paste formatting", NULL, M_PASTEFMT } };
        if (rb_big(46, I_PASTE, "Paste", 1, "Paste (Ctrl+V); the arrow below offers Paste values / formatting")) {
            if (U.my >= rb_y + 54) menu_at(pm, 3, px, rb_y + 68);       /* the arrow part */
            else do_action(M_PASTE);
        }
        x = rb_x;
    }
    if (rb_small(x, y1, 26, I_CUT, NULL, 0, "Cut (Ctrl+X)")) do_action(M_CUT);
    if (rb_small(x, y2, 26, I_COPY, NULL, 0, "Copy (Ctrl+C)")) do_action(M_COPY);
    if (rb_small(x, y3 - 4, 26, I_PAINTER, NULL, painter_on, "Format Painter: copy the format of the active cell to other cells")) do_action(M_PAINTER);
    rb_x = x + 28;
    group_end("Clipboard");
    /* Font */
    group_begin();
    x = rb_x;
    if (rb_combo(x, y1, 120, font_names[f->font & 3], "Font")) { do_action(M_FONTPICK); }
    snprintf(sz, sizeof sz, "%d", fmt_size_pt(f));
    if (rb_combo(x + 124, y1, 44, sz, "Font size")) do_action(M_SIZEPICK);
    if (rb_small(x, y2, 24, I_BOLD, NULL, f->bold, "Bold (Ctrl+B)")) do_action(M_BOLD);
    if (rb_small(x + 26, y2, 24, I_ITAL, NULL, f->ital, "Italic")) do_action(M_ITAL);
    if (rb_small(x + 52, y2, 24, I_UND, NULL, f->und, "Underline (Ctrl+U)")) do_action(M_UND);
    if (rb_small(x + 84, y2, 26, I_GROW, NULL, 0, "Increase font size")) do_action(M_GROW);
    if (rb_small(x + 112, y2, 26, I_SHRINK, NULL, 0, "Decrease font size")) do_action(M_SHRINK);
    r = rb_split(x, y3 - 4, 38, I_BORDER, NULL, "Borders");
    if (r) do_action(M_BORDERPICK);
    r = rb_split(x + 44, y3 - 4, 38, I_FILL, NULL, "Fill colour (arrow: choose a colour)");
    if (r == 1) do_action(M_BGAPPLY); else if (r == 2) do_action(M_BGPICK);
    r = rb_split(x + 88, y3 - 4, 38, I_FONTCOL, NULL, "Font colour (arrow: choose a colour)");
    if (r == 1) do_action(M_FGAPPLY); else if (r == 2) do_action(M_FGPICK);
    rb_x = x + 170;
    group_end("Font");
    /* Alignment */
    group_begin();
    if (!wide) {
        if (rb_big(70, I_ALIGN, "Alignment", 1, "Alignment: left, center, right, top, middle, bottom, wrap text")) do_action(M_ALIGNMENU);
    } else {
        x = rb_x;
        if (rb_small(x, y1, 24, I_VA_T, NULL, f->valign == VA_TOP, "Top align")) do_action(M_VA_TOP);
        if (rb_small(x + 26, y1, 24, I_VA_M, NULL, f->valign == VA_MIDDLE, "Middle align")) do_action(M_VA_MID);
        if (rb_small(x + 52, y1, 24, I_VA_B, NULL, f->valign == VA_BOTTOM, "Bottom align")) do_action(M_VA_BOT);
        if (rb_small(x, y2, 24, I_AL_L, NULL, f->halign == HA_LEFT, "Align left")) do_action(M_AL_LEFT);
        if (rb_small(x + 26, y2, 24, I_AL_C, NULL, f->halign == HA_CENTER, "Center")) do_action(M_AL_CENTER);
        if (rb_small(x + 52, y2, 24, I_AL_R, NULL, f->halign == HA_RIGHT, "Align right")) do_action(M_AL_RIGHT);
        if (rb_small(x, y3 - 4, 94, I_WRAP, "Wrap", f->wrap, "Wrap text")) do_action(M_WRAP);
        rb_x = x + 96;
    }
    group_end("Alignment");
    /* Number */
    group_begin();
    if (!wide) {
        if (rb_big(64, I_NUMBER, "Number", 1, "Number format")) do_action(M_NUMMENU);
    } else {
        x = rb_x;
        if (rb_combo(x, y1, 110, nf_names[f->nfmt < NF_COUNT ? f->nfmt : 0], "Number format")) do_action(M_NUMMENU);
        if (rb_small(x, y2, 24, I_CURR, NULL, 0, "Currency format")) do_action(M_CURR);
        if (rb_small(x + 26, y2, 24, I_PCT, NULL, 0, "Percent style")) do_action(M_PCT);
        if (rb_small(x + 52, y2, 26, I_COMMA, NULL, 0, "Comma style")) do_action(M_COMMA);
        if (rb_small(x, y3 - 4, 26, I_DECINC, NULL, 0, "More decimals")) do_action(M_DECINC);
        if (rb_small(x + 28, y3 - 4, 26, I_DECDEC, NULL, 0, "Fewer decimals")) do_action(M_DECDEC);
        rb_x = x + 112;
    }
    group_end("Number");
    /* Styles */
    group_begin();
    x = rb_x;
    if (rb_small(x, y1 - 2, 186, I_COND, "Conditional Formatting", 0, "Highlight cells by rules")) do_action(M_CONDMENU);
    small_arrow(x + 176, y1 + 7, C_ICON);
    if (rb_small(x, y2 - 2, 186, I_TABLE, "Format as Table", 0, "Header and banded rows for the data around the cursor")) do_action(M_TABLEMENU);
    small_arrow(x + 176, y2 + 7, C_ICON);
    if (rb_small(x, y3 - 6, 186, I_STYLES, "Cell Styles", 0, "Good, Bad, Neutral, headings, totals ...")) do_action(M_STYLEMENU);
    small_arrow(x + 176, y3 + 3, C_ICON);
    rb_x = x + 188;
    group_end("Styles");
    /* Cells */
    group_begin();
    if (!wide) {
        if (rb_big(50, I_CELLS, "Cells", 1, "Insert, delete and format rows, columns and sheets")) do_action(M_CELLSMENU);
    } else {
        x = rb_x;
        if (rb_small(x, y1 - 2, 80, I_INSROW, "Insert", 0, "Insert rows, columns or a sheet")) do_action(M_INSMENU);
        if (rb_small(x, y2 - 2, 80, I_DELROW, "Delete", 0, "Delete rows, columns or the sheet")) do_action(M_DELMENU);
        if (rb_small(x, y3 - 6, 80, I_FORMAT, "Format", 0, "Row height, column width, hide / unhide")) do_action(M_FMTMENU);
        rb_x = x + 82;
    }
    group_end("Cells");
    /* Editing */
    group_begin();
    if (!wide) {
        if (rb_big(58, I_FIND, "Editing", 1, "AutoSum, fill, clear, sort, find")) do_action(M_EDITMENU);
    } else {
        x = rb_x;
        r = rb_split(x, y1 - 2, 96, I_SIGMA, "AutoSum", "AutoSum (arrow: Average, Count, Max, Min)");
        if (r == 1) do_action(M_AUTOSUM); else if (r == 2) do_action(M_SUMMENU);
        if (rb_small(x, y2 - 2, 96, I_FILLDOWN, "Fill", 0, "Fill down / right / series")) do_action(M_FILLMENU);
        if (rb_small(x, y3 - 6, 96, I_CLEAR, "Clear", 0, "Clear all, formats or contents")) do_action(M_CLEARMENU);
        rb_x = x + 98;
        if (rb_big(52, I_SORTAZ, "Sort", 1, "Sort A to Z / Z to A")) { static const struct ui_menuitem sm[] = { { "Sort A to Z", NULL, M_SORTASC }, { "Sort Z to A", NULL, M_SORTDESC }, { "Remove duplicates", NULL, M_DEDUP } }; menu_at(sm, 3, U.mx, U.my + 8); }
        if (rb_big(52, I_FIND, "Find", 1, "Find, replace, go to")) { static const struct ui_menuitem fm[] = { { "Find...", "Ctrl+F", M_FIND }, { "Replace...", NULL, M_REPLACE }, { "Go to...", "Ctrl+G", M_GOTO } }; menu_at(fm, 3, U.mx, U.my + 8); }
    }
    group_end("Editing");
}

static void rib_insert(void)
{
    group_begin();
    if (rb_big(78, I_INSROW, "Row above", 0, "Insert rows above the selection")) do_action(M_INSROW);
    if (rb_big(84, I_INSCOL, "Column left", 0, "Insert columns left of the selection")) do_action(M_INSCOL);
    if (rb_big(54, I_SHEET, "Sheet", 0, "Insert a new sheet (F11)")) do_action(M_INSSHEET);
    group_end("Cells");
    group_begin();
    if (rb_big(64, I_FUNC, "Function", 1, "Insert a function into the formula")) do_action(M_INSFUNC);
    group_end("Functions");
    group_begin();
    if (rb_big(50, I_DATE, "Date", 0, "Today's date (a fixed value)")) do_action(M_INSDATE);
    if (rb_big(50, I_TIME, "Time", 0, "The time now (a fixed value)")) do_action(M_INSTIME);
    group_end("Date and time");
    group_begin();
    if (rb_big(62, I_TABLE, "Table", 1, "Format the data around the cursor as a table")) do_action(M_TABLEMENU);
    group_end("Tables");
}

static void rib_formulas(void)
{
    int i;
    group_begin();
    if (rb_big(64, I_FUNC, "Insert", 1, "Insert a function")) do_action(M_INSFUNC);
    if (rb_big(64, I_SIGMA, "AutoSum", 1, "Sum, Average, Count, Max, Min")) do_action(M_SUMMENU);
    for (i = 0; i < NITEMS(fn_cats); i++) {
        static const int ic[] = { I_CALC, I_SIGMA, I_INFO, I_FUNC, I_DATE, I_FIND };
        if (rb_big(i == 4 ? 86 : 72, ic[i], fn_cats[i], 1, "Functions of this kind")) insert_function(i);
    }
    group_end("Function library");
    group_begin();
    {
        int x = rb_x;
        if (rb_small(x, rb_y + 6, 140, I_SHOWF, "Show Formulas", show_formulas, "Show formulas instead of their results")) do_action(M_SHOWFORM);
        if (rb_small(x, rb_y + 32, 140, I_CALC, "Calculate Now", 0, "Recalculate the workbook (F9)")) do_action(M_CALC);
        rb_x = x + 142;
    }
    group_end("Calculation");
}

static void rib_data(void)
{
    group_begin();
    if (rb_big(70, I_CSV, "From CSV", 0, "Import a CSV file at the cursor")) do_action(M_IMPORTCSV);
    if (rb_big(70, I_EXPORT, "To CSV", 0, "Export this sheet as CSV")) do_action(M_EXPORT);
    group_end("Get and save data");
    group_begin();
    if (rb_big(58, I_SORTAZ, "Sort A-Z", 0, "Sort ascending by the active column")) do_action(M_SORTASC);
    if (rb_big(58, I_SORTZA, "Sort Z-A", 0, "Sort descending by the active column")) do_action(M_SORTDESC);
    group_end("Sort");
    group_begin();
    if (rb_big(88, I_DEDUP, "Duplicates", 0, "Remove duplicate rows")) do_action(M_DEDUP);
    if (rb_big(62, I_FIND, "Find", 1, "Find and replace")) { static const struct ui_menuitem fm[] = { { "Find...", "Ctrl+F", M_FIND }, { "Replace...", NULL, M_REPLACE } }; menu_at(fm, 2, U.mx, U.my + 8); }
    group_end("Data tools");
    group_begin();
    if (rb_big(66, I_CALC, "Calculate", 0, "Recalculate everything (F9)")) do_action(M_CALC);
    group_end("Calculation");
}

static void rib_view(void)
{
    int x;
    group_begin();
    if (rb_big(60, I_GRID, "Normal", 0, "Normal view")) { }
    group_end("Views");
    group_begin();
    x = rb_x;
    if (rb_small(x, rb_y + 6, 120, I_GRID, "Gridlines", !ES->nogrid, "Show gridlines on this sheet")) do_action(M_GRID);
    if (rb_small(x, rb_y + 32, 120, I_HEAD, "Headings", show_headings, "Show row and column headings")) do_action(M_HEADINGS);
    if (rb_small(x + 124, rb_y + 6, 128, I_FBAR, "Formula Bar", show_fbar, "Show the formula bar")) do_action(M_FBAR);
    if (rb_small(x + 124, rb_y + 32, 128, I_FBAR, "Ribbon", !ribbon_min, "Collapse the ribbon (click a tab to open it again)")) do_action(M_RIBBON);
    rb_x = x + 254;
    group_end("Show");
    group_begin();
    if (rb_big(48, I_ZOOM, "Zoom", 1, "Zoom")) do_action(M_ZOOMMENU);
    if (rb_big(48, I_ZOOM, "100%", 0, "Zoom to 100%")) do_action(M_ZOOM100);
    if (rb_big(80, I_ZOOM, "Selection", 0, "Zoom so the selection fills the window")) do_action(M_ZOOMSEL);
    group_end("Zoom");
    group_begin();
    if (rb_big(86, I_FREEZE, "Freeze Panes", 1, "Keep rows and columns visible while scrolling")) do_action(M_FREEZEMENU);
    if (rb_big(60, I_HIDE, "Unhide", 0, "Show all hidden rows and columns")) do_action(M_UNHIDEALL);
    group_end("Window");
}

static void rib_help(void)
{
    group_begin();
    if (rb_big(50, I_HELP, "Keys", 0, "Keyboard keys (F1)")) do_action(M_KEYS);
    if (rb_big(56, I_INFO, "About", 0, "About rozsheets")) do_action(M_ABOUT);
    group_end("Help");
}

static const char *const tab_names[] = { "File", "Home", "Insert", "Formulas", "Data", "View", "Help" };

/* quick access bar (AutoSave, save, new, open) and the ribbon tabs */
static void tab_strip(void)
{
    int x = 6, y = 0, i;
    gfx_fill_rect(U.s, 0, y, U.w, TABS_H, C_TABBG);
    /* AutoSave toggle like a switch */
    gfx_text(U.s, UF, x, y + (TABS_H - fh) / 2, "AutoSave", C_TEXT);
    x += txt_w("AutoSave") + 6;
    gfx_fill_round_rect(U.s, x, y + 7, 34, 14, 7, autosave ? C_GREEN : C_PAPER);
    gfx_round_rect(U.s, x, y + 7, 34, 14, 7, C_ICON);
    aa_gfill_circle(U.s, autosave ? x + 26 : x + 7, y + 14, 4, autosave ? C_PAPER : C_ICON);
    set_tip(x - 70, y, 110, TABS_H, autosave ? "AutoSave is on (every 2 minutes)" : "AutoSave is off - click to turn it on");
    if (hit(x - 70, y, 110, TABS_H)) do_action(M_AUTOSAVE);
    x += 44;
    if (rb_small(x, y + 3, 24, I_SAVE, NULL, 0, "Save (Ctrl+S)")) do_action(M_SAVE);
    if (rb_small(x + 26, y + 3, 24, I_NEW, NULL, 0, "New (Ctrl+N)")) do_action(M_NEW);
    if (rb_small(x + 52, y + 3, 24, I_OPEN, NULL, 0, "Open (Ctrl+O)")) do_action(M_OPEN);
    x += 90;
    gfx_vline(U.s, x - 6, y + 6, TABS_H - 12, C_RIBLINE);
    for (i = 0; i < NITEMS(tab_names); i++) {
        int w = txt_w(tab_names[i]) + 22, on = i == rib_tab && !ribbon_min;
        if (ui_hover(&U, x, y, w, TABS_H)) gfx_fill_rect(U.s, x, y + 2, w, TABS_H - 4, C_HOVER);
        gfx_text(U.s, UF, x + 11, y + (TABS_H - fh) / 2, tab_names[i], on ? C_GREEN : C_TEXT);
        if (on) gfx_fill_rect(U.s, x + 8, y + TABS_H - 4, w - 16, 3, C_GREEN);
        if (hit(x, y, w, TABS_H)) {
            if (i == 0) do_action(M_FILEMENU);
            else if (U.dclick && i == rib_tab) ribbon_min = !ribbon_min;
            else { rib_tab = i; ribbon_min = 0; }
        }
        x += w;
    }
    /* the workbook's name on the right, like a title */
    {
        char t[300];
        snprintf(t, sizeof t, "%s%s - rozsheets", base_name(path), modified ? " *" : "");
        if (x + txt_w(t) + 20 < U.w) gfx_text(U.s, UF, U.w - txt_w(t) - 12, y + (TABS_H - fh) / 2, t, C_LABEL);
    }
}

static void ribbon(void)
{
    if (ribbon_min) return;
    rb_y = TABS_H;
    gfx_fill_rect(U.s, 0, rb_y, U.w, rib_h, C_TABBG);
    gfx_fill_round_rect(U.s, 4, rb_y + 1, U.w - 8, rib_h - 4, 6, C_RIBBG);
    gfx_round_rect(U.s, 4, rb_y + 1, U.w - 8, rib_h - 4, 6, C_RIBLINE);
    gfx_set_clip(U.s, 6, rb_y + 1, U.w - 32, rib_h - 4);
    rb_x = 12;
    switch (rib_tab) {
    case 2: rib_insert(); break;
    case 3: rib_formulas(); break;
    case 4: rib_data(); break;
    case 5: rib_view(); break;
    case 6: rib_help(); break;
    default: rib_home(); break;
    }
    gfx_reset_clip(U.s);
    /* collapse button, bottom right */
    {
        int bx = U.w - 26, by = rb_y + rib_h - 24;
        btn_face(bx, by, 18, 16, 0);
        aa_gline(U.s, bx + 5, by + 10, bx + 9, by + 6, C_ICON);
        aa_gline(U.s, bx + 9, by + 6, bx + 13, by + 10, C_ICON);
        set_tip(bx, by, 18, 16, "Collapse the ribbon");
        if (hit(bx, by, 18, 16)) ribbon_min = 1;
    }
}

/* ---------- colour palette (drawn here: the menus can only show text) ---------- */

static const unsigned pal_cols[6][10] = {
    { 0xFFFFFF, 0x000000, 0xE7E6E6, 0x44546A, 0x4472C4, 0xED7D31, 0xA5A5A5, 0xFFC000, 0x5B9BD5, 0x70AD47 },
    { 0xF2F2F2, 0x7F7F7F, 0xD0CECE, 0xD6DCE4, 0xD9E1F2, 0xFCE4D6, 0xEDEDED, 0xFFF2CC, 0xDDEBF7, 0xE2EFDA },
    { 0xD9D9D9, 0x595959, 0xAEAAAA, 0xACB9CA, 0xB4C6E7, 0xF8CBAD, 0xDBDBDB, 0xFFE699, 0xBDD7EE, 0xC6E0B4 },
    { 0xBFBFBF, 0x404040, 0x757171, 0x8497B0, 0x8EA9DB, 0xF4B084, 0xC9C9C9, 0xFFD966, 0x9BC2E6, 0xA9D08E },
    { 0xA6A6A6, 0x262626, 0x3A3838, 0x333F4F, 0x305496, 0xC65911, 0x7B7B7B, 0xBF8F00, 0x2F75B5, 0x548235 },
    { 0xC00000, 0xFF0000, 0xFFC000, 0xFFFF00, 0x92D050, 0x00B050, 0x00B0F0, 0x0070C0, 0x002060, 0x7030A0 },
};
#define PAL_W (10 * 18 + 12)
#define PAL_H (6 * 18 + 44)

static void palette_geom(int *x, int *y)
{
    *x = pal_x;
    *y = pal_y;
    if (*x + PAL_W > U.w) *x = U.w - PAL_W - 2;
    if (*y + PAL_H > U.h) *y = U.h - PAL_H - 2;
    if (*x < 0) *x = 0;
    if (*y < 0) *y = 0;
}

static void palette_apply(unsigned col)
{
    if (pal_kind == 1) { if (col) last_fg = col; apply_format(FA_FG, (int)col); }
    else if (pal_kind == 2) { if (col) last_bg = col; apply_format(FA_BG, (int)col); }
    else if (pal_kind == 3) { undo_point(); SH[cur_sh]->tabcol = col; }
}

/* called at the start of a frame: handles a click while the palette is open */
static void palette_input(void)
{
    int x, y, r, c;
    if (!pal_kind) return;
    if (U.key == GFX_KEY_ESC) { pal_kind = 0; U.key = 0; return; }
    if (!U.pressed && !U.rpressed) return;
    palette_geom(&x, &y);
    if (U.pressed && ui_hover(&U, x + 6, y + 6, PAL_W - 12, 22)) palette_apply(0);           /* automatic / no colour */
    else if (U.pressed)
        for (r = 0; r < 6; r++)
            for (c = 0; c < 10; c++)
                if (ui_hover(&U, x + 6 + c * 18, y + 34 + r * 18, 16, 16)) palette_apply(COLSET | pal_cols[r][c]);
    pal_kind = 0;
    U.pressed = 0;                  /* the click is used up */
    U.rpressed = 0;
    U.dclick = 0;
}

static void palette_draw(void)
{
    int x, y, r, c;
    const char *none = pal_kind == 1 ? "Automatic" : pal_kind == 2 ? "No fill" : "No colour";
    if (!pal_kind) return;
    palette_geom(&x, &y);
    gfx_fill_rect(U.s, x + 3, y + 3, PAL_W, PAL_H, GFX_RGBA(0, 0, 0, 60));
    gfx_fill_rect(U.s, x, y, PAL_W, PAL_H, C_PAPER);
    gfx_rect(U.s, x, y, PAL_W, PAL_H, GFX_RGB(160, 160, 160));
    btn_face(x + 6, y + 6, PAL_W - 12, 22, 0);
    gfx_rect(U.s, x + 10, y + 10, 14, 14, C_ICON);
    if (pal_kind != 1) aa_gline(U.s, x + 10, y + 23, x + 23, y + 10, C_RED);
    else gfx_fill_rect(U.s, x + 11, y + 11, 12, 12, C_TEXT);
    gfx_text(U.s, UF, x + 32, y + 6 + (22 - fh) / 2, none, C_TEXT);
    for (r = 0; r < 6; r++)
        for (c = 0; c < 10; c++) {
            int sx = x + 6 + c * 18, sy = y + 34 + r * 18 + (r == 5 ? 4 : 0);
            gfx_fill_rect(U.s, sx, sy, 16, 16, GFX_RGB(0, 0, 0) | pal_cols[r][c]);
            gfx_rect(U.s, sx, sy, 16, 16, ui_hover(&U, sx, sy, 16, 16) ? GFX_RGB(240, 120, 0) : GFX_RGB(200, 200, 200));
        }
}

/* ---------- drawing ---------- */


static void draw_label_center(int x, int y, int w, int h, const char *s)
{
    int tw = txt_w(s);
    gfx_text(U.s, UF, x + (w - tw) / 2, y + (h - fh) / 2, s, C_TEXT);
}

/* fonts for formatted cells (cached; the default cell font is the UI font, as in phase 1) */
typedef struct { int face, px, bold, ital, fake; gfx_font *f; } FontEnt;
static FontEnt fcache[48];
static int nfc;

static int file_exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

static gfx_font *cell_font(const Fmt *f, int *fake_bold)
{
    static const char *const reg[2] = { "/usr/share/fonts/DejaVuSans.ttf", "/usr/share/fonts/DejaVuSansMono.ttf" };
    static const char *const bld[2] = { "/usr/share/fonts/DejaVuSans-Bold.ttf", "/usr/share/fonts/DejaVuSansMono-Bold.ttf" };
    static const char *const obl[2] = { "/usr/share/fonts/DejaVuSans-Oblique.ttf", "/usr/share/fonts/DejaVuSansMono-Oblique.ttf" };
    static const char *const bob[2] = { "/usr/share/fonts/DejaVuSans-BoldOblique.ttf", "/usr/share/fonts/DejaVuSansMono-BoldOblique.ttf" };
    int z = zoom_pct(), pt = fmt_size_pt(f), face = f->font & 3, mono = face == 1 || face == 3, px, i, fake;
    gfx_font *ft = NULL;
    *fake_bold = 0;
    if (face == 0 && pt == 11 && z == 100 && !f->ital) { *fake_bold = f->bold; return UF; }
    px = (pt * 14 * z + 550) / 1100;
    if (px < 6) px = 6;
    for (i = 0; i < nfc; i++)
        if (fcache[i].face == face && fcache[i].px == px && fcache[i].bold == f->bold && fcache[i].ital == f->ital) {
            *fake_bold = fcache[i].fake;
            return fcache[i].f;
        }
    if (nfc >= NITEMS(fcache)) { *fake_bold = f->bold; return UF; }
    fake = f->bold;
    if (f->ital) {
        const char *p = f->bold ? bob[mono] : obl[mono];
        if (file_exists(p)) ft = gfx_font_load_ttf(p, px, mono);
        if (!ft && f->bold && file_exists(obl[mono])) ft = gfx_font_load_ttf(obl[mono], px, mono);
        else if (ft && f->bold) fake = 0;
    }
    if (!ft && f->bold && face >= 2 && file_exists(bld[mono])) { ft = gfx_font_load_ttf(bld[mono], px, mono); if (ft) fake = 0; }
    if (!ft) {
        if (face <= 1) ft = gfx_font_system(face, px);
        else ft = gfx_font_load_ttf(reg[mono], px, mono);
    }
    if (!ft) { *fake_bold = f->bold; return UF; }
    fcache[nfc].face = face; fcache[nfc].px = px; fcache[nfc].bold = f->bold; fcache[nfc].ital = f->ital; fcache[nfc].fake = fake; fcache[nfc].f = ft;
    nfc++;
    *fake_bold = fake;
    return ft;
}

static uint32_t rgb_of(unsigned col) { return GFX_RGB((col >> 16) & 255, (col >> 8) & 255, col & 255); }

static void text_styled(gfx_font *ft, int x, int y, const char *t, uint32_t col, int fake, int und, int tfh)
{
    gfx_text(U.s, ft, x, y, t, col);
    if (fake) gfx_text(U.s, ft, x + 1, y, t, col);
    if (und) gfx_hline(U.s, x, y + tfh - 2, gfx_text_width(ft, t) + fake, col);
}

/* visible columns / rows of this frame (frozen first, then from the scroll position) */
static int vcn, vci[MAXC], vcx[MAXC], vcw[MAXC];
static int vrn, vri[MAXR], vry[MAXR], vrh[MAXR];

static void grid_layout(void)
{
    int c, r, x = gx0, y = gy0;
    vcn = vrn = 0;
    vis_c = vis_r = 0;
    for (c = 0; c < ES->frz_c && x < gx0 + gw; x += CW(c), c++) if (CW(c) > 0) { vci[vcn] = c; vcx[vcn] = x; vcw[vcn] = CW(c); vcn++; }
    for (c = first_sc(); c < MAXC && x < gx0 + gw; x += CW(c), c++) if (CW(c) > 0) { vci[vcn] = c; vcx[vcn] = x; vcw[vcn] = CW(c); vcn++; vis_c++; }
    for (r = 0; r < ES->frz_r && y < gy0 + gh; y += RH(r), r++) if (RH(r) > 0) { vri[vrn] = r; vry[vrn] = y; vrh[vrn] = RH(r); vrn++; }
    for (r = first_sr(); r < MAXR && y < gy0 + gh; y += RH(r), r++) if (RH(r) > 0) { vri[vrn] = r; vry[vrn] = y; vrh[vrn] = RH(r); vrn++; vis_r++; }
    if (vis_c == 0) vis_c = 1;
    if (vis_r == 0) vis_r = 1;
}

/* the first k bytes of p fit in w pixels */
static int wrap_fits(gfx_font *ft, const char *p, int k, int w)
{
    char line[512];
    if (k > (int)sizeof line - 1) return 0;      /* 2.1.0: longer than the buffer = does not fit (before: only
                                                  * the first 511 bytes were measured, the line was then cut) */
    memcpy(line, p, (size_t)k);
    line[k] = 0;
    return gfx_text_width(ft, line) <= w;
}

/* phase 3: break text into the lines of a wrapped cell w pixels wide: at spaces, at line breaks
 * (Alt+Enter), and inside a word that is wider than the cell (never inside a UTF-8 character) */
static int wrap_lines(gfx_font *ft, int w, const char *t, const char **starts, int *lens, int maxl)
{
    const char *p = t;
    int n = 0;
    if (w < 8) w = 8;
    while (*p && n < maxl) {
        int best = 0, m = 0;
        for (;;) {
            int e = m;
            if (!p[m] || p[m] == '\n') { best = m; break; }
            while (p[e] == ' ') e++;
            while (p[e] && p[e] != ' ' && p[e] != '\n') e++;
            if (wrap_fits(ft, p, e, w)) { best = e; m = e; continue; }
            if (best == 0) {                       /* one word wider than the cell: cut it */
                int k = 0;
                while (p[k] && p[k] != '\n') {
                    int nx = k + 1;
                    while (((unsigned char)p[nx] & 0xC0) == 0x80) nx++;
                    if (k > 0 && !wrap_fits(ft, p, nx, w)) break;
                    k = nx;
                    if (p[k] == ' ') break;
                }
                best = k;
            }
            break;
        }
        starts[n] = p;
        lens[n] = best;
        n++;
        p += best;
        while (*p == ' ') p++;
        if (*p == '\n') p++;
    }
    return n;
}

/* phase 3: fit the row height to its wrapped cells (force: also a row sized by hand, and rows
 * without wrapped text go back to the height their text needs). Never lower than the default. */
static void autofit_row(int r, int force)
{
    int c, need = 0, z = zoom_pct(), any = 0;
    char buf[64];
    if (!UF || r < 0 || r >= MAXR) return;
    if (!force && ES->rowman[r]) return;
    for (c = 0; c < MAXC; c++) {
        Cell *x = G[r][c];
        Fmt ef;
        gfx_font *ft;
        int fake, tfh, h;
        const char *t;
        if (!has_content(x)) continue;
        effective_fmt(r, c, &ef);
        ft = cell_font(&ef, &fake);
        tfh = gfx_font_height(ft);
        t = show_formulas && x->isf ? x->raw : cell_text(r, c, buf, sizeof buf);
        if (ef.wrap && !(show_formulas && x->isf)) {
            const char *st[64];
            int ln[64], n = wrap_lines(ft, CW(c) - 8, t, st, ln, 64);
            h = (n > 0 ? n : 1) * tfh + 6;
            any = 1;
        } else {
            h = tfh + 6;
        }
        if (h > need) need = h;
    }
    if (!any && !force) return;
    need = (need * 100 + z - 1) / z;
    if (need < DEF_RH) need = DEF_RH;
    if (need > 400) need = 400;
    rowh[r] = need;
    if (force) ES->rowman[r] = 0;
}

/* draws wrapped text inside the cell; returns nothing */
static void draw_wrapped(gfx_font *ft, int x, int y, int w, int h, const char *t, const Fmt *f, uint32_t col, int fake, int tfh)
{
    char line[512];
    int lines, k, total;
    const char *starts[64];
    int lens[64];
    lines = wrap_lines(ft, w - 8, t, starts, lens, 64);
    total = lines * tfh;

    {
        int ty = f->valign == VA_TOP ? y + 2 : f->valign == VA_MIDDLE ? y + (h - total) / 2 : y + h - total - 3;
        if (ty < y + 1) ty = y + 1;
        for (k = 0; k < lines; k++) {
            int lw, tx, n = lens[k] < (int)sizeof line - 1 ? lens[k] : (int)sizeof line - 1;
            memcpy(line, starts[k], (size_t)n);
            line[n] = 0;
            lw = gfx_text_width(ft, line);
            tx = f->halign == HA_CENTER ? x + (w - lw) / 2 : f->halign == HA_RIGHT ? x + w - 4 - lw : x + 4;
            text_styled(ft, tx, ty + k * tfh, line, col, fake, f->und, tfh);
        }
    }
}

static void draw_grid(void)
{
    int i, j, r1, c1, r2, c2, x, y;
    char buf[64];
    uint32_t hdrsel_txt = C_CUR;
    sel_range(&r1, &c1, &r2, &c2);
    grid_layout();
    gfx_fill_rect(U.s, gx0, gy0, gw, gh, GFX_WHITE);
    gfx_set_clip(U.s, gx0, gy0, gw, gh);
    /* grid lines */
    if (!ES->nogrid) {
        for (j = 0; j < vcn; j++) gfx_vline(U.s, vcx[j] + vcw[j] - 1, gy0, gh, C_GRID);
        for (i = 0; i < vrn; i++) gfx_hline(U.s, gx0, vry[i] + vrh[i] - 1, gw, C_GRID);
    }
    /* fills */
    for (i = 0; i < vrn; i++)
        for (j = 0; j < vcn; j++) {
            Fmt ef;
            if (!G[vri[i]][vci[j]] && !(ES->nanch && occupied(vri[i], vci[j]))) continue;
            effective_fmt(vri[i], vci[j], &ef);

            if (ef.bg) gfx_fill_rect(U.s, vcx[j], vry[i], vcw[j], vrh[i], rgb_of(ef.bg));
        }
    /* contents */
    for (i = 0; i < vrn; i++) {
        int r = vri[i];
        y = vry[i];
        for (j = 0; j < vcn; j++) {
            int c = vci[j], cw = vcw[j], h = vrh[i], fake, tfh, tw, tx, ty, clipw = cw, ha, k;
            Cell *cl = G[r][c];
            const char *t;
            Fmt ef;
            gfx_font *ft;
            uint32_t col;
            static Cell spc;                   /* phase 3: a value spilled into this cell */
            Val sv;
            x = vcx[j];
            if (editing && r == cr && c == cc) continue;
            if (!has_content(cl)) {
                if (!ES->nanch || !spill_lookup(r, c, &sv, 0, NULL, NULL)) continue;
                memset(&spc, 0, sizeof spc);
                if (cl) spc.f = cl->f;
                spc.raw = (char *)"";
                spc.v = sv;
                cl = &spc;
            }
            t = show_formulas && cl->isf ? cl->raw : cell_text(r, c, buf, sizeof buf);
            if (!*t) continue;
            effective_fmt(r, c, &ef);
            ft = cell_font(&ef, &fake);
            tfh = gfx_font_height(ft);
            col = ef.fg ? rgb_of(ef.fg) : cl->v.t == V_ERR ? GFX_RGB(190, 30, 30) : C_TEXT;
            if (ef.wrap && !(show_formulas && cl->isf)) {
                gfx_set_clip(U.s, x + 1 > gx0 ? x + 1 : gx0, y + 1, cw - 1, h - 1);
                draw_wrapped(ft, x, y, cw, h, t, &ef, col, fake, tfh);
                gfx_set_clip(U.s, gx0, gy0, gw, gh);
                continue;
            }
            tw = gfx_text_width(ft, t) + fake;
            ha = ef.halign;
            if (ha == HA_GENERAL) {
                if (show_formulas && cl->isf) ha = HA_LEFT;
                else ha = cl->v.t == V_NUM ? HA_RIGHT : (cl->v.t == V_BOOL || cl->v.t == V_ERR) ? HA_CENTER : HA_LEFT;
                if (ha == HA_LEFT)       /* text runs into empty cells on the right (phase 1) */
                    for (k = j + 1; k < vcn && tw + 8 > clipw && !occupied(r, vci[k]) && x + clipw < gx0 + gw; k++) clipw += vcw[k];
            } else if (ha == HA_LEFT && cl->v.t == V_STR) {
                for (k = j + 1; k < vcn && tw + 8 > clipw && !occupied(r, vci[k]) && x + clipw < gx0 + gw; k++) clipw += vcw[k];
            }
            tx = ha == HA_RIGHT ? x + cw - 4 - tw : ha == HA_CENTER ? x + (cw - tw) / 2 : x + 4;
            if (ef.valign == VA_TOP) ty = y + 2;
            else if (ef.valign == VA_MIDDLE) ty = y + (h - tfh) / 2;
            else { ty = y + (h - tfh) / 2; if (h - tfh - 3 > (h - tfh) / 2) ty = y + h - tfh - 3; }
            {
                int cx0 = x + 1 > gx0 ? x + 1 : gx0, cx1 = x + (clipw < gw ? clipw : gw);
                if (cx1 > gx0 + gw) cx1 = gx0 + gw;
                if (cx1 - cx0 > 0) {
                    gfx_set_clip(U.s, cx0, y + 1, cx1 - cx0 - 1 > 0 ? cx1 - cx0 - 1 : 1, h - 1);
                    text_styled(ft, tx, ty, t, col, fake, ef.und, tfh);
                }
            }
            gfx_set_clip(U.s, gx0, gy0, gw, gh);
        }
    }
    /* borders */
    for (i = 0; i < vrn; i++)
        for (j = 0; j < vcn; j++) {
            Cell *cl = G[vri[i]][vci[j]];
            int b, th, x0 = vcx[j] - 1, y0 = vry[i] - 1, x1 = vcx[j] + vcw[j] - 1, y1 = vry[i] + vrh[i] - 1;
            if (!cl || !cl->f.border) continue;
            b = cl->f.border;
            th = (b & BD_THICK) ? 2 : 1;
            if (b & BD_TOP) gfx_fill_rect(U.s, x0, y0, x1 - x0 + 1, th, C_TEXT);
            if (b & BD_BOTTOM) gfx_fill_rect(U.s, x0, y1 - th + 1, x1 - x0 + 1, th, C_TEXT);
            if (b & BD_LEFT) gfx_fill_rect(U.s, x0, y0, th, y1 - y0 + 1, C_TEXT);
            if (b & BD_RIGHT) gfx_fill_rect(U.s, x1 - th + 1, y0, th, y1 - y0 + 1, C_TEXT);
        }
    /* phase 3: a thin blue frame around the spill block the active cell belongs to (as in Excel) */
    {
        Val sv;
        int sr = -1, sc = -1;
        Cell *a = G[cr][cc];
        if (a && a->isf && a->sp) { sr = cr; sc = cc; }
        else if (!has_content(a) && ES->nanch) spill_lookup(cr, cc, &sv, 0, &sr, &sc);
        if (sr >= 0 && G[sr][sc] && G[sr][sc]->sp) {
            int r2s = sr + G[sr][sc]->sp_rows - 1, c2s = sc + G[sr][sc]->sp_cols - 1;
            int xa = col_left(sc), xb = col_left(c2s) + CW(c2s), ya = row_top(sr), yb = row_top(r2s) + RH(r2s);
            gfx_rect(U.s, xa - 1, ya - 1, xb - xa + 1, yb - ya + 1, GFX_RGB(70, 130, 230));
        }
    }
    /* frozen pane lines */
    if (ES->frz_c) gfx_vline(U.s, gx0 + frozen_w() - 1, gy0, gh, GFX_RGB(120, 120, 120));
    if (ES->frz_r) gfx_hline(U.s, gx0, gy0 + frozen_h() - 1, gw, GFX_RGB(120, 120, 120));
    /* selection */
    if (r1 != r2 || c1 != c2) {
        for (i = 0; i < vrn; i++) {
            if (vri[i] < r1 || vri[i] > r2) continue;
            for (j = 0; j < vcn; j++)
                if (vci[j] >= c1 && vci[j] <= c2 && !(vri[i] == cr && vci[j] == cc))
                    gfx_fill_rect_alpha(U.s, vcx[j], vry[i], vcw[j] - 1, vrh[i] - 1, GFX_RGBA(60, 120, 230, 55));
        }
        /* outline of the selection */
        {
            int xa = col_left(c1), xb = col_left(c2) + CW(c2), ya = row_top(r1), yb = row_top(r2) + RH(r2);
            gfx_rect(U.s, xa - 1, ya - 1, xb - xa + 1, yb - ya + 1, C_CUR);
            gfx_rect(U.s, xa, ya, xb - xa - 1, yb - ya - 1, C_CUR);
        }
    }
    /* active cell */
    {
        int ax = col_left(cc), ay = row_top(cr), aw = CW(cc), ah = RH(cr);
        if (editing && strchr(ebuf, '\n')) {
            /* phase 3: text with line breaks (Alt+Enter) is edited on several lines */
            int st[64], nl = 0, k, tw = 0, ew, lh, cl = 0;
            st[nl++] = 0;
            for (k = 0; ebuf[k] && nl < 64; k++) if (ebuf[k] == '\n') st[nl++] = k + 1;
            for (k = 0; k < nl; k++) {
                int e = k + 1 < nl ? st[k + 1] - 1 : (int)strlen(ebuf), wdt = sub_w(ebuf, st[k], e);
                if (wdt > tw) tw = wdt;
                if (ecur >= st[k] && ecur <= e) cl = k;
            }
            tw += 12;
            ew = aw > tw ? aw : tw;
            if (ax + ew > gx0 + gw) ew = gx0 + gw - ax;
            lh = nl * fh + 4;
            if (ah < lh) ah = lh;
            if (ay + ah > gy0 + gh) ah = gy0 + gh - ay;
            gfx_fill_rect(U.s, ax, ay, ew, ah, GFX_WHITE);
            gfx_set_clip(U.s, ax + 1, ay + 1, ew - 2, ah - 2);
            for (k = 0; k < nl; k++) {
                char line[EBUF + 4];
                int e = k + 1 < nl ? st[k + 1] - 1 : (int)strlen(ebuf);
                snprintf(line, sizeof line, "%.*s", e - st[k], ebuf + st[k]);
                gfx_text(U.s, UF, ax + 3, ay + 2 + k * fh, line, C_TEXT);
            }
            if (U.blink) gfx_fill_rect(U.s, ax + 3 + sub_w(ebuf, st[cl], ecur), ay + 2 + cl * fh, 1, fh, C_TEXT);
            gfx_set_clip(U.s, gx0, gy0, gw, gh);
            gfx_rect(U.s, ax - 1, ay - 1, ew + 1, ah + 1, C_CUR);
            gfx_rect(U.s, ax, ay, ew - 1, ah - 1, C_CUR);
        } else if (editing) {
            int tw = txt_w(ebuf) + 12, ew = aw > tw ? aw : tw;
            if (ax + ew > gx0 + gw) ew = gx0 + gw - ax;
            if (ah < fh + 4) ah = fh + 4;
            gfx_fill_rect(U.s, ax, ay, ew, ah, GFX_WHITE);
            gfx_set_clip(U.s, ax + 1, ay + 1, ew - 2, ah - 2);
            gfx_text(U.s, UF, ax + 3, ay + (ah - fh) / 2, ebuf, C_TEXT);
            if (U.blink) gfx_fill_rect(U.s, ax + 3 + sub_w(ebuf, 0, ecur), ay + (ah - fh) / 2, 1, fh, C_TEXT);
            gfx_set_clip(U.s, gx0, gy0, gw, gh);
            gfx_rect(U.s, ax - 1, ay - 1, ew + 1, ah + 1, C_CUR);
            gfx_rect(U.s, ax, ay, ew - 1, ah - 1, C_CUR);
        } else {
            gfx_rect(U.s, ax - 1, ay - 1, aw + 1, ah + 1, C_CUR);
            gfx_rect(U.s, ax, ay, aw - 1, ah - 1, C_CUR);
        }
        /* fill handle: the small square at the bottom right of the selection */
        if (!editing) {
            int hx = col_left(c2) + CW(c2), hy = row_top(r2) + RH(r2);
            gfx_fill_rect(U.s, hx - 4, hy - 4, 7, 7, GFX_WHITE);
            gfx_fill_rect(U.s, hx - 3, hy - 3, 5, 5, C_CUR);
        }
    }
    gfx_reset_clip(U.s);
    if (!show_headings) return;
    /* headers */
    gfx_fill_rect(U.s, 0, hdr_y, gx0, colhdr_h, C_HDR);
    gfx_rect(U.s, 0, hdr_y, gx0, colhdr_h, C_GRID);
    gfx_fill_triangle(U.s, gx0 - 4, hdr_y + colhdr_h - 4, gx0 - 4, hdr_y + 6, gx0 - 14, hdr_y + colhdr_h - 4, GFX_RGB(180, 180, 180));
    gfx_fill_rect(U.s, gx0, hdr_y, gw, colhdr_h, C_HDR);
    for (j = 0; j < vcn; j++) {
        char nm[8];
        int c = vci[j], sel = c >= c1 && c <= c2, w = vcw[j];
        x = vcx[j];
        if (x + w > gx0 + gw) w = gx0 + gw - x;
        gfx_fill_rect(U.s, x, hdr_y, w, colhdr_h, sel ? C_HDRSEL : C_HDR);
        gfx_rect(U.s, x, hdr_y, vcw[j] < w ? vcw[j] : w, colhdr_h, C_GRID);
        if (sel) gfx_fill_rect(U.s, x, hdr_y + colhdr_h - 2, w, 2, hdrsel_txt);
        col_name(c, nm);
        gfx_set_clip(U.s, x, hdr_y, w, colhdr_h);
        draw_label_center(x, hdr_y, vcw[j], colhdr_h, nm);
        gfx_reset_clip(U.s);
    }
    gfx_fill_rect(U.s, 0, gy0, gx0, gh, C_HDR);
    for (i = 0; i < vrn; i++) {
        char nm[16];
        int r = vri[i], sel = r >= r1 && r <= r2, h = vrh[i];
        y = vry[i];
        if (y + h > gy0 + gh) h = gy0 + gh - y;
        gfx_fill_rect(U.s, 0, y, gx0, h, sel ? C_HDRSEL : C_HDR);
        gfx_rect(U.s, 0, y, gx0, h, C_GRID);
        if (sel) gfx_fill_rect(U.s, gx0 - 2, y, 2, h, hdrsel_txt);
        snprintf(nm, sizeof(nm), "%d", r + 1);
        gfx_set_clip(U.s, 0, y, gx0, h);
        draw_label_center(0, y, gx0, vrh[i], nm);
        gfx_reset_clip(U.s);
    }
}

/* break s into display lines of the expanded formula bar: starts[] gets byte offsets */
static int bar_lines(const char *s, int w, int *starts, int maxl)
{
    int n = 0, i = 0, len = (int)strlen(s);
    starts[n++] = 0;
    while (i < len && n < maxl) {
        int j = i, last = i;
        while (j < len && s[j] != '\n' && sub_w(s, i, u8_next(s, j)) <= w) { last = u8_next(s, j); j = last; }
        if (j < len && s[j] == '\n') last = j + 1;          /* phase 3: a line break in the cell */
        else if (last == i) last = u8_next(s, i);
        if (last >= len && !(last == len && s[len - 1] == '\n')) break;
        starts[n++] = last;
        i = last;
    }
    return n;
}

/* name box and formula bar */
static int bar_btn_x;                    /* x of the cancel / enter / fx buttons */

static void draw_bar(void)
{
    char nm[48], nm2[16];
    int r1, c1, r2, c2, fy, fhgt;
    if (!show_fbar) { name_w = field_w = 0; return; }
    sel_range(&r1, &c1, &r2, &c2);
    gfx_fill_rect(U.s, 0, bar_y, U.w, bar_h, C_TABBG);
    name_x = 6;
    name_w = 110;
    bar_btn_x = name_x + name_w + 10;
    field_x = bar_btn_x + 3 * 26 + 8;
    field_w = U.w - field_x - 30;
    fy = bar_y + 3;
    fhgt = bar_h - 6;
    /* name box with its drop-down arrow */
    gfx_fill_rect(U.s, name_x, fy, name_w, BAR_H - 6, C_PAPER);
    gfx_rect(U.s, name_x, fy, name_w, BAR_H - 6, GFX_RGB(190, 190, 190));
    cell_name(r1, c1, nm);
    if (r1 != r2 || c1 != c2) { cell_name(r2, c2, nm2); strcat(nm, ":"); strcat(nm, nm2); }
    gfx_set_clip(U.s, name_x + 1, fy + 1, name_w - 18, BAR_H - 8);
    gfx_text(U.s, UF, name_x + 6, fy + (BAR_H - 6 - fh) / 2, nm, C_TEXT);
    gfx_reset_clip(U.s);
    btn_face(name_x + name_w - 16, fy + 1, 15, BAR_H - 8, 0);
    small_arrow(name_x + name_w - 12, fy + 9, C_ICON);
    gfx_vline(U.s, bar_btn_x - 4, fy + 3, BAR_H - 12, C_RIBLINE);
    /* cancel, enter, fx */
    {
        int bx = bar_btn_x, by = fy, en = editing;
        uint32_t c1c = en ? C_RED : GFX_RGB(180, 180, 180), c2c = en ? C_GREEN : GFX_RGB(180, 180, 180);
        btn_face(bx, by, 24, BAR_H - 6, 0);
        aa_gline(U.s, bx + 7, by + 6, bx + 16, by + 15, c1c); aa_gline(U.s, bx + 16, by + 6, bx + 7, by + 15, c1c);
        btn_face(bx + 26, by, 24, BAR_H - 6, 0);
        aa_gline(U.s, bx + 32, by + 11, bx + 36, by + 15, c2c); aa_gline(U.s, bx + 36, by + 15, bx + 44, by + 6, c2c);
        btn_face(bx + 52, by, 24, BAR_H - 6, 0);
        gfx_text(U.s, UF, bx + 57, by + (BAR_H - 6 - fh) / 2, "fx", C_TEXT);
        set_tip(bx, by, 24, BAR_H - 6, "Cancel the edit (Esc)");
        set_tip(bx + 26, by, 24, BAR_H - 6, "Enter the edit");
        set_tip(bx + 52, by, 24, BAR_H - 6, "Insert a function");
    }
    /* the formula field */
    gfx_fill_rect(U.s, field_x, fy, field_w, fhgt, C_PAPER);
    gfx_rect(U.s, field_x, fy, field_w, fhgt, GFX_RGB(190, 190, 190));
    gfx_set_clip(U.s, field_x + 1, fy + 1, field_w - 2, fhgt - 2);
    if (bar_expanded) {
        const char *s = editing ? ebuf : raw_of(cr, cc);
        int starts[64], n = bar_lines(s, field_w - 14, starts, 64), k, cl = 0;
        for (k = 0; k < n; k++) {
            char line[EBUF + 4];
            int e = k + 1 < n ? starts[k + 1] : (int)strlen(s);
            snprintf(line, sizeof line, "%.*s", e - starts[k], s + starts[k]);
            if (line[0] && line[strlen(line) - 1] == '\n') line[strlen(line) - 1] = 0;
            gfx_text(U.s, UF, field_x + 5, fy + 3 + k * fh, line, C_TEXT);
            if (editing && ecur >= starts[k] && (ecur < e || k == n - 1)) cl = k;
        }
        if (editing && U.blink) gfx_fill_rect(U.s, field_x + 5 + sub_w(s, starts[cl], ecur), fy + 3 + cl * fh, 1, fh, C_TEXT);
    } else if (editing) {
        if (ecur < bar_off) bar_off = ecur;
        while (bar_off < ecur && sub_w(ebuf, bar_off, ecur) > field_w - 16) bar_off = u8_next(ebuf, bar_off);
        gfx_text(U.s, UF, field_x + 5, fy + (BAR_H - 6 - fh) / 2, ebuf + bar_off, C_TEXT);
        if (U.blink) gfx_fill_rect(U.s, field_x + 5 + sub_w(ebuf, bar_off, ecur), fy + (BAR_H - 6 - fh) / 2, 1, fh, C_TEXT);
    } else {
        char one[EBUF + 4], *q;
        uint32_t tc = C_TEXT;
        int sr = -1, sc = -1;
        Val sv;
        snprintf(one, sizeof one, "%s", raw_of(cr, cc));
        if (!one[0] && ES->nanch && spill_lookup(cr, cc, &sv, 0, &sr, &sc)) {   /* phase 3: a spilled cell shows */
            snprintf(one, sizeof one, "%s", raw_of(sr, sc));                     /* its formula, greyed (as Excel) */
            tc = GFX_RGB(150, 150, 150);
        }
        for (q = one; *q; q++) if (*q == '\n') *q = ' ';     /* phase 3: line breaks shown as spaces */
        gfx_text(U.s, UF, field_x + 5, fy + (BAR_H - 6 - fh) / 2, one, tc);
    }
    gfx_reset_clip(U.s);
    /* expand / collapse the formula bar */
    {
        int ex = field_x + field_w + 6;
        btn_face(ex, fy, 18, BAR_H - 6, 0);
        if (bar_expanded) { aa_gline(U.s, ex + 5, fy + 13, ex + 9, fy + 9, C_ICON); aa_gline(U.s, ex + 9, fy + 9, ex + 13, fy + 13, C_ICON); }
        else small_arrow(ex + 6, fy + 9, C_ICON);
        set_tip(ex, fy, 18, BAR_H - 6, bar_expanded ? "Collapse the formula bar" : "Expand the formula bar");
    }
}

/* horizontal scroll bar */
static int hs_drag, hs_off;

static void hscroll(int x, int y, int w, int h)
{
    const struct ui_theme *t = ui_theme_get();
    int page = vis_c > 0 ? vis_c : 1, range = MAXC - page, tw, tx;
    if (w < 30) return;
    if (range < 1) range = 1;
    tw = w * page / MAXC;
    if (tw < 24) tw = 24;
    tx = x + (w - tw) * scroll_c / range;
    if (tx > x + w - tw) tx = x + w - tw;
    ui_panel(U.s, x, y, w, h, t->face, 0);
    ui_button(U.s, tx, y, tw, h, "", hs_drag ? UI_DOWN : ui_hover(&U, tx, y, tw, h) ? UI_HOVER : UI_NORMAL);
    if (U.pressed && ui_hover(&U, x, y, w, h)) {
        if (U.mx >= tx && U.mx < tx + tw) { hs_drag = 1; hs_off = U.mx - tx; }
        else scroll_c += U.mx < tx ? -page : page;
    }
    if (hs_drag) {
        if (U.buttons & GFX_BUTTON_LEFT) {
            int p = U.mx - hs_off - x;
            scroll_c = (w - tw) > 0 ? p * range / (w - tw) : 0;
        } else hs_drag = 0;
    }
    if (scroll_c < 0) scroll_c = 0;
    if (scroll_c > MAXC - 1) scroll_c = MAXC - 1;
}

/* ---------- sheet bar: tab navigation, sheet tabs, new sheet, splitter, scroll bar ---------- */

static int tab_first, tabs_w = 460, split_drag, split_off;

static void sheet_bar(void)
{
    int y = U.h - STATUS_H - SHEETBAR_H, x, i, end, lastvis = -1;
    gfx_fill_rect(U.s, 0, y, U.w, SHEETBAR_H, C_TABBG);
    gfx_hline(U.s, 0, y, U.w, C_RIBLINE);
    if (tabs_w > U.w - 200) tabs_w = U.w - 200;
    if (tabs_w < 140) tabs_w = 140;
    /* previous / next */
    btn_face(4, y + 3, 22, 20, 0);
    aa_gline(U.s, 17, y + 8, 12, y + 13, tab_first > 0 ? C_ICON : C_GRID); aa_gline(U.s, 12, y + 13, 17, y + 18, tab_first > 0 ? C_ICON : C_GRID);
    btn_face(28, y + 3, 22, 20, 0);
    aa_gline(U.s, 36, y + 8, 41, y + 13, C_ICON); aa_gline(U.s, 41, y + 13, 36, y + 18, C_ICON);
    set_tip(4, y + 3, 22, 20, "Scroll the sheet tabs left");
    set_tip(28, y + 3, 22, 20, "Scroll the sheet tabs right");
    if (hit(4, y + 3, 22, 20) && tab_first > 0) tab_first--;
    /* tabs */
    if (cur_sh < tab_first) tab_first = cur_sh;
    for (;;) {                                   /* make the active tab visible */
        int w = 0;
        for (i = tab_first; i <= cur_sh && i < nsheets; i++) w += txt_w(SH[i]->name) + 26;
        if (w <= tabs_w - 34 || tab_first >= cur_sh) break;
        tab_first++;
    }
    x = 56;
    end = 56 + tabs_w - 34;
    for (i = tab_first; i < nsheets; i++) {
        int w = txt_w(SH[i]->name) + 26, on = i == cur_sh;
        if (x + w > end) break;
        lastvis = i;
        if (on) gfx_fill_rect(U.s, x, y + 1, w, SHEETBAR_H - 3, C_PAPER);
        else if (ui_hover(&U, x, y, w, SHEETBAR_H)) gfx_fill_rect(U.s, x, y + 2, w, SHEETBAR_H - 4, C_HOVER);
        if (SH[i]->tabcol) gfx_fill_rect(U.s, x + 2, y + SHEETBAR_H - (on ? 5 : 7), w - 4, on ? 2 : 4, rgb_of(SH[i]->tabcol));
        gfx_text(U.s, UF, x + 13, y + (SHEETBAR_H - fh) / 2, SH[i]->name, on ? C_GREEN : C_TEXT);
        if (on) { gfx_text(U.s, UF, x + 14, y + (SHEETBAR_H - fh) / 2, SH[i]->name, C_GREEN); gfx_fill_rect(U.s, x + 8, y + SHEETBAR_H - 4, w - 16, 2, C_GREEN); }
        gfx_vline(U.s, x + w, y + 6, SHEETBAR_H - 12, C_RIBLINE);
        if (hit(x, y, w, SHEETBAR_H)) {
            sheet_go(i);
            if (U.dclick && i == cur_sh) do_action(M_SH_RENAME);
        }
        if (U.rpressed && ui_hover(&U, x, y, w, SHEETBAR_H)) {
            sheet_go(i);
            U.rpressed = 0;
            do_action(M_SH_MENU);
        }
        x += w + 1;
    }
    if (hit(28, y + 3, 22, 20) && lastvis < nsheets - 1) tab_first++;
    /* new sheet */
    btn_face(x + 6, y + 3, 24, 20, 0);
    aa_gline(U.s, x + 12, y + 13, x + 24, y + 13, C_ICON);
    aa_gline(U.s, x + 18, y + 7, x + 18, y + 19, C_ICON);
    set_tip(x + 6, y + 3, 24, 20, "New sheet (F11)");
    if (hit(x + 6, y + 3, 24, 20)) do_action(M_INSSHEET);
    /* splitter between the tabs and the scroll bar */
    x = 56 + tabs_w;
    gfx_fill_rect(U.s, x - 1, y + 8, 2, 2, C_ICON); gfx_fill_rect(U.s, x - 1, y + 12, 2, 2, C_ICON); gfx_fill_rect(U.s, x - 1, y + 16, 2, 2, C_ICON);
    set_tip(x - 4, y, 8, SHEETBAR_H, "Drag to give the tabs more or less room");
    if (hit(x - 4, y, 8, SHEETBAR_H)) { split_drag = 1; split_off = U.mx - tabs_w; }
    if (split_drag) {
        if (U.buttons & GFX_BUTTON_LEFT) tabs_w = U.mx - split_off;
        else split_drag = 0;
    }
    hscroll(x + 6, y + 5, U.w - VS_W - x - 8, HS_H);
}

/* ---------- status bar: mode, messages, Sum / Average / Count, view, zoom ---------- */

static void status_bar(void)
{
    int W = U.w, y = U.h - STATUS_H, rx, z;
    char st[900], nm[32], stats[160] = "";
    const char *mode = editing ? (point_mode() ? "Point" : edit_mode == 1 ? "Enter" : "Edit") : "Ready";
    int r1, c1, r2, c2;
    sel_range(&r1, &c1, &r2, &c2);
    cell_name(cr, cc, nm);
    snprintf(st, sizeof(st), "%s  |  %s  |  %s%s%s%s", mode, nm, modified ? "modified  |  " : "", circ_found ? "circular reference  |  " : "",
             painter_on ? "Format Painter  |  " : "", tip[0] ? tip : status_msg);
    if (r1 != r2 || c1 != c2) {
        char sel[64];
        int r, c;
        long cnt = 0, num = 0;
        double sum = 0;
        snprintf(sel, sizeof(sel), "%d x %d cells  |  ", r2 - r1 + 1, c2 - c1 + 1);
        memmove(st + strlen(sel), st, strlen(st) + 1);
        memcpy(st, sel, strlen(sel));
        for (r = r1; r <= r2; r++)
            for (c = c1; c <= c2; c++) {
                Val xv;
                if (!disp_val(r, c, &xv)) continue;     /* phase 3: spilled values count too */
                cnt++;
                if (xv.t == V_NUM) { num++; sum += xv.n; }
            }

        if (num) {
            char a[40], s[40];
            fmt_number(sum / (double)num, 0, a, sizeof a);
            fmt_number(sum, 0, s, sizeof s);
            snprintf(stats, sizeof stats, "Average: %s    Count: %ld    Sum: %s", a, cnt, s);
        } else if (cnt > 1) snprintf(stats, sizeof stats, "Count: %ld", cnt);
    }
    ui_statusbar(U.s, 0, y, W, STATUS_H, st);
    /* right side: zoom percent, +, slider, -, normal view */
    z = zoom_pct();
    rx = W - 50;
    {
        char zt[8];
        snprintf(zt, sizeof zt, "%d%%", z);
        gfx_fill_rect(U.s, rx - 270, y + 2, 320, STATUS_H - 4, ui_theme_get()->face);
        btn_face(rx, y + 2, 46, STATUS_H - 4, 0);
        gfx_text(U.s, UF, rx + 6, y + (STATUS_H - fh) / 2, zt, ui_theme_get()->text);
        set_tip(rx, y, 46, STATUS_H, "Zoom");
        if (hit(rx, y, 46, STATUS_H)) do_action(M_ZOOMMENU);
        rx -= 22;
        btn_face(rx, y + 3, 18, STATUS_H - 6, 0);
        gfx_text(U.s, UF, rx + 5, y + (STATUS_H - fh) / 2, "+", ui_theme_get()->text);
        if (hit(rx, y, 18, STATUS_H)) do_action(M_ZOOMIN);
        rx -= 112;
        {
            int v = z;
            if (ui_do_slider(&U, rx, y + 4, 108, &v, 50, 200)) set_zoom(v);
        }
        rx -= 22;
        btn_face(rx, y + 3, 18, STATUS_H - 6, 0);
        gfx_text(U.s, UF, rx + 6, y + (STATUS_H - fh) / 2, "-", ui_theme_get()->text);
        if (hit(rx, y, 18, STATUS_H)) do_action(M_ZOOMOUT);
        rx -= 34;
        btn_face(rx, y + 2, 26, STATUS_H - 4, 1);
        draw_icon(I_GRID, rx + 5, y + 4, 16);
        set_tip(rx, y, 26, STATUS_H, "Normal view");
    }
    if (stats[0]) {
        int sw = txt_w(stats);
        gfx_fill_rect(U.s, rx - sw - 24, y + 2, sw + 20, STATUS_H - 4, ui_theme_get()->face);
        gfx_text(U.s, UF, rx - sw - 14, y + (STATUS_H - fh) / 2, stats, ui_theme_get()->text);
    }
}

/* ---------- mouse ---------- */

enum { D_NONE, D_CELLS, D_COLS, D_ROWS, D_RESIZE_COL, D_RESIZE_ROW, D_FILL };
static int drag, drag_idx, drag_start, drag_size0;
static int fill_r2, fill_c2;          /* fill handle target */

static int border_col(int mx)
{
    int j;
    for (j = 0; j < vcn; j++) {
        int x = vcx[j] + vcw[j];
        if (mx >= x - 3 && mx <= x + 2) return vci[j];
    }
    return -1;
}

static int border_row(int my)
{
    int i;
    for (i = 0; i < vrn; i++) {
        int y = vry[i] + vrh[i];
        if (my >= y - 3 && my <= y + 2) return vri[i];
    }
    return -1;
}

static int in_selection(int r, int c)
{
    int r1, c1, r2, c2;
    sel_range(&r1, &c1, &r2, &c2);
    return r >= r1 && r <= r2 && c >= c1 && c <= c2;
}

/* ধাপ ৩৭ঠ: ডান-ক্লিকের মেনু ফ্রেমের শেষে খোলে — আগে নতুন বাছাইটা পর্দায় আঁকা হয় */
static const struct ui_menuitem *pend_menu;
static int pend_n, pend_x, pend_y, pend_ready;

static void mouse(void)
{
    int over_grid = ui_hover(&U, gx0, gy0, gw, gh);
    int over_chdr = show_headings && ui_hover(&U, gx0, hdr_y, gw, colhdr_h);
    int over_rhdr = show_headings && ui_hover(&U, 0, gy0, gx0, gh);
    int over_corner = show_headings && ui_hover(&U, 0, hdr_y, gx0, colhdr_h);
    int shift = (U.mods & GFX_MOD_SHIFT) != 0, ctrl = (U.mods & GFX_MOD_CTRL) != 0;
    if (U.wheel && (over_grid || over_rhdr || over_chdr)) {
        if (ctrl) set_zoom(zoom_pct() - U.wheel * 10);          /* Ctrl+wheel zooms */
        else if (shift) scroll_c += U.wheel;
        else scroll_r += U.wheel * 3;
    }
    /* right button: menus */
    if (U.rpressed) {
        int c = col_at_x(U.mx), r = row_at_y(U.my);
        if (over_grid && c >= 0 && r >= 0) {
            edit_commit();
            if (!in_selection(r, c)) set_active(r, c);
            pend_menu = cell_menu; pend_n = NITEMS(cell_menu); pend_x = U.mx; pend_y = U.my;
        } else if (over_chdr && c >= 0) {
            int r1, c1, r2, c2;
            edit_commit();
            sel_range(&r1, &c1, &r2, &c2);
            if (!(c >= c1 && c <= c2 && r1 == 0 && r2 == MAXR - 1)) { ac = c; cc = c; cr = first_sr(); ar = 0; er = MAXR - 1; ec = c; }
            pend_menu = col_menu; pend_n = NITEMS(col_menu); pend_x = U.mx; pend_y = U.my;
        } else if (over_rhdr && r >= 0) {
            int r1, c1, r2, c2;
            edit_commit();
            sel_range(&r1, &c1, &r2, &c2);
            if (!(r >= r1 && r <= r2 && c1 == 0 && c2 == MAXC - 1)) { ar = r; cr = r; cc = first_sc(); ac = 0; er = r; ec = MAXC - 1; }
            pend_menu = row_menu; pend_n = NITEMS(row_menu); pend_x = U.mx; pend_y = U.my;
        }
    }
    if (U.pressed) {
        int r1, c1, r2, c2, hx, hy;
        sel_range(&r1, &c1, &r2, &c2);
        hx = col_left(c2) + CW(c2);
        hy = row_top(r2) + RH(r2);
        if (show_fbar && ui_hover(&U, name_x + name_w - 16, bar_y, 16, BAR_H)) {
            do_action(M_NAMEMENU);
        } else if (show_fbar && ui_hover(&U, name_x, bar_y, name_w, BAR_H)) {
            edit_commit();
            goto_dialog();
        } else if (show_fbar && ui_hover(&U, bar_btn_x, bar_y, 24, BAR_H)) {
            edit_cancel();
        } else if (show_fbar && ui_hover(&U, bar_btn_x + 26, bar_y, 24, BAR_H)) {
            edit_commit();
        } else if (show_fbar && ui_hover(&U, bar_btn_x + 52, bar_y, 24, BAR_H)) {
            do_action(M_INSFUNC);
        } else if (show_fbar && ui_hover(&U, field_x + field_w + 6, bar_y, 18, BAR_H)) {
            do_action(M_FBAREXP);
        } else if (show_fbar && ui_hover(&U, field_x, bar_y, field_w, bar_h)) {
            if (!editing) edit_begin(raw_of(cr, cc), 1);
            if (bar_expanded) {
                int starts[64], n = bar_lines(ebuf, field_w - 14, starts, 64), k = (U.my - bar_y - 6) / (fh > 0 ? fh : 16), e;
                if (k < 0) k = 0;
                if (k >= n) k = n - 1;
                e = k + 1 < n ? starts[k + 1] : (int)strlen(ebuf);
                {
                    char line[EBUF + 4];
                    snprintf(line, sizeof line, "%.*s", e - starts[k], ebuf + starts[k]);
                    ecur = starts[k] + caret_from_x(line, field_x + 5, U.mx);
                }
            } else {
                ecur = caret_from_x(ebuf + bar_off, field_x + 5, U.mx) + bar_off;
            }
        } else if (over_corner) {
            edit_commit();
            ar = 0; ac = 0; er = MAXR - 1; ec = MAXC - 1;
        } else if (over_chdr) {
            int bc = border_col(U.mx), c = col_at_x(U.mx);
            edit_commit();
            if (bc >= 0) {
                if (U.dclick) { undo_point(); colw[bc] = autofit_width(bc); }
                else { undo_point(); drag = D_RESIZE_COL; drag_idx = bc; drag_start = U.mx; drag_size0 = colw[bc]; }
            } else if (c >= 0) {
                if (!shift) { ac = c; cc = c; cr = first_sr(); ar = 0; }
                er = MAXR - 1;
                ec = c;
                drag = D_COLS;
            }
        } else if (over_rhdr) {
            int br = border_row(U.my), r = row_at_y(U.my);
            edit_commit();
            if (br >= 0) {
                if (U.dclick) { undo_point(); rowh[br] = DEF_RH; ES->rowman[br] = 0; autofit_row(br, 1); }   /* phase 3: fit the content */
                else { undo_point(); drag = D_RESIZE_ROW; drag_idx = br; drag_start = U.my; drag_size0 = rowh[br]; }
            } else if (r >= 0) {
                if (!shift) { ar = r; cr = r; cc = first_sc(); ac = 0; }
                er = r;
                ec = MAXC - 1;
                drag = D_ROWS;
            }
        } else if (over_grid && !editing && !shift && U.mx >= hx - 5 && U.mx <= hx + 4 && U.my >= hy - 5 && U.my <= hy + 4) {
            drag = D_FILL;                         /* the fill handle */
            fill_r2 = r2;
            fill_c2 = c2;
        } else if (over_grid) {
            int c = col_at_x(U.mx), r = row_at_y(U.my);
            if (c >= 0 && r >= 0) {
                if (editing && point_mode()) {
                    char nm[16];
                    cell_name(r, c, nm);
                    edit_insert(nm, (int)strlen(nm));
                } else {
                    edit_commit();
                    if (shift) { er = r; ec = c; }
                    else set_active(r, c);
                    drag = D_CELLS;
                    if (U.dclick && !shift) edit_begin(raw_of(cr, cc), 1);
                }
            }
        }
    } else if (drag && (U.buttons & GFX_BUTTON_LEFT)) {
        int zp = zoom_pct();
        if (drag == D_CELLS) {
            int c = col_at_x(U.mx), r = row_at_y(U.my);
            if (U.mx >= gx0 + gw) c = first_sc() + vis_c;
            if (U.my >= gy0 + gh) r = first_sr() + vis_r;
            if (U.mx < gx0 && scroll_c > 0) c = first_sc() - 1;
            if (U.my < gy0 && scroll_r > 0) r = first_sr() - 1;
            if (c >= 0 && c < MAXC) ec = c;
            if (r >= 0 && r < MAXR) er = r;
            if (c >= 0 && r >= 0 && !editing) ensure_visible(er, ec);
        } else if (drag == D_FILL) {
            int c = col_at_x(U.mx), r = row_at_y(U.my);
            if (U.my >= gy0 + gh) r = first_sr() + vis_r;
            if (U.mx >= gx0 + gw) c = first_sc() + vis_c;
            if (r >= MAXR) r = MAXR - 1;
            if (c >= MAXC) c = MAXC - 1;
            if (r >= 0) fill_r2 = r;
            if (c >= 0) fill_c2 = c;
            if (r >= 0 && c >= 0) ensure_visible(fill_r2, fill_c2);
        } else if (drag == D_COLS) {
            int c = col_at_x(U.mx);
            if (c >= 0) ec = c;
        } else if (drag == D_ROWS) {
            int r = row_at_y(U.my);
            if (r >= 0) er = r;
        } else if (drag == D_RESIZE_COL) {
            int w = drag_size0 + (U.mx - drag_start) * 100 / zp;
            colw[drag_idx] = w < 20 ? 20 : w > 600 ? 600 : w;
        } else if (drag == D_RESIZE_ROW) {
            int h = drag_size0 + (U.my - drag_start) * 100 / zp;
            rowh[drag_idx] = h < 12 ? 12 : h > 300 ? 300 : h;
            ES->rowman[drag_idx] = 1;
        }
    }
    if (drag == D_FILL) {                          /* show where the fill goes */
        int r1, c1, r2, c2;
        sel_range(&r1, &c1, &r2, &c2);
        if (fill_r2 > r2 || fill_c2 > c2) {
            int down = fill_r2 - r2 >= fill_c2 - c2;
            int tr = down ? fill_r2 : r2, tc = down ? c2 : fill_c2;
            int xa = col_left(c1), xb = col_left(tc) + CW(tc), ya = row_top(r1), yb = row_top(tr) + RH(tr);
            gfx_set_clip(U.s, gx0, gy0, gw, gh);
            gfx_rect(U.s, xa - 1, ya - 1, xb - xa + 1, yb - ya + 1, GFX_RGB(120, 120, 120));
            gfx_reset_clip(U.s);
        }
    }
    if (!(U.buttons & GFX_BUTTON_LEFT)) {
        if (drag == D_FILL) {
            int r1, c1, r2, c2;
            sel_range(&r1, &c1, &r2, &c2);
            if (fill_r2 > r2 || fill_c2 > c2) {
                int down = fill_r2 - r2 >= fill_c2 - c2;
                fill_series(r1, c1, r2, c2, down ? fill_r2 : r2, down ? c2 : fill_c2);
                ar = r1; ac = c1; er = down ? fill_r2 : r2; ec = down ? c2 : fill_c2;
            }
        } else if (drag == D_CELLS && painter_on) {
            int r1, c1, r2, c2, r, c;
            sel_range(&r1, &c1, &r2, &c2);
            undo_point();
            for (r = r1; r <= r2; r++)
                for (c = c1; c <= c2; c++) set_fmt(r, c, &painter_fmt);
            recalc_all();
            painter_on = 0;
            snprintf(status_msg, sizeof(status_msg), "Format painted");
        }
        drag = D_NONE;
    }
}

/* every shortcut of the menus works as a key, as the phase 1 menu bar did */
static int shortcut_action(int key)
{
    int m, i;
    for (m = 0; m < NMENUS; m++)
        for (i = 0; i < menus[m].n; i++)
            if (menus[m].items[i].shortcut && key == ui_shortcut_key(menus[m].items[i].shortcut)) return menus[m].items[i].id;
    for (i = 0; i < NITEMS(extra_keys); i++)
        if (key == ui_shortcut_key(extra_keys[i].shortcut)) return extra_keys[i].id;
    return 0;
}

static void frame(void)
{
    int W = U.w, H = U.h;
    tip[0] = 0;
    palette_input();
    rib_h = ribbon_min ? 0 : RIB_H;
    bar_h = show_fbar ? (bar_expanded ? BAR_H * 3 - 8 : BAR_H) : 0;
    rowhdr_w = show_headings ? ROWHDR_W : 0;
    colhdr_h = show_headings ? COLHDR_H : 0;
    bar_y = TABS_H + rib_h;
    hdr_y = bar_y + bar_h;
    gx0 = rowhdr_w;
    gy0 = hdr_y + colhdr_h;
    gw = W - VS_W - gx0;
    gh = H - STATUS_H - SHEETBAR_H - gy0;
    if (gw < 40) gw = 40;
    if (gh < 40) gh = 40;
    if (U.key == GFX_KEY_F1) { show_keys(); U.key = 0; }
    if (U.key == GFX_KEY_ESC && painter_on && !editing) { painter_on = 0; U.key = 0; snprintf(status_msg, sizeof(status_msg), "Format Painter off"); }
    if (U.key) {
        int a = shortcut_action(U.key);
        if (a) { U.key = 0; do_action(a); }
    }
    if (U.key) {
        handle_key(U.key, U.mods);
        U.key = 0;
    }
    gfx_fill_rect(U.s, 0, 0, W, H, C_TABBG);
    tab_strip();
    ribbon();
    draw_bar();
    mouse();
    if (scroll_r < 0) scroll_r = 0;
    if (scroll_r > MAXR - 1) scroll_r = MAXR - 1;
    if (scroll_c < 0) scroll_c = 0;
    if (scroll_c > MAXC - 1) scroll_c = MAXC - 1;
    if (follow_cursor) {
        ensure_visible(editing || drag != D_NONE || (er == cr && ec == cc) ? cr : er, editing || (er == cr && ec == cc) ? cc : ec);
        follow_cursor = 0;
    }
    draw_grid();
    {
        int pos = scroll_r, page = vis_r > 0 ? vis_r : 1;
        gfx_fill_rect(U.s, W - VS_W, hdr_y, VS_W, gy0 - hdr_y, C_TABBG);
        if (ui_do_vscroll(&U, W - VS_W, gy0, VS_W, gh, &pos, MAXR, page)) scroll_r = pos;
    }
    sheet_bar();
    status_bar();
    palette_draw();
    /* ধাপ ৩৭ঠ: ডান-ক্লিকের মেনু দুই ফ্রেম পরে — মেনুর পেছনের ছবি ui_run-এর শেষ দেখানো ফ্রেম (last_frame),
     * তাই আগে নতুন বাছাইসহ পুরো ফ্রেম (নামের ঘর, fx সারিও — ওগুলো mouse()-এর আগে আঁকা) দেখানো হোক */
    if (pend_menu) {
        if (pend_ready < 2) {
            pend_ready++;
            ui_redraw(&U);
        } else {
            const struct ui_menuitem *m = pend_menu;
            pend_menu = NULL;
            pend_ready = 0;
            do_action(popup(m, pend_n, pend_x, pend_y));
        }
    }
    /* AutoSave: every 2 minutes while there are changes */
    if (autosave && modified && !editing && !untitled && has_ext(path, ".rsh") && gfx_ticks_ms() - last_autosave > 120000L) {
        last_autosave = gfx_ticks_ms();
        if (save_doc(path) == 0) snprintf(status_msg, sizeof(status_msg), "AutoSaved %s", base_name(path));
    }
}

static void update_title(void)
{
    char t[600];
    snprintf(t, sizeof(t), "%s%s - rozsheets", base_name(path), modified ? " *" : "");
    gfx_set_title(t);
}

int main(int argc, char **argv)
{
    int was_mod = -1;
    char was_path[512] = "";
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        printf("usage: rozsheets [FILE.rsh | FILE.xlsx | FILE.csv]   - spreadsheet\n"
               "       rozsheets -c IN OUT    convert .rsh / .xlsx / .csv to .rsh or .csv (no window)\n"
               "       rozsheets -T           engine self-test (no window)\n");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "-T")) { cli_mode = 1; return self_test(); }
    if (argc > 1 && !strcmp(argv[1], "-c")) {
        if (argc < 4) { fprintf(stderr, "usage: rozsheets -c IN OUT\n"); return 2; }
        cli_mode = 1;
        sheet_reset();
        if (load_doc(argv[2]) < 0) { fprintf(stderr, "rozsheets: cannot open %s\n", argv[2]); return 1; }
        {
            char note[600];
            snprintf(note, sizeof note, "%s", strstr(status_msg, " - ") ? strstr(status_msg, " - ") + 3 : "");
            if (save_doc(argv[3]) < 0) return 1;
            printf("%s -> %s\n", argv[2], argv[3]);
            if (note[0]) printf("%s\n", note);           /* what the import left out */
        }
        return 0;
    }
    if (gfx_init_window("rozsheets", 1120, 760) < 0) {
        perror("rozsheets: no screen");
        return 1;
    }
    UF = gfx_font_ui();
    fh = gfx_font_height(UF);
    sheet_reset();
    new_doc();
    if (argc > 1) {
        if (load_doc(argv[1]) < 0) {
            struct stat st;
            if (stat(argv[1], &st) == 0) {
                char msg[1000];
                snprintf(msg, sizeof(msg), "Cannot open %s%s%s", argv[1], status_msg[0] ? "\n" : "", status_msg);
                ui_msgbox("rozsheets", msg, UI_MB_OK | UI_MB_ERROR);
            } else {
                snprintf(path, sizeof(path), "%s", argv[1]);
                untitled = 0;
                snprintf(status_msg, sizeof(status_msg), "New sheet %s", base_name(path));
            }
        }
    } else {
        snprintf(status_msg, sizeof(status_msg), "F1 keys  |  type to enter data, = for a formula  |  right-click for more");
    }
    ui_init(&U);
    ui_ask_before_close(&U, 1);
    U.tick_ms = 500;                                     /* blinking caret, AutoSave timer */
    while (ui_run(&U)) {
        if (U.closing) {
            edit_commit();
            if (confirm_discard()) { ui_quit(&U); continue; }
            U.closing = 0;
        }
        frame();
        if (modified != was_mod || strcmp(path, was_path)) {
            was_mod = modified;
            snprintf(was_path, sizeof(was_path), "%s", path);
            update_title();
        }
    }
    gfx_quit();
    return 0;
}
