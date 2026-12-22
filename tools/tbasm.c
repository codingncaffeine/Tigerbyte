/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Tigerbyte - tbasm, a small assembler for the SM8521 (SM85CPU).
 *
 * It exists so that test programs for the core can be written as readable
 * source instead of hand-placed bytes. The operand notation is the one the
 * chip's datasheet uses for its addressing modes:
 *
 *   r0-r7              general register
 *   rr0,rr2,...,rr14   general register pair
 *   expr               register file (00h-FFh), the special page (FF00h-FFFFh)
 *                      or a full 16-bit address, chosen by the value
 *   #expr              immediate
 *   @r  (r)+  -(r)  n(r)        through an 8-bit register (memory 00h-FFh)
 *   @rr (rr)+ -(rr) nn(rr)      through a register pair (any address)
 *   @expr  @expr(r)             jump and call through a word in memory
 *
 * Where one statement has more than one encoding, the shortest form that the
 * operand names allow is used: "mov r1,#5" is the two-byte register form,
 * "mov p0,#5" the two-byte port form, and "mov 14h,#5" the three-byte
 * register-file form.
 *
 * Numbers: 123, 12h, $12, 0x12, 1010b, 'A'. A lone $ is the address of the
 * current statement. Expressions use the usual precedence and parentheses.
 * Directives: org, db, dw, dm, defs, equ, include, end. Mnemonics, registers
 * and symbols are not case sensitive.
 *
 *   tbasm [-o image.bin] [-l listing] [-f fill] [-t] source.asm
 *
 * -t checks the source against itself: every line that ends in a comment of
 * the form ";= 12AB.." must assemble to exactly those bytes.
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXLINE   1024
#define MAXSYMS   8192
#define MAXOPS    8
#define MAXPASSES 12

typedef struct { const char *file; int no; char *text; long addr; int len; } srcline;
typedef struct { char name[64]; long val; int known; int pass_defined; } symbol;

static srcline *lines;
static int      nlines, caplines;
static symbol   syms[MAXSYMS];
static int      nsyms;

static uint8_t  mem[0x10000];
static uint8_t  used[0x10000];
static long     pc;            /* where the next byte goes */
static long     stmt_addr;     /* address of the statement being assembled ($) */
static int      pass;
static int      changed;       /* a symbol moved during this pass */
static int      report;        /* the last pass: print errors */
static int      nerrors;
static const srcline *cur;

/* ---- small helpers ---- */
static int eqi(const char *a, const char *b)
{
   while (*a && *b) { if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0; a++; b++; }
   return *a == *b;
}
static void error(const char *fmt, ...)
{
   va_list va;
   if (!report) return;
   nerrors++;
   fprintf(stderr, "%s:%d: ", cur ? cur->file : "?", cur ? cur->no : 0);
   va_start(va, fmt); vfprintf(stderr, fmt, va); va_end(va);
   fputc('\n', stderr);
}
static char *trim(char *s)
{
   char *e;
   while (isspace((unsigned char)*s)) s++;
   e = s + strlen(s);
   while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
   return s;
}
static void emit(long b)
{
   if (pc < 0 || pc > 0xFFFF) { error("address %lX is outside the 64 KB space", pc); pc++; return; }
   mem[pc] = (uint8_t)b; used[pc] = 1; pc++;
}
static void emit16(long w) { emit((w >> 8) & 0xFF); emit(w & 0xFF); }

/* ---- symbols ---- */
static symbol *find_symbol(const char *name)
{
   for (int i = 0; i < nsyms; i++) if (eqi(syms[i].name, name)) return &syms[i];
   return NULL;
}
static void define_symbol(const char *name, long val, int known)
{
   symbol *s = find_symbol(name);
   if (!s) {
      if (nsyms == MAXSYMS) { error("too many symbols"); return; }
      s = &syms[nsyms++];
      snprintf(s->name, sizeof s->name, "%s", name);
      s->known = 0; s->val = 0; s->pass_defined = 0;
   } else if (s->pass_defined == pass) {
      error("symbol '%s' is defined twice", name);
      return;
   }
   if (s->known != known || s->val != val) changed = 1;
   s->val = val; s->known = known; s->pass_defined = pass;
}

/* The registers the CPU itself owns. Device registers belong in an include. */
static const struct { const char *name; int addr; } CPU_REGS[] = {
   {"ie0",0x10},{"ie1",0x11},{"ir0",0x12},{"ir1",0x13},{"p0",0x14},{"p1",0x15},{"p2",0x16},{"p3",0x17},
   {"sys",0x19},{"ckc",0x1A},{"sph",0x1C},{"spl",0x1D},{"ps0",0x1E},{"ps1",0x1F}
};
#define NCPU_REGS ((int)(sizeof CPU_REGS / sizeof CPU_REGS[0]))

/* ---- expressions ---- */
static const char *ep;
static int         e_known;
static long expr_or(void);

