/* ----------------------------------------------------------------------------------------------------------------- */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <stddef.h>
#include "coniox.h"


/* ----------------------------------------------------------------------------------------------------------------- */
#define CONIOX_MAX_CHARINFO     (160 * 100)

#if defined(__WATCOMC__)
        #define coniox_inline __inline
#elif (defined(__TURBOC__) && (__BORLANDC__ >= 0x450))
        #define coniox_inline __inline
#elif defined(__TURBOC__)
        #define coniox_inline   /* Borland/Turbo C before 4.5 has no inline keyword in C mode */
#else
        #define coniox_inline inline
#endif

static struct text_info ti;     /* moved above the WIN32 block: coniox_out_push() reads it */

#if ((__WIN32__) || (__WINDOWS__) || (__NT__)) || (_WIN32)
        #include <wchar.h>
        #include <windows.h>                    /* early: the deferred-output state below uses CHAR_INFO */
        static coniox_inline wchar_t coniox_ansi2unicode(char ch);
        static coniox_inline void coniox_putwchxyattr(int x, int y, wchar_t ch, int attr);
        int cputws(const wchar_t *__str);       /* used by cwprintf() before its own definition */

        /* Deferred cell output - the Windows twin of the DOS directvideo cell cache. putch() and
           putwch() append the cell under the logical cursor to a pending run in coniox_charinfo
           instead of one WriteConsoleOutput per cell; the run is painted with a single
           WriteConsoleOutput[A|W] call at the flush points: the wait points (kbhit/getch/delay
           via coniox_flush_cursor()), gotoxy(), and every other console write (cputs, gettext,
           clrscr, the scrolls...), which must not let older cells land after newer output.
           Coordinates are captured at append time, so a later window/textmode change cannot
           re-point a pending run. A line of putch() output costs one syscall instead of one per
           character, which is what the DOS directvideo=1 path already does with its cell cache. */
        static CHAR_INFO coniox_charinfo[CONIOX_MAX_CHARINFO];
        static int coniox_orgx = 0;     /* buffer column of screen column 1 */
        static int coniox_orgy = 0;     /* buffer row of screen row 1 */
        static int coniox_out_len = 0;          /* cells pending in coniox_charinfo (0 = nothing deferred) */
        static int coniox_out_x, coniox_out_y;  /* buffer coords of the first pending cell */
        static int coniox_out_wide = 0;         /* 0 = narrow run (WriteConsoleOutputA), 1 = wide (WriteConsoleOutputW) */
        static void coniox_flush_output(void);

        /* Append the cell the printable putch()/putwch() path would write. Contiguous appends
           (same row, exactly one column past the run end, same width) extend the run. A write
           that lands ON the run's last cell - a BS+character pair (the classic spinner/progress
           redraw) or a repeated _wscroll=0 edge overwrite - replaces that cell in place: last
           writer wins on the same cell, so the painted result is identical and the rewrite
           costs no syscall. Anything else (a CR that moved the cursor back, a narrow/wide
           switch, a jump elsewhere) paints the run first and starts a new one, so a run never
           spans two rows and never writes a cell that is not its next one or its own last one. */
        static coniox_inline void coniox_out_push(int ch, int wide)
        {
                unsigned long cell = ((unsigned long) (WORD) ti.attribute << 16)
                                   | (wide ? ((unsigned long) ch & 0xFFFFuL) : ((unsigned long) ch & 0xFFuL));
                int x = coniox_orgx + ti.winleft + ti.curx - 2;      /* the cell coniox_putchxyattr() computes */
                int y = coniox_orgy + ti.wintop + ti.cury - 2;

                if ((coniox_out_len != 0) && (coniox_out_wide == wide) && (y == coniox_out_y)
                        && (x == coniox_out_x + coniox_out_len) && (coniox_out_len < CONIOX_MAX_CHARINFO))
                {
                        ((unsigned long *) coniox_charinfo)[coniox_out_len] = cell;
                        coniox_out_len++;
                        return;
                }
                if ((coniox_out_len != 0) && (coniox_out_wide == wide) && (y == coniox_out_y)
                        && (x == coniox_out_x + coniox_out_len - 1))
                {
                        /* Same cell rewritten in place: the pending run keeps its geometry, so
                           nothing is painted here and the next flush sends the final content. */
                        ((unsigned long *) coniox_charinfo)[coniox_out_len - 1] = cell;
                        return;
                }
                coniox_flush_output();
                coniox_out_x = x;
                coniox_out_y = y;
                coniox_out_wide = wide;
                ((unsigned long *) coniox_charinfo)[0] = cell;
                coniox_out_len = 1;
        }
#endif

static coniox_inline void coniox_putchxyattr(int x, int y, int ch, int attr);
static void coniox_putchxyattrwh(int x, int y, int ch, int attr, int w, int h);
static coniox_inline int coniox_inwindow(int x, int y);
static coniox_inline void coniox_readnormattr(void);
static coniox_inline void coniox_flush_cursor(void);


/* ----------------------------------------------------------------------------------------------------------------- */

/* Inline "already initialized?" test: ti.screenwidth stays 0 until coniox_init() succeeds (textmode() also zeroes it to force a reinit).
   Saves a call and return on every public function, which matters most in the tiny ones (textcolor, wherex, putch, gotoxy). */
#define coniox_ready()  do { if (ti.screenwidth == 0) { coniox_init(NULL); } } while (0)

/* Window size cache: putch()/cputs() need it on every call. Kept out of text_info, whose layout is public; coniox_winsize() must follow every change of ti.winleft/winright/wintop/winbottom. */
static int coniox_winwidth;
static int coniox_winheight;
#define coniox_winsize()        (coniox_winwidth = ti.winright - ti.winleft + 1, coniox_winheight = ti.winbottom - ti.wintop + 1)
int directvideo = 1;
int _wscroll = 1;

static int coniox_setcursortype = _NORMALCURSOR;
static int coniox_cursor_shape_set = 0; /* 0 until the first _setcursortype() actually programmed the shape; lets the unchanged-style short-circuit fire only after the cache reflects reality (init does not call _setcursortype, so the static _NORMALCURSOR default is not yet programmed) */
static int coniox_cursor_dirty = 0;     /* 1 = physical cursor lags behind ti.curx/ti.cury */
static int getch_last_extended_key = 0; /* scan code pending after getch() returned 0 for an extended key */

#if ((__DOS__) || (__MSDOS__))
#define coniox_basecrt 0x3D4

/* coniox_far is empty in FLAT and DJGPP: the same declaration is a near pointer there and a far one in real mode. */
typedef unsigned short coniox_far *coniox_cellptr;
static coniox_cellptr coniox_vram;
static coniox_cellptr coniox_cell;      /* cell under the logical cursor, kept by putch(), cputs() and gotoxy() */
#if ((defined(__FLAT__)) && (!defined(__DJGPP__)))
        #define coniox_int86 int386
#else
        #define coniox_int86 int86
#endif
#define coniox_offset(piX, piY) (coniox_vram + ((ti.screenwidth * (piY)) + (piX)))

/* --- Real-mode segment helpers ----------------------------------------
   The DOSBox VESA detection needs an INT 10h call with ES:DI pointing at a conventional-memory
   (low 1MB) buffer that the real-mode VBE BIOS can read and write. Real-mode builds already have
   every far pointer in that range; protected-mode builds (DJGPP, Watcom DOS32) must allocate a
   dedicated DOS-memory block.

   coniox_int86x is the segment-aware twin of coniox_int86: int86x (real-mode, DJGPP/DPMI) or
   int386x (Watcom FLAT). coniox_w() selects the WORDREGS member of union REGS, which is .x in
   real-mode Watcom / Borland / DJGPP and .w in 32-bit Watcom (its .x is DWORDREGS there).

   coniox_dpmi_alloc_dos / coniox_dpmi_free_dos go straight to DPMI 0x0100 / 0x0101 instead of
   wrapping _dos_allocmem/_dos_freemem: the libc wrapper changed signature between Open Watcom
   1.9 (2 args: size, &seg) and 2.0 (3 args: size, &seg, &sel), while the raw DPMI service is the
   same in every version and in DJGPP. */
#if (defined(__DJGPP__))
        #include <dpmi.h>
#endif
#if ((defined(__FLAT__)) && (!defined(__DJGPP__)))
        #define coniox_int86x int386x
#else
        #define coniox_int86x int86x
#endif
#if (defined(__WATCOMC__))
        #define coniox_w(regs) (regs).w /* OW: WORDREGS exposed as .w in 16- and 32-bit builds */
#else
        #define coniox_w(regs) (regs).x /* Borland/Turbo C, DJGPP: WORDREGS exposed as .x */
#endif

/* ----------------------------------------------------------------------------------------------------------------- */
#if defined(__WATCOMC__)
        static coniox_inline void coniox_fmemsetw(void coniox_far *m, short val, size_t count);
        static coniox_inline void coniox_fmemcpy(void coniox_far *dst, const void coniox_far *src, size_t count);
        static coniox_inline void coniox_fmemout(unsigned int port, const void coniox_far *src, size_t count);
        static coniox_inline void coniox_fmemcpyr(void coniox_far *dst, const void coniox_far *src, size_t count);
        static coniox_inline unsigned int coniox_putrun(coniox_cellptr piDst, const char coniox_far *piSrc, unsigned int piAttr, size_t piCount);
        #if (defined(__FLAT__))
                /* parm [AX] only guarantees the low word: zero-extend it before building the duplicated cell word.
                   386+: a leading STOSW brings EDI to a dword boundary (cells are words, so only bit 1 can differ), so every STOSD of the REP is aligned. */
                #pragma aux coniox_fmemsetw = \
                        "movzx eax, ax" \
                        "mov edx, eax" \
                        "shl eax, 16" \
                        "or eax, edx" \
                        "cld" \
                        "test edi, 2" \
                        "jz short _fsal" \
                        "jecxz _fsdone" \
                        "stosw" \
                        "dec ecx" \
                        "_fsal:" \
                        "mov edx, ecx" \
                        "shr ecx, 1" \
                        "rep stosd" \
                        "test dl, 1" \
                        "jz short _fsdone" \
                        "stosw" \
                        "_fsdone:" \
                        parm [EDI][AX][ECX] \
                        modify exact [EDI EDX ECX EAX];
                /* Scans and writes the run in one pass; returns the number of cells written (it stops at the first NUL, BS, LF or CR, or after ECX chars).
                   386+: with a dword aligned destination it moves 4 chars per pass: one dword load, a SWAR test for any byte < 14 (such a quad goes char by char), two STOSD.
                   The dword load is skipped when it would cross a 4K page, because the string may end inside the quad and the next page may not be mapped. */
                #pragma aux coniox_putrun = \
                        "and ebx, 0FF00h" \
                        "cld" \
                        "push ecx" \
                        "mov edx, ebx" \
                        "shl ebx, 16" \
                        "or ebx, edx" \
                        "test edi, 2" \
                        "jnz short _prsingle" \
                        "_prqcheck:" \
                        "cmp ecx, 4" \
                        "jb short _prsingle" \
                        "_prquad:" \
                        "mov eax, esi" \
                        "and eax, 0FFFh" \
                        "cmp eax, 0FFCh" \
                        "ja short _prsingle" \
                        "mov edx, [esi]" \
                        "mov eax, edx" \
                        "sub eax, 0E0E0E0Eh" \
                        "not edx" \
                        "and eax, edx" \
                        "not edx" \
                        "and eax, 80808080h" \
                        "jnz short _prsingle" \
                        "add esi, 4" \
                        "movzx eax, dh" \
                        "shl eax, 16" \
                        "mov al, dl" \
                        "or eax, ebx" \
                        "stosd" \
                        "shr edx, 16" \
                        "movzx eax, dh" \
                        "shl eax, 16" \
                        "mov al, dl" \
                        "or eax, ebx" \
                        "stosd" \
                        "sub ecx, 4" \
                        "cmp ecx, 4" \
                        "jae short _prquad" \
                        "_prsingle:" \
                        "test ecx, ecx" \
                        "jz short _prdone" \
                        "movzx eax, byte ptr [esi]" \
                        "cmp al, 13" \
                        "jbe short _prctl" \
                        "_prput:" \
                        "inc esi" \
                        "or eax, ebx" \
                        "stosw" \
                        "dec ecx" \
                        "test edi, 2" \
                        "jnz short _prsingle" \
                        "jmp short _prqcheck" \
                        "_prctl:" \
                        "je short _prdone" \
                        "cmp al, 10" \
                        "je short _prdone" \
                        "cmp al, 8" \
                        "je short _prdone" \
                        "test al, al" \
                        "jnz short _prput" \
                        "_prdone:" \
                        "pop eax" \
                        "sub eax, ecx" \
                        parm [EDI][ESI][EBX][ECX] \
                        value [EAX] \
                        modify exact [EDI ESI ECX EDX EAX EBX];
                /* 386+: a leading MOVSW aligns the destination to a dword when it is only word aligned (partial-width windows, user buffers). */
                #pragma aux coniox_fmemcpy = \
                        "cld" \
                        "mov ecx, ebx" \
                        "test edi, 2" \
                        "jz short _fcal" \
                        "cmp ecx, 2" \
                        "jb short _fcal" \
                        "movsw" \
                        "sub ecx, 2" \
                        "_fcal:" \
                        "push ecx" \
                        "shr ecx, 2" \
                        "rep movsd" \
                        "pop ecx" \
                        "and ecx, 3" \
                        "rep movsb" \
                        parm [EDI][ESI][EBX] \
                        modify exact [ECX EDI ESI];
                /* Backwards copy (STD) for overlapping moves toward higher addresses: dst > src, count in bytes (even, whole cells).
                   Dwords from the top down, then the one leftover word at the bottom; CLD on exit, as the ABI expects. */
                #pragma aux coniox_fmemcpyr = \
                        "mov edx, ecx" \
                        "lea esi, [esi+ecx-4]" \
                        "lea edi, [edi+ecx-4]" \
                        "shr ecx, 2" \
                        "std" \
                        "rep movsd" \
                        "test dl, 2" \
                        "jz short _fcrdone" \
                        "add esi, 2" \
                        "add edi, 2" \
                        "movsw" \
                        "_fcrdone:" \
                        "cld" \
                        parm [EDI][ESI][ECX] \
                        modify exact [ECX EDX ESI EDI];
                /* port in DX (low word of EDX), source in ESI, byte count in ECX: one REP OUTSB to a fixed I/O port.
                   General string-I/O primitive, kept even though the DAC palette writes must stay per-byte OUT (the REP OUTSB
                   block write to 3C9h blacked the screen on real hardware). */
                #pragma aux coniox_fmemout = \
                        "cld" \
                        "rep outsb" \
                        parm [EDX][ESI][ECX] \
                        modify exact [ESI ECX];
        #else
                #pragma aux coniox_fmemsetw = \
                        "cld" \
                        "rep stosw" \
                        parm [ES DI][AX][CX] \
                        modify exact [DI CX];
                /* Scans and writes the run in one pass; returns the number of cells written (it stops at the first NUL, BS, LF or CR, or after CX chars). */
                #pragma aux coniox_putrun = \
                        "push ds" \
                        "mov ds, dx" \
                        "cld" \
                        "push cx" \
                        "jcxz short _prdone" \
                        "mov ah, bh" \
                        "_prnext:" \
                        "lodsb" \
                        "cmp al, 13" \
                        "jbe short _prctl" \
                        "_prput:" \
                        "stosw" \
                        "loop _prnext" \
                        "jmp short _prdone" \
                        "_prctl:" \
                        "je short _prdone" \
                        "cmp al, 10" \
                        "je short _prdone" \
                        "cmp al, 8" \
                        "je short _prdone" \
                        "or al, al" \
                        "jnz short _prput" \
                        "_prdone:" \
                        "pop ax" \
                        "sub ax, cx" \
                        "pop ds" \
                        parm [ES DI][DX SI][BX][CX] \
                        value [AX] \
                        modify exact [DI SI CX AX];
                #pragma aux coniox_fmemcpy = \
                        "push ds" \
                        "mov ds, dx" \
                        "cld" \
                        "shr cx, 1" \
                        "rep movsw" \
                        "jnc short _fcpy_done" \
                        "movsb" \
                        "_fcpy_done:" \
                        "pop ds" \
                        parm [ES DI][DX SI][CX] \
                        modify exact [CX SI DI];
                /* Backwards copy (STD) for overlapping moves toward higher addresses: dst > src, count in bytes (even, whole cells). Pure 8086. */
                #pragma aux coniox_fmemcpyr = \
                        "push ds" \
                        "mov ds, dx" \
                        "std" \
                        "mov ax, cx" \
                        "shr cx, 1" \
                        "add si, ax" \
                        "sub si, 2" \
                        "add di, ax" \
                        "sub di, 2" \
                        "rep movsw" \
                        "cld" \
                        "pop ds" \
                        parm [ES DI][DX SI][CX] \
                        modify exact [AX CX SI DI];
                /* port in DX, far source in AX:SI, byte count in CX. Kept as a general string-I/O
                   primitive (the DAC palette writes must stay per-byte OUT - see coniox_enhanced_palette).
                   Pure 8086 loop (LODSB/OUT/LOOP): REP OUTSB is 186+ and rejected when the
                   compiler CPU setting is 8086 (default DOS16 without -3/-4). */
                #pragma aux coniox_fmemout = \
                        "push ds" \
                        "mov ds, ax" \
                        "cld" \
                        "jcxz short _fmodone" \
                        "_fmonext:" \
                        "lodsb" \
                        "out dx, al" \
                        "loop _fmonext" \
                        "_fmodone:" \
                        "pop ds" \
                        parm [DX][AX SI][CX] \
                        modify exact [SI CX AX];
        #endif
#else
        #define coniox_fmemcpy      _fmemmove

        /* Backwards copy for overlapping moves toward higher addresses: dst > src, count in bytes (even, whole cells). */
        static coniox_inline void coniox_fmemcpyr(void coniox_far *dst, const void coniox_far *src, size_t count)
        {
                unsigned short coniox_far *d = (unsigned short coniox_far *) dst + (count >> 1);
                const unsigned short coniox_far *s = (const unsigned short coniox_far *) src + (count >> 1);

                /* Backward copy in 4-byte (2-cell) steps, mirroring the Watcom FLAT std;rep movsd
                   path; a 2-byte tail handles the odd-cell case. count is always a whole number
                   of cells (even bytes), so no 1-byte tail. Reading the high 2 cells before
                   writing them is overlap-safe for the right-shift moves movetext() needs. */
                if (count & 2)
                {
                        *--d = *--s;
                        count -= 2;
                }
                while (count >= 4)
                {
                        d -= 2;
                        s -= 2;
                        *(unsigned long coniox_far *) d = *(const unsigned long coniox_far *) s;
                        count -= 4;
                }
        }
        static coniox_inline void coniox_fmemsetw(void coniox_far *m, short val, size_t count)
        {
                short coniox_far *buf = (short coniox_far *) m;
                unsigned long wide;

                /* Replicate the 16-bit cell word into both halves of a dword so one store
                   fills two cells (DJGPP/DOS32: a 32-bit store; Borland DOS16: two 16-bit
                   stores with half the loop overhead). Mirrors the Watcom FLAT REP STOSD
                   path: a leading short reaches dword alignment when the cell offset is
                   odd, then bulk dword stores, then a trailing short for an odd count. */
                wide = (unsigned long) (unsigned short) val | ((unsigned long) (unsigned short) val << 16);
                if ((count != 0) && (((unsigned long) buf & 2) != 0))
                {
                        *buf = val;
                        buf++;
                        count--;
                }
                while (count >= 2)
                {
                        *(unsigned long coniox_far *) buf = wide;
                        buf += 2;
                        count -= 2;
                }
                if (count != 0)
                {
                        *buf = val;
                }
        }

        /* Byte stream to a fixed I/O port. Kept as a general string-I/O primitive: the DAC palette writes
           must stay per-byte OUT (the block write blacked the screen on real hardware), but other ports that
           accept a REP OUTSB burst can use this. */
        static coniox_inline void coniox_fmemout(unsigned int port, const void coniox_far *src, size_t count)
        {
                const unsigned char coniox_far *p = (const unsigned char coniox_far *) src;

                while (count--)
                {
                        outportb(port, *p++);
                }
        }

        /* Scans and writes the run in one pass; returns the number of cells written (it stops at the first NUL, BS, LF or CR, or after piCount chars).
           Pointer form instead of indexing: better code generation on older compilers (Turbo C, early Watcom without pragma). */
        static coniox_inline unsigned int coniox_putrun(coniox_cellptr piDst, const char coniox_far *piSrc, unsigned int piAttr, unsigned int piCount)
        {
                unsigned short cellword = (unsigned short) (piAttr & 0xFF00);
                unsigned short coniox_far *dst = piDst;
                const char coniox_far *src = piSrc;
                unsigned int n = 0;
                unsigned int count = piCount;
                unsigned long celldw;

                /* Replicate the attr byte into both halves of a dword: one store fills two cells.
                   This is a faithful C port of the Watcom FLAT coniox_putrun pragma aux (asm above):
                   same SWAR (s - 0x0E0E0E0E) & ~s & 0x80808080 test for any byte <= 0x0D, same dword
                   splat, same page-crossing guard, same 1-cell align prologue. On DJGPP (32-bit) each
                   store is one 32-bit write = 2 cells; on Borland DOS16 it is two 16-bit writes with a
                   4x-reduced scan. The Watcom FLAT build keeps its own pragma (REP STOSD/SWAR). */
                celldw = (unsigned long) cellword | ((unsigned long) cellword << 16);

                /* Align prologue: if dst is at an odd cell (2-byte-but-not-4-byte aligned), emit one
                   leading cell per-byte to reach a dword boundary. Mirrors 'test edi,2; jnz _prsingle'. */
                if (count && (((unsigned long) dst & 2u) != 0u))
                {
                        unsigned char ch = (unsigned char) *src;
                        /* Printable test first (the putch() idiom), same as the quad fallback, the
                           tail and the Watcom pragmas: chars above 13 settle with one compare. */
                        if (ch > '\r' || (ch != 0 && ch != '\r' && ch != '\n' && ch != '\b'))
                        {
                                *dst++ = (unsigned short) (cellword | ch);
                                src++;
                                n++;
                                count--;
                        }
                        else
                        {
                                return n;
                        }
                }

                /* Quad loop: 4 source bytes -> 4 cells (2 dwords) per pass. */
                while (count >= 4)
                {
                        unsigned long s, hit;
        #if (defined(__DJGPP__))
                        /* Page-crossing guard (DJGPP DPMI, linear 4K pages): the source C string may end
                           mid-quad on an unmapped page. Borland DOS16 segment:offset wraps within the
                           segment, so the guard is DJGPP-only. Mirrors 'and eax,0FFFh; cmp 0FFCh; ja'. */
                        if (((unsigned long) src & 0xFFFu) > (0x1000u - 4u))
                        {
                                goto perbyte;
                        }
        #endif
                        s = *(const unsigned long coniox_far *) src;
                        /* SWAR: any byte <= 0x0D ?  If so, drop to per-byte (the precise test there
                           distinguishes stop-chars {0,8,10,13} from writable {1..7,9,11,12}). */
                        hit = (s - 0x0E0E0E0Eu) & (~s) & 0x80808080u;
                        if (hit)
                        {
                                goto perbyte;
                        }
                        /* All 4 bytes > 13: splat into 2 dwords (4 cells). Each dword = (cellword|b_lo)
                           in the low half, (cellword|b_hi) in the high half. */
                        {
                                unsigned long lo, hi;
                                lo = celldw | (s & 0xFFu) | ((s & 0xFF00u) << 8);
                                hi = celldw | ((s >> 16) & 0xFFu) | (((s >> 16) & 0xFF00u) << 8);
                                *(unsigned long coniox_far *) dst = lo;
                                *(((unsigned long coniox_far *) dst) + 1) = hi;
                        }
                        dst += 4;
                        src += 4;
                        n += 4;
                        count -= 4;
                        continue;

                perbyte:
                        /* Per-byte fallback for one quad (page-cross or a byte <= 0x0D candidate).
                           At most 4 iterations; preserves the exact stop-set {0,8,10,13}. */
                        {
                                unsigned int q;
                                for (q = 0; q < 4 && count; q++)
                                {
                                        unsigned char ch = (unsigned char) *src;
                                        /* Printable test first (the putch() idiom): chars above 13, the common
                                           case, settle with one compare. */
                                        if (ch > '\r' || (ch != 0 && ch != '\r' && ch != '\n' && ch != '\b'))
                                        {
                                                *dst++ = (unsigned short) (cellword | ch);
                                                src++;
                                                n++;
                                                count--;
                                        }
                                        else
                                        {
                                                return n;
                                        }
                                }
                        }
                }

                /* Tail: 0..3 cells, per-byte. Printable test first (the putch() idiom): chars
                   above 13, the common case, settle with one compare instead of the whole
                   stop-set chain. */
                while (count)
                {
                        unsigned char ch = (unsigned char) *src;
                        if (ch > '\r' || (ch != 0 && ch != '\r' && ch != '\n' && ch != '\b'))
                        {
                                *dst++ = (unsigned short) (cellword | ch);
                                src++;
                                n++;
                                count--;
                        }
                        else
                        {
                                break;
                        }
                }
                return n;
        }

