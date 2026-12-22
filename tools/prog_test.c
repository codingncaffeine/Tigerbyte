/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Tigerbyte - runs a test program on the bare CPU core and checks what it
 * left in memory.
 *
 *   prog_test image.bin source.asm
 *
 * The image (assembled by tbasm from the source) is loaded at the reset
 * address, 1020h, into 64 KB of plain memory and run until STOP. The source
 * says what must be found afterwards, one check per line:
 *
 *     ;! 00D6 = 11 22        memory from 00D6h on holds 11h 22h
 *
 * Text after the bytes is a remark. Exit status 0 means every check held.
 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu/sm8521.h"

#define RESET_PC 0x1020

static uint8_t mem[0x10000];
static uint8_t rd(void *ctx, uint16_t a) { (void)ctx; return mem[a]; }
static void    wr(void *ctx, uint16_t a, uint8_t v) { (void)ctx; mem[a] = v; }

int main(int argc, char **argv)
{
   FILE *f; size_t n; sm8521_t c; long steps = 0; char line[1024];
   int no = 0, checks = 0, failed = 0;

   if (argc != 3) { fprintf(stderr, "usage: prog_test image.bin source.asm\n"); return 2; }
   f = fopen(argv[1], "rb");
   if (!f) { fprintf(stderr, "prog_test: cannot open %s\n", argv[1]); return 2; }
   n = fread(mem + RESET_PC, 1, sizeof mem - RESET_PC, f);
   fclose(f);
   if (!n) { fprintf(stderr, "prog_test: %s is empty\n", argv[1]); return 2; }

   sm8521_init(&c, rd, wr, NULL);
   sm8521_reset(&c);
   while (!c.stopped && !c.trapped && steps < 1000000) { sm8521_step(&c); steps++; }
   if (c.trapped)  { printf("FAIL: unimplemented opcode %02X at %04X\n", c.trap_op, c.trap_pc); return 1; }
   if (!c.stopped) { printf("FAIL: the program never reached STOP\n"); return 1; }

   f = fopen(argv[2], "r");
   if (!f) { fprintf(stderr, "prog_test: cannot open %s\n", argv[2]); return 2; }
   while (fgets(line, sizeof line, f)) {
      char *p = strstr(line, ";!"), *end; long addr; uint8_t want[32]; int nw = 0, ok = 1;
      no++;
      if (!p) continue;
      line[strcspn(line, "\r\n")] = 0;
      addr = strtol(p + 2, &end, 16);
      while (isspace((unsigned char)*end)) end++;
      if (end == p + 2 || *end != '=' || addr < 0 || addr > 0xFFFF) { printf("%s:%d: not a check: %s\n", argv[2], no, p); failed++; checks++; continue; }
      for (p = end + 1; nw < 32; ) {
         while (*p == ' ') p++;
         if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1]) || isxdigit((unsigned char)p[2])) break;
         { char h[3] = { p[0], p[1], 0 }; want[nw++] = (uint8_t)strtol(h, NULL, 16); }
         p += 2;
      }
      checks++;
      if (!nw || addr + nw > 0x10000) ok = 0;
      for (int k = 0; ok && k < nw; k++) if (mem[addr + k] != want[k]) ok = 0;
      if (!ok) {
         failed++;
         printf("%s:%d: %04lX holds", argv[2], no, addr);
         for (int k = 0; k < nw && addr + k < 0x10000; k++) printf(" %02X", mem[addr + k]);
         printf("   %s\n", strstr(line, ";!"));
      }
   }
   fclose(f);
   printf("%d checks, %d failed (%ld instructions)\n", checks, failed, steps);
   return (checks > 0 && failed == 0) ? 0 : 1;
}