static void skip_ws(void) { while (isspace((unsigned char)*ep)) ep++; }
static long parse_number(void)
{
   char tok[80]; int n = 0; long v = 0; size_t len;
   while (isalnum((unsigned char)*ep) && n < 79) tok[n++] = *ep++;
   tok[n] = 0; len = (size_t)n;
   if (len > 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
      char *end; v = strtol(tok + 2, &end, 16);
      if (*end) error("bad number '%s'", tok);
   } else if (tolower((unsigned char)tok[len - 1]) == 'h') {
      char *end; tok[len - 1] = 0; v = strtol(tok, &end, 16);
      if (*end) error("bad hexadecimal number '%sh'", tok);
   } else if (tolower((unsigned char)tok[len - 1]) == 'b' && strspn(tok, "01") == len - 1) {
      tok[len - 1] = 0; v = strtol(tok, NULL, 2);
   } else {
      char *end; v = strtol(tok, &end, 10);
      if (*end) error("bad number '%s'", tok);
   }
   return v;
}
static long expr_primary(void)
{
   skip_ws();
   if (*ep == '(') { long v; ep++; v = expr_or(); skip_ws(); if (*ep == ')') ep++; else error("missing ')'"); return v; }
   if (*ep == '-') { ep++; return -expr_primary(); }
   if (*ep == '+') { ep++; return expr_primary(); }
   if (*ep == '~') { ep++; return ~expr_primary(); }
   if (*ep == '\'') {
      long v = (unsigned char)ep[1];
      if (!ep[1] || ep[2] != '\'') { error("bad character constant"); ep += strlen(ep); return 0; }
      ep += 3; return v;
   }
   if (*ep == '$') {
      ep++;
      if (isxdigit((unsigned char)*ep)) { char *end; long v = strtol(ep, &end, 16); ep = end; return v; }
      return stmt_addr;
   }
   if (isdigit((unsigned char)*ep)) return parse_number();
   if (isalpha((unsigned char)*ep) || *ep == '_') {
      char name[64]; int n = 0; symbol *s;
      while ((isalnum((unsigned char)*ep) || *ep == '_') && n < 63) name[n++] = *ep++;
      name[n] = 0;
      for (int i = 0; i < NCPU_REGS; i++) if (eqi(name, CPU_REGS[i].name)) return CPU_REGS[i].addr;
      s = find_symbol(name);
      if (!s || !s->known) { e_known = 0; if (pass > 1) error("unknown symbol '%s'", name); return 0; }
      return s->val;
   }
   error("unexpected '%c' in an expression", *ep ? *ep : ' ');
   ep += strlen(ep);
   return 0;
}
static long expr_mul(void)
{
   long v = expr_primary();
   for (;;) {
      skip_ws();
      if (*ep == '*') { ep++; v *= expr_primary(); }
      else if (*ep == '/' || *ep == '%') {
         char o = *ep++; long d = expr_primary();
         if (d == 0) { if (e_known) error("division by zero"); d = 1; }
         v = (o == '/') ? v / d : v % d;
      } else return v;
   }
}
static long expr_add(void)
{
   long v = expr_mul();
   for (;;) {
      skip_ws();
      if (*ep == '+') { ep++; v += expr_mul(); }
      else if (*ep == '-') { ep++; v -= expr_mul(); }
      else return v;
   }
}
static long expr_shift(void)
{
   long v = expr_add();
   for (;;) {
      skip_ws();
      if (ep[0] == '<' && ep[1] == '<') { ep += 2; v <<= expr_add(); }
      else if (ep[0] == '>' && ep[1] == '>') { ep += 2; v >>= expr_add(); }
      else return v;
   }
}
static long expr_and(void) { long v = expr_shift(); for (;;) { skip_ws(); if (*ep == '&') { ep++; v &= expr_shift(); } else return v; } }
static long expr_xor(void) { long v = expr_and();   for (;;) { skip_ws(); if (*ep == '^') { ep++; v ^= expr_and(); }   else return v; } }
static long expr_or(void)  { long v = expr_xor();   for (;;) { skip_ws(); if (*ep == '|') { ep++; v |= expr_xor(); }   else return v; } }

/* Evaluate a whole string. *known is 0 while a symbol in it has no value yet. */
static long eval(const char *s, int *known)
{
   long v;
   ep = s; e_known = 1;
   v = expr_or();
   skip_ws();
   if (*ep) error("unexpected '%s' after an expression", ep);
   if (known) *known = e_known;
   return v;
}

/* ---- operands ---- */
enum {
   O_REG, O_RR, O_IMM, O_EXPR, O_BF,
   O_IND_R, O_INC_R, O_DEC_R, O_IDX_R,          /* @r  (r)+  -(r)  n(r)   */
   O_IND_RR, O_INC_RR, O_DEC_RR, O_IDX_RR,      /* @rr (rr)+ -(rr) nn(rr) */
   O_INDIRECT, O_INDIRECT_IDX                   /* @expr  @expr(r)        */
};
enum { N_NONE, N_PORT, N_PS0 };                 /* an operand spelled as a register name */
typedef struct { int kind; int reg; long val; int known; int named; char text[MAXLINE]; } operand;

/* general register pair address (0,2,..14) <-> its 3-bit number in an opcode */
static const int PAIR_ADDR[8] = { 0, 8, 2, 10, 4, 12, 6, 14 };
static int pair_number(int addr) { for (int i = 0; i < 8; i++) if (PAIR_ADDR[i] == addr) return i; return 0; }