#endif
#endif


/* ----------------------------------------------------------------------------------------------------------------- */
/* INTERNAL (Private)*/
/* ----------------------------------------------------------------------------------------------------------------- */
static int coniox_vsscanf(const char *buffer, const char *format, va_list argPtr)
{
        #ifdef _MSC_VER
                void *a[40] = {NULL};   /* Room for up to 20 arguments plus possible sizes */
        #else
                void *a[20] = {NULL};   /* sscanf is called with 20 arguments */
        #endif
        size_t count = 0;
        const char *p;
        char c;

        if (!buffer || !format)
        {
                return(0);
        }

        p = format;
        while ((c = *p++) != 0)
        {
                if (c == '%')
                {
                        if (*p == '%' || *p == '*')
                        {
                                p++;
                                continue;
                        }
                        /* Skip optional width modifiers */
                        while (*p >= '0' && *p <= '9')
                        {
                                p++;
                        }
                        /* Skip optional length modifiers (l, h, z, j, t, L) */
                        while (*p == 'l' || *p == 'h' || *p == 'z' || *p == 'j' || *p == 't' || *p == 'L')
                        {
                                p++;
                        }
                        /* A trailing % consumes no argument */
                        if (!*p)
                        {
                                break;
                        }
                        #ifdef _MSC_VER
                                if (count >= 39)        /* a[40]: buffer+size pair, last index 39 */
                                {
                                        break;
                                }
                                a[count++] = va_arg(argPtr, void *);
                                if (*p == 's' || *p == 'c' || *p == '[')
                                {
                                        a[count++] = (void *) va_arg(argPtr, size_t);   /* sscanf_s takes the buffer size by value */
                                }
                        #else
                                if (count >= 20)        /* sscanf is called with 20 arguments */
                                {
                                        break;
                                }
                                a[count++] = va_arg(argPtr, void *);
                        #endif
                }
        }
        #ifdef _MSC_VER
                return(sscanf_s(buffer, format, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21], a[22], a[23], a[24], a[25], a[26], a[27], a[28], a[29], a[30], a[31], a[32], a[33], a[34], a[35], a[36], a[37], a[38], a[39]));
        #else
                return(sscanf(buffer, format, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19]));
        #endif
}