static int is_reg(const char *s, int *n)
{
   if (tolower((unsigned char)s[0]) == 'r' && s[1] >= '0' && s[1] <= '7' && !s[2]) { *n = s[1] - '0'; return 1; }
   return 0;
}
static int is_pair(const char *s, int *addr)
{
   char *end; long v;
   if (tolower((unsigned char)s[0]) != 'r' || tolower((unsigned char)s[1]) != 'r' || !isdigit((unsigned char)s[2])) return 0;
   v = strtol(s + 2, &end, 10);
   if (*end || v < 0 || v > 14 || (v & 1)) return 0;
   *addr = (int)v; return 1;
}
/* If s ends in "(reg)" or "(pair)", cut it off and report which. */
static int split_index(char *s, int *reg, int *is_word)
{
   size_t len = strlen(s); char *open;
   if (len < 4 || s[len - 1] != ')') return 0;
   open = strrchr(s, '(');
   if (!open) return 0;
   s[len - 1] = 0;
   if (is_reg(open + 1, reg))  { *is_word = 0; *open = 0; return 1; }
   if (is_pair(open + 1, reg)) { *is_word = 1; *open = 0; return 1; }
   s[len - 1] = ')';
   return 0;
}
static void parse_operand(const char *src, operand *o)
{
   char buf[MAXLINE]; char *s; int reg, word; size_t len;
   snprintf(buf, sizeof buf, "%s", src);
   s = trim(buf);
   snprintf(o->text, sizeof o->text, "%s", s);
   o->reg = 0; o->val = 0; o->known = 1; o->named = N_NONE;
   len = strlen(s);

   if (s[0] == '#') { o->kind = O_IMM; o->val = eval(s + 1, &o->known); return; }
   if (eqi(s, "bf")) { o->kind = O_BF; return; }
   if (is_reg(s, &o->reg))  { o->kind = O_REG; o->val = o->reg; return; }
   if (is_pair(s, &o->reg)) { o->kind = O_RR;  o->val = o->reg; return; }
   if (s[0] == '@') {
      char *t = trim(s + 1);
      if (is_reg(t, &o->reg))  { o->kind = O_IND_R;  return; }
      if (is_pair(t, &o->reg)) { o->kind = O_IND_RR; return; }
      if (split_index(t, &reg, &word)) {
         if (word) { error("'%s': the index of an indirect jump is an 8-bit register", src); }
         o->kind = O_INDIRECT_IDX; o->reg = reg; o->val = eval(t, &o->known); return;
      }
      o->kind = O_INDIRECT; o->val = eval(t, &o->known); return;
   }
   if (s[0] == '(' && len > 3 && s[len - 1] == '+' && s[len - 2] == ')') {
      char in[MAXLINE]; snprintf(in, sizeof in, "%.*s", (int)(len - 3), s + 1);
      if (is_reg(trim(in), &o->reg))  { o->kind = O_INC_R;  return; }
      if (is_pair(trim(in), &o->reg)) { o->kind = O_INC_RR; return; }
   }
   if (s[0] == '-' && s[1] == '(' && len > 3 && s[len - 1] == ')') {
      char in[MAXLINE]; snprintf(in, sizeof in, "%.*s", (int)(len - 3), s + 2);
      if (is_reg(trim(in), &o->reg))  { o->kind = O_DEC_R;  return; }
      if (is_pair(trim(in), &o->reg)) { o->kind = O_DEC_RR; return; }
   }
   if (split_index(s, &reg, &word) && *trim(s)) {
      o->kind = word ? O_IDX_RR : O_IDX_R; o->reg = reg; o->val = eval(s, &o->known); return;
   }
   snprintf(buf, sizeof buf, "%s", src);            /* split_index may have cut the copy */
   s = trim(buf);
   o->kind = O_EXPR;
   if (eqi(s, "ps0")) o->named = N_PS0;
   else for (int i = 0; i < 8; i++) if (eqi(s, CPU_REGS[i].name)) o->named = N_PORT;
   o->val = eval(s, &o->known);
}

/* How an operand can be used. */
static int as_file(const operand *o, long *v)      /* register file address 00h-FFh */
{
   if (o->kind == O_REG || o->kind == O_RR) { *v = o->reg; return 1; }
   if (o->kind == O_EXPR && o->known && o->val >= 0 && o->val <= 0xFF) { *v = o->val; return 1; }
   return 0;
}
static int is_special_page(const operand *o) { return o->kind == O_EXPR && o->known && o->val >= 0xFF00 && o->val <= 0xFFFF; }
static int is_mem8(const operand *o)
{ return o->kind == O_IND_R || o->kind == O_INC_R || o->kind == O_DEC_R || o->kind == O_IDX_R || is_special_page(o); }
static int is_ptr16(const operand *o)
{ return o->kind == O_IND_RR || o->kind == O_INC_RR || o->kind == O_DEC_RR || o->kind == O_IDX_RR; }
static int is_address(const operand *o) { return o->kind == O_EXPR; }

static long byte_value(const operand *o, const char *what)
{
   if (o->known && (o->val < -128 || o->val > 255)) error("%s %ld does not fit in a byte", what, o->val);
   return o->val & 0xFF;
}
static long word_value(const operand *o, const char *what)
{
   if (o->known && (o->val < -32768 || o->val > 0xFFFF)) error("%s %ld does not fit in a word", what, o->val);
   return o->val & 0xFFFF;
}
static long bit_value(const operand *o)
{
   if (o->kind != O_IMM) { error("the bit number is written #0 to #7"); return 0; }
   if (o->known && (o->val < 0 || o->val > 7)) error("bit number %ld is not 0 to 7", o->val);
   return o->val & 7;
}
/* Mode byte (and displacement) for a byte reached through an 8-bit register. */
static void emit_mem8(const operand *o, int field)
{
   switch (o->kind) {
   case O_IND_R: emit(0x00 | (field << 3) | o->reg); break;
   case O_INC_R: emit(0x40 | (field << 3) | o->reg); break;
   case O_DEC_R: emit(0xC0 | (field << 3) | o->reg); break;
   case O_IDX_R:
      if (o->reg == 0) error("r0 cannot be an index register");
      emit(0x80 | (field << 3) | o->reg); emit(byte_value(o, "displacement")); break;
   default:      emit(0x80 | (field << 3)); emit(o->val & 0xFF); break;       /* special page FFnn */
   }
}
/* Mode byte (and displacement) for a register-pair pointer or a full address. */
static void emit_mem16(const operand *o, int field)
{
   switch (o->kind) {
   case O_IND_RR: emit(0x00 | (field << 3) | pair_number(o->reg)); break;
   case O_INC_RR: emit(0x40 | (field << 3) | pair_number(o->reg)); break;
   case O_DEC_RR: emit(0xC0 | (field << 3) | pair_number(o->reg)); break;
   case O_IDX_RR:
      if (o->reg == 0) error("rr0 cannot be an index register");
      emit(0x80 | (field << 3) | pair_number(o->reg)); emit16(word_value(o, "displacement")); break;
   default:       emit(0x80 | (field << 3)); emit16(word_value(o, "address")); break;
   }
}
/* The last byte of a relative branch: the distance from the next statement. */
static void emit_relative(const operand *o)
{
   long off = o->val - (pc + 1);
   if (o->kind != O_EXPR) { error("'%s' is not a branch target", o->text); off = 0; }
   else if (o->known && (off < -128 || off > 127)) { error("branch target is %ld bytes away (the reach is -128 to 127)", off); off = 0; }
   emit(off & 0xFF);
}

/* ---- instructions ---- */
enum {
   K_PLAIN, K_UNARY, K_ALU, K_MOV, K_MOVW, K_ALUW, K_WORD1, K_BIT, K_BRBIT, K_BTST, K_BMOV, K_BFOP,
   K_MULT, K_DIV, K_MOVM, K_JMP, K_CALL, K_CALS, K_BR, K_DBNZ
};
static const struct { const char *name; int kind; int n; } MNEMONICS[] = {
   {"stop",K_PLAIN,0xF0},{"halt",K_PLAIN,0xF1},{"ret",K_PLAIN,0xF8},{"iret",K_PLAIN,0xF9},
   {"clrc",K_PLAIN,0xFA},{"comc",K_PLAIN,0xFB},{"setc",K_PLAIN,0xFC},{"ei",K_PLAIN,0xFD},
   {"di",K_PLAIN,0xFE},{"nop",K_PLAIN,0xFF},
   {"clr",K_UNARY,0},{"neg",K_UNARY,1},{"com",K_UNARY,2},{"rr",K_UNARY,3},{"rl",K_UNARY,4},{"rrc",K_UNARY,5},
   {"rlc",K_UNARY,6},{"srl",K_UNARY,7},{"inc",K_UNARY,8},{"dec",K_UNARY,9},{"sra",K_UNARY,10},{"sll",K_UNARY,11},
   {"da",K_UNARY,12},{"swap",K_UNARY,13},{"push",K_UNARY,14},{"pop",K_UNARY,15},
   {"cmp",K_ALU,0},{"add",K_ALU,1},{"sub",K_ALU,2},{"adc",K_ALU,3},{"sbc",K_ALU,4},{"and",K_ALU,5},{"or",K_ALU,6},{"xor",K_ALU,7},
   {"cmpw",K_ALUW,0},{"addw",K_ALUW,1},{"subw",K_ALUW,2},{"adcw",K_ALUW,3},{"sbcw",K_ALUW,4},{"andw",K_ALUW,5},{"orw",K_ALUW,6},{"xorw",K_ALUW,7},
   {"mov",K_MOV,0},{"movw",K_MOVW,0},{"movm",K_MOVM,0},
   {"incw",K_WORD1,0x18},{"decw",K_WORD1,0x19},{"pushw",K_WORD1,0x1E},{"popw",K_WORD1,0x1F},{"exts",K_WORD1,0x2C},
   {"bclr",K_BIT,0},{"bset",K_BIT,1},{"bbc",K_BRBIT,0},{"bbs",K_BRBIT,1},{"btst",K_BTST,0},
   {"bmov",K_BMOV,0},{"bcmp",K_BFOP,0},{"band",K_BFOP,1},{"bor",K_BFOP,2},{"bxor",K_BFOP,3},
   {"mult",K_MULT,0},{"div",K_DIV,0},
   {"jmp",K_JMP,0},{"call",K_CALL,0},{"cals",K_CALS,0},{"br",K_BR,0},{"dbnz",K_DBNZ,0}
};
#define NMNEMONICS ((int)(sizeof MNEMONICS / sizeof MNEMONICS[0]))

static const struct { const char *name; int cc; } CONDITIONS[] = {
   {"f",0},{"lt",1},{"le",2},{"ule",3},{"ov",4},{"mi",5},{"z",6},{"c",7},
   {"t",8},{"ge",9},{"gt",10},{"ugt",11},{"nov",12},{"pl",13},{"nz",14},{"nc",15},
   {"eq",6},{"ne",14},{"ult",7},{"uge",15}
};
static int condition(const char *s)
{
   for (size_t i = 0; i < sizeof CONDITIONS / sizeof CONDITIONS[0]; i++) if (eqi(s, CONDITIONS[i].name)) return CONDITIONS[i].cc;
   error("'%s' is not a condition", s);
   return 8;
}
static void bad_operands(const char *mn) { error("'%s' does not take these operands", mn); }