/* ----------------------------------------------------------------------------------------------------------------- */
static coniox_inline int coniox_inwindow(int x, int y)
{
        /* Use the cached window size (kept in sync by coniox_winsize() at every window/textmode/init/kbhit-resize)
           instead of recomputing winright-winleft / winbottom-wintop on every call. */
        return ((unsigned int)(x - ti.winleft) < (unsigned int) coniox_winwidth) && ((unsigned int)(y - ti.wintop) < (unsigned int) coniox_winheight);
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* PORTABLE FUNCTIONS */
/* ----------------------------------------------------------------------------------------------------------------- */
void clreol(void)
{
        int aw;


        coniox_ready();
        aw = coniox_winwidth - ti.curx + 1;     /* cells remaining to the end of the line */
        #if ((__DOS__) || (__MSDOS__))
                if ((directvideo) && (aw > 0))
                {
                        /* coniox_cell already points at the cursor cell: one direct fill, no offset computation. */
                        coniox_fmemsetw(coniox_cell, (short) ((ti.attribute << 8) | ' '), (size_t) aw);
                        return;
                }
        #endif
        coniox_putchxyattrwh(ti.winleft + ti.curx - 1, ti.wintop + ti.cury - 1, ' ', ti.attribute, aw, 1);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void inittextinfo(void)
{
        coniox_readnormattr();  /* re-read the real startup attribute, not a fixed 7 */
        textattr(ti.normattr);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void gettextinfo(struct text_info *__r)
{
        coniox_ready();
        if (__r != NULL)
        {
                *__r = ti;
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
void highvideo(void)
{
        coniox_ready();
        ti.attribute |= 0x08;
}


/* ----------------------------------------------------------------------------------------------------------------- */
void lowvideo(void)
{
        coniox_ready();
        ti.attribute &= (unsigned short) ~0x08;
}


/* ----------------------------------------------------------------------------------------------------------------- */
void normvideo(void)
{
        coniox_ready();
        ti.attribute = ti.normattr;
}


/* ----------------------------------------------------------------------------------------------------------------- */
void textbackground(int __newcolor)
{
        coniox_ready();
        ti.attribute = (unsigned short)((ti.attribute & 0x8F) | ((__newcolor & 0x07) << 4));
}


/* ----------------------------------------------------------------------------------------------------------------- */
void textcolor(int __newcolor)
{
        coniox_ready();
        ti.attribute = (unsigned short)((ti.attribute & 0x70) | (__newcolor & 0x8F));
}


/* ----------------------------------------------------------------------------------------------------------------- */
void window(int __left, int __top, int __right, int __bottom)
{
        coniox_ready();

        if (__left < 1 || __top < 1 || __right > ti.screenwidth || __bottom > ti.screenheight || __left > __right || __top > __bottom)
        {
                return;
        }
        ti.winleft   = (unsigned short) __left;
        ti.winright  = (unsigned short) __right;
        ti.wintop    = (unsigned short) __top;
        ti.winbottom = (unsigned short) __bottom;
        coniox_winsize();
        coniox_cursor_dirty = 1;        /* force the gotoxy() below to move the physical cursor into the new window: its same-position fast path would skip it */
        gotoxy(1, 1);
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* Cursor movement shared by putch(), putwch(), cputs() and cputws(). The DOS callers use the return values to keep their cell pointer in step. */
#if ((__DOS__) || (__MSDOS__))
        #define coniox_celladd(piCell, piDelta) ((piCell) += (piDelta))
#else
        #define coniox_celladd(piCell, piDelta) ((void) (piDelta))
#endif

/* Scrolls the window one line up. delline() works on the cursor row and never moves the cursor, so aim it at the first window row and put it back. */
static coniox_inline void coniox_scrollup(void)
{
        unsigned short oldx = ti.curx;
        unsigned short oldy = ti.cury;

        ti.curx = 1;
        ti.cury = 1;
        delline();
        ti.curx = oldx;
        ti.cury = oldy;
}

/* CR: returns the columns moved back. */
static coniox_inline int coniox_cr(void)
{
        int moved = ti.curx - 1;

        ti.curx = 1;
        return moved;
}

/* BS: returns 1 when the cursor moved back. */
static coniox_inline int coniox_bs(void)
{
        if (ti.curx > 1)
        {
                ti.curx--;
                return 1;
        }
        return 0;
}

/* LF: keeps the column. Returns 1 when the cursor moved down a row, 0 when it scrolled or stayed (_wscroll = 0 on the last line). */
static coniox_inline int coniox_lf(void)
{
        if (ti.cury < coniox_winheight)
        {
                ti.cury++;
                return 1;
        }
        if (_wscroll)
        {
                coniox_scrollup();
        }
        return 0;
}

/* Char just written on the last column: returns 0 when the cursor stays there (_wscroll = 0, further output overwrites the edge cell),
   1 when it went to column 1 of the next row, 2 when the window scrolled and it is on column 1 of the last row. */
static coniox_inline int coniox_wrap(void)
{
        if (!_wscroll)
        {
                return 0;
        }
        ti.curx = 1;
        if (ti.cury < coniox_winheight)
        {
                ti.cury++;
                return 1;
        }
        coniox_scrollup();
        return 2;
}


/* ----------------------------------------------------------------------------------------------------------------- */
static coniox_inline void coniox_flush_cursor(void)
{
        /* Deferred physical cursor sync: putch()/putwch() only set coniox_cursor_dirty; the wait points (kbhit/getch) and gotoxy() do the real sync.
           gotoxy() must still see coniox_cursor_dirty == 1 here: on Windows its same-position fast path bails out when the flag is clear,
           and then SetConsoleCursorPosition would never run and the physical cursor would freeze after putch()/cputs().
           gotoxy() clears the flag itself once it has synced (or hidden) the cursor. */
        #if ((__WIN32__) || (__WINDOWS__) || (__NT__)) || (_WIN32)
                /* Paint the deferred putch()/putwch() run first: the wait points are the flush
                   points of the output batch too, and the cursor must not overtake cells written
                   before it. */
                coniox_flush_output();
        #endif
        if ((!coniox_cursor_dirty) || (coniox_setcursortype == _NOCURSOR))
        {
                return;
        }
        gotoxy(ti.curx, ti.cury);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int putch(int __c)
{
        int winwidth, wrapped;

        coniox_ready();
        winwidth = coniox_winwidth;

        /* Printable first: only CR, LF and BS are controls, so every char above 13 skips the three tests. */
        if (__c > '\r' || (__c != '\r' && __c != '\n' && __c != '\b'))
        {
                #if ((__DOS__) || (__MSDOS__))
                        if (directvideo)
                        {
                                /* Fast path: write straight into the cached coniox_cell (the same cell coniox_putchxyattr() would compute).
                                   Attribute is read once; the | with the character byte is a single 16-bit store. */
                                *coniox_cell = (unsigned short) ((ti.attribute << 8) | ((unsigned char) __c));
                        }
                        else
                        {
                                coniox_putchxyattr(ti.winleft + ti.curx - 1, ti.wintop + ti.cury - 1, __c, ti.attribute);
                        }
                #else
                        /* Windows: defer the cell into the pending output run - the twin of the DOS
                           directvideo cell cache above. One WriteConsoleOutput paints the whole run at
                           the next flush point (wait points, gotoxy(), any other console write) instead
                           of one syscall per character. Writes and scrolls issued by the wrap below
                           flush the run themselves (coniox_scroll_line/coniox_putchxyattrwh), so output
                           order never depends on the deferral. */
                        coniox_out_push(__c, 0);
                #endif
                if (ti.curx < winwidth)
                {
                        coniox_celladd(coniox_cell, 1);
                        ti.curx++;
                        coniox_cursor_dirty = 1;        /* cursor advanced */
                }
                else
                {
                        /* The cell cache stays on the written edge cell: one screen row minus the winwidth - 1 columns walked back, or just the walk back when scrolled. */
                        wrapped = coniox_wrap();
                        if (wrapped == 1)
                        {
                                coniox_celladd(coniox_cell, ti.screenwidth - winwidth + 1);
                                coniox_cursor_dirty = 1;        /* wrapped to column 1 of the next row */
                        }
                        else if (wrapped == 2)
                        {
                                coniox_celladd(coniox_cell, 1 - winwidth);
                                coniox_cursor_dirty = 1;        /* scrolled: cursor at column 1 of the last row */
                        }
                        /* wrapped == 0 (_wscroll=0): the cursor stays on the edge cell, so the hardware
                           cursor (if synced) is already there and the dirty flag must not flip — otherwise
                           the next kbhit()/getch() flush would call gotoxy() for a position that did not move. */
                }
        }
        else
        {
                int moved = 0;

                switch (__c)
                {
                        case '\r':
                                moved = coniox_cr();
                                coniox_celladd(coniox_cell, -moved);
                                break;
                        case '\n':
                                if (coniox_lf())
                                {
                                        coniox_celladd(coniox_cell, ti.screenwidth);
                                        moved = 1;
                                }
                                break;
                        case '\b':
                                moved = coniox_bs();
                                coniox_celladd(coniox_cell, -moved);
                                break;
                }
                /* Only a control char that really moves the cursor sets dirty (the printable
                   branch has done this since 5.25): a CR at column 1, a BS at column 1 and an
                   LF that scrolled or hit _wscroll=0 leave the cursor where it was, and the
                   flush they used to trigger only re-synced an already-synced cursor. */
                if (moved)
                {
                        coniox_cursor_dirty = 1;
                }
        }
        return(__c & 0xFF);
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* Line editor shared by cgets() and getpass(): reads chars until Enter/EOF, skips extended keys,
   handles backspace on the spot (erases the cell, moves the deferred cursor back). echo != 0
   prints that char instead of the typed one (getpass('*')), echo == 0 echoes the char itself.
   Returns the length. The flush covers the putch() echoes, like getche() already does. */
static int coniox_readline(char *str, int maxlen, int echo)
{
        int length = 0;
        int ch = 0;

        while (ch != '\r' && ch != EOF)
        {
                ch = getch();
                if (ch == 0)
                {
                        getch();        /* extended key: consume its scan code */
                }
                else if (ch != '\r' && ch != EOF)
                {
                        if (ch == '\b')
                        {
                                if (length > 0)
                                {
                                        length--;
                                        if (ti.curx > 1)
                                        {
                                                gotoxy(ti.curx - 1, ti.cury);
                                        }
                                        else if (ti.cury > 1)
                                        {
                                                gotoxy(coniox_winwidth, ti.cury - 1);
                                        }
                                        coniox_putchxyattr(ti.winleft + ti.curx - 1, ti.wintop + ti.cury - 1, ' ', ti.attribute);
                                }
                        }
                        else if (length < maxlen)
                        {
                                putch(echo ? echo : ch);
                                str[length++] = (char) ch;
                        }
                }
        }
        coniox_flush_cursor();
        return length;
}

char *cgets(char *__str)
{
        char *str;
        int length;

        coniox_ready();

        if (__str == NULL)
        {
                return(NULL);
        }
        str = __str + 2;
        length = coniox_readline(str, (int) (unsigned char) __str[0] - 1, 0);
        __str[1] = (char) length;
        str[length] = 0;
        return str;
}


/* ----------------------------------------------------------------------------------------------------------------- */
int cvprintf(const char *__format, va_list __arglist)
{
        char buffer[PRINTFBUF_SIZE];

        if (!__format || !__format[0])
        {
                return(0);
        }

        /* Exactly "%s": the argument already is the output, so skip vsnprintf() and the 255 char truncation (the most common cprintf() format). */
        if (__format[0] == '%' && __format[1] == 's' && __format[2] == 0)
        {
                const char *str = va_arg(__arglist, const char *);

                return(cputs(str ? str : "(null)"));
        }

        /* No conversion specifier: the format already is the output, so skip the formatting pass (and the PRINTFBUF_SIZE truncation). */
        if (strchr(__format, '%') == NULL)
        {
                return(cputs(__format));
        }

        buffer[0] = 0;
        #if ((__WIN32__) || (__WINDOWS__) || (__NT__)) || (_WIN32) || defined(__DJGPP__)
                vsnprintf(buffer, PRINTFBUF_SIZE, __format, __arglist);
        #elif defined(__WATCOMC__)
                _vsnprintf(buffer, PRINTFBUF_SIZE, __format, __arglist);
        #else
                vsprintf(buffer, __format, __arglist);
        #endif
        buffer[PRINTFBUF_SIZE - 1] = 0; /* the legacy _vsnprintf does not terminate a truncated string */
        return(cputs(buffer));  /* cputs() returns the chars it consumed: strlen(buffer), without a second pass */
}


/* ----------------------------------------------------------------------------------------------------------------- */
int cprintf(const char *__format, ...)
{
        int r;
        va_list ap;

        va_start(ap, __format);
        r = cvprintf(__format, ap);
        va_end(ap);
        return(r);
}

/* ----------------------------------------------------------------------------------------------------------------- */
int cscanf(const char *__format, ...)
{
        int r;
        va_list ap;
        unsigned char buffer[PRINTFBUF_SIZE + 3];

        buffer[0] = PRINTFBUF_SIZE;
        cgets((char *) buffer);
        va_start(ap, __format);
        r = coniox_vsscanf((const char *) buffer + 2, __format, ap);
        va_end(ap);
        return r;
}


/* ----------------------------------------------------------------------------------------------------------------- */
int getche(void)
{
        int ch;
        int isext;

        isext = getch_last_extended_key;        /* a pending scan code is not a character: it is not echoed */
        ch = getch();
        if (!isext && ch != 0 && ch != EOF)
        {
                putch(ch);
                coniox_flush_cursor();
        }
        return(ch);
}


/* ----------------------------------------------------------------------------------------------------------------- */
char *getpass(const char *__prompt)
{
        static char str[PASS_MAX + 1];
        int length;

        coniox_ready();
        cputs(__prompt);
        length = coniox_readline(str, PASS_MAX, '*');
        str[length] = 0;
        return(str);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int wherex(void)
{
        coniox_ready();
        return(ti.curx);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int wherey(void)
{
        coniox_ready();
        return(ti.cury);
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* WINDOWS ONLY (Portable) */
/* ----------------------------------------------------------------------------------------------------------------- */
#if ((__WIN32__) || (__WINDOWS__) || (__NT__)) || (_WIN32)


/* ----------------------------------------------------------------------------------------------------------------- */
static int coniox_vswscanf(const wchar_t* buffer, const wchar_t* format, va_list argPtr)
{
        void *a[20] = { NULL };
        size_t count = 0;
        const wchar_t *p;
        wchar_t c;

        if (!buffer || !format)
        {
                return(0);
        }

        p = format;
        while ((c = *p++) != 0)
        {
                if (c == L'%')
                {
                        if (p[0] == L'%' || p[0] == L'*')
                        {
                                p++;
                                continue;
                        }
                        if (!p[0])
                        {
                                break;
                        }
                        if (count >= 20)        /* plain swscanf: one argument per specifier */
                        {
                                break;
                        }
                        a[count++] = va_arg(argPtr, void*);
                }
        }
        return(swscanf(buffer, format, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19]));
}


/* ----------------------------------------------------------------------------------------------------------------- */
wchar_t *cgetws(wchar_t *__str)
{
        wchar_t *str;
        int maxlen;
        int length = 0;
        wchar_t ch = 0;

        coniox_ready();
        if (__str == NULL)
        {
                return(NULL);
        }

        str = __str + 2;
        maxlen = (int)(__str[0]) - 1;

        while (ch != L'\r' && ch != (wchar_t) EOF)
        {
                ch = getwch();
                if (ch == 0)
                {
                        getwch();       /* extended key: consume its scan code */
                }
                else if (ch != L'\r' && ch != (wchar_t) EOF)
                {
                        switch (ch)
                        {
                                case L'\b':
                                        if (length > 0)
                                        {
                                                length--;
                                                if (ti.curx > 1)
                                                {
                                                        gotoxy(ti.curx - 1, ti.cury);
                                                }
                                                else if (ti.cury > 1)
                                                {
                                                        gotoxy(coniox_winwidth, ti.cury - 1);
                                                }
                                                coniox_putwchxyattr(ti.winleft + ti.curx - 1, ti.wintop + ti.cury - 1, ' ', ti.attribute);
                                        }
                                        break;
                                default:
                                        if (length < maxlen)
                                        {
                                                putwch(ch);
                                                str[length++] = ch;
                                        }
                        }
                }
        }
        __str[1] = (wchar_t)length;
        str[length] = 0;
        coniox_flush_cursor();  /* the loop echoed via putwch(): sync the deferred cursor, like getwche() already does */
        return str;
}


/* ----------------------------------------------------------------------------------------------------------------- */
wchar_t putwch(wchar_t __c)
{
        int winwidth;
        int moved;


        coniox_ready();
        winwidth = coniox_winwidth;

        switch (__c)
        {
                case L'\r':
                        moved = coniox_cr();
                        break;
                case L'\n':
                        moved = coniox_lf();
                        break;
                case L'\b':
                        moved = coniox_bs();
                        break;
                default:
                        /* Deferred like putch(): cells join the pending wide run, painted by one
                           WriteConsoleOutputW at the next flush point. */
                        coniox_out_push((int) __c, 1);
                        if (ti.curx < winwidth)
                        {
                                ti.curx++;
                                moved = 1;
                        }
                        else
                        {
                                moved = coniox_wrap();
                        }
        }
        /* Same precise dirty as putch(): only a char that really moves the cursor marks the
           physical one as lagging (a CR/BS at column 1, an LF that scrolled or hit
           _wscroll=0, and the _wscroll=0 edge overwrite do not move it). */
        if (moved)
        {
                coniox_cursor_dirty = 1;
        }
        return(__c);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int cwscanf(const wchar_t* __format, ...)
{
        int r;
        va_list ap;
        wchar_t buffer[PRINTFBUF_SIZE + 3];

        buffer[0] = PRINTFBUF_SIZE;
        cgetws(buffer);
        va_start(ap, __format);
        r = coniox_vswscanf(buffer + 2, __format, ap);
        va_end(ap);
        return(r);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int cwprintf(const wchar_t *__format, ...)
{
        wchar_t buffer[PRINTFBUF_SIZE];
        va_list ap;

        if (!__format || !__format[0])
        {
                return(0);
        }

        /* Exactly "%s": the argument already is the output, so skip vswprintf() and the PRINTFBUF_SIZE truncation (the most common printf format). Mirrors cvprintf(). */
        if (__format[0] == L'%' && __format[1] == L's' && __format[2] == 0)
        {
                const wchar_t *str;

                va_start(ap, __format);
                str = va_arg(ap, const wchar_t *);
                va_end(ap);
                return(cputws(str ? str : L"(null)"));
        }

        /* No conversion specifier: the format already is the output, so skip the formatting pass (and the PRINTFBUF_SIZE truncation). Mirrors cvprintf(). */
        if (wcschr(__format, L'%') == NULL)
        {
                return(cputws(__format));
        }

        buffer[0] = 0;
        va_start(ap, __format);
        vswprintf(buffer, PRINTFBUF_SIZE, __format, ap);
        va_end(ap);
        buffer[PRINTFBUF_SIZE - 1] = 0; /* a truncated string is not always terminated */
        /* cputws() returns the chars it consumed: wcslen(buffer) without a second pass. */
        return(cputws(buffer));
}
#endif


/* ----------------------------------------------------------------------------------------------------------------- */
/* WINDOWS ONLY (Non portable) */
/* ----------------------------------------------------------------------------------------------------------------- */
#if ((__WIN32__) || (__WINDOWS__) || (__NT__)) || (_WIN32)
/* <windows.h> is already included at the top of this file (it must precede the deferred-output
   state), and it pulls <wincon.h> in the Platform SDK, so the two includes that used to sit
   here only re-armed their include guards. */


/* ----------------------------------------------------------------------------------------------------------------- */
static HANDLE coniox_console_output = NULL;
static HANDLE coniox_console_input = NULL;
/* coniox_charinfo/coniox_orgx/coniox_orgy live in the top WIN32 block: the deferred-output
   batch of putch()/putwch() shares the scratch buffer with cputs()/cputws()/gettext()/
   puttext()/movetext(), which flush the batch before touching it. */
static wchar_t coniox_oem2uni[256];     /* OEM byte -> Unicode, built once at init; replaces a per-key GetOEMCP()+MultiByteToWideChar pair */
static unsigned short coniox_last_console_attr = 0xFFFF;        /* last attribute passed to SetConsoleTextAttribute; 0xFFFF forces the first textattr() to sync */
static DWORD coniox_input_mode = 0;     /* console input mode cached at init; getch() toggles ENABLE_PROCESSED_INPUT off this value instead of a per-key GetConsoleMode() syscall */
static int coniox_input_ok = 0;         /* GetConsoleMode() succeeded at init (false => redirected stdin, getch() returns EOF) */
static int coniox_origw = 80;           /* visible screen size at program startup, captured at init; textmode(_ORIGMODE) restores it */
static int coniox_origh = 25;

/* Batch-read FIFO: getch() reads the console queue in batches (up to 16 events per Peek/Read
   pair) and parks the key events beyond the one it returns here, so a key burst (keyboard
   macro, clipboard paste) costs one read instead of one per key. kbhit() reports it first and
   getch() serves from it first; ungetch() keeps writing to the console queue, whose tail is
   always served after the FIFO - exactly the order 5.46 produced (and DOS ungetch() matches
   deliberately). */
#define CONIOX_KEYFIFO_SIZE 32
static INPUT_RECORD coniox_keyfifo[CONIOX_KEYFIFO_SIZE];
static unsigned int coniox_keyfifo_head = 0;
static unsigned int coniox_keyfifo_count = 0;


/* ----------------------------------------------------------------------------------------------------------------- */
/* Paint the pending putch()/putwch() run with one WriteConsoleOutput[A|W] call. Every other
   console write and every wait point lands here first (directly or via
   coniox_flush_cursor()), so output order never depends on how many cells were deferred. */
static void coniox_flush_output(void)
{
        SMALL_RECT r;
        COORD s, c;
        int len = coniox_out_len;

        if (len == 0)
        {
                return;
        }
        coniox_out_len = 0;     /* cleared first: a re-entry (there is none, but stay safe) cannot loop */
        if (coniox_console_output == NULL)
        {
                return;         /* no console (init failed): drop the batch */
        }
        r.Left = (short) coniox_out_x;
        r.Top = (short) coniox_out_y;
        r.Right = (short) (coniox_out_x + len - 1);
        r.Bottom = (short) coniox_out_y;
        s.X = (short) len;
        s.Y = 1;
        c.X = 0;
        c.Y = 0;
        if (coniox_out_wide)
        {
                WriteConsoleOutputW(coniox_console_output, coniox_charinfo, s, c, &r);
        }
        else
        {
                WriteConsoleOutputA(coniox_console_output, coniox_charinfo, s, c, &r);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
void coniox_init(const void *title)
{
        int i;
        DWORD m;
        UINT acp;
        CONSOLE_SCREEN_BUFFER_INFO info;

        /* Check if already initialized: an explicit title is still applied */
        if (coniox_console_output)
        {
                if (title)
                {
                        SetConsoleTitleA((LPCSTR) title);
                }
                return;
        }
/* A full (re)init lands on a fresh console: a pending output run and any batch-read keys
   targeted the previous one. The already-initialized early return above keeps them. */
        coniox_out_len = 0;
        coniox_keyfifo_head = 0;
        coniox_keyfifo_count = 0;
        coniox_console_output = GetStdHandle(STD_OUTPUT_HANDLE);
        coniox_console_input = GetStdHandle(STD_INPUT_HANDLE);

        for (i = 0; i < 2; ++i)
        {
                if (GetConsoleScreenBufferInfo(coniox_console_output, &info))
                {
                        break;
                }
                if (i)
                {
                        /* Clear the handles so later calls can retry (e.g. after a later AttachConsole); leaving them set would make the library look initialized with a zeroed ti forever. */
                        coniox_console_output = NULL;
                        coniox_console_input = NULL;
                        return;
                }
                FreeConsole();
                AllocConsole();
                /* The new console has different standard handles: fetch them again. */
                coniox_console_output = GetStdHandle(STD_OUTPUT_HANDLE);
                coniox_console_input = GetStdHandle(STD_INPUT_HANDLE);
        }
        ti.normattr = (unsigned short) (info.wAttributes & 0xFF);
        /* The screen is the visible window, not the (often 9001 lines high) buffer. */
        coniox_orgx = info.srWindow.Left;
        coniox_orgy = info.srWindow.Top;
        ti.screenwidth = (unsigned short) (info.srWindow.Right - info.srWindow.Left + 1);
        ti.screenheight = (unsigned short) (info.srWindow.Bottom - info.srWindow.Top + 1);
        coniox_origw = ti.screenwidth;
        coniox_origh = ti.screenheight;
        ti.winleft = 1;
        ti.wintop = 1;
        ti.winright = ti.screenwidth;
        ti.winbottom = ti.screenheight;
        coniox_winsize();
        i = info.dwCursorPosition.X - coniox_orgx + 1;
        ti.curx = (unsigned short) ((i < 1 || i > ti.screenwidth) ? 1 : i);
        i = info.dwCursorPosition.Y - coniox_orgy + 1;
        ti.cury = (unsigned short) ((i < 1 || i > ti.screenheight) ? 1 : i);
        ti.attribute = (unsigned short) (info.wAttributes & 0xFF);
        coniox_last_console_attr = ti.attribute;        /* the console already has this attr: a matching first textattr() can skip the syscall */
        ti.currmode = (unsigned short) ((ti.screenwidth <= 40) ? C40 : C80);
        acp = GetOEMCP();
        if (GetConsoleOutputCP() != acp)
        {
                SetConsoleOutputCP(acp);
                SetConsoleCP(acp);
        }
        /* Build the 256-entry OEM byte -> Unicode table once: every getwch()/cgetws()/cwscanf()
           would otherwise pay a GetOEMCP() + MultiByteToWideChar() kernel pair per key. The
           OEM CP is single-byte, so one call maps all 256 bytes. */
        {
                unsigned char byte256[256];
                int k;
                for (k = 0; k < 256; k++)
                {
                        byte256[k] = (unsigned char) k;
                }
                MultiByteToWideChar(acp, 0, (const char *) byte256, 256, coniox_oem2uni, 256);
        }
        if (GetConsoleMode(coniox_console_input, &m))
        {
                /* Cache the resting input mode once: getch() toggles ENABLE_PROCESSED_INPUT off
                   this cached value per key instead of re-reading it with a GetConsoleMode() call.
                   coniox_input_ok stays 0 for redirected stdin so getch() can return EOF. */
                /* Mouse input is stripped from the resting mode: coniox has no mouse API and
                   kbhit()/getch() only ever discarded mouse events, so leaving the bit on made
                   every mouse move queue an event that woke getch()'s wait and cost kbhit() a
                   Peek plus a 16-event Read per batch just to drop it. Keyboard and window-resize
                   events (ENABLE_WINDOW_INPUT) keep working unchanged. */
                coniox_input_mode = (m | ENABLE_WINDOW_INPUT) & ~(DWORD) ENABLE_MOUSE_INPUT;
                coniox_input_ok = 1;
                SetConsoleMode(coniox_console_input, coniox_input_mode);
        }

        atexit(coniox_flush_cursor);    /* the cursor is synced lazily: sync it once more when the program ends */

        if (title)
        {
                SetConsoleTitleA((LPCSTR) title);
        }
}

/* ----------------------------------------------------------------------------------------------------------------- */
static coniox_inline void coniox_readnormattr(void)
{
        CHAR_INFO ci;
        COORD c = { 0, 0 }, s = { 1, 1 };
        SMALL_RECT r;

        coniox_ready();
        /* Paint the deferred putch()/putwch()/cputs() cells first: the read must see the same
           cell state the DOS directvideo VRAM read would see. */
        coniox_flush_output();
        /* Read the real startup attribute for ti.normattr from the cell under the cursor, like the DOS version: GetConsoleScreenBufferInfo returns the attribute textattr() left, not the startup one. If the read fails (redirected output) the coniox_init() value is kept. */
        r.Left = (short) (coniox_orgx + ti.winleft + ti.curx - 2);
        r.Top = (short) (coniox_orgy + ti.wintop + ti.cury - 2);
        r.Right = r.Left;
        r.Bottom = r.Top;
        if (ReadConsoleOutput(coniox_console_output, &ci, s, c, &r))
        {
                ti.normattr = (unsigned short) (ci.Attributes & 0xFF);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
int cputs(const char *__str)
{
        const char *orig = __str;
        const char *run;
        unsigned int ch;
        int runlen, remaining;
        unsigned long attrcell;
        unsigned long long ab;      /* ab is hoisted: attrcell is constant for the whole call */
        int winwidth;
        int baseX, baseY;
        int oldx, oldy;
        int cellx, celly;
        CHAR_INFO *ci;

        if (__str == NULL)
        {
                return(0);
        }

        coniox_ready();

        winwidth = coniox_winwidth;
        /* Hoisted out of the loop: ti.attribute and the org+window origin are constant for the
           whole call; only ti.curx/ti.cury advance. */
        attrcell = (unsigned long) ti.attribute << 16;
        ab = (unsigned long long) attrcell | ((unsigned long long) attrcell << 32);     /* splat for the SWAR quads, once per call */
        baseX = coniox_orgx + ti.winleft - 2;
        baseY = coniox_orgy + ti.wintop - 2;
        oldx = ti.curx;
        oldy = ti.cury;

        while (*__str)
        {
                /* Read the byte once: three separate comparisons used to reload *__str three times. */
                ch = (unsigned char) *__str;
                /* Carriage return: back to start of line. WriteConsoleOutput neither reads nor moves the console cursor; the deferred sync paints it. */
                if (ch == '\r')
                {
                        coniox_cr();
                        ++__str;
                        continue;
                }

                /* Line feed: advance or scroll the window, keeping the column. */
                if (ch == '\n')
                {
                        coniox_lf();
                        ++__str;
                        continue;
                }

                /* Backspace: move back without erasing. */
                if (ch == '\b')
                {
                        coniox_bs();
                        ++__str;
                        continue;
                }

                /* Group printable characters up to the next control, the window edge or the batch
                   size. The run extends the pending putch()/putwch() batch when it lands exactly
                   one cell past it (same row, same narrow kind); anything else paints the batch
                   first and opens a new one. The cells wait for the next flush point, so a line
                   assembled from several cputs() calls - or mixed putch()/cputs() pieces - costs
                   zero WriteConsoleOutputA until a wait point, gotoxy() or another console write
                   paints it: the cputs() twin of the putch() deferral. */
                run = __str;
                if (ti.curx > winwidth)
                {
                        ti.curx = (unsigned short) winwidth;
                }
                cellx = baseX + ti.curx;
                celly = baseY + ti.cury;
                if ((coniox_out_len == 0) || (coniox_out_wide != 0) || (celly != coniox_out_y)
                        || (cellx != coniox_out_x + coniox_out_len))
                {
                        coniox_flush_output();
                        coniox_out_x = cellx;
                        coniox_out_y = celly;
                        coniox_out_wide = 0;
                        coniox_out_len = 0;
                }
                remaining = winwidth - ti.curx + 1;
                if (remaining > CONIOX_MAX_CHARINFO - coniox_out_len)
                {
                        remaining = CONIOX_MAX_CHARINFO - coniox_out_len;
                }
                runlen = 0;     /* the SWAR run-build below reads runlen before writing it; reset per run (cputws does the same) */
                ci = coniox_charinfo + coniox_out_len;  /* the run appends at the batch end; the builder below writes run-relative */
                /* SWAR run-build: scan 4 source bytes at a time and splat 4 CHAR_INFOs (16 bytes)
                   per quad via two 8-byte stores. Falls back to per-byte for the tail, for any quad
                   containing a byte <= 0x0D (the per-byte path distinguishes stop-chars {0,8,10,13}
                   from writable {1..7,9,11,12}), and when a 4-byte load would cross a 4K page (the
                   source C string may end mid-quad on an unmapped page). Mirrors the Watcom FLAT
                   coniox_putrun SWAR quad path. ci is 4-byte aligned; x86 tolerates the unaligned
                   8-byte store (precedent: coniox_putchxyattrwh fill). runlen is always even in the
                   quad path, so runlen/2 is the qword slot index. */
                {
                        while (remaining - runlen >= 4)
                        {
                                unsigned long quad, hit;
                                /* Page-crossing guard: a 4-byte load must not straddle a 4K page. */
                                if (((size_t) (run + runlen) & 0xFFFu) > (0x1000u - 4u))
                                {
                                        goto perbyte_l1;
                                }
                                quad = *(const unsigned long *) (run + runlen);
                                /* SWAR: any byte <= 0x0D ?  (0x0E0E0E0E / 0x80808080 trick.) */
                                hit = (quad - 0x0E0E0E0Eu) & (~quad) & 0x80808080u;
                                if (hit)
                                {
                                        goto perbyte_l1;
                                }
                                /* All 4 bytes > 13: splat into 2 qwords (4 CHAR_INFOs). lo = [cell(b0),cell(b1)], hi = [cell(b2),cell(b3)]. */
                                {
                                        unsigned long long lo, hi;
                                        lo = ab | (unsigned long long) (quad & 0xFFu) | ((unsigned long long) ((quad >> 8) & 0xFFu) << 32);
                                        hi = ab | (unsigned long long) ((quad >> 16) & 0xFFu) | ((unsigned long long) ((quad >> 24) & 0xFFu) << 32);
                                        ((unsigned long long *) ci)[runlen / 2] = lo;
                                        ((unsigned long long *) ci)[runlen / 2 + 1] = hi;
                                }
                                runlen += 4;
                                continue;

                        perbyte_l1:
                                /* Per-byte fallback for one quad (page-cross or a byte <= 0x0D candidate). */
                                {
                                        unsigned int q;
                                        for (q = 0; q < 4 && runlen < remaining; q++)
                                        {
                                                ch = (unsigned char) run[runlen];
                                                if (ch > '\r')
                                                {
                                                        ((unsigned long *) ci)[runlen] = attrcell | ch;
                                                        runlen++;
                                                        continue;
                                                }
                                                if (ch == 0 || ch == '\r' || ch == '\n' || ch == '\b')
                                                {
                                                        goto cputs_run_done;
                                                }
                                                ((unsigned long *) ci)[runlen] = attrcell | ch;
                                                runlen++;
                                        }
                                }
                        }
                        /* Tail: 0..3 cells, per-byte. */
                        while (runlen < remaining)
                        {
                                ch = (unsigned char) run[runlen];
                                if (ch > '\r')
                                {
                                        ((unsigned long *) ci)[runlen] = attrcell | ch;
                                        runlen++;
                                        continue;
                                }
                                if (ch == 0 || ch == '\r' || ch == '\n' || ch == '\b')
                                {
                                        break;
                                }
                                ((unsigned long *) ci)[runlen] = attrcell | ch;
                                runlen++;
                        }
                cputs_run_done: ;
                }

                if (runlen)
                {
                        /* The run is now part of the pending batch: no WriteConsoleOutputA here.
                           The flush points (the wait points via coniox_flush_cursor(), gotoxy(),
                           every other console write) paint it with one call, so output order never
                           depends on how many cells were deferred. */
                        coniox_out_len += runlen;
                        ti.curx = (unsigned short)(ti.curx + runlen);
                }

                /* A run never crosses the window edge: the wrap is decided once. */
                if (ti.curx > winwidth)
                {
                        ti.curx = (unsigned short) winwidth;
                        coniox_wrap();
                }
                __str += runlen;
        }
        /* Deferred physical cursor sync, exactly like DOS cputs() and putch(): the real cursor is programmed
                at the next wait point (kbhit/getch/cgets/getpass/delay) via coniox_flush_cursor(), or at exit.
                The flag is only raised when the call actually moved the logical cursor: WriteConsoleOutput neither
                reads nor moves the console cursor, so a cputs() that only overwrote cells (empty string, a CR at
                column 1, an LF that scrolled, _wscroll=0 edge output) leaves the physical cursor already in place,
                and the sync it used to trigger was a no-op SetConsoleCursorPosition syscall. */
        if ((ti.curx != oldx) || (ti.cury != oldy))
        {
                coniox_cursor_dirty = 1;
        }
        return (int)(__str - orig);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int cputws(const wchar_t *__str)
{
        const wchar_t *orig = __str;
        const wchar_t *run;
        unsigned int ch;
        int runlen, remaining;
        unsigned long attrcell;
        unsigned long long ab;      /* ab is hoisted: attrcell is constant for the whole call */
        int winwidth;
        int baseX, baseY;
        int oldx, oldy;
        int cellx, celly;
        CHAR_INFO *ci;

        if (__str == NULL)
        {
                return(0);
        }

        coniox_ready();

        winwidth = coniox_winwidth;
        /* Hoisted out of the loop: attrcell and the org+window origin are constant for the whole call. */
        attrcell = (unsigned long) ti.attribute << 16;
        ab = (unsigned long long) attrcell | ((unsigned long long) attrcell << 32);     /* splat for the SWAR quads, once per call */
        baseX = coniox_orgx + ti.winleft - 2;
        baseY = coniox_orgy + ti.wintop - 2;
        oldx = ti.curx;
        oldy = ti.cury;

        while (*__str)
        {
                /* Read the wide char once: three separate comparisons used to reload *__str three times. */
                ch = (unsigned short) *__str;
                /* Carriage return: back to start of line (deferred sync). */
                if (ch == L'\r')
                {
                        coniox_cr();
                        ++__str;
                        continue;
                }

                /* Line feed: advance or scroll the window, keeping the column. */
                if (ch == L'\n')
                {
                        coniox_lf();
                        ++__str;
                        continue;
                }

                /* Backspace: move back without erasing. */
                if (ch == L'\b')
                {
                        coniox_bs();
                        ++__str;
                        continue;
                }

                /* Unicode twin of cputs(): the run extends the pending putch()/putwch()/cputws()
                   batch when it lands exactly one cell past it (same row, wide kind); anything
                   else paints the batch first and opens a new one. No WriteConsoleOutputW here:
                   the flush points paint it (see cputs()). */
                run = __str;
                if (ti.curx > winwidth)
                {
                        ti.curx = (unsigned short) winwidth;
                }
                cellx = baseX + ti.curx;
                celly = baseY + ti.cury;
                if ((coniox_out_len == 0) || (coniox_out_wide != 1) || (celly != coniox_out_y)
                        || (cellx != coniox_out_x + coniox_out_len))
                {
                        coniox_flush_output();
                        coniox_out_x = cellx;
                        coniox_out_y = celly;
                        coniox_out_wide = 1;
                        coniox_out_len = 0;
                }
                remaining = winwidth - ti.curx + 1;
                if (remaining > CONIOX_MAX_CHARINFO - coniox_out_len)
                {
                        remaining = CONIOX_MAX_CHARINFO - coniox_out_len;
                }
                runlen = 0;
                ci = coniox_charinfo + coniox_out_len;  /* the run appends at the batch end; the builder below writes run-relative */

                /* SWAR run-build (Unicode twin of cputs): scan 4 wchars (8 bytes) at a time and splat
                   4 CHAR_INFOs (16 bytes) per quad via two 8-byte stores. Falls back to per-wchar for
                   the tail, for any quad containing a wchar whose 16-bit lane is <= 0x000D (i.e. high
                   byte 0 AND low byte <= 0x0D: the per-wchar path distinguishes stop-chars {0,8,10,13}
                   from writable {1..7,9,11,12} and from fast wchars > 13), and when an 8-byte load
                   would cross a 4K page. ci is 4-byte aligned; x86 tolerates the unaligned 8-byte
                   store. runlen is always even in the quad path, so runlen/2 is the qword slot index. */
                {
                        while (remaining - runlen >= 4)
                        {
                                unsigned long long q, hit;
                                const wchar_t *wp = run + runlen;

                                /* Page-crossing guard: an 8-byte load must not straddle a 4K page. */
                                if (((size_t) wp & 0xFFFu) > (0x1000u - 8u))
                                {
                                        goto perbyte_l2;
                                }
                                q = *(const unsigned long long *) wp;
                                /* Fused 16-bit-lane SWAR test (5.41): high byte 0 AND low byte <= 0x0D is exactly
                                   "lane <= 0x000D", so one subtract-and-mask over the four 16-bit lanes replaces
                                   the byte packing (h and l, ~20 ALU ops) plus the two 32-bit SWAR tests per quad.
                                   A borrow can only start in a hit lane and at most turns a following 0x000E lane
                                   into a false positive, which costs only the per-wchar fallback — never a missed
                                   stop-char (no false negatives). */
                                hit = (q - 0x000E000E000E000EuLL) & (~q) & 0x8000800080008000uLL;
                                if (hit)
                                {
                                        goto perbyte_l2;
                                }
                                /* All 4 wchars fast (> 13): splat into 2 qwords (4 CHAR_INFOs). lo = [cell(w0),cell(w1)], hi = [cell(w2),cell(w3)]. */
                                {
                                        unsigned long long lo, hi;
                                        lo = ab | (unsigned long long) (q & 0xFFFFu) | ((unsigned long long) ((q >> 16) & 0xFFFFu) << 32);
                                        hi = ab | (unsigned long long) ((q >> 32) & 0xFFFFu) | ((unsigned long long) ((q >> 48) & 0xFFFFu) << 32);
                                        ((unsigned long long *) ci)[runlen / 2]     = lo;
                                        ((unsigned long long *) ci)[runlen / 2 + 1] = hi;
                                }
                                runlen += 4;
                                continue;

                        perbyte_l2:
                                /* Per-wchar fallback for one quad (page-cross or a candidate wchar). */
                                {
                                        unsigned int q4;
                                        for (q4 = 0; q4 < 4 && runlen < remaining; q4++)
                                        {
                                                ch = (unsigned short) run[runlen];
                                                if (ch > L'\r')
                                                {
                                                        ((unsigned long *) ci)[runlen] = attrcell | ch;
                                                        runlen++;
                                                        continue;
                                                }
                                                if (ch == 0 || ch == L'\r' || ch == L'\n' || ch == L'\b')
                                                {
                                                        goto cputws_run_done;
                                                }
                                                ((unsigned long *) ci)[runlen] = attrcell | ch;
                                                runlen++;
                                        }
                                }
                        }
                        /* Tail: 0..3 cells, per-wchar. */
                        while (runlen < remaining)
                        {
                                ch = (unsigned short) run[runlen];
                                if (ch > L'\r')
                                {
                                        ((unsigned long *) ci)[runlen] = attrcell | ch;
                                        runlen++;
                                        continue;
                                }
                                if (ch == 0 || ch == L'\r' || ch == L'\n' || ch == L'\b')
                                {
                                        break;
                                }
                                ((unsigned long *) ci)[runlen] = attrcell | ch;
                                runlen++;
                        }
                cputws_run_done: ;
                }

                if (runlen)
                {
                        /* The run joins the pending batch (see cputs()): painted at the next flush
                           point with one WriteConsoleOutputW. */
                        coniox_out_len += runlen;
                        ti.curx = (unsigned short)(ti.curx + runlen);
                }

                /* A run never crosses the window edge: the wrap is decided once. */
                if (ti.curx > winwidth)
                {
                        ti.curx = (unsigned short) winwidth;
                        coniox_wrap();
                }
                __str += runlen;
        }
        /* Deferred physical cursor sync, same precise flag as cputs(): dirty only when the
                logical cursor really moved (see cputs() for the cases that do not). */
        if ((ti.curx != oldx) || (ti.cury != oldy))
        {
                coniox_cursor_dirty = 1;
        }
        return (int)(__str - orig);
}


/* ----------------------------------------------------------------------------------------------------------------- */
static coniox_inline void coniox_putchxyattr(int x, int y, int ch, int attr)
{
        /* Static size/origin: avoids rebuilding two COORD structs on every putch() cell.
           CHAR_INFO is written as a single 32-bit store (char in bits 0-7, attr in 16-23) so the
           high byte of the character field is zero — valid for WriteConsoleOutputA. */
        static const COORD origin = { 0, 0 };
        static const COORD onesize = { 1, 1 };
        CHAR_INFO ci;
        SMALL_RECT r;
        short left = (short) (coniox_orgx + x - 1);
        short top = (short) (coniox_orgy + y - 1);

        /* The cgets()/getpass() erase and any other direct cell write must not be overwritten
           by the deferred putch() run landing after it. */
        coniox_flush_output();

        r.Left = left;
        r.Top = top;
        r.Right = left;
        r.Bottom = top;
        *(unsigned long *) &ci = ((unsigned long) (WORD) attr << 16) | (unsigned char) ch;
        WriteConsoleOutputA(coniox_console_output, &ci, onesize, origin, &r);
}


/* ----------------------------------------------------------------------------------------------------------------- */
static coniox_inline void coniox_putwchxyattr(int x, int y, wchar_t ch, int attr)
{
        static const COORD origin = { 0, 0 };
        static const COORD onesize = { 1, 1 };
        CHAR_INFO ci;
        SMALL_RECT r;
        short left = (short) (coniox_orgx + x - 1);
        short top = (short) (coniox_orgy + y - 1);

        /* The cgetws() erase must not be overwritten by the deferred putch()/putwch() run. */
        coniox_flush_output();

        r.Left = left;
        r.Top = top;
        r.Right = left;
        r.Bottom = top;
        ci.Char.UnicodeChar = ch;
        ci.Attributes = (WORD) attr;
        WriteConsoleOutputW(coniox_console_output, &ci, onesize, origin, &r);
}


/* ----------------------------------------------------------------------------------------------------------------- */
static void coniox_putchxyattrwh(int x, int y, int ch, int attr, int w, int h)
{
        int total;
        unsigned long cell;
        SMALL_RECT r;
        COORD s, c;
        CHAR_INFO *ci;

        /* clrscr()/clreol() fill cells a pending putch() run may still target: the run must
           land BEFORE the fill, or the fill would be painted over. */
        coniox_flush_output();

        if (w <= 0 || h <= 0)
        {
                return;
        }

        total = w * h;
        ci = (total <= CONIOX_MAX_CHARINFO) ? coniox_charinfo : (CHAR_INFO *) malloc((size_t) total * sizeof(CHAR_INFO));
        if (ci == NULL)
        {
                return;
        }

        /* Fill two CHAR_INFO cells per store (8 bytes) via an unsigned long long.
           Win64: native 64-bit stores, unroll by 8 pairs (16 cells) — clrscr 80x50 is
           250 iterations instead of 2000 single-cell stores.
           Win32: each ull store is two 32-bit writes, unroll by 4 pairs (8 cells). */
        cell = ((unsigned long) (WORD) attr << 16) | (unsigned char) ch;
        {
                unsigned long long cellpair;
                unsigned long long *p;
                int pairs;

                cellpair = (unsigned long long) cell | ((unsigned long long) cell << 32);
                p = (unsigned long long *) ci;
                pairs = total >> 1;
#if defined(_WIN64) || defined(__x86_64__) || defined(__amd64__) || defined(_M_X64) || defined(_M_AMD64)
                while (pairs >= 8)
                {
                        p[0] = cellpair;
                        p[1] = cellpair;
                        p[2] = cellpair;
                        p[3] = cellpair;
                        p[4] = cellpair;
                        p[5] = cellpair;
                        p[6] = cellpair;
                        p[7] = cellpair;
                        p += 8;
                        pairs -= 8;
                }
#else
                while (pairs >= 4)
                {
                        p[0] = cellpair;
                        p[1] = cellpair;
                        p[2] = cellpair;
                        p[3] = cellpair;
                        p += 4;
                        pairs -= 4;
                }
#endif
                while (pairs--)
                {
                        *p++ = cellpair;
                }
                if (total & 1)
                {
                        ((unsigned long *) ci)[total - 1] = cell;
                }
        }

        r.Left = (short) (coniox_orgx + x - 1);
        r.Top = (short) (coniox_orgy + y - 1);
        r.Right = (short) (r.Left + w - 1);
        r.Bottom = (short) (r.Top + h - 1);

        s.X = (short) w;
        s.Y = (short) h;
        c.X = 0;
        c.Y = 0;

        WriteConsoleOutputA(coniox_console_output, ci, s, c, &r);
        if (ci != coniox_charinfo)
        {
                free(ci);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
wchar_t getwch(void)
{
        int isext = getch_last_extended_key;    /* read before getch() clears the pending flag */
        int ch = getch();

        if (ch == EOF)
        {
                return((wchar_t) EOF);
        }
        /* An extended-key scan code is not a character: hand it back raw, like getch() itself and
           like the DOS getwch() ((wchar_t) getch()). It used to go through coniox_ansi2unicode(),
           so F1 (scan code 59) came back as the OEM character 59 maps to (';' in CP437) instead of
           59, and a wchar_t app comparing getwch() against the KEY_* constants - or against the
           DOS behaviour - never matched. Only real characters are mapped from the OEM byte to
           Unicode. getwche() already skipped the echo for scan codes (5.12) and cgetws() discards
           them, so only the direct getwch() caller was affected. */
        return(isext ? (wchar_t) ch : coniox_ansi2unicode((char) ch));
}


/* ----------------------------------------------------------------------------------------------------------------- */
wchar_t getwche(void)
{
        int isext = getch_last_extended_key;
        wchar_t ch = getwch();

        if (!isext && ch != 0 && ch != (wchar_t) EOF)
        {
                putwch(ch);
                coniox_flush_cursor();
        }
        return(ch);
}


/* ----------------------------------------------------------------------------------------------------------------- */
static coniox_inline wchar_t coniox_ansi2unicode(char ch)
{
        /* One table load instead of GetOEMCP() + MultiByteToWideChar() per key. The table is
           built in coniox_init() for the active OEM code page. */
        return(coniox_oem2uni[(unsigned char) ch]);
}


/* The key filter kbhit() and getch() share: a character, or one of the keys DOS reports
   as 0 + scan code (F1-F12, the cursor block, Insert, Delete and keypad 5), on key-down. */
static coniox_inline int coniox_key_ready(const INPUT_RECORD *ir)
{
        WORD vk;

        if ((ir->EventType != KEY_EVENT) || (!ir->Event.KeyEvent.bKeyDown))
        {
                return(0);
        }
        vk = ir->Event.KeyEvent.wVirtualKeyCode;
        return((ir->Event.KeyEvent.uChar.AsciiChar != 0) || (vk >= VK_F1 && vk <= VK_F12) || (vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE || vk == VK_CLEAR);
}


/* A WINDOW_BUFFER_SIZE_EVENT was seen: follow the console geometry, like coniox_init()
   did at startup. Shared by kbhit() and getch()'s batch read. */
static void coniox_window_resized(void)
{
        CONSOLE_SCREEN_BUFFER_INFO csbi;

        if (GetConsoleScreenBufferInfo(coniox_console_output, &csbi))
        {
                coniox_orgx = csbi.srWindow.Left;
                coniox_orgy = csbi.srWindow.Top;
                ti.screenwidth = (unsigned short) (csbi.srWindow.Right - csbi.srWindow.Left + 1);
                ti.screenheight = (unsigned short) (csbi.srWindow.Bottom - csbi.srWindow.Top + 1);
        }
        if (ti.winright > ti.screenwidth)
        {
                ti.winright = ti.screenwidth;
        }
        if (ti.winbottom > ti.screenheight)
        {
                ti.winbottom = ti.screenheight;
        }
        if (ti.winleft > ti.winright)
        {
                ti.winleft = ti.winright;
        }
        if (ti.wintop > ti.winbottom)
        {
                ti.wintop = ti.winbottom;
        }
        coniox_winsize();
        if (!coniox_inwindow(ti.winleft + ti.curx - 1, ti.wintop + ti.cury - 1))
        {
                gotoxy(1, 1);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
int getch(void)
{
        INPUT_RECORD ir[16];
        CHAR first_char = 0;            /* the first key of the batch, as two scalar fields: the
                                           ReadConsoleInputA below reuses ir[], so the whole
                                           INPUT_RECORD copy (16-20 bytes) bought nothing over the
                                           4 bytes getch() actually decodes from it */
        WORD first_scan = 0;
        DWORD nevents, i, done, want;
        int have_first;
        int ch = EOF;

        coniox_ready(); /* getch() may be the first conio call: ensure handles */
        coniox_flush_cursor();  /* wait point: paint the deferred output run, sync the cursor */
        if (getch_last_extended_key)
        {
                ch = getch_last_extended_key;
                getch_last_extended_key = 0;
                /* A pending scan code is not a wait point, but output may have moved the logical
                   cursor since the matching 0 was returned; the flush above covers it. */
                return(ch);
        }
        if (!coniox_input_ok)
        {
                return(EOF);    /* redirected input (GetConsoleMode failed at init) */
        }
        if (coniox_keyfifo_count != 0)
        {
                /* Batch-read leftover: the oldest queued key needs no syscall at all (and none of
                   the two SetConsoleMode calls around a real read either). The two decoded fields
                   are read straight from the slot - no whole INPUT_RECORD copy. */
                INPUT_RECORD *slot = &coniox_keyfifo[coniox_keyfifo_head];

                ch = (unsigned char) slot->Event.KeyEvent.uChar.AsciiChar;
                if (ch == 0)
                {
                        getch_last_extended_key = slot->Event.KeyEvent.wVirtualScanCode;
                }
                coniox_keyfifo_head = (coniox_keyfifo_head + 1) % CONIOX_KEYFIFO_SIZE;
                coniox_keyfifo_count--;
                return(ch);
        }
        if (coniox_input_mode & ENABLE_PROCESSED_INPUT)
        {
                /* Ctrl+C is a key, not a signal. When the resting mode never had the bit, the two
                   SetConsoleMode calls around the read are no-ops and both are skipped: 2 syscalls
                   less per key (getch/getwch/getche/cgets/getpass/cscanf all funnel through here). */
                SetConsoleMode(coniox_console_input, coniox_input_mode & ~(DWORD)ENABLE_PROCESSED_INPUT);
        }
        have_first = 0;
        for (;;)
        {
                /* Batch read: one Peek + one Read serve every queued event (a paste burst of N keys
                   costs one read, not N), in the same event order. The room left in the FIFO bounds
                   the batch, so it can never overflow; coniox_key_ready() is the exact filter
                   kbhit() uses, so getch() and kbhit() always agree on what a key is. */
                want = (DWORD) (CONIOX_KEYFIFO_SIZE - coniox_keyfifo_count);
                if (want > (DWORD) (sizeof(ir) / sizeof(ir[0])))
                {
                        want = (DWORD) (sizeof(ir) / sizeof(ir[0]));
                }
                if (!PeekConsoleInputA(coniox_console_input, ir, want, &nevents) || nevents == 0)
                {
                        WaitForSingleObject(coniox_console_input, INFINITE);
                        continue;
                }
                for (i = 0; i < nevents; i++)
                {
                        if (coniox_key_ready(&ir[i]))
                        {
                                if (have_first == 0)
                                {
                                        first_char = ir[i].Event.KeyEvent.uChar.AsciiChar;
                                        first_scan = ir[i].Event.KeyEvent.wVirtualScanCode;
                                        have_first = 1;
                                }
                                else
                                {
                                        coniox_keyfifo[(coniox_keyfifo_head + coniox_keyfifo_count) % CONIOX_KEYFIFO_SIZE] = ir[i];
                                        coniox_keyfifo_count++;
                                }
                        }
                        else if (ir[i].EventType == WINDOW_BUFFER_SIZE_EVENT)
                        {
                                coniox_window_resized();
                        }
                }
                if (!ReadConsoleInputA(coniox_console_input, ir, nevents, &done) || done != nevents)
                {
                        /* Nothing was consumed: undo the FIFO pushes (their events are still in the
                           queue) and report EOF, like 5.46 did when its read failed. */
                        coniox_keyfifo_head = 0;
                        coniox_keyfifo_count = 0;
                        break;
                }
                if (have_first != 0)
                {
                        ch = (unsigned char) first_char;
                        if (ch == 0)
                        {
                                getch_last_extended_key = first_scan;
                        }
                        break;
                }
                /* The batch held only events coniox discards (key releases, resizes, mouse): wait
                   for a real key. */
        }
        if (coniox_input_mode & ENABLE_PROCESSED_INPUT)
        {
                SetConsoleMode(coniox_console_input, coniox_input_mode);        /* restore the cached resting mode */
        }
        return(ch);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void gotoxy(int __x, int __y)
{
        COORD c;

        coniox_ready();
        /* Paint the deferred putch()/putwch() run first: a cursor move must not overtake the
           cells written before it (cgets()/cgetws() backspace positions the cursor, then
           erases the cell). The same-position short-circuit below still returns without any
           console call, so it keeps its zero-syscall cost. */
        coniox_flush_output();
        /* Short-circuit: if the logical position is already (__x,__y) and the hardware cursor is
           synced (not dirty), SetConsoleCursorPosition would be a no-op. Mirrors the DOS gotoxy()
           BDA-peek short-circuit (peekw(0x40,0x50) == target). Saves the syscall on the
           flush_cursor-driven gotoxy(ti.curx,ti.cury) calls fired by kbhit()/getch()/delay(). */
        if ((__x == ti.curx) && (__y == ti.cury) && (!coniox_cursor_dirty))
        {
                return;
        }
        if (!coniox_inwindow(ti.winleft + __x - 1, ti.wintop + __y - 1))
        {
                return;
        }
        ti.curx = (unsigned short) __x;
        ti.cury = (unsigned short) __y;
        coniox_cursor_dirty = 0;        /* gotoxy leaves the physical cursor up to date (or hidden) */
        if (coniox_setcursortype != _NOCURSOR)
        {
                c.X = (short) (coniox_orgx + ti.winleft + ti.curx - 2);
                c.Y = (short) (coniox_orgy + ti.wintop + ti.cury - 2);
                SetConsoleCursorPosition(coniox_console_output, c);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
void clrscr(void)
{
        gotoxy(1, 1);
        coniox_putchxyattrwh(ti.winleft, ti.wintop, ' ', ti.attribute, coniox_winwidth, coniox_winheight);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void textattr(int __newattr)
{
        unsigned short na;

        coniox_ready();
        na = (unsigned short) (__newattr & 0xFF);
        ti.attribute = na;
        /* No coniox output path reads the console's current attribute (every cell carries its
           own via CHAR_INFO), so the kernel call here only matters for stdio printf sync.
           Skip it when the attribute is unchanged — color setup is called very frequently. */
        if (na != coniox_last_console_attr)
        {
                coniox_last_console_attr = na;
                SetConsoleTextAttribute(coniox_console_output, na);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* Scroll the current window row up (delline: delete the current line) or down (insline: open a blank line).
   The two public functions differ only in which rows are the scroll source and destination, so they share
   the validation, the last-line clear fallback, the CHAR_INFO fill and the ScrollConsoleScreenBuffer call. */
static void coniox_scroll_line(int ins)
{
        COORD c;
        SMALL_RECT r;
        CHAR_INFO ci;
        int baseX, baseY;

        coniox_ready();
        /* A scroll moves cells a pending putch() run may still target: paint the run first,
           then move it - otherwise the scroll would relocate blank cells and the run would
           land on top of the result. delline()/insline()/coniox_scrollup() all come through
           here, which is what keeps putch()/cputs() output ordered across LF scrolls. */
        coniox_flush_output();
        /* Last window line (or a one-line window): the scroll rectangle is empty and ScrollConsoleScreenBuffer would fail, so clear the line instead. */
        if (ti.cury >= coniox_winheight)
        {
                coniox_putchxyattrwh(ti.winleft, ti.wintop + ti.cury - 1, ' ', ti.attribute, coniox_winwidth, 1);
                return;
        }
        /* Hoisted once: the org+window origin is constant for the call, only ti.cury selects the row. */
        baseX = coniox_orgx + ti.winleft - 1;
        baseY = coniox_orgy + ti.wintop - 1;
        c.X = (short) baseX;
        r.Left = c.X;
        r.Right = (short) (baseX + coniox_winwidth - 1);
        if (ins)
        {
                /* Insert: scroll cury..winbottom-2 down by one; the current row becomes the blank. */
                c.Y = (short) (baseY + ti.cury);
                r.Top = (short) (baseY + ti.cury - 1);
                r.Bottom = (short) (baseY + coniox_winheight - 2);
        }
        else
        {
                /* Delete: scroll cury+1..winbottom-1 up into the current row. */
                c.Y = (short) (baseY + ti.cury - 1);
                r.Top = (short) (baseY + ti.cury);
                r.Bottom = (short) (baseY + coniox_winheight - 1);
        }
        ci.Attributes = ti.attribute;
        /* ScrollConsoleScreenBuffer has no ANSI variant: it always reads Char.UnicodeChar, so write the whole WCHAR, not just its low byte. */
        ci.Char.UnicodeChar = L' ';
        ScrollConsoleScreenBuffer(coniox_console_output, &r, NULL, c, &ci);
        /* ScrollConsoleScreenBuffer does not move the console cursor; the sync happens via coniox_flush_cursor(). */
}


/* ----------------------------------------------------------------------------------------------------------------- */
void delline(void)
{
        coniox_scroll_line(0);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void insline(void)
{
        coniox_scroll_line(1);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int gettext(int __left, int __top, int __right, int __bottom, void *__destin)
{
        int i;
        int total;
        int ok;
        SMALL_RECT r;
        unsigned short *buf;
        COORD s, c = { 0,0 };
        CHAR_INFO *ci;


        coniox_ready();
        coniox_flush_output();  /* gettext() must read what putch() wrote, like the DOS VRAM read does */
        /* Borland-style validation: rectangle inside the absolute screen. */
        if (__destin == NULL || __left < 1 || __top < 1 || __right > ti.screenwidth || __bottom > ti.screenheight || __right < __left || __bottom < __top)
        {
                return(0);
        }
        total = (__right - __left + 1) * (__bottom - __top + 1);
        ci = (total <= CONIOX_MAX_CHARINFO) ? coniox_charinfo : (CHAR_INFO *) malloc((size_t) total * sizeof(CHAR_INFO));
        if (ci == NULL)
        {
                return(0);
        }


        r.Left = (short) (coniox_orgx + __left - 1);
        r.Top = (short) (coniox_orgy + __top - 1);
        r.Right = (short) (coniox_orgx + __right - 1);
        r.Bottom = (short) (coniox_orgy + __bottom - 1);
        s.X = (short) (__right - __left + 1);
        s.Y = (short) (__bottom - __top + 1);
        buf = (unsigned short *) __destin;
        ok = ReadConsoleOutputA(coniox_console_output, ci, s, c, &r);
        /* Four cells per pass: two 8-byte loads from ci (4 CHAR_INFO) and one 8-byte store to
           buf (4 packed cells). Halves the loop iterations and the store count vs the 2-cell
           pass; on Win64 the 8-byte store is native. Each CHAR_INFO has char in bits 0-7,
           attribute in bits 16-23; the cell word is char | (attr << 8). x86 tolerates the
           unaligned 8-byte load / 8-byte store. Mirrors the cputs()/cputws() SWAR splat. */
        {
                int quads;

                quads = total >> 2;
                for (i = 0; ok && i < quads; i++)
                {
                        unsigned long long q0 = ((unsigned long long *) ci)[i * 2];
                        unsigned long long q1 = ((unsigned long long *) ci)[i * 2 + 1];
                        unsigned long v0 = (unsigned long) q0;
                        unsigned long v1 = (unsigned long) (q0 >> 32);
                        unsigned long v2 = (unsigned long) q1;
                        unsigned long v3 = (unsigned long) (q1 >> 32);
                        unsigned long c0 = (v0 & 0xFF) | ((v0 >> 8) & 0xFF00);
                        unsigned long c1 = (v1 & 0xFF) | ((v1 >> 8) & 0xFF00);
                        unsigned long c2 = (v2 & 0xFF) | ((v2 >> 8) & 0xFF00);
                        unsigned long c3 = (v3 & 0xFF) | ((v3 >> 8) & 0xFF00);
                        ((unsigned long long *) buf)[i] = (unsigned long long) c0
                                                        | ((unsigned long long) c1 << 16)
                                                        | ((unsigned long long) c2 << 32)
                                                        | ((unsigned long long) c3 << 48);
                }
                /* 2-cell tail. */
                if (ok && (total & 2))
                {
                        unsigned long long q = ((unsigned long long *) ci)[quads * 2];
                        unsigned long v0 = (unsigned long) q;
                        unsigned long v1 = (unsigned long) (q >> 32);
                        unsigned long c0 = (v0 & 0xFF) | ((v0 >> 8) & 0xFF00);
                        unsigned long c1 = (v1 & 0xFF) | ((v1 >> 8) & 0xFF00);
                        ((unsigned long *) buf)[quads * 2] = c0 | (c1 << 16);
                }
                /* 1-cell tail. */
                if (ok && (total & 1))
                {
                        unsigned long v = ((unsigned long *) ci)[total - 1];
                        buf[total - 1] = (unsigned short) ((v & 0xFF) | ((v >> 8) & 0xFF00));
                }
        }
        if (ci != coniox_charinfo)
        {
                free(ci);
        }
        return(ok ? 1 : 0);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int movetext(int __left, int __top, int __right, int __bottom, int __destleft, int __desttop)
{
        COORD s, c = { 0, 0 };
        SMALL_RECT r;
        CHAR_INFO *scratch;
        int w, h, total, ok;

        coniox_ready();
        coniox_flush_output();  /* the move must read (and leave) the deferred putch() cells in place */

        /* Borland-style validation: source and destination inside the screen. */
        if (__left < 1 || __top < 1 || __right < __left || __bottom < __top || __right > ti.screenwidth || __bottom > ti.screenheight)
        {
                return(0);
        }
        if (__destleft < 1 || __desttop < 1 || __destleft + (__right - __left) > ti.screenwidth || __desttop + (__bottom - __top) > ti.screenheight)
        {
                return(0);
        }
        if (__left == __destleft && __top == __desttop)
        {
                return(1);
        }

        w = __right - __left + 1;
        h = __bottom - __top + 1;
        total = w * h;
        scratch = (total <= CONIOX_MAX_CHARINFO) ? coniox_charinfo : (CHAR_INFO *) malloc((size_t) total * sizeof(CHAR_INFO));
        if (scratch == NULL)
        {
                return(0);
        }

        r.Left = (short) (coniox_orgx + __left - 1);
        r.Top = (short) (coniox_orgy + __top - 1);
        r.Right = (short) (coniox_orgx + __right - 1);
        r.Bottom = (short) (coniox_orgy + __bottom - 1);
        s.X = (short) w;
        s.Y = (short) h;
        ok = ReadConsoleOutputW(coniox_console_output, scratch, s, c, &r);
        if (ok)
        {
                r.Left = (short) (coniox_orgx + __destleft - 1);
                r.Top = (short) (coniox_orgy + __desttop - 1);
                r.Right = (short) (coniox_orgx + __destleft + w - 2);
                r.Bottom = (short) (coniox_orgy + __desttop + h - 2);
                ok = WriteConsoleOutputW(coniox_console_output, scratch, s, c, &r);
        }
        if (scratch != coniox_charinfo)
        {
                free(scratch);
        }
        return(ok ? 1 : 0);
}


/* ----------------------------------------------------------------------------------------------------------------- */
int puttext(int __left, int __top, int __right, int __bottom, void *__source)
{
        int i;
        int total;
        int ok;
        SMALL_RECT r;
        unsigned short *ci;
        COORD s, c = { 0,0 };
        CHAR_INFO *buffer;


        coniox_ready();
        coniox_flush_output();  /* pending putch() cells must not land on top of puttext() */
        /* Borland-style validation: rectangle inside the absolute screen. */
        if (__source == NULL || __left < 1 || __top < 1 || __right > ti.screenwidth || __bottom > ti.screenheight || __right < __left || __bottom < __top)
        {
                return(0);
        }
        total = (__right - __left + 1) * (__bottom - __top + 1);
        buffer = (total <= CONIOX_MAX_CHARINFO) ? coniox_charinfo : (CHAR_INFO *) malloc((size_t) total * sizeof(CHAR_INFO));
        if (buffer == NULL)
        {
                return(0);
        }

        r.Left = (short) (coniox_orgx + __left - 1);
        r.Top = (short) (coniox_orgy + __top - 1);
        r.Right = (short) (coniox_orgx + __right - 1);
        r.Bottom = (short) (coniox_orgy + __bottom - 1);
        s.X = (short) (__right - __left + 1);
        s.Y = (short) (__bottom - __top + 1);

        ci = (unsigned short *) __source;
        /* Four cells per pass: one 8-byte load from the source (4 ushorts) and two 8-byte stores
           to buffer (4 CHAR_INFO). Halves the loop iterations and the load count vs the 2-cell
           pass; on Win64 the 8-byte load is native. Each cell word is char | (attr << 8); the
           CHAR_INFO form is char | padding | (attr << 16). x86 tolerates the unaligned 8-byte
           load / 8-byte store. Mirrors the cputs()/cputws() SWAR splat. */
        {
                int quads;

                quads = total >> 2;
                for (i = 0; i < quads; i++)
                {
                        unsigned long long sq = ((unsigned long long *) ci)[i];
                        unsigned long s0 = (unsigned long) sq;
                        unsigned long s1 = (unsigned long) (sq >> 32);
                        unsigned long long out0, out1;
                        out0 = (unsigned long long) ((s0 & 0xFF) | (((s0 >> 8) & 0xFF) << 16))
                             | ((unsigned long long) (((s0 >> 16) & 0xFF) | (((s0 >> 24) & 0xFF) << 16)) << 32);
                        out1 = (unsigned long long) ((s1 & 0xFF) | (((s1 >> 8) & 0xFF) << 16))
                             | ((unsigned long long) (((s1 >> 16) & 0xFF) | (((s1 >> 24) & 0xFF) << 16)) << 32);
                        ((unsigned long long *) buffer)[i * 2]     = out0;
                        ((unsigned long long *) buffer)[i * 2 + 1] = out1;
                }
                /* 2-cell tail. */
                if (total & 2)
                {
                        unsigned long spair = ((unsigned long *) ci)[quads * 2];
                        unsigned long long out;
                        out = (unsigned long long) ((spair & 0xFF) | (((spair >> 8) & 0xFF) << 16))
                            | ((unsigned long long) (((spair >> 16) & 0xFF) | (((spair >> 24) & 0xFF) << 16)) << 32);
                        ((unsigned long long *) buffer)[quads * 2] = out;
                }
                /* 1-cell tail. */
                if (total & 1)
                {
                        unsigned short cell = ci[total - 1];
                        ((unsigned long *) buffer)[total - 1] = (unsigned long) (cell & 0xFF) | ((unsigned long) (cell >> 8) << 16);
                }
        }
        ok = WriteConsoleOutputA(coniox_console_output, buffer, s, c, &r);
        if (buffer != coniox_charinfo)
        {
                free(buffer);
        }
        return(ok ? 1 : 0);
}


/* ----------------------------------------------------------------------------------------------------------------- */
typedef char coniox_wchar_info_size_check[(sizeof(wchar_info) == sizeof(CHAR_INFO)) ? 1 : -1];

/* Shared validate + rect/size setup for putwtext/getwtext: wchar_info and CHAR_INFO share
   the WCHAR+WORD (4-byte) layout, so the console reads/writes the caller buffer directly —
   no conversion pass, no scratch copy. The two public functions differ only in direction. */
static int coniox_wtext_io(int left, int top, int right, int bottom, void *buf, int is_write)
{
        SMALL_RECT r;
        COORD s, c = { 0, 0 };

        coniox_ready();
        coniox_flush_output();  /* putwtext()/getwtext() see and leave the deferred putch() cells */
        /* Borland-style validation: rectangle inside the absolute screen. */
        if (buf == NULL || left < 1 || top < 1 || right > ti.screenwidth || bottom > ti.screenheight || right < left || bottom < top)
        {
                return(0);
        }
        r.Left = (short) (coniox_orgx + left - 1);
        r.Top = (short) (coniox_orgy + top - 1);
        r.Right = (short) (coniox_orgx + right - 1);
        r.Bottom = (short) (coniox_orgy + bottom - 1);
        s.X = (short) (right - left + 1);
        s.Y = (short) (bottom - top + 1);
        if (is_write)
        {
                return(WriteConsoleOutputW(coniox_console_output, (const CHAR_INFO *) buf, s, c, &r) ? 1 : 0);
        }
        return(ReadConsoleOutputW(coniox_console_output, (CHAR_INFO *) buf, s, c, &r) ? 1 : 0);
}
/* ----------------------------------------------------------------------------------------------------------------- */
int putwtext(int __left, int __top, int __right, int __bottom, const wchar_info *__source)
{
        return(coniox_wtext_io(__left, __top, __right, __bottom, (void *) __source, 1));
}
/* ----------------------------------------------------------------------------------------------------------------- */
int getwtext(int __left, int __top, int __right, int __bottom, wchar_info *__destin)
{
        return(coniox_wtext_io(__left, __top, __right, __bottom, (void *) __destin, 0));
}
/* ----------------------------------------------------------------------------------------------------------------- */
void textmode(int __newmode)
{
        CONSOLE_SCREEN_BUFFER_INFO csbi;

        coniox_ready();
        coniox_flush_output();  /* pending cells target the old buffer geometry: paint before the resize */
        /* A mode switch reprograms the console cursor shape to the new buffer's default, so the
           coniox_cursor_shape_set cache no longer reflects reality: force the _setcursortype() below
           (and any later same-style call) to actually reprogram the shape. */
        coniox_cursor_shape_set = 0;

        if (__newmode == LASTMODE)
        {
                __newmode = ti.currmode;
        }
        /* DigitalMars crashes if SetConsoleScreenBufferInfoEx is used */
        #if (!defined(__ZTC__))
                if (__newmode == _ORIGMODE)
                {
                        /* Restore the visible size captured at init: the C40/C80 mode value alone cannot express an 80x50 (or 40x14) startup. */
                        CONSOLE_SCREEN_BUFFER_INFOEX info;

                        info.cbSize = sizeof(info);
                        if (GetConsoleScreenBufferInfoEx(coniox_console_output, &info))
                        {
                                info.dwSize.X = (short) coniox_origw;
                                info.dwSize.Y = (short) coniox_origh;
                                info.srWindow.Left = 0;
                                info.srWindow.Top = 0;
                                info.srWindow.Right = (short) (coniox_origw - 1);
                                info.srWindow.Bottom = (short) (coniox_origh - 1);
                                info.dwCursorPosition.X = 0;
                                info.dwCursorPosition.Y = 0;
                                if (SetConsoleScreenBufferInfoEx(coniox_console_output, &info))
                                {
                                        ti.currmode = (unsigned short) ((coniox_origw <= 40) ? C40 : C80);
                                }
                        }
                }
                else if (__newmode != ti.currmode)
                {
                        /* Mode table: first match wins; any unlisted mode falls back to 80x25. */
                        static const struct { int mode; short w, h; } coniox_modes[] =
                        {
                                { C40X14, 40, 14 }, { BW40X14, 40, 14 },
                                { C40X21, 40, 21 }, { BW40X21, 40, 21 },
                                { C40X28, 40, 28 }, { BW40X28, 40, 28 },
                                { C40X43, 40, 43 }, { BW40X43, 40, 43 },
                                { C40X50, 40, 50 }, { BW40X50, 40, 50 },
                                { C40X60, 40, 60 }, { BW40X60, 40, 60 },
                                { MONO14, 80, 14 }, { C80X14, 80, 14 }, { BW80X14, 80, 14 },
                                { MONO21, 80, 21 }, { C80X21, 80, 21 }, { BW80X21, 80, 21 },
                                { MONO28, 80, 28 }, { C80X28, 80, 28 }, { BW80X28, 80, 28 },
                                { MONO43, 80, 43 }, { C80X43, 80, 43 }, { BW80X43, 80, 43 },
                                { MONO50, 80, 50 }, { C80X50, 80, 50 }, { BW80X50, 80, 50 },
                                { MONO60, 80, 60 }, { C80X60, 80, 60 }, { BW80X60, 80, 60 },
                                { C4350,  80, 50 },
                                { BW40,   40, 25 }, { C40,    40, 25 },
                                { BW80,   80, 25 }, { C80,    80, 25 },
                                { MONO,   80, 25 }
                        };
                        CONSOLE_SCREEN_BUFFER_INFOEX info;
                        unsigned int mi;

                        info.cbSize = sizeof(info);
                        /* A failed Get would leave garbage geometry for SetConsoleScreenBufferInfoEx to apply: skip the resize instead. */
                        if (GetConsoleScreenBufferInfoEx(coniox_console_output, &info))
                        {
                                info.dwSize.X = 80;
                                info.dwSize.Y = 25;
                                for (mi = 0; mi < sizeof(coniox_modes) / sizeof(coniox_modes[0]); mi++)
                                {
                                        if (coniox_modes[mi].mode == __newmode)
                                        {
                                                info.dwSize.X = coniox_modes[mi].w;
                                                info.dwSize.Y = coniox_modes[mi].h;
                                                break;
                                        }
                                }
                                /* SetConsoleScreenBufferInfoEx applies the whole structure: the window and the cursor must fit the new buffer size, or the call fails. */
                                info.srWindow.Left = 0;
                                info.srWindow.Top = 0;
                                info.srWindow.Right = info.dwSize.X - 1;
                                info.srWindow.Bottom = info.dwSize.Y - 1;
                                info.dwCursorPosition.X = 0;
                                info.dwCursorPosition.Y = 0;
                                info.dwMaximumWindowSize = info.dwSize;
                                if (SetConsoleScreenBufferInfoEx(coniox_console_output, &info))
                                {
                                        ti.currmode = (unsigned short) __newmode;
                                }
                        }
                }
        #endif
        /* Like DOS: the window is the whole visible area again and the attribute goes back to the startup one. */
        if (GetConsoleScreenBufferInfo(coniox_console_output, &csbi))
        {
                coniox_orgx = csbi.srWindow.Left;
                coniox_orgy = csbi.srWindow.Top;
                ti.screenwidth = (unsigned short) (csbi.srWindow.Right - csbi.srWindow.Left + 1);
                ti.screenheight = (unsigned short) (csbi.srWindow.Bottom - csbi.srWindow.Top + 1);
                ti.winleft = 1;
                ti.wintop = 1;
                ti.winright = ti.screenwidth;
                ti.winbottom = ti.screenheight;
                coniox_winsize();
        }
        textattr(ti.normattr);
        clrscr();
        _setcursortype(_NORMALCURSOR);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void _setcursortype(int __cur_t)
{
        CONSOLE_CURSOR_INFO cci;

        coniox_ready();
        /* Short-circuit when the style is unchanged AND the shape has been programmed at least
           once (coniox_setcursortype defaults to _NORMALCURSOR before any call, so the first call
           must run to actually set the console's cursor shape). Saves the SetConsoleCursorInfo
           syscall on redundant calls (textmode() re-init, defensive "ensure cursor visible"). */
        if (coniox_cursor_shape_set && (__cur_t == coniox_setcursortype))
        {
                return;
        }
        coniox_setcursortype = __cur_t;
        coniox_cursor_shape_set = 1;
        switch(__cur_t)
        {
                case _NOCURSOR:
                        cci.dwSize = 100;
                        cci.bVisible = FALSE;
                        break;
                case _SOLIDCURSOR:
                        cci.dwSize = 100;
                        cci.bVisible = TRUE;
                        break;
                case _NORMALCURSOR:
                default:
                        cci.dwSize = 10;
                        cci.bVisible = TRUE;
        }
        SetConsoleCursorInfo(coniox_console_output, &cci);

        /* gotoxy() does not move the physical cursor while hidden (_NOCURSOR) but still clears the dirty flag; raise it so the same-position fast path of gotoxy() cannot skip the reposition when re-enabled. */
        if (__cur_t != _NOCURSOR)
        {
                coniox_cursor_dirty = 1;
                gotoxy(ti.curx, ti.cury);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
int kbhit(void)
{
        DWORD nevents = 0, i, done;
        INPUT_RECORD ir[16];

        coniox_ready();
        /* Always sync the deferred cursor first: even a pending extended key is a user-visible
           wait point (apps poll kbhit between putch runs), so the physical cursor must not lag.
           coniox_flush_cursor() also paints the deferred putch()/putwch() run. */
        coniox_flush_cursor();
        if (getch_last_extended_key)
        {
                return(getch_last_extended_key);
        }
        if (coniox_keyfifo_count != 0)
        {
                return(1);      /* the getch() batch reader already holds a decoded key */
        }

        /* Peek a batch of events: the leading ones that are not a key (key releases, resizes, mouse) are dropped with a single ReadConsoleInput instead of a Peek + Read pair each. */
        while (PeekConsoleInputA(coniox_console_input, ir, (DWORD) (sizeof(ir) / sizeof(ir[0])), &nevents) && nevents != 0)
        {
                i = 0;
                while (i < nevents)
                {
                        if (coniox_key_ready(&ir[i]))
                        {
                                break;
                        }
                        if (ir[i].EventType == WINDOW_BUFFER_SIZE_EVENT)
                        {
                                coniox_window_resized();
                        }
                        i++;
                }
                /* Drop the i events that are not a key; the key itself (i < nevents) stays at the head of the queue for getch(). */
                if (i != 0 && (!ReadConsoleInputA(coniox_console_input, ir, i, &done) || done == 0))
                {
                        return(0);
                }
                if (i < nevents)
                {
                        return(1);
                }
                if (nevents < (DWORD) (sizeof(ir) / sizeof(ir[0])))
                {
                        return(0);      /* the batch covered the whole queue and it is now empty: no second Peek needed */
                }
        }
        return(0);
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* Shared key-event push for ungetch/ungetwch: builds a down+up INPUT_RECORD pair and
   writes it to the console input queue. The two public functions differ only in the
   union char field (AsciiChar vs UnicodeChar) and the A/W write call. */
static int coniox_ungetk(int ch, int is_wide)
{
        INPUT_RECORD ir[2];
        DWORD written;
        BOOL ok;

        coniox_ready();
        ir[0].EventType = KEY_EVENT;
        ir[0].Event.KeyEvent.bKeyDown = TRUE;
        ir[0].Event.KeyEvent.wRepeatCount = 1;
        ir[0].Event.KeyEvent.wVirtualKeyCode = 0;
        ir[0].Event.KeyEvent.wVirtualScanCode = 0;
        if (is_wide)
        {
                ir[0].Event.KeyEvent.uChar.UnicodeChar = (wchar_t) ch;
        }
        else
        {
                ir[0].Event.KeyEvent.uChar.AsciiChar = (CHAR) ch;
        }
        ir[0].Event.KeyEvent.dwControlKeyState = 0;
        ir[1] = ir[0];
        ir[1].Event.KeyEvent.bKeyDown = FALSE;
        ok = is_wide ? WriteConsoleInputW(coniox_console_input, ir, 2, &written)
                     : WriteConsoleInputA(coniox_console_input, ir, 2, &written);
        return((ok && written == 2) ? ch : EOF);
}
/* ----------------------------------------------------------------------------------------------------------------- */
int ungetch(int __ch)
{
        return(coniox_ungetk(__ch, 0));
}


/* ----------------------------------------------------------------------------------------------------------------- */
wchar_t ungetwch(wchar_t __ch)
{
        return((wchar_t) coniox_ungetk(__ch, 1));
}


/* ----------------------------------------------------------------------------------------------------------------- */
void delay(unsigned int ms)
{
        coniox_flush_cursor();
        Sleep(ms);
}

#endif /* ((__WIN32__) || (__WINDOWS__) || (__NT__)) || (_WIN32) */


/* ----------------------------------------------------------------------------------------------------------------- */
/* DOS ONLY (Non portable) */
/* ----------------------------------------------------------------------------------------------------------------- */
#if ((__DOS__) || (__MSDOS__))

static void coniox_idle(void);
static int coniox_get_is_emulator(void);
static coniox_inline int coniox_emulator(void);
static int coniox_detect_dosbox_vesa(void);
#if (defined(__DJGPP__)) || (defined(__FLAT__))
static int coniox_dpmi_alloc_dos(unsigned int bytes, unsigned int *seg, unsigned int *sel);
static void coniox_dpmi_free_dos(unsigned int sel);
#endif
static void coniox_blink(unsigned int blink);
static void coniox_enhanced_palette(unsigned int pal);
static void coniox_exit(void);
static int coniox_is_emulator = -1;      /* -1 = not detected yet: the probe (port 4F4h + VBE INT 10h) only runs when delline()/insline() need it, never at startup */
static unsigned short coniox_kb_start = 0;      /* BIOS keyboard buffer start (BDA 0040:0080), cached at init; getch()/ungetch() read this instead of two far peeks per key */
static unsigned short coniox_kb_end = 0;        /* BIOS keyboard buffer end   (BDA 0040:0082), cached at init */
static int coniox_origmode = -1;                /* video mode at program startup, captured once at the first init; textmode(_ORIGMODE) restores it */

/* ----------------------------------------------------------------------------------------------------------------- */
void coniox_init(const void* title)
{
        unsigned int cursor;
        unsigned char bioswidth = 0;
        union REGS r;

        (void) title;   /* W303: suppress unused parameter warning */

        /* Already initialized? screenwidth is 0 only before the first coniox_init(); textmode() resets it to 0 to force reinitialization. */
        if (ti.screenwidth != 0)
        {
                return;
        }


        #if (defined(__DJGPP__))
                __djgpp_nearptr_enable();
        #endif

        /* Get current video mode */
        if (ti.currmode != C4350)
        {
                if (directvideo)
                {
                        ti.currmode = peekb(0x40, 0x49) & 0x7F; /* mask the BIOS no-clear flag, like the INT 10h path */
                }
                else
                {
                        r.h.ah = 0xF;
                        coniox_int86(0x10, &r, &r);
                        ti.currmode = r.h.al & 0x7F;
                        bioswidth = r.h.ah;     /* AH=0Fh also reports the column count: reused below instead of a second INT 10h call */
                }
        }
        /* textmode(_ORIGMODE) must restore the mode the program started in, so it is captured here,
           once: re-inits after textmode() would otherwise overwrite it with the switched-to mode. */
        if (coniox_origmode < 0)
        {
                coniox_origmode = ti.currmode;
        }

        #if (defined(__FLAT__))
                coniox_vram = (unsigned short *) ((ti.currmode == MONO) ? 0x000B0000UL : 0x000B8000UL);
        #elif (defined(__DJGPP__))
                coniox_vram = (unsigned short *) (((ti.currmode == MONO) ? 0x000B0000UL : 0x000B8000UL) + __djgpp_conventional_base);
        #else
                coniox_vram = MK_FP((ti.currmode == MONO) ? 0xB000 : 0xB800, 0);
        #endif

        /* Base for 6845 CRT controller: keep the default 0x3D4 even if the adapter
                is monochrome (BDA 0040:0063 = 0x3B4). Programming the cursor through
                3B4h leaves it broken on emulators and some VGA boards. */

        /* Get cursor position */
        if (directvideo)
        {
                cursor = peekw(0x40, 0x50);
                ti.curx = (cursor & 0xFF) + 1;
                ti.cury = ((cursor >> 8) & 0xFF) + 1;
        }
        else
        {
                r.h.ah = 0x3;
                r.h.bh = 0;
                coniox_int86(0x10, &r, &r);
                ti.curx = r.h.dl + 1;
                ti.cury = r.h.dh + 1;
        }

        /* Get screen mode */
        if (directvideo)
        {
                ti.screenwidth = peekw(0x40, 0x4A);
                if (ti.currmode == C4350)
                {
                        ti.screenheight = 50;
                }
                else
                {
                        ti.screenheight = peekb(0x40, 0x84) + 1;
                }
        }
        else
        {
                ti.screenwidth = bioswidth;     /* already read by the AH=0Fh call above */
                if (ti.currmode == C4350)
                {
                        ti.screenheight = 50;
                }
                else
                {
                        ti.screenheight = peekb(0x40, 0x84) + 1;        /* INT 10h AH=0Fh reports no row count: use the BDA one, validated below */
                }
        }
        /* BDA 0040:0084 is only meaningful on EGA/VGA-class systems.
                Reject implausible heights (including the pre-EGA value 1). */
        if (ti.screenheight < 2 || ti.screenheight > 128)
        {
                ti.screenheight = 25;
        }
        /* Same plausibility check for the column count: BDA 0040:004A is only
           meaningful once the mode has been set. Reject garbage before it
           reaches coniox_winsize()/coniox_offset(), which would compute
           addresses outside the VRAM window. */
        if (ti.screenwidth < 2 || ti.screenwidth > 132)
        {
                ti.screenwidth = 80;
        }
        /* ti.screenwidth is now validated; the position is the only field taken raw. */
        if (ti.curx < 1 || ti.curx > ti.screenwidth)
        {
                ti.curx = 1;
        }
        if (ti.cury < 1 || ti.cury > ti.screenheight)
        {
                ti.cury = 1;
        }
        /* Cache the BIOS keyboard buffer bounds once: getch()/ungetch() used to peek
           0040:0080/0082 every call. Fixed at POST; the start==0 fallback covers the
           same emulators the per-call guard did. */
        coniox_kb_start = peekw(0x40, 0x80);
        coniox_kb_end = peekw(0x40, 0x82);
        if (coniox_kb_start == 0 || coniox_kb_end <= coniox_kb_start)
        {
                coniox_kb_start = 0x1E;
                coniox_kb_end = 0x3E;
        }
        ti.winleft = 1;
        ti.wintop = 1;
        ti.winright = ti.screenwidth;
        ti.winbottom = ti.screenheight;
        coniox_winsize();
        /* Initial position of the putch()/cputs() cell cache: the just-read (curx, cury) cell; gotoxy() keeps it up to date. */
        coniox_cell = coniox_offset(ti.winleft + ti.curx - 2, ti.wintop + ti.cury - 2);
        /* Real startup attribute at the cursor cell, like Borland and the Windows version, instead of a fixed 7. */
        coniox_readnormattr();
        ti.attribute = ti.normattr;


        /* Activate blink */
        coniox_blink(1);
        coniox_enhanced_palette(1);

        {
                static int coniox_exit_hooked = 0;

                if (!coniox_exit_hooked)
                {
                        coniox_exit_hooked = 1;
                        atexit(coniox_exit);    /* sync the lazy cursor and give the DAC palette back when the program ends */
                }
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
static coniox_inline void coniox_readnormattr(void)
{
        union REGS r;

        coniox_ready();
        /* Real screen attribute for ti.normattr, read at the logical cursor cell: the coniox_cell cache with directvideo=1, INT 10h AH=08h otherwise (the deferred cursor is flushed first). */
        if (directvideo)
        {
                ti.normattr = (unsigned short)((*coniox_cell >> 8) & 0xFF);
        }
        else
        {
                coniox_flush_cursor();
                r.h.ah = 0x8;
                r.h.bh = 0;
                coniox_int86(0x10, &r, &r);
                ti.normattr = r.h.ah;
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
int cputs(const char *__str)
{
        const char *orig = __str;
        const char *run;
        unsigned int runlen, remaining;
        int winwidth, wrapped;
        unsigned short attrword;
        unsigned char attrbyte;
        unsigned short physcursor = 0;          /* BIOS-path cursor seed; seeded from the BDA below on
                                                   the only path that reads it. Zero-initialized so no
                                                   compiler can claim an uninitialized read on the
                                                   directvideo path, where it is never used. */
        unsigned short oldx, oldy;
        coniox_cellptr coniox_currentoffset;

        if (__str == NULL)
        {
                return 0;
        }

        coniox_ready();

        winwidth = coniox_winwidth;

        /* The putch()/gotoxy() cell cache already points at the (curx, cury) cell: it is tracked here and stored back on exit. */
        attrword = (unsigned short) (ti.attribute << 8);
        attrbyte = (unsigned char) ti.attribute;
        /* BIOS AH=02h short-circuit seed, tracked below. Only the BIOS RLE path reads it:
           the directvideo=1 path - the hottest cputs() configuration - skips the far read. */
        if (!directvideo)
        {
                physcursor = peekw(0x40, 0x50);
        }
        coniox_currentoffset = coniox_cell;
        oldx = ti.curx;
        oldy = ti.cury;

        while (*__str)
        {
                /* Read the byte once: three separate comparisons used to reload *__str three times. */
                unsigned char c = (unsigned char) *__str;

                /* Carriage return: back to start of line. */
                if (c == '\r')
                {
                        coniox_currentoffset -= coniox_cr();
                        ++__str;
                        continue;
                }

                /* Line feed: advance or scroll the window. A scroll moves neither the cursor nor the cell cache: coniox_currentoffset still matches (curx, cury). */
                if (c == '\n')
                {
                        if (coniox_lf())
                        {
                                coniox_currentoffset += ti.screenwidth;
                        }
                        ++__str;
                        continue;
                }

                /* Backspace: move back without erasing. */
                if (c == '\b')
                {
                        coniox_currentoffset -= coniox_bs();
                        ++__str;
                        continue;
                }

                run = __str;
                if (ti.curx > winwidth)
                {
                        /* Re-sync the offset with the clamp so the run paints inside the window. */
                        ti.curx = (unsigned short) winwidth;
                        coniox_currentoffset = coniox_offset(ti.winleft + ti.curx - 2, ti.wintop + ti.cury - 2);
                }
                remaining = winwidth - ti.curx + 1;

                if (directvideo)
                {
                        /* Fast path: coniox_putrun() scans the run and writes it straight to VRAM in one pass; it stops at the first control or after remaining chars and returns how many cells it wrote. */
                        runlen = coniox_putrun(coniox_currentoffset, run, attrword, remaining);
                }
                else
                {
                        const char *rp, *rend;
                        int row = ti.wintop + ti.cury - 1;
                        int col = ti.winleft + ti.curx - 2;

                        /* BIOS path: RLE-batch identical characters into one AH=02 + AH=09 (CX=count).
                           Spaces, box-drawing runs and repeated digits drop from 2*N interrupts to 2*R
                           where R is the number of runs. Mixed text still pays per distinct char.
                           5.45: the grouping loop walks up to the window edge directly instead of a
                           separate bounded scan first - one pass over the run instead of two. A stop
                           char {NUL, BS, LF, CR} never compares equal to a printable char, so the run
                           boundaries are exactly the old ones.
                           5.46: pointer form instead of indexing (better code on the older compilers,
                           the same note coniox_putrun() makes), and AH=02h only when the BDA cursor
                           word is not already at the group's cell. The word and the hardware cursor
                           are always programmed together (see gotoxy()), and nothing between groups
                           moves the cursor: AH=09h writes at it without advancing it and the
                           AH=06h/AH=07h scrolls of coniox_lf() leave it untouched. physcursor seeds
                           from one far read per call and then tracks the AH=02h calls themselves, so
                           a group whose cell the cursor already is at skips the interrupt: every
                           cputs() right after a wait point (the kbhit/getch flush) starts there, and
                           the cprintf("frame %u\r", n) redraw pattern drops one interrupt per call. */
                        rp = run;
                        rend = run + remaining;
                        while (rp < rend)
                        {
                                unsigned char ch = (unsigned char) *rp;
                                const char *rq;
                                union REGS reg;
                                unsigned short target;

                                if (ch == 0 || ch == '\r' || ch == '\n' || ch == '\b')
                                {
                                        break;
                                }
                                rq = rp + 1;
                                while (rq < rend && (unsigned char) *rq == ch)
                                {
                                        rq++;
                                }
                                target = (unsigned short) (((row - 1) << 8) | col);
                                if (physcursor != target)
                                {
                                        reg.h.ah = 0x02;
                                        reg.h.bh = 0;
                                        reg.h.dh = (unsigned char) (row - 1);
                                        reg.h.dl = (unsigned char) col;
                                        coniox_int86(0x10, &reg, &reg);
                                        physcursor = target;
                                }
                                reg.h.ah = 0x09;
                                reg.h.al = ch;
                                reg.h.bh = 0;
                                reg.h.bl = attrbyte;
                                coniox_w(reg).cx = (unsigned short) (rq - rp);
                                coniox_int86(0x10, &reg, &reg);
                                col += rq - rp;
                                rp = rq;
                        }
                        runlen = (unsigned int) (rp - run);
                }
                coniox_currentoffset += runlen;
                ti.curx = (unsigned short)(ti.curx + runlen);

                /* A run never crosses the window edge: the wrap is decided once. The run has stepped one cell past the edge, so go back to the last column first and apply the same cell cache moves as putch(). */
                if (ti.curx > winwidth)
                {
                        /* The run stepped one cell past the edge, so coniox_currentoffset is at (winwidth+1, row):
                           fold that into the wrap deltas (one fewer op than backing up to the edge then applying
                           putch()'s at-edge deltas). wrap==1: past-edge → col 1 next row = +(sw - winwidth).
                           wrap==2: past-edge → col 1 bottom row (scrolled) = -winwidth.
                           wrap==0 (_wscroll = 0): coniox_wrap() leaves the cursor on the edge cell, so the cache
                           must step back from the one-past-the-edge cell to the edge cell itself, exactly where
                           putch() leaves it (5.27 fix: without this, every later run of the same line painted one
                           cell right of the logical cursor and the cache drifted one cell per run while ti.curx
                           kept reporting the edge column). */
                        ti.curx = (unsigned short) winwidth;
                        wrapped = coniox_wrap();
                        if (wrapped == 1)
                        {
                                coniox_currentoffset += ti.screenwidth - winwidth;
                        }
                        else if (wrapped == 2)
                        {
                                coniox_currentoffset -= winwidth;
                        }
                        else
                        {
                                coniox_currentoffset--;
                        }
                }
                __str += runlen;
        }
        /* Precise dirty (like Windows cputs): only mark lagging when the call actually moved the
           logical cursor. An empty string, a CR at column 1, an LF that scrolled or hit _wscroll=0,
           and _wscroll=0 edge output leave the physical cursor already in place; the BDA-peek
           short-circuit on the next flush would make the sync a no-op, but skipping the flag still
           avoids the gotoxy() call/ret and the BDA read on those paths.
           Exception, the BIOS path (directvideo=0): every RLE chunk moves the hardware cursor to the
           cell it writes (INT 10h AH=02h), so a run followed by a CR/BS that brings the logical cursor
           back to its entry position (the classic cprintf("frame %u\r", n) redraw pattern) leaves the
           physical cursor parked mid-run with dirty == 0, and no wait point ever resyncs it. There the
           flag is raised on any output, not on movement: the sync costs one gotoxy() whose BDA peek
           (or the AH=02h itself) is far cheaper than the wrong cursor the user would keep seeing.
           Direct video writes to VRAM never touch the hardware cursor, and Windows
           WriteConsoleOutput neither reads nor moves the console cursor, so the movement-only
           condition stays exact for both. */
        if (!directvideo || ti.curx != oldx || ti.cury != oldy)
        {
                coniox_cursor_dirty = 1;
        }
        /* Leave the cell cache pointing at (curx, cury) for the next putch()/cputs(). */
        coniox_cell = coniox_currentoffset;
        return (int)(__str - orig);
}


/* ----------------------------------------------------------------------------------------------------------------- */
static coniox_inline void coniox_putchxyattr(int x, int y, int ch, int attr)
{
        if (directvideo)
        {
                *coniox_offset(x - 1, y - 1) = (unsigned short) ((attr << 8) | (ch & 0xFF));
        }
        else
        {
                union REGS r;

                r.h.ah = 2;
                r.h.bh = 0;
                r.h.dh = y - 1;
                r.h.dl = x - 1;
                /* AH=02h only when the BDA cursor word is not already at the target cell: the
                   word and the hardware cursor are always programmed together (see gotoxy()),
                   and AH=09h writes at the cursor without moving it. The wait points flush the
                   deferred cursor to exactly where the next putch()/erase writes, so the first
                   output after a flush drops its positioning interrupt instead of re-issuing
                   what gotoxy() just did. */
                if (peekw(0x40, 0x50) != (unsigned short) ((r.h.dh << 8) | r.h.dl))
                {
                        coniox_int86(0x10, &r, &r);
                }

                r.h.ah = 0x9;
                r.h.al = ch;
                r.h.bh = 0;
                r.h.bl = attr;
                coniox_w(r).cx = 1;
                coniox_int86(0x10, &r, &r);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
static void coniox_putchxyattrwh(int x, int y, int ch, int attr, int w, int h)
{
        int y1, ylim;

        if (w <= 0 || h <= 0)
        {
                return;
        }

        if (directvideo)
        {
                unsigned short coniox_far *p;
                unsigned short v;
                int sw;

                v = (unsigned short)((attr << 8) | (ch & 0xFF));
                sw = ti.screenwidth;
                p = coniox_offset(x - 1, y - 1);
                if (w == sw)
                {
                        /* Full-screen-width block: VRAM rows are contiguous, one fill covers all rows. */
                        coniox_fmemsetw(p, v, (size_t) w * (size_t) h);
                        return;
                }
                for (y1 = 0; y1 < h; y1++)
                {
                        coniox_fmemsetw(p, v, w);
                        p += sw;
                }
        }
        else
        {
                union REGS r;
                unsigned short physcursor = peekw(0x40, 0x50);

                ylim = y + h;
                for (y1 = y; y1 < ylim; y1++)
                {
                        r.h.ah = 0x02;
                        r.h.bh = 0;
                        r.h.dh = (unsigned char)(y1 - 1);
                        r.h.dl = (unsigned char)(x - 1);
                        /* AH=02h only when the BDA cursor word is not already at the row start (see
                           gotoxy()): clreol() writes at the cursor cell itself, so a sync done by
                           the last wait point already parked the cursor exactly there. */
                        if (physcursor != (unsigned short) ((r.h.dh << 8) | r.h.dl))
                        {
                                coniox_int86(0x10, &r, &r);
                                physcursor = (unsigned short) ((r.h.dh << 8) | r.h.dl);
                        }

                        /* Restore all inputs for AH=09h after the cursor-position call. */
                        r.h.ah = 0x09;
                        r.h.al = (unsigned char)ch;
                        r.h.bh = 0;
                        r.h.bl = (unsigned char)attr;
                        coniox_w(r).cx = (unsigned short)w;
                        coniox_int86(0x10, &r, &r);
                }
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
static void coniox_idle(void)
{
        union REGS r;

        /*
                This interrupt was undocumented prior to DOS 5.0, but it has been
                supported without change since DOS 2.0.  It lets programs such as the
                DOS Print command carry out background tasks while the system awaits
                keyboard input.
                Programs that are idle (polling for input) can issue INT 28H or call
                INT 2FH 1680H to free up a timeslice so that background tasks can operate.
                DOS itself calls INT 28H during fns 01H through 0cH (DOS I/O services)
                while it is awaiting user response.
        */
        memset(&r, 0, sizeof(r));
        coniox_int86(0x28, &r, &r);


        /*
                Programs can use this function in idle loops to enhance performance
                under multitaskers; this call is supported by MS Windows 3+, DOS 5+,
                DPMI 1.0+, and in OS/2 2.0+ for multitasking DOS applications
                does not block the program; it just gives up the remainder of the time
                slice
                should not be used by Windows-specific programs
                when called very often without intermediate screen output under
                MS Windows 3.x, the VM will go into an idle-state and will not
                receive the next slice before 8 seconds have elapsed. This time can
                be changed in SYSTEM.INI through "IdleVMWakeUpTime=<seconds>".
                Setting it to zero results in a long wait.
                this function has no effect under OS/2 2.10-4.0 if the DOS box has an
                "Idle Sensitivity" setting of 100
        */
        coniox_w(r).ax = 0x1680;
        coniox_int86(0x2F, &r, &r);


        /*
                Under DESQview, if the process issuing this call has hooked INT 08h,
                the current time-slice is set to expire at the next clock tick rather
                than immediately
        */
        coniox_w(r).ax = 0x1000;
        coniox_int86(0x15, &r, &r);

}


/* ----------------------------------------------------------------------------------------------------------------- */
/* DPMI 0x0100 (allocate DOS memory block): AX=0x0100, BX=paragraphs, returns AX=real-mode segment,
   DX=protected-mode selector, CF set on error. The same call works under DJGPP (via __dpmi_int) and
   Watcom DOS32 (via int386x(0x31)). Real-mode builds skip the function entirely. */
#if (defined(__DJGPP__)) || (defined(__FLAT__))
static int coniox_dpmi_alloc_dos(unsigned int bytes, unsigned int *seg, unsigned int *sel)
{
#if (defined(__DJGPP__))
        int local_sel = 0;
        unsigned long rm_seg = __dpmi_allocate_dos_memory((bytes + 15) >> 4, &local_sel);
        if (rm_seg == (unsigned long) -1)
        {
                return 1;
        }
        *seg = (unsigned int) rm_seg;
        *sel = (unsigned int) local_sel;
        return 0;
#else
        union REGS inregs, outregs;
        memset(&inregs, 0, sizeof(inregs));
        coniox_w(inregs).ax = 0x0100;
        coniox_w(inregs).bx = (unsigned short) ((bytes + 15) >> 4);
        int386(0x31, &inregs, &outregs);
        if (coniox_w(outregs).cflag)
        {
                return 1;
        }
        *seg = coniox_w(outregs).ax;
        *sel = coniox_w(outregs).dx;
        return 0;
#endif
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* DPMI 0x0101 (free DOS memory block): AX=0x0101, DX=selector. */
static void coniox_dpmi_free_dos(unsigned int sel)
{
#if (defined(__DJGPP__))
        __dpmi_free_dos_memory((int) sel);
#else
        union REGS inregs, outregs;
        memset(&inregs, 0, sizeof(inregs));
        coniox_w(inregs).ax = 0x0101;
        coniox_w(inregs).dx = (unsigned short) sel;
        int386(0x31, &inregs, &outregs);
#endif
}
#endif /* (defined(__DJGPP__)) || (defined(__FLAT__)) */


/* ----------------------------------------------------------------------------------------------------------------- */
/* DOSBox / vDos detection via VESA VBE 1.x/2.0+.
   DOSBox (and derivatives: DOSBox-X, DOSBox Staging) report an OEM string that contains "DOSBox".
   vDos reports itself as "vDos" (sometimes upper-cased "VDOS"). The OEM string lives either inside
   the VbeInfoBlock (VBE 2.0+ extended block, requested by writing "VBE2" at offset 0 before the call)
   or in a far buffer pointed to by OemStringPtr (VBE 1.x). We scan the whole 512-byte block, which is
   enough for VBE 2.0+ on every emulator tested.

   The same INT 10h call works under real mode, DJGPP (DPMI) and Watcom DOS32 because coniox_int86x,
   coniox_w, coniox_dpmi_alloc_dos and coniox_dpmi_free_dos already abstract the differences. In real
   mode the local far buffer is itself in conventional memory, so we can skip the DOS-memory alloc. */
static int coniox_detect_dosbox_vesa(void)
{
        static const char coniox_dosbox[6] = { 'D','O','S','B','o','x' };
        static const char coniox_vdos_lo[4] = { 'v','D','o','s' };
        static const char coniox_vdos_hi[4] = { 'V','D','O','S' };
        unsigned char buffer[512];
        unsigned char coniox_far *block;
        unsigned int seg = 0;
#if (defined(__DJGPP__)) || (defined(__FLAT__))
        unsigned int sel = 0;
#endif
        union REGS inregs, outregs;
        struct SREGS sregs;
        int i, j;
        int ret = 0;
        static const unsigned char marker[4] = { 'V','B','E','2' };

#if (defined(__DJGPP__)) || (defined(__FLAT__))
        /* Protected mode: allocate a conventional-memory block the BIOS can touch. coniox_dpmi_alloc_dos
           issues DPMI 0x0100 directly, so it does not depend on the Watcom _dos_allocmem signature
           (2 args in OW 1.9, 3 args in OW 2.0). */
        if (coniox_dpmi_alloc_dos(512, &seg, &sel) != 0)
        {
                return 0;
        }
        block = (unsigned char coniox_far *) MK_FP(seg, 0);
#else
        /* Real mode: the stack buffer is already in conventional memory, addressed directly by ES:DI. */
        block = (unsigned char coniox_far *) buffer;
#endif
        /* block is __far in real mode: use the far-aware helpers instead of memset/memcpy,
           which take near void * and would truncate the segment half of the pointer (W112). */
        coniox_fmemsetw(block, 0, 256);                 /* 256 shorts = 512 bytes of zeros */
        coniox_fmemcpy(block, marker, sizeof(marker));

        memset(&inregs, 0, sizeof(inregs));
        segread(&sregs);        /* keep the real DS/ES/SS: int86x() loads them into the CPU for the BIOS call (a zeroed DS is not safe) */
        coniox_w(inregs).ax = 0x4F00;
#if (defined(__DJGPP__)) || (defined(__FLAT__))
        /* seg already holds the real-mode segment returned by the DPMI alloc; offset inside the paragraph is 0. */
        coniox_w(inregs).di = 0;
#else
        /* Real mode: point ES:DI at the local far buffer (segment + offset of the stack array). */
        seg = FP_SEG(block);
        coniox_w(inregs).di = FP_OFF(block);
#endif
        sregs.es = (unsigned short) seg;
        coniox_int86x(0x10, &inregs, &outregs, &sregs);

        if (coniox_w(outregs).ax == 0x004F)
        {
#if (defined(__DJGPP__)) || (defined(__FLAT__))
                _fmemcpy(buffer, block, 512);
#endif
                /* Sanity check: a real VBE BIOS leaves the "VESA" signature at offset 0. */
                if (buffer[0] == 'V' && buffer[1] == 'E' && buffer[2] == 'S' && buffer[3] == 'A')
                {
                        for (i = 0; i <= (int)(sizeof(buffer) - sizeof(coniox_dosbox)); i++)
                        {
                                if (buffer[i]   == (unsigned char) coniox_dosbox[0] &&
                                    buffer[i+1] == (unsigned char) coniox_dosbox[1] &&
                                    buffer[i+2] == (unsigned char) coniox_dosbox[2] &&
                                    buffer[i+3] == (unsigned char) coniox_dosbox[3] &&
                                    buffer[i+4] == (unsigned char) coniox_dosbox[4] &&
                                    buffer[i+5] == (unsigned char) coniox_dosbox[5])
                                {
                                        ret = 1;
                                        break;
                                }
                        }
                        if (!ret)
                        {
                                for (j = 0; j <= (int)(sizeof(buffer) - sizeof(coniox_vdos_lo)); j++)
                                {
                                        if ((buffer[j]   == (unsigned char) coniox_vdos_lo[0] &&
                                             buffer[j+1] == (unsigned char) coniox_vdos_lo[1] &&
                                             buffer[j+2] == (unsigned char) coniox_vdos_lo[2] &&
                                             buffer[j+3] == (unsigned char) coniox_vdos_lo[3]) ||
                                            (buffer[j]   == (unsigned char) coniox_vdos_hi[0] &&
                                             buffer[j+1] == (unsigned char) coniox_vdos_hi[1] &&
                                             buffer[j+2] == (unsigned char) coniox_vdos_hi[2] &&
                                             buffer[j+3] == (unsigned char) coniox_vdos_hi[3]))
                                        {
                                                ret = 1;
                                                break;
                                        }
                                }
                        }
                }
        }

#if (defined(__DJGPP__)) || (defined(__FLAT__))
        coniox_dpmi_free_dos(sel);
#endif
        return ret;
}


/* ----------------------------------------------------------------------------------------------------------------- */
static int coniox_get_is_emulator(void)
{
        unsigned char result;

        /* Fast path: the 0x4F4 port is DOSBox's documented detection port (write 0x00, read back 0xFF).
           Cheap (two port I/Os) and covers vanilla DOSBox, but DOSBox-X, DOSBox Staging and vDos
           do not implement it, so a non-hit falls through to the slower VESA VBE OEM scan. */
        outportb(0x04F4, 0x00);
        result = inportb(0x04F4);
        if (result == 0xFF)
        {
                return 1;
        }

        /* Slow path: VESA VBE OEM string scan. Catches DOSBox variants that do not hook 0x4F4
           and still reports DOSBox itself when 0x4F4 happens to be wired to a real device on hardware. */
        return coniox_detect_dosbox_vesa();
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* coniox_inline: delline()/insline() consult the cached probe on every call, and coniox_scrollup()
   calls delline() on every scrolling LF / edge wrap; inlined, the cached-global return folds into
   one load+test in the caller instead of a call+ret. */
static coniox_inline int coniox_emulator(void)
{
        if (coniox_is_emulator < 0)
        {
                coniox_is_emulator = coniox_get_is_emulator();
        }
        return(coniox_is_emulator);
}


/* ----------------------------------------------------------------------------------------------------------------- */
static void coniox_enhanced_palette(unsigned int pal)
{
        unsigned int i;
        const unsigned char (*coniox_rgb)[3];
        /* In text modes the attribute controller maps colour 0-15 to these DAC registers, not to DAC 0-15. */
        static const unsigned char coniox_dac[16] = {0, 1, 2, 3, 4, 5, 20, 7, 56, 57, 58, 59, 60, 61, 62, 63};
        /* Enhanced palette 5.30: vivid, tuned against the palettes actually used in text mode -
           the VGA DAC defaults (0x00/0x15/0x2A/0x3F steps, brown as darkened yellow), xterm/VT102
           (dark primaries at 80% = 205/255 ~= 0x33, bright primaries at 100%), the Windows console
           "Campbell" scheme (pure saturated primaries, blue #0037DA) and the Linux VT console
           (VGA-classic 0xAA/0x55 grays). Rules:
           - Dark primaries keep 100% saturation with the dominant channel raised 0x2A -> 0x33:
             more vivid AND more contrast on black (WCAG): green 6.75 -> 9.87, red 2.71 -> 3.64,
             magenta 3.29 -> 4.53, brown 4.01 -> 5.67.
           - Blue stays pure (R = G = 0) at 0x34: it is the ZEROFILL work background, and any
             second channel would eat the contrast of the disk-map zone colors painted on it; it
             still gains 1.58 -> 1.94 as a foreground, keeps white text at 10.9:1 and every zone
             color at 4.1:1 or better.
           - Cyan keeps the VGA 0x2A: it is both a foreground (7.3:1) and the ZEROFILL header
             background, where white text holds the VGA 2.9:1 ratio.
           - Light variants keep the VGA full-primary form (0x3F primary + 0x15 mix). Only the
             weak ones change: light blue (worst color on the blue background: 2.6:1 VGA, 1.8:1
             5.29) becomes the azure 0x18/0x28/0x3F at 4.2:1 on blue and 8.1:1 on black; light
             red and light magenta take a slightly wider mix for 4.1:1 / 4.4:1 on blue. Yellow
             goes pure 0x3F/0x3F/0x00. Light green and light cyan were already optimal (VGA).
           - Gray ramp restored and lifted: color 8 is gray again (5.29 had navy 00 00 1D there,
             the darkest cell of the whole table at 1.3:1) and brighter than VGA (3.8 vs 2.8:1);
             color 7 moves closer to white (10.8 vs 9.0:1).
           Net result: every color has an equal or better WCAG contrast on black than the stock
           VGA palette (yellow -0.7%, its luminance was already at the R+G maximum, traded for
           100% saturation); worst color of the table is now blue at 1.94:1 (VGA 1.58, 5.29 1.26). */
        static const unsigned char coniox_palette[16][3] =
        {
                {0x00, 0x00, 0x00},
                {0x00, 0x00, 0x34},     /* blue: pure, brighter than the VGA 0x2A */
                {0x00, 0x33, 0x00},     /* green: xterm's 205 */
                {0x00, 0x2A, 0x2A},     /* cyan: VGA value, doubles as the header background */
                {0x33, 0x00, 0x00},     /* red */
                {0x33, 0x00, 0x33},     /* magenta */
                {0x33, 0x1A, 0x00},     /* brown: keeps the VGA 2:1 red/green ratio */
                {0x2E, 0x2E, 0x2E},     /* light gray */
                {0x1A, 0x1A, 0x1A},     /* dark gray: gray again, brighter than VGA 0x15 */
                {0x18, 0x28, 0x3F},     /* light blue: azure, 4.2:1 on the blue background */
                {0x15, 0x3F, 0x15},     /* light green: VGA value, already optimal */
                {0x15, 0x3F, 0x3F},     /* light cyan: VGA value, already optimal */
                {0x3F, 0x1C, 0x1C},     /* light red: 4.1:1 on blue (VGA 4.2, 5.29 1.9) */
                {0x3F, 0x18, 0x3F},     /* light magenta: 4.4:1 on blue */
                {0x3F, 0x3F, 0x00},     /* yellow: pure, maximum saturation */
                {0x3F, 0x3F, 0x3F}
        };
        /* Standard VGA colours, as the BIOS programs them in the DAC registers above. */
        static const unsigned char coniox_default[16][3] =
        {
                {0x00, 0x00, 0x00},
                {0x00, 0x00, 0x2A},
                {0x00, 0x2A, 0x00},
                {0x00, 0x2A, 0x2A},
                {0x2A, 0x00, 0x00},
                {0x2A, 0x00, 0x2A},
                {0x2A, 0x15, 0x00},
                {0x2A, 0x2A, 0x2A},
                {0x15, 0x15, 0x15},
                {0x15, 0x15, 0x3F},
                {0x15, 0x3F, 0x15},
                {0x15, 0x3F, 0x3F},
                {0x3F, 0x15, 0x15},
                {0x3F, 0x15, 0x3F},
                {0x3F, 0x3F, 0x15},
                {0x3F, 0x3F, 0x3F}
        };

        if (ti.currmode == MONO)
        {
                return;
        }

        /* pal = 0: default VGA palette; pal != 0: CONIOX enhanced palette. */
        coniox_rgb = pal ? coniox_palette : coniox_default;

        if (directvideo)
        {
                /* Same sequence as CONIOX 5.00 (the one known to work on VMware): the DAC index is written for every register, no auto-increment bursts,
                   and the R,G,B triple goes out as three individual OUTs to 3C9h. The coniox_fmemout() block write (one REP OUTSB on Watcom FLAT) turned
                   out to black the screen out, so the DAC stays on the per-byte sequence that always worked - do not fold the triple back into a string
                   write; use coniox_fmemout() only for ports that tolerate it. */
                for (i = 0; i < 16; i++)
                {
                        outportb(0x3C8, coniox_dac[i]);
                        outportb(0x3C9, coniox_rgb[i][0]);      /* R */
                        outportb(0x3C9, coniox_rgb[i][1]);      /* G */
                        outportb(0x3C9, coniox_rgb[i][2]);      /* B */
                }
        }
        else
        {
                union REGS r;
                for (i = 0; i < 16; i++)
                {
                        coniox_w(r).ax = 0x1010;        /* Set DAC register */
                        coniox_w(r).bx = coniox_dac[i]; /* BX = DAC register */
                        r.h.dh = coniox_rgb[i][0];      /* R */
                        r.h.ch = coniox_rgb[i][1];      /* G */
                        r.h.cl = coniox_rgb[i][2];      /* B */
                        coniox_int86(0x10, &r, &r);
                }
        }
}

/* ----------------------------------------------------------------------------------------------------------------- */
static void coniox_exit(void)
{
        /* atexit() hook: plain void (void) cdecl function, valid for Watcom, Borland/Turbo C, DJGPP, Digital Mars and Microsoft C. */
        coniox_flush_cursor();
        coniox_enhanced_palette(0);     /* the enhanced palette is programmed in the DAC: leave the standard VGA one for the shell */
}


/* ----------------------------------------------------------------------------------------------------------------- */
static void coniox_blink(unsigned int blink)
{
        if ((directvideo) && (ti.currmode != MONO))
        {
                unsigned char v;

                _disable();
                inportb(coniox_basecrt + 6);    /* 3DAh color input status: reset the ATTR flip-flop */
                outportb(0x3C0, 0x10 | 0x20);
                v = inportb(0x3C1);
                if (blink)
                {
                        v |= 0x08;
                }
                else
                {
                        v &= ~0x08;
                }
                outportb(0x3C0, v);
                outportb(0x3C0, 0x20);  /* flip-flop to index, video on */
                _enable();
        }
        else
        {
                union REGS r;
                coniox_w(r).ax = 0x1003;
                coniox_w(r).bx = blink ? 1 : 0;
                coniox_int86(0x10, &r, &r);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
void delay(unsigned int ms)
{
        union REGS r;
        unsigned long lTicks, lWait, lNow;
        unsigned long lIdleTick = 0xFFFFFFFFUL; /* the tick counter never reaches this value: forces a coniox_idle() on the first lap */

        coniox_flush_cursor();

        lWait = (((unsigned long) ms * 91UL) + 4999UL) / 5000UL;        /* ms -> ticks at 18.2 Hz, rounded up */
        lTicks = 0xFFFFFFFFUL;
        while (lWait)
        {
                if (directvideo)
                {
                        lNow = peekl(0x40, 0x6C);       /* BDA 0040:006C tick counter */
                }
                else
                {
                        r.h.ah = 0;     /* INT 1Ah AH=00h: read ticks */
                        coniox_int86(0x1A, &r, &r);
                        lNow = ((unsigned long) coniox_w(r).cx << 16) | coniox_w(r).dx;
                }
                if (lTicks == 0xFFFFFFFFUL)
                {
                        lTicks = lNow;  /* first lap: start of the wait */
                }
                if (lNow < lTicks)
                {
                        lNow += 0x1800B0UL;     /* the BDA counter wraps at midnight after 0x1800B0 ticks, not at 2^32 */
                }
                if ((lNow - lTicks) >= lWait)
                {
                        break;
                }
                /* coniox_idle() only when the tick changes (18.2 Hz): the spin used to raise 3 software INTs per lap. */
                if (lNow != lIdleTick)
                {
                        lIdleTick = lNow;
                        coniox_idle();
                }
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
void textmode(int __newmode)
{
        union REGS r;

        coniox_ready();
        /* A BIOS mode switch (INT 10h AH=00h) reprograms the CRTC cursor shape to the new mode's
           default, so the coniox_cursor_shape_set cache no longer reflects reality: force the
           _setcursortype() below (and any later same-style call) to actually reprogram the shape. */
        coniox_cursor_shape_set = 0;
        if (__newmode == LASTMODE)
        {
                __newmode = ti.currmode;
        }
        if (__newmode == _ORIGMODE)
        {
                /* Restore the mode captured at the first init; coniox_init() is what knows it. */
                __newmode = coniox_origmode;
        }
        /* INT 10h only knows the BIOS text modes (BW40, C40, BW80, C80, MONO) plus the emulated C4350: anything else would select a graphics mode. */
        if (__newmode != ti.currmode && (__newmode == C4350 || __newmode == MONO || (unsigned int) __newmode <= C80))
        {
                if (__newmode == C4350)
                {
                        coniox_w(r).ax = C80;
                        coniox_int86(0x10, &r, &r);
                        /* For 4350 additionally we need to load 8x8 EGA/VGA font */
                        coniox_w(r).ax = 0x1112;
                        coniox_w(r).bx = 0;
                        coniox_int86(0x10, &r, &r);
                        /* For 4350 select alternate print screen routine */
                        coniox_w(r).ax = 0x1200;
                        r.h.bl = 0x20;
                        coniox_int86(0x10, &r, &r);
                        pokeb(0x40, 0x87, peekb(0x40, 0x87) | 1);       /* Disable cursor size emulation */
                        pokew(0x40, 0x4C, 8000);        /* Correct video buffer size */
                }
                else
                {
                        coniox_w(r).ax = __newmode;
                        coniox_int86(0x10, &r, &r);
                }
                ti.currmode = (unsigned short) __newmode;
                /* Reinit */
                ti.screenwidth = 0;     /* force coniox_init() to reinitialize */
                coniox_init(NULL);
        }
        window(1, 1, ti.screenwidth, ti.screenheight);
        textattr(ti.normattr);
        clrscr();
        _setcursortype(_NORMALCURSOR);
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* One 6845 CRTC register (index at 3D4h, data at 3D5h). One 16-bit OUT to 3D4h (index in AL, data in AH) instead of two 8-bit OUT: an ISA/PCI word OUT is
   delivered as two byte cycles, low byte to 3D4h (index) then high byte to 3D5h (data), which is exactly what every real and virtual VGA decodes, so the
   fast form is also the portable one. */

static coniox_inline void coniox_crtc(unsigned char index, unsigned char value)
{
        outportw(coniox_basecrt, ((unsigned int) value << 8) | index);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void _setcursortype(int __cur_t)
{
        int cursor_start, cursor_end, cellheight;


        coniox_ready();
        /* Short-circuit when the style is unchanged AND the shape has been programmed at least
           once (coniox_setcursortype defaults to _NORMALCURSOR before any call). Saves the
           peekb(0x40,0x85) + 2 CRTC OUT writes (directvideo) or the INT 10h AH=01h call (BIOS) on
           redundant same-style calls — the CRTC OUTs are the slowest thing _setcursortype() does
           (~1 us each on real VGA, uncached on emulators). The cursor-position resync below still
           runs, matching the original always-resync behavior (no observable change). */
        if (coniox_cursor_shape_set && (__cur_t == coniox_setcursortype))
        {
                /* Style unchanged: skip the shape reprogramming, but still resync the cursor position —
                   the original _setcursortype() always did this (it recovers a stale cursor address after
                   a _NOCURSOR period and re-syncs a lagging cursor when dirty=1; cheap BDA peek + the
                   existing BDA-peek short-circuit when the cursor is already synced). */
                if (__cur_t != _NOCURSOR)
                {
                        gotoxy(ti.curx, ti.cury);
                }
                return;
        }
        coniox_setcursortype = __cur_t;
        coniox_cursor_shape_set = 1;
        if (directvideo)
        {
                /* Writing CRTC 0x0A/0x0B directly bypasses BIOS cursor emulation: scale
                        the shape to the actual cell height from BDA 0040:0085 (h), instead
                        of the 8 scan line based constants expected by INT 10h AH=01h. */
                cellheight = peekb(0x40, 0x85);
                if (cellheight < 2 || cellheight > 32)
                {
                        cellheight = 16;
                }
                switch (__cur_t)
                {
                        case _NOCURSOR:
                                cursor_start = 0x20;    /* start > end: cursor hidden */
                                cursor_end = 0;
                                break;
                        case _SOLIDCURSOR:
                                cursor_start = 0;
                                cursor_end = cellheight - 1;
                                break;
                        case _NORMALCURSOR:
                        default:
                                cursor_start = cellheight - 2;
                                cursor_end = cellheight - 1;
                                break;
                }
                coniox_crtc(0x0A, (unsigned char) cursor_start);
                coniox_crtc(0x0B, (unsigned char) cursor_end);

                /* Re-program the cursor address: while the cursor was hidden gotoxy()
                        skipped the CRTC update, so 0x0E/0x0F can hold a stale position.
                        gotoxy() syncs both BDA 0040:0050 and CRTC 0x0E/0x0F. */
                if (__cur_t != _NOCURSOR)
                {
                        gotoxy(ti.curx, ti.cury);
                }
        }
        else
        {
                union REGS r;
                /* BIOS branch: constants for INT 10h AH=01h (sized over the 8-scanline grid the interrupt assumes). */
                switch (__cur_t)
                {
                        case _NOCURSOR:
                                cursor_start = 0x20;
                                cursor_end = 0;
                                break;
                        case _SOLIDCURSOR:
                                if (ti.screenheight == 43)
                                {
                                        cursor_start = 0;
                                        cursor_end = 8;
                                }
                                else
                                {
                                        cursor_start = 0;
                                        cursor_end = ti.currmode == MONO ? 12 : 7;
                                }
                                break;
                        case _NORMALCURSOR:
                        default:
                                if (ti.currmode == MONO)
                                {
                                        cursor_start = 11;
                                        cursor_end = 12;
                                }
                                else
                                {
                                        /* 6..7 works for the 16-scan cells of 25-line modes and for the 8-scan cells of the 43/50-line ones; end < start would hide the cursor. */
                                        cursor_start = 6;
                                        cursor_end = 7;
                                }
                                break;
                }
                r.h.ah = 0x1;
                r.h.ch = cursor_start;
                r.h.cl = cursor_end;
                coniox_int86(0x10, &r, &r);
                /* While the cursor was hidden gotoxy() skipped the BIOS position update: reposition it when re-enabled. */
                if (__cur_t != _NOCURSOR)
                {
                        gotoxy(ti.curx, ti.cury);
                }
        }

}


/* ----------------------------------------------------------------------------------------------------------------- */
void textattr(int __newattr)
{
        coniox_ready();
        ti.attribute = (unsigned short) (__newattr & 0xFF);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void gotoxy(int __x, int __y)
{
        int cursor;
        unsigned int scrx;
        unsigned int scry;

        coniox_ready();
        if (!coniox_inwindow(ti.winleft + __x - 1, ti.wintop + __y - 1))
        {
                return;
        }
        ti.curx = __x;
        ti.cury = __y;
        scrx = (unsigned int) (ti.winleft + __x - 2);
        scry = (unsigned int) (ti.wintop  + __y - 2);
        coniox_cursor_dirty = 0;        /* gotoxy leaves the physical cursor up to date (or hidden) */

        /* The cell cache and the 6845 cursor address share the same linear offset: compute it just once. */
        cursor = scry * ti.screenwidth + scrx;
        coniox_cell = coniox_vram + cursor;

        /* Only move cursor if visible */
        if (coniox_setcursortype != _NOCURSOR)
        {
                /* The BDA cursor word and the hardware cursor are always programmed together: the
                   directvideo path writes BDA 0040:0050 and the CRTC below, and INT 10h AH=02h updates
                   both itself, so when the word already holds this position the hardware cursor is
                   already there. No port writes and no software interrupt - they are the slowest thing
                   a gotoxy() does (the directvideo branch has trusted this word since 5.09; the BIOS
                   branch now skips the INT 10h call the same way, which every redundant gotoxy(), the
                   _setcursortype() position resync and the window()/textmode() resyncs of a
                   directvideo=0 app used to pay in full). */
                if (peekw(0x40, 0x50) != (unsigned short) ((scry << 8) | (scrx & 0xFF)))
                {
                        if (directvideo)
                        {
                                pokew(0x40, 0x50, (scry << 8) | (scrx & 0xFF)); /* Put cursor position in BIOS */
                                /* CRTC index+data in one 16-bit OUT (index at 3D4h, data at 3D5h): two port writes instead of four. */
                                coniox_crtc(0x0F, (unsigned char) (cursor & 0xFF));
                                coniox_crtc(0x0E, (unsigned char) ((cursor >> 8) & 0xFF));
                        }
                        else
                        {
                                union REGS r;
                                r.h.ah = 2;
                                r.h.bh = 0;
                                r.h.dh = (unsigned char) scry;
                                r.h.dl = (unsigned char) scrx;
                                coniox_int86(0x10, &r, &r);     /* updates BDA 0040:0050 too */
                        }
                }
        }
}


/* Shared INT 10h AH=06h/AH=07h scroll setup for the DOS clrscr/delline/insline BIOS
   branches: only the AX value (0601h up / 0701h down / 0600h clear) and the top row differ. */
static void coniox_bios_scroll(int ax, int top)
{
        union REGS r;
        coniox_w(r).ax = (unsigned short) ax;
        r.h.bh = ti.attribute;
        r.h.cl = ti.winleft - 1;
        r.h.ch = (unsigned char) top;
        r.h.dl = ti.winright - 1;
        r.h.dh = ti.winbottom - 1;
        coniox_int86(0x10, &r, &r);
}


/* ----------------------------------------------------------------------------------------------------------------- */
void delline(void)
{
        coniox_ready();
        /* Seems to be faster using BIOS under emulators */
        if ((directvideo) && (!coniox_emulator()))
        {
                unsigned short coniox_far *srcrow;
                unsigned short coniox_far *dstrow;
                size_t rowbytes;
                int y, sw, yfirst, ylast, width;

                sw = ti.screenwidth;
                yfirst = ti.cury + ti.wintop;
                ylast = ti.winbottom;
                width = coniox_winwidth;
                rowbytes = (size_t) width * sizeof(unsigned short);

                srcrow = coniox_offset(ti.winleft - 1, yfirst - 1);
                dstrow = srcrow - sw;
                if ((width == sw) && (yfirst <= ylast))
                {
                        /* Full window width: VRAM rows contiguous and copying upwards (dst < src), so the whole block is one forward memcpy. */
                        size_t blockbytes = rowbytes * (size_t)(ylast - yfirst + 1);
                        unsigned short coniox_far *blank;
                        coniox_fmemcpy(dstrow, srcrow, blockbytes);
                        /* The blank-fill row is exactly blockbytes past dstrow (the row just past the moved
                           block): reuse the byte count already computed for the copy instead of recomputing
                           coniox_offset(winleft-1, winbottom-1), which would re-multiply screenwidth*(winbottom-1). */
                        blank = dstrow + (blockbytes / sizeof(unsigned short));
                        coniox_fmemsetw(blank, (short)(unsigned short)((ti.attribute << 8) | ' '), (size_t) width);
                }
                else
                {
                        for (y = yfirst; y <= ylast; y++)
                        {
                                coniox_fmemcpy(dstrow, srcrow, rowbytes);
                                srcrow += sw;
                                dstrow += sw;
                        }
                        /* dstrow now points at the last window row (the blank-fill target), saving a coniox_offset() multiply. */
                        coniox_fmemsetw(dstrow, (short)(unsigned short)((ti.attribute << 8) | ' '), (size_t) width);
                }
        }
        else
        {
                coniox_bios_scroll(0x0601, ti.cury + ti.wintop - 2);    /* Scroll up */
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
void insline(void)
{
        coniox_ready();
        /* Seems to be faster using BIOS under emulators */
        if ((directvideo) && (!coniox_emulator()))
        {
                size_t rowbytes;
                int sw, ytop, width;

                sw = ti.screenwidth;
                ytop = ti.cury + ti.wintop - 1;
                width = coniox_winwidth;
                rowbytes = (size_t) width * sizeof(unsigned short);

                if ((width == sw) && (ytop < ti.winbottom))
                {
                        /* Full window width: VRAM rows contiguous. The block moves down (dst = src + sw), so
                           copy backward to read each row before it is overwritten. The freed top row (the
                           cursor's row) is exactly srcblk, saving a coniox_offset() multiply — same pattern as
                           delline()'s full-width branch. ytop < winbottom guarantees >= 1 row to copy. */
                        size_t blockbytes = rowbytes * (size_t)(ti.winbottom - ytop);
                        unsigned short coniox_far *srcblk = coniox_offset(ti.winleft - 1, ytop - 1);
                        coniox_fmemcpyr(srcblk + sw, srcblk, blockbytes);
                        coniox_fmemsetw(srcblk, (short)(unsigned short)((ti.attribute << 8) | ' '), (size_t) width);
                }
                else
                {
                        int y;
                        unsigned short coniox_far *srcrow;
                        unsigned short coniox_far *dstrow;

                        srcrow = coniox_offset(ti.winleft - 1, ti.winbottom - 2);
                        dstrow = srcrow + sw;
                        for (y = ti.winbottom - 1; y >= ytop; y--)
                        {
                                coniox_fmemcpy(dstrow, srcrow, rowbytes);
                                srcrow -= sw;
                                dstrow -= sw;
                        }
                        /* dstrow now points at the freed top row (the blank-fill target), saving a coniox_offset() multiply. */
                        coniox_fmemsetw(dstrow, (short)(unsigned short)((ti.attribute << 8) | ' '), (size_t) width);
                }
        }
        else
        {
                coniox_bios_scroll(0x0701, ti.cury + ti.wintop - 2);    /* Scroll down */
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
/* Shared geometry for gettext/puttext: validate the rectangle inside the screen and compute the VRAM cell,
   the real VRAM stride and the row/total byte counts. The two public functions differ only in copy direction. */
static int coniox_rect_geom(int left, int top, int right, int bottom, unsigned short coniox_far **pp,
                            unsigned int *pwidth, unsigned int *psw, int *prows, size_t *prow_bytes, size_t *ptotal_bytes)
{
        coniox_ready();
        if (left < 1 || top < 1 || right < left || bottom < top || right > ti.screenwidth || bottom > ti.screenheight)
        {
                return 0;
        }
        *pwidth = (unsigned int)(right - left + 1);
        *prows = bottom - top + 1;
        *prow_bytes = (size_t)(*pwidth) * sizeof(unsigned short);
        *ptotal_bytes = (*prow_bytes) * (size_t)(*prows);
        *pp = coniox_offset(left - 1, top - 1);
        *psw = ti.screenwidth;
        return 1;
}


/* ----------------------------------------------------------------------------------------------------------------- */
int gettext(int __left, int __top, int __right, int __bottom, void coniox_far *__destin)
{
        unsigned short coniox_far *p;
        unsigned short coniox_far *dst;
        unsigned int width, sw;
        int rows, y;
        size_t row_bytes, total_bytes;

        if (__destin == NULL || !coniox_rect_geom(__left, __top, __right, __bottom, &p, &width, &sw, &rows, &row_bytes, &total_bytes))
        {
                return 0;
        }
        dst = (unsigned short coniox_far *)__destin;
        /* Full screen width: all rows contiguous. */
        if (__left == 1 && __right == ti.screenwidth)
        {
                coniox_fmemcpy(dst, p, total_bytes);
        }
        else
        {
                /* Copy row by row honoring the real VRAM stride. */
                for (y = 0; y < rows; y++)
                {
                        coniox_fmemcpy(dst, p, row_bytes);
                        p += sw;
                        dst += width;
                }
        }
        return 1;
}

/* ----------------------------------------------------------------------------------------------------------------- */
int puttext(int __left, int __top, int __right, int __bottom, void coniox_far *__source)
{
        unsigned short coniox_far *p;
        unsigned short coniox_far *src;
        unsigned int width, sw;
        int rows, y;
        size_t row_bytes, total_bytes;

        if (__source == NULL || !coniox_rect_geom(__left, __top, __right, __bottom, &p, &width, &sw, &rows, &row_bytes, &total_bytes))
        {
                return 0;
        }
        src = (unsigned short coniox_far *)__source;
        /* Full screen width: all rows contiguous. */
        if (__left == 1 && __right == ti.screenwidth)
        {
                coniox_fmemcpy(p, src, total_bytes);
        }
        else
        {
                /* Copy row by row without touching adjacent cells. */
                for (y = 0; y < rows; y++)
                {
                        coniox_fmemcpy(p, src, row_bytes);
                        p += sw;
                        src += width;
                }
        }
        return 1;
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Copies one row of cells, backwards when the destination overlaps the source inside that
   row. That inside-row overlap only exists when dy == 0 and 0 < dx < w (dst = src + dx);
   for any other dy the row stride keeps the destination outside the row being read, so a
   forward copy is already safe - the flag just folds that one case into the loop. */
static coniox_inline void coniox_rowcopy(unsigned short coniox_far *dst, const unsigned short coniox_far *src, size_t bytes, int backward)
{
        if (backward)
        {
                coniox_fmemcpyr(dst, src, bytes);
        }
        else
        {
                coniox_fmemcpy(dst, src, bytes);
        }
}

int movetext(int __left, int __top, int __right, int __bottom, int __destleft, int __desttop)
{
        unsigned short coniox_far *src;
        unsigned short coniox_far *dst;
        int w, h, sw, dx, dy, row, backward;
        size_t rowbytes, blockbytes;

        coniox_ready();

        /* Coordinates are absolute screen coordinates. Reject empty/out-of-range rectangles. */
        if (__left < 1 || __top < 1 || __right < __left || __bottom < __top || __right > ti.screenwidth || __bottom > ti.screenheight)
        {
                return 0;
        }
        if (__destleft < 1 || __desttop < 1 || __destleft + (__right - __left) > ti.screenwidth || __desttop + (__bottom - __top) > ti.screenheight)
        {
                return 0;
        }
        if (__left == __destleft && __top == __desttop)
        {
                return 1;
        }

        w = __right - __left + 1;
        h = __bottom - __top + 1;
        sw = ti.screenwidth;
        dx = __destleft - __left;
        dy = __desttop - __top;
        src = coniox_offset(__left - 1, __top - 1);
        dst = coniox_offset(__destleft - 1, __desttop - 1);
        /* Hoisted out of the per-row loops: the compiler could not prove w loop-invariant through the coniox_rowcopy call. */
        rowbytes = (size_t) w * sizeof(unsigned short);
        blockbytes = rowbytes * (size_t) h;

        /* Within-row overlap exists only when dy == 0 and 0 < dx < w (verified against a
           memmove reference for every dx/dy/w/h combination); when w == sw there is no room
           for dx != 0. The row ORDER handles the vertical overlap (dy): bottom-up when the
           destination block is below and overlaps (like insline()), top-down otherwise
           (like delline()). This replaces the three-way branch of 5.30 with the same
           copy decisions folded into one flag. */
        backward = (dx > 0 && dx < w);
        if (dy > 0 && dy < h)
        {
                if (w == sw)
                {
                        /* Full width: VRAM rows are contiguous, so the whole block is one backwards copy (dst > src). */
                        coniox_fmemcpyr(dst, src, blockbytes);
                }
                else
                {
                        /* Copy bottom-up to read each source row before it is overwritten. */
                        src += (h - 1) * sw;
                        dst += (h - 1) * sw;
                        for (row = 0; row < h; row++)
                        {
                                coniox_rowcopy(dst, src, rowbytes, backward);
                                src -= sw;
                                dst -= sw;
                        }
                }
        }
        else
        {
                if (w == sw)
                {
                        /* Full width: contiguous rows, single block, copying forward and top-down. */
                        coniox_fmemcpy(dst, src, blockbytes);
                }
                else
                {
                        /* All remaining cases: top-down, reads always stay ahead of writes vertically. */
                        for (row = 0; row < h; row++)
                        {
                                coniox_rowcopy(dst, src, rowbytes, backward);
                                src += sw;
                                dst += sw;
                        }
                }
        }
        return 1;
}


/* ----------------------------------------------------------------------------------------------------------------- */
void clrscr(void)
{
        gotoxy(1, 1);
        if (directvideo)
        {
                coniox_putchxyattrwh(ti.winleft, ti.wintop, ' ', ti.attribute, coniox_winwidth, coniox_winheight);
        }
        else
        {
                coniox_bios_scroll(0x0600, ti.wintop - 1);
        }
}


/* ----------------------------------------------------------------------------------------------------------------- */
wchar_t getwch(void)
{
        return((wchar_t) getch());
}

/* ----------------------------------------------------------------------------------------------------------------- */
int kbhit(void)
{
        unsigned long q;

        coniox_ready();
        /* Always sync the deferred cursor first: even a pending extended key is a user-visible
           wait point (apps poll kbhit between putch runs), so the physical cursor must not lag. */
        coniox_flush_cursor();
        if (getch_last_extended_key)
        {
                return(getch_last_extended_key);
        }

        /* One far dword read: head in the low word (0x1A), tail in the high word (0x1C); they differ iff a key is pending. INT 16h AH=01h answers from this same buffer, so the BIOS call is redundant here, and not every compiler's union REGS exposes the ZF. */
        q = peekl(0x40, 0x1A);
        return ((unsigned short) q != (unsigned short) (q >> 16));
}


/* ----------------------------------------------------------------------------------------------------------------- */
int getch(void)
{
        coniox_ready();
        if (getch_last_extended_key)
        {
                int ch = getch_last_extended_key;
                getch_last_extended_key = 0;
                /* A pending scan code is not a wait point, but output may have moved the logical
                   cursor since the matching 0 was returned; sync before handing the key back. */
                coniox_flush_cursor();
                return ch;
        }

        if (directvideo)
        {
                unsigned short start, end, head, scancode;
                unsigned long q;
                unsigned long lIdleTick = peekl(0x40, 0x6C) - 1UL;      /* forces idle on the first lap */
                unsigned long lNowTick;

                /* Wait-point cursor sync, exactly where the BIOS branch and the old in-loop kbhit()
                   call did it: the dirty flag can only fire here, nothing moves the logical cursor
                   during the spin (single-threaded). */
                coniox_flush_cursor();
                start = coniox_kb_start;
                end   = coniox_kb_end;
                for (;;)
                {
                        /* One check per lap with interrupts off: the head/tail words are read stable,
                           so there is no empty-pop race at all (the IRQ can only write the tail while
                           IF=1), and the spin carries no kbhit() call - the call re-tested ready /
                           extended / dirty and read the head+tail words a second time on every lap. */
                        _disable();
                        /* Head (0040:001A) and tail (0040:001C) come out of one far dword read, the
                           same fused read kbhit() uses: one far pointer setup per spin lap instead
                           of two. Under IF=0 the dword is stable, so this is still the 5.34
                           one-check-per-lap algorithm, byte for byte. */
                        q = peekl(0x40, 0x1A);
                        head = (unsigned short) q;
                        if (head != (unsigned short) (q >> 16))
                        {
                                scancode = peekw(0x40, head);
                                head += 2;
                                if (head >= end)
                                {
                                        head = start;
                                }
                                pokew(0x40, 0x1A, head);
                                _enable();
                                break;
                        }
                        _enable();

                        /* coniox_idle() only when the BDA tick changes (18.2 Hz): the spin itself stays a plain BDA poll. */
                        lNowTick = peekl(0x40, 0x6C);
                        if (lNowTick != lIdleTick)
                        {
                                lIdleTick = lNowTick;
                                coniox_idle();
                        }
                }

                if (((scancode & 0xFF) == 0) || (((scancode & 0xFF) == 0xE0) && (scancode > 0xFF)))
                {
                        getch_last_extended_key = scancode >> 8;
                        return 0;
                }
                else
                {
                        return scancode & 0xFF;
                }
        }
        else
        {
                union REGS r;

                coniox_flush_cursor();
                r.h.ah = 0;
                coniox_int86(0x16, &r, &r);
                if ((r.h.al == 0) || ((r.h.al == 0xE0) && (r.h.ah != 0)))
                {
                        getch_last_extended_key = r.h.ah;
                        return 0;
                }
                else
                {
                        return r.h.al;
                }
        }
}

/* ----------------------------------------------------------------------------------------------------------------- */
int ungetch(int __ch)
{
        coniox_ready();
        if (directvideo)
        {
                unsigned short start, end, head, tail, new_tail;
                unsigned long q;

                start = coniox_kb_start;
                end   = coniox_kb_end;

                /* Windows WriteConsoleInput() appends to the input queue, so consecutive
                        ungetch() calls are read back FIFO. Prepending at the head reverses
                        them, so coniodemo finish() would type "uoy knahT" instead of
                        "Thank you". Append at the BIOS keyboard buffer tail to match the
                        Windows behaviour. */
                _disable();
                q = peekl(0x40, 0x1A);  /* head + tail in one far read, as in getch() and kbhit() */
                head = (unsigned short) q;
                tail = (unsigned short) (q >> 16);
                new_tail = tail + 2;
                if (new_tail >= end)
                {
                        new_tail = start;
                }
                if (new_tail == head)
                {
                        _enable();
                        return(EOF);    /* buffer full */
                }
                pokew(0x40, tail, (__ch & 0xFF));
                pokew(0x40, 0x1C, new_tail);
                _enable();
                return __ch;
        }
        else
        {
                union REGS r;

                /* INT 16h AH=05h takes the key in CX ((scan << 8) | ASCII); AL is output only (0 = success). A zero scan code makes getch() read back exactly __ch. */
                memset(&r, 0, sizeof(r));
                r.h.ah = 0x05;
                coniox_w(r).cx = (unsigned short) (__ch & 0xFF);
                coniox_int86(0x16, &r, &r);

                if (r.h.al == 0)
                {
                        return __ch;
                }
                else
                {
                        return EOF;
                }
        }
}
#endif /* ((__DOS__) || (__MSDOS__)) */