static void assemble(const char *mn, int kind, int n, char **arg, int nargs)
{
   operand o[MAXOPS]; long a, b; int first = 0;

   /* the leading operand of br/jmp may be a condition, which is not an expression */
   if ((kind == K_BR || kind == K_JMP) && nargs == 2) first = 1;
   for (int i = first; i < nargs; i++) parse_operand(arg[i], &o[i]);

   switch (kind) {
   case K_PLAIN:
      if (nargs) bad_operands(mn);
      emit(n); return;

   case K_UNARY:
      if (nargs != 1) break;
      if (as_file(&o[0], &a)) { emit(n); emit(a); return; }
      if (o[0].kind == O_IND_R) { emit(n < 8 ? 0x1A : 0x1B); emit((o[0].reg << 3) | (n & 7)); return; }
      break;

   case K_WORD1:
      if (nargs != 1 || !as_file(&o[0], &a)) break;
      emit(n); emit(a); return;

   case K_ALU:
      if (nargs != 2) break;
      if (o[0].kind == O_REG) {
         int d = o[0].reg;
         if (o[1].kind == O_REG)       { emit(0x10 + n); emit((d << 3) | o[1].reg); return; }
         if (o[1].kind == O_IMM)       { emit(0x50 + n); emit(byte_value(&o[1], "immediate")); emit(d); return; }
         if (as_file(&o[1], &b))       { emit(0x40 + n); emit(b); emit(d); return; }
         if (is_mem8(&o[1]))           { emit(0x20 + n); emit_mem8(&o[1], d); return; }
         if (is_ptr16(&o[1]) || is_address(&o[1])) { emit(0x30 + n); emit_mem16(&o[1], d); return; }
         break;
      }
      if (as_file(&o[0], &a)) {
         if (o[1].kind == O_IMM)       { emit(0x50 + n); emit(byte_value(&o[1], "immediate")); emit(a); return; }
         if (as_file(&o[1], &b))       { emit(0x40 + n); emit(b); emit(a); return; }
         break;
      }
      if (n == 0 && is_mem8(&o[0]) && o[1].kind == O_IMM) {
         emit(0x5A); emit_mem8(&o[0], 0); emit(byte_value(&o[1], "immediate")); return;
      }
      break;

   case K_MOV:
      if (nargs != 2) break;
      if (o[0].kind == O_REG) {
         int d = o[0].reg;
         if (o[1].kind == O_IMM)       { emit(0xC0 + d); emit(byte_value(&o[1], "immediate")); return; }
         if (as_file(&o[1], &b))       { emit(0xB0 + d); emit(b); return; }
         if (is_mem8(&o[1]))           { emit(0x28); emit_mem8(&o[1], d); return; }
         if (is_ptr16(&o[1]) || is_address(&o[1])) { emit(0x38); emit_mem16(&o[1], d); return; }
         break;
      }
      if (as_file(&o[0], &a)) {
         if (o[1].kind == O_REG)       { emit(0xB8 + o[1].reg); emit(a); return; }
         if (o[1].kind == O_IMM) {
            long v = byte_value(&o[1], "immediate");
            if (o[0].named == N_PS0)       { emit(0x2E); emit(v); }
            else if (o[0].named == N_PORT) { emit(0xC8 + (int)(a - 0x10)); emit(v); }
            else                           { emit(0x58); emit(v); emit(a); }
            return;
         }
         if (as_file(&o[1], &b))       { emit(0x48); emit(b); emit(a); return; }
         break;
      }
      if (is_mem8(&o[0])) {
         if (o[1].kind == O_REG)       { emit(0x29); emit_mem8(&o[0], o[1].reg); return; }
         if (o[1].kind == O_IMM)       { emit(0x5B); emit_mem8(&o[0], 0); emit(byte_value(&o[1], "immediate")); return; }
         break;
      }
      if ((is_ptr16(&o[0]) || is_address(&o[0])) && o[1].kind == O_REG) { emit(0x39); emit_mem16(&o[0], o[1].reg); return; }
      break;

   case K_MOVW:
      if (nargs != 2) break;
      if (o[0].kind == O_RR) {
         int d = pair_number(o[0].reg);
         if (o[1].kind == O_IMM)       { emit(0x78 + d); emit16(word_value(&o[1], "immediate")); return; }
         if (o[1].kind == O_RR)        { emit(0x3C); emit((d << 3) | pair_number(o[1].reg)); return; }
         if (as_file(&o[1], &b))       { emit(0x4A); emit(b); emit(o[0].reg); return; }
         if (is_ptr16(&o[1]) || is_address(&o[1])) { emit(0x3A); emit_mem16(&o[1], d); return; }
         break;
      }
      if (as_file(&o[0], &a)) {
         if (o[1].kind == O_IMM)       { emit(0x4B); emit(a); emit16(word_value(&o[1], "immediate")); return; }
         if (as_file(&o[1], &b))       { emit(0x4A); emit(b); emit(a); return; }
         break;
      }
      if ((is_ptr16(&o[0]) || is_address(&o[0])) && o[1].kind == O_RR) { emit(0x3B); emit_mem16(&o[0], pair_number(o[1].reg)); return; }
      break;

   case K_ALUW:
      if (nargs != 2 || !as_file(&o[0], &a)) break;
      if (o[1].kind == O_IMM)          { emit(0x68 + n); emit(a); emit16(word_value(&o[1], "immediate")); return; }
      if (as_file(&o[1], &b))          { emit(0x60 + n); emit(b); emit(a); return; }
      break;

   case K_BIT:                                           /* bclr/bset dst,#b */
      if (nargs != 2) break;
      b = bit_value(&o[1]);
      if (as_file(&o[0], &a))          { emit((n ? 0xA8 : 0xA0) + (int)b); emit(a); return; }
      if (o[0].kind == O_IDX_R) {
         if (o[0].reg == 0) error("r0 cannot be an index register");
         emit(n ? 0x1D : 0x1C); emit((o[0].reg << 3) | (int)b); emit(byte_value(&o[0], "displacement")); return;
      }
      if (is_special_page(&o[0]))      { emit(n ? 0x1D : 0x1C); emit(b); emit(o[0].val & 0xFF); return; }
      break;

   case K_BRBIT:                                         /* bbc/bbs src,#b,target */
      if (nargs != 3) break;
      b = bit_value(&o[1]);
      if (as_file(&o[0], &a))          { emit((n ? 0x88 : 0x80) + (int)b); emit(a); emit_relative(&o[2]); return; }
      if (o[0].kind == O_IDX_R) {
         if (o[0].reg == 0) error("r0 cannot be an index register");
         emit(n ? 0x2B : 0x2A); emit((o[0].reg << 3) | (int)b); emit(byte_value(&o[0], "displacement")); emit_relative(&o[2]); return;
      }
      if (is_special_page(&o[0]))      { emit(n ? 0x2B : 0x2A); emit(b); emit(o[0].val & 0xFF); emit_relative(&o[2]); return; }
      break;

   case K_BTST:
      if (nargs != 2 || !as_file(&o[0], &a) || o[1].kind != O_IMM) break;
      emit(0x2F); emit(a); emit(byte_value(&o[1], "immediate")); return;

   case K_BMOV:                                          /* bmov bf,R,#b  |  bmov R,#b,bf */
      if (nargs != 3) break;
      if (o[0].kind == O_BF && as_file(&o[1], &a)) { emit(0x4E); emit(bit_value(&o[2])); emit(a); return; }
      if (o[2].kind == O_BF && as_file(&o[0], &a)) { emit(0x4E); emit(0x40 | bit_value(&o[1])); emit(a); return; }
      break;

   case K_BFOP:                                          /* bcmp/band/bor/bxor bf,R,#b */
      if (nargs != 3 || o[0].kind != O_BF || !as_file(&o[1], &a)) break;
      emit(0x4F); emit((n << 6) | bit_value(&o[2])); emit(a); return;

   case K_MULT:
      if (nargs != 2 || !as_file(&o[0], &a)) break;
      if (o[1].kind == O_IMM)          { emit(0x4D); emit(byte_value(&o[1], "immediate")); emit(a); return; }
      if (as_file(&o[1], &b))          { emit(0x4C); emit(b); emit(a); return; }
      break;

   case K_DIV:
      if (nargs != 2 || !as_file(&o[0], &a)) break;
      if (o[1].kind == O_IMM)          { emit(0x5D); emit(byte_value(&o[1], "immediate")); emit(a); return; }
      if (as_file(&o[1], &b))          { emit(0x5C); emit(b); emit(a); return; }
      break;

   case K_MOVM:                                          /* movm dst,#mask,src */
      if (nargs != 3 || !as_file(&o[0], &a) || o[1].kind != O_IMM) break;
      if (o[2].kind == O_IMM)          { emit(0x5F); emit(a); emit(byte_value(&o[1], "mask")); emit(byte_value(&o[2], "immediate")); return; }
      if (as_file(&o[2], &b))          { emit(0x5E); emit(a); emit(byte_value(&o[1], "mask")); emit(b); return; }
      break;

   case K_JMP:
      if (nargs == 2) {
         if (o[1].kind != O_EXPR) break;
         emit(0x90 + condition(trim(arg[0]))); emit16(word_value(&o[1], "address")); return;
      }
      if (nargs != 1) break;
      if (o[0].kind == O_EXPR)         { emit(0x98); emit16(word_value(&o[0], "address")); return; }
      /* fall through */
   case K_CALL:
      if (nargs != 1) break;
      if (kind == K_CALL && o[0].kind == O_EXPR) { emit(0x49); emit16(word_value(&o[0], "address")); return; }
      n = (kind == K_JMP) ? 0x3E : 0x3F;
      if (o[0].kind == O_IND_RR)       { emit(n); emit(pair_number(o[0].reg)); return; }
      if (o[0].kind == O_INDIRECT)     { emit(n); emit(0x40); emit16(word_value(&o[0], "address")); return; }
      if (o[0].kind == O_INDIRECT_IDX) {
         if (o[0].reg == 0) error("r0 cannot be an index register");
         emit(n); emit(0x40 | (o[0].reg << 3)); emit16(word_value(&o[0], "address")); return;
      }
      break;

   case K_CALS:
      if (nargs != 1 || o[0].kind != O_EXPR) break;
      if (o[0].known && (o[0].val < 0x1000 || o[0].val > 0x1FFF)) error("cals reaches 1000h to 1FFFh, not %lXh", o[0].val);
      emit(0xE0 | ((o[0].val >> 8) & 0x0F)); emit(o[0].val & 0xFF); return;

   case K_BR:
      if (nargs == 2)      { emit(0xD0 + condition(trim(arg[0]))); emit_relative(&o[1]); return; }
      else if (nargs == 1) { emit(0xD8); emit_relative(&o[0]); return; }
      break;

   case K_DBNZ:
      if (nargs != 2 || o[0].kind != O_REG) break;
      emit(0x70 + o[0].reg); emit_relative(&o[1]); return;
   }
   bad_operands(mn);
}

/* ---- statements ---- */
static const char *const IGNORED[] = { "title", "type", "program", "data", "global", "nlist", "list" };
static int is_ignored(const char *w)
{ for (size_t i = 0; i < sizeof IGNORED / sizeof IGNORED[0]; i++) if (eqi(w, IGNORED[i])) return 1; return 0; }
static int is_directive(const char *w)
{
   static const char *const D[] = { "org", "db", "dw", "dm", "defs", "equ", "end", "include" };
   for (size_t i = 0; i < sizeof D / sizeof D[0]; i++) if (eqi(w, D[i])) return 1;
   return is_ignored(w);
}
static int find_mnemonic(const char *w)
{ for (int i = 0; i < NMNEMONICS; i++) if (eqi(w, MNEMONICS[i].name)) return i; return -1; }
static int is_statement_word(const char *w) { return is_directive(w) || find_mnemonic(w) >= 0; }

/* Cut the comment off a line, leaving quoted text alone. */
static void strip_comment(char *s)
{
   int quoted = 0;
   for (; *s; s++) {
      if (*s == '\'') quoted = !quoted;
      else if (*s == ';' && !quoted) { *s = 0; return; }
   }
}
/* Split operands at top-level commas. */
static int split_args(char *s, char **arg)
{
   int n = 0, quoted = 0, depth = 0;
   s = trim(s);
   if (!*s) return 0;
   arg[n++] = s;
   for (; *s; s++) {
      if (*s == '\'') quoted = !quoted;
      else if (quoted) continue;
      else if (*s == '(') depth++;
      else if (*s == ')') depth--;
      else if (*s == ',' && depth == 0) {
         *s = 0;
         if (n == MAXOPS) { error("too many operands"); return n; }
         arg[n++] = s + 1;
      }
   }
   return n;
}
static char *next_word(char **s)
{
   char *w = *s;
   while (isspace((unsigned char)*w)) w++;
   *s = w;
   while (**s && !isspace((unsigned char)**s)) (*s)++;
   if (**s) *(*s)++ = 0;
   return w;
}
static void data_bytes(char **arg, int nargs, int width)
{
   for (int i = 0; i < nargs; i++) {
      char *a = trim(arg[i]); size_t len = strlen(a);
      if (width == 1 && len >= 2 && a[0] == '\'' && a[len - 1] == '\'' && len != 3) {
         for (size_t k = 1; k + 1 < len; k++) emit((unsigned char)a[k]);
      } else {
         int known; long v = eval(a, &known);
         if (width == 1) { if (known && (v < -128 || v > 255)) error("%ld does not fit in a byte", v); emit(v & 0xFF); }
         else            { if (known && (v < -32768 || v > 0xFFFF)) error("%ld does not fit in a word", v); emit16(v & 0xFFFF); }
      }
   }
}

/* Returns 0 when the statement was "end". */
static int statement(srcline *ln)
{
   char buf[MAXLINE]; char *s, *w, *label = NULL; char *arg[MAXOPS]; int nargs, m, known; long v;

   cur = ln;
   snprintf(buf, sizeof buf, "%s", ln->text);
   strip_comment(buf);
   s = buf;
   stmt_addr = pc; ln->addr = pc; ln->len = 0;

   w = next_word(&s);
   if (!*w) return 1;
   if (w[strlen(w) - 1] == ':') { w[strlen(w) - 1] = 0; label = w; w = next_word(&s); }
   else if (!is_statement_word(w)) {
      char *save = s, *second = next_word(&s);
      if (is_statement_word(second)) { label = w; w = second; }
      else { s = save; }
   }
   if (label && eqi(w, "equ")) {
      v = eval(trim(s), &known);
      define_symbol(label, v, known);
      return 1;
   }
   if (label) define_symbol(label, pc, 1);
   if (!*w) return 1;

   if (eqi(w, "end")) return 0;
   if (is_ignored(w) || eqi(w, "include")) return 1;      /* includes were expanded while loading */
   nargs = split_args(s, arg);

   if (eqi(w, "org")) {
      if (nargs != 1) { error("org takes one address"); return 1; }
      v = eval(arg[0], &known);
      if (!known) error("the address of org must already be known");
      else if (v < 0 || v > 0xFFFF) error("org %lXh is outside the 64 KB space", v);
      else { pc = v; ln->addr = pc; }
      return 1;
   }
   if (eqi(w, "equ")) { error("equ needs a name in front of it"); return 1; }
   if (eqi(w, "defs")) {
      if (nargs != 1) { error("defs takes one size"); return 1; }
      v = eval(arg[0], &known);
      if (!known || v < 0) error("the size of defs must already be known");
      else pc += v;
      return 1;
   }
   if (eqi(w, "db")) { data_bytes(arg, nargs, 1); ln->len = (int)(pc - ln->addr); return 1; }
   if (eqi(w, "dw")) { data_bytes(arg, nargs, 2); ln->len = (int)(pc - ln->addr); return 1; }
   if (eqi(w, "dm")) {
      char *a = nargs == 1 ? trim(arg[0]) : (char *)""; size_t len = strlen(a);
      if (len < 2 || a[0] != '\'' || a[len - 1] != '\'') error("dm takes one quoted text");
      else for (size_t k = 1; k + 1 < len; k++) emit((unsigned char)a[k]);
      ln->len = (int)(pc - ln->addr);
      return 1;
   }
   m = find_mnemonic(w);
   if (m < 0) { error("unknown instruction '%s'", w); return 1; }
   assemble(MNEMONICS[m].name, MNEMONICS[m].kind, MNEMONICS[m].n, arg, nargs);
   ln->len = (int)(pc - ln->addr);
   return 1;
}

/* ---- source loading (includes are expanded here) ---- */
static char *copy_string(const char *s)
{
   size_t n = strlen(s) + 1; char *p = malloc(n);
   if (!p) { fprintf(stderr, "tbasm: out of memory\n"); exit(2); }
   memcpy(p, s, n); return p;
}
static int load(const char *path, int depth)
{
   FILE *f; char buf[MAXLINE]; int no = 0; const char *fname = copy_string(path);
   if (depth > 16) { fprintf(stderr, "tbasm: includes nested too deeply at %s\n", path); return 0; }
   f = fopen(path, "r");
   if (!f) { fprintf(stderr, "tbasm: cannot open %s\n", path); return 0; }
   while (fgets(buf, sizeof buf, f)) {
      char probe[MAXLINE]; char *p, *w;
      buf[strcspn(buf, "\r\n")] = 0;
      no++;
      if (nlines == caplines) {
         caplines = caplines ? caplines * 2 : 1024;
         lines = realloc(lines, (size_t)caplines * sizeof *lines);
         if (!lines) { fprintf(stderr, "tbasm: out of memory\n"); exit(2); }
      }
      lines[nlines].file = fname; lines[nlines].no = no; lines[nlines].text = copy_string(buf);
      lines[nlines].addr = 0; lines[nlines].len = 0;
      nlines++;

      snprintf(probe, sizeof probe, "%s", buf);
      strip_comment(probe);
      p = probe; w = next_word(&p);
      if (eqi(w, "include")) {
         char inc[MAXLINE * 2]; char *name = trim(p); const char *slash = strrchr(path, '/');
         size_t nl = strlen(name);
         if (nl >= 2 && (name[0] == '"' || name[0] == '\'') && name[nl - 1] == name[0]) { name[nl - 1] = 0; name++; }
         if (slash && name[0] != '/') snprintf(inc, sizeof inc, "%.*s/%s", (int)(slash - path), path, name);
         else                         snprintf(inc, sizeof inc, "%s", name);
         if (!load(inc, depth + 1)) { fclose(f); return 0; }
      }
   }
   fclose(f);
   return 1;
}

static void run_pass(void)
{
   pc = 0; changed = 0;
   memset(used, 0, sizeof used);
   for (int i = 0; i < nlines; i++) if (!statement(&lines[i])) break;
}

/* -t: every ";= HEX" comment must match the bytes its line produced. */
static int self_check(void)
{
   int checked = 0, wrong = 0;
   for (int i = 0; i < nlines; i++) {
      const char *p = strstr(lines[i].text, ";="); uint8_t want[64]; int n = 0, same;
      if (!p) continue;
      for (p += 2; *p && n < 64; ) {
         if (isspace((unsigned char)*p)) { p++; continue; }
         if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1])) break;
         { char h[3] = { p[0], p[1], 0 }; want[n++] = (uint8_t)strtol(h, NULL, 16); }
         p += 2;
      }
      checked++;
      same = (n == lines[i].len);
      for (int k = 0; same && k < n; k++) if (mem[lines[i].addr + k] != want[k]) same = 0;
      if (!same) {
         wrong++;
         fprintf(stderr, "%s:%d: expected", lines[i].file, lines[i].no);
         for (int k = 0; k < n; k++) fprintf(stderr, " %02X", want[k]);
         fprintf(stderr, ", assembled");
         for (int k = 0; k < lines[i].len; k++) fprintf(stderr, " %02X", mem[lines[i].addr + k]);
         fprintf(stderr, "   %s\n", lines[i].text);
      }
   }
   printf("%d lines checked, %d wrong\n", checked, wrong);
   return checked > 0 && wrong == 0;
}

int main(int argc, char **argv)
{
   const char *out = NULL, *lst = NULL, *src = NULL; int fill = 0xFF, check = 0, stable = 0;

   for (int i = 1; i < argc; i++) {
      if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
      else if (!strcmp(argv[i], "-l") && i + 1 < argc) lst = argv[++i];
      else if (!strcmp(argv[i], "-f") && i + 1 < argc) fill = (int)strtol(argv[++i], NULL, 0) & 0xFF;
      else if (!strcmp(argv[i], "-t")) check = 1;
      else if (argv[i][0] == '-' || src) { src = NULL; break; }
      else src = argv[i];
   }
   if (!src) { fprintf(stderr, "usage: tbasm [-o image.bin] [-l listing] [-f fill] [-t] source.asm\n"); return 2; }
   if (!load(src, 0)) return 2;

   /* Lay the program out until no symbol moves, then assemble once more to report. */
   for (pass = 1; pass <= MAXPASSES && !stable; pass++) { run_pass(); stable = !changed; }
   if (!stable) { fprintf(stderr, "tbasm: the layout did not settle after %d passes\n", MAXPASSES); return 1; }
   report = 1;
   run_pass();
   if (nerrors) { fprintf(stderr, "tbasm: %d error%s\n", nerrors, nerrors == 1 ? "" : "s"); return 1; }

   if (lst) {
      FILE *f = strcmp(lst, "-") ? fopen(lst, "w") : stdout;
      if (!f) { fprintf(stderr, "tbasm: cannot write %s\n", lst); return 2; }
      for (int i = 0; i < nlines; i++) {
         fprintf(f, "%5d %04lX ", lines[i].no, lines[i].addr & 0xFFFF);
         for (int k = 0; k < lines[i].len; k++) fprintf(f, "%02X", mem[lines[i].addr + k]);
         fprintf(f, "\t%s\n", lines[i].text);
      }
      if (f != stdout) fclose(f);
   }
   if (out) {
      long lo = 0, hi = 0xFFFF; FILE *f;
      while (lo <= 0xFFFF && !used[lo]) lo++;
      while (hi >= 0 && !used[hi]) hi--;
      if (lo > hi) { fprintf(stderr, "tbasm: the program is empty\n"); return 1; }
      for (long a = lo; a <= hi; a++) if (!used[a]) mem[a] = (uint8_t)fill;
      f = fopen(out, "wb");
      if (!f || fwrite(mem + lo, 1, (size_t)(hi - lo + 1), f) != (size_t)(hi - lo + 1)) { fprintf(stderr, "tbasm: cannot write %s\n", out); return 2; }
      fclose(f);
   }
   if (check) return self_check() ? 0 : 1;
   return 0;
}
