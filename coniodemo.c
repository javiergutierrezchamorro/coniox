/* ================================================================================================================= */
/*                                                                                                                   */
/*  C O N I O X   T E X T M O D E   D E M O                                                                          */
/*  ---------------------------------------                                                                          */
/*                                                                                                                   */
/*  A spectacular text-mode demo exercising the public CONIO.H API through CONIOX v5.0                               */
/*  by Javier Gutierrez Chamorro (https://nikkhokkho.sourceforge.io).                                                */
/*  Runs on DOS16, DOS32, Win32 and Win64 through CONIOX. It builds with Watcom/OpenWatcom,                          */
/*  Borland/Turbo C and DJGPP on DOS, and with Microsoft Visual C/C++, MinGW-w64 GCC, LLVM                           */
/*  Clang, Pelles C, TinyCC, Digital Mars and Embarcadero C++Builder on Windows. The                                 */
/*  reference build is DOS16 real mode with OpenWatcom (tiny model).                                                 */
/*                                                                                                                   */
/*  No floating point is used anywhere: every effect runs on integer math and a precomputed                          */
/*  256-entry sine table, so it flies even on a 286. Full-screen frames are composed                                 */
/*  off-screen and blitted with a single puttext(1,1,80,25) call, which CONIOX                                       */
/*  turns into one direct far memcpy into video RAM.                                                                 */
/*                                                                                                                   */
/*  Effects:                                                                                                         */
/*     1. Shining CONIOX logo with typewriter intro                                                                  */
/*     2. CONIO information report in a framed window with the logo                                                  */
/*     3. 3D starfield warp                                                                                          */
/*     4. Double sine scroller with bouncing module box                                                              */
/*     5. TUI desktop showcasing window/clrscr/gettext/puttext/delline/insline/ungetch/cursor                        */
/*     6. Speed benchmark: putch, cputs, cprintf, puttext, gettext, movetext, gotoxy and clrscr, 1 second each       */
/*     7. Closing credits                                                                                            */
/*                                                                                                                   */
/*  Controls: ANY KEY = skip to the next effect, ESC = quit the demo.                                                */
/*  A live FPS counter is shown on the top right corner of the animated effects                                      */
/*  only: it is composited into every off-screen frame, so it never flickers.                                        */
/*                                                                                                                   */
/*  Reference build (DOS16 real mode with OpenWatcom, tiny model):                                                   */
/*     wcl -mt -bt=dos -d0 -os -ox -fe=coniodemo.exe coniodemo.c coniox.c                                            */
/*                                                                                                                   */
/*  This demo code is public domain. Use, copy, distribute and modify it free of charge.                             */
/* ================================================================================================================= */

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "coniox.h"

/* ----------------------------------------------------------------------------------------------------------------- */
/* Geometry. textmode(C80) guarantees an 80x25 color text screen on DOS16.                                           */
/* ----------------------------------------------------------------------------------------------------------------- */
#define DEMO_COLS   80
#define DEMO_ROWS   25

#define KEY_NONE    0
#define KEY_SKIP    1
#define KEY_QUIT    2

static struct text_info demo_ti;
static int SW = DEMO_COLS;
static int SH = DEMO_ROWS;

/* Off-screen frame buffer in gettext()/puttext() word format: low byte = char, high byte = attribute. */
static unsigned short demo_fb[DEMO_ROWS * DEMO_COLS];

/* Live FPS counter: demo_wait() counts one frame per call and paints the count on the top right corner. */
static int demo_fps = 0;                     /* 1 while the current effect shows the FPS overlay */
static int demo_fpsframes = 0;               /* frames counted since the last reset */
static int demo_fpsrate = 0;                 /* frames counted in the last completed second */
static clock_t demo_fpsclock = 0;            /* clock() at the last reset */
static unsigned short demo_fpsbuf[8];        /* cells of the FPS overlay */

/* 256-entry sine table scaled to +/-127 (fixed point; no floating point anywhere in this demo). */
static signed char demo_sin[256] =
{
	   0,    3,    6,    9,   12,   16,   19,   22,   25,   28,   31,   34,   37,   40,   43,   46,
	  49,   51,   54,   57,   60,   63,   65,   68,   71,   73,   76,   78,   81,   83,   85,   88,
	  90,   92,   94,   96,   98,  100,  102,  104,  106,  107,  109,  111,  112,  113,  115,  116,
	 117,  118,  120,  121,  122,  122,  123,  124,  125,  125,  126,  126,  126,  127,  127,  127,
	 127,  127,  127,  127,  126,  126,  126,  125,  125,  124,  123,  122,  122,  121,  120,  118,
	 117,  116,  115,  113,  112,  111,  109,  107,  106,  104,  102,  100,   98,   96,   94,   92,
	  90,   88,   85,   83,   81,   78,   76,   73,   71,   68,   65,   63,   60,   57,   54,   51,
	  49,   46,   43,   40,   37,   34,   31,   28,   25,   22,   19,   16,   12,    9,    6,    3,
	   0,   -3,   -6,   -9,  -12,  -16,  -19,  -22,  -25,  -28,  -31,  -34,  -37,  -40,  -43,  -46,
	 -49,  -51,  -54,  -57,  -60,  -63,  -65,  -68,  -71,  -73,  -76,  -78,  -81,  -83,  -85,  -88,
	 -90,  -92,  -94,  -96,  -98, -100, -102, -104, -106, -107, -109, -111, -112, -113, -115, -116,
	-117, -118, -120, -121, -122, -122, -123, -124, -125, -125, -126, -126, -126, -127, -127, -127,
	-127, -127, -127, -127, -126, -126, -126, -125, -125, -124, -123, -122, -122, -121, -120, -118,
	-117, -116, -115, -113, -112, -111, -109, -107, -106, -104, -102, -100,  -98,  -96,  -94,  -92,
	 -90,  -88,  -85,  -83,  -81,  -78,  -76,  -73,  -71,  -68,  -65,  -63,  -60,  -57,  -54,  -51,
	 -49,  -46,  -43,  -40,  -37,  -34,  -31,  -28,  -25,  -22,  -19,  -16,  -12,   -9,   -6,   -3
};

/* Rainbow attribute palette: foreground colors on black background, hue ordered. */
static const unsigned char demo_rainbow[14] =
{
	0x04, 0x0C, 0x0E, 0x0A, 0x02, 0x03, 0x0B, 0x09, 0x01, 0x05, 0x0D, 0x0F, 0x07, 0x06
};

/* Defined later in the TUI desktop section, shared by the information report. */
static void demo_window(int l, int t, int r, int b, const char *title);

/* ----------------------------------------------------------------------------------------------------------------- */
/* Tiny 16-bit LCG random generator: deterministic, no CRT dependency.                                               */
/* ----------------------------------------------------------------------------------------------------------------- */
static unsigned int demo_seed = 0xACE1;

static int demo_rand(int range)
{
	demo_seed = (unsigned int) (demo_seed * 25173u + 13849u);
	return (int) ((demo_seed >> 2) % (unsigned int) range);
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Keyboard: kbhit()/getch() with extended key handling. Returns KEY_NONE/KEY_SKIP/KEY_QUIT.                         */
/* ----------------------------------------------------------------------------------------------------------------- */
static int demo_pollkey(void)
{
	int ch;

	if (!kbhit())
	{
		return KEY_NONE;
	}
	ch = getch();
	if (ch == 0)
	{
		getch();    /* extended key: consume its scan code */
	}
	if (ch == KEY_ESC)
	{
		return KEY_QUIT;
	}
	return KEY_SKIP;
}

/* Wait roughly 'ticks' milliseconds (delay(1) each), polling the keyboard. Returns any key event.
   Counts one frame per call; when demo_fps is set, refreshes the live FPS counter on the top right.
   Direct-drawing effects get it via puttext(); fb_flush() composites the same cells into every
   off-screen frame so full-screen blits never erase it and it cannot flicker. */
static int demo_wait(int ticks)
{
	int k;

	while (ticks-- > 0)
	{
		k = demo_pollkey();
		if (k != KEY_NONE)
		{
			return k;
		}
		delay(1);
	}
	if (demo_fps)
	{
		int n, p;

		demo_fpsframes++;
		if (clock() - demo_fpsclock >= (clock_t) CLOCKS_PER_SEC)
		{
			demo_fpsrate = demo_fpsframes;
			demo_fpsframes = 0;
			demo_fpsclock = clock();
		}
		p = 7;
		demo_fpsbuf[p--] = (unsigned short) ((0x70 << 8) | 'S');
		demo_fpsbuf[p--] = (unsigned short) ((0x70 << 8) | 'P');
		demo_fpsbuf[p--] = (unsigned short) ((0x70 << 8) | 'F');
		demo_fpsbuf[p--] = (unsigned short) ((0x70 << 8) | ' ');
		n = demo_fpsrate;
		if (n > 9999)
		{
			n = 9999;
		}
		do
		{
			demo_fpsbuf[p--] = (unsigned short) ((0x70 << 8) | ('0' + (n % 10)));
			n /= 10;
		} while (n > 0);
		while (p >= 0)
		{
			demo_fpsbuf[p--] = (unsigned short) ((0x70 << 8) | ' ');
		}
		puttext(SW - 7, 1, SW, 1, demo_fpsbuf);
	}
	return KEY_NONE;
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Frame buffer helpers.                                                                                             */
/* ----------------------------------------------------------------------------------------------------------------- */
static void fb_set(int x, int y, int ch, int attr)
{
	if ((unsigned int) x < (unsigned int) SW && (unsigned int) y < (unsigned int) SH)
	{
		demo_fb[(y * SW) + x] = (unsigned short) (((attr & 0xFF) << 8) | (ch & 0xFF));
	}
}

/* Unchecked: caller guarantees 0 <= x < SW and 0 <= y < SH. Used in full-frame hot loops. */
#define fb_set_fast(x, y, ch, attr) \
	(demo_fb[((y) * SW) + (x)] = (unsigned short) ((((attr) & 0xFF) << 8) | ((ch) & 0xFF)))


static void fb_clear(void)
{
	memset(demo_fb, 0, sizeof(demo_fb));
}

static void fb_flush(void)
{
	if (demo_fps)
	{
		/* Composite the FPS overlay into the frame before the blit: the overlay cells are part of */
		/* every frame, so the screen never shows an intermediate state without them. */
		memcpy(demo_fb + SW - 8, demo_fpsbuf, sizeof(demo_fpsbuf));
	}
	puttext(1, 1, SW, SH, demo_fb);
}

static void fb_text(int x, int y, const char *s, int attr)
{
	int i;

	for (i = 0; s[i] != 0; i++)
	{
		fb_set(x + i, y, s[i], attr);
	}
}

/* Draws a centered string into the frame buffer. Returns the leftmost column used. */
static int fb_text_centered(int y, const char *s, int attr)
{
	int x;

	x = SW / 2 - (int) strlen(s) / 2;
	fb_text(x, y, s, attr);
	return x;
}

/* Diagonal checker dissolve to black. The dissolve is progressive, so the snapshot taken with gettext() */
/* is dirtied in place: no second buffer is needed. It also works after direct (non-fb) drawing. */
static int demo_wipeout(void)
{
	int phase, x, y, k;

	gettext(1, 1, SW, SH, demo_fb);
	for (phase = 0; phase < 8; phase++)
	{
		/* Phase p blanks only the cells whose diagonal index ((x + y) & 7) equals p:
		   the ones with a smaller index were already blanked by an earlier phase, so
		   the old ((x + y) & 7) <= phase) test rewrote the same 0x0020 cell up to
		   8 times. Stepping x by 8 from the first match of the row ((phase - y) & 7)
		   keeps every phase's frame content identical and cuts the wipes of a
		   80x25 screen from 16000 tested stores to 2000 straight ones. */
		for (y = 0; y < SH; y++)
		{
			for (x = (phase - y) & 7; x < SW; x += 8)
			{
				demo_fb[(y * SW) + x] = 0x0020;
			}
		}
		fb_flush();
		k = demo_wait(1);
		if (k != KEY_NONE)
		{
			return k;
		}
	}
	return KEY_NONE;
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Effect 1: shining CONIOX logo + typewriter intro.                                                                 */
/* ----------------------------------------------------------------------------------------------------------------- */
static const char *demo_logo[6][5] =
{
	{ " \xDB\xDB\xDB\xDB ", "\xDB     ", "\xDB     ", "\xDB     ", " \xDB\xDB\xDB\xDB " },    /* C */
	{ " \xDB\xDB\xDB\xDB ", "\xDB   \xDB ", "\xDB   \xDB ", "\xDB   \xDB ", " \xDB\xDB\xDB\xDB " },    /* O */
	{ "\xDB   \xDB ", "\xDB\xDB  \xDB ", "\xDB \xDB \xDB ", "\xDB  \xDB\xDB ", "\xDB   \xDB " },       /* N */
	{ "\xDB\xDB\xDB\xDB  ", "  \xDB    ", "  \xDB    ", "  \xDB    ", "\xDB\xDB\xDB\xDB  " },          /* I */
	{ " \xDB\xDB\xDB\xDB ", "\xDB   \xDB ", "\xDB   \xDB ", "\xDB   \xDB ", " \xDB\xDB\xDB\xDB " },    /* O */
	{ "\xDB   \xDB ", " \xDB \xDB  ", "  \xDB    ", " \xDB \xDB  ", "\xDB   \xDB " }                   /* X */
};

static const unsigned char demo_shine[8] = { 0x09, 0x0B, 0x0F, 0x0B, 0x09, 0x01, 0x03, 0x01 };

static int fx_intro(void)
{
	static const char *lines[4] =
	{
		"TEXTMODE CONIO AT ITS FINEST",
		"16 COLORS - 80X25 - DIRECT VIDEO",
		"PUBLIC DOMAIN - JAVIER GUTIERREZ CHAMORRO",
		"DOS16 / DOS32 / WIN32 / WIN64 EDITION"
	};
	const char *s;
	int t, x, y, li, i, lim, len, k, blink;

	_setcursortype(_NOCURSOR);
	demo_fps = 1;
	fb_clear();
	fb_flush();

	k = KEY_NONE;
	for (t = 0; ; t++)
	{
		fb_clear();

		/* Shimmering block logo: 6 letters x 6 columns at column 22. */
		for (y = 0; y < 5; y++)
		{
			for (li = 0; li < 6; li++)
			{
				s = demo_logo[li][y];
				for (x = 0; x < 6; x++)
				{
					if (s[x] == '\xDB')
					{
						fb_set(22 + (li * 6) + x, 4 + y, 0xDB, demo_shine[(x + t) & 7]);
					}
				}
			}
		}

		/* Frame lines and version caption: y is 0 or 24 and x < SW by the loop,
		   so the checked fb_set only added two compares per store. */
		for (x = 0; x < SW; x++)
		{
			fb_set_fast(x, 0, 0xCD, 0x08);
			fb_set_fast(x, 24, 0xCD, 0x08);
		}
		fb_text_centered(10, "V E R S I O N   5 . 0", 0x0B);

		/* Typewriter lines, one character per frame, with blinking block cursor. */
		for (i = 0; i < 4; i++)
		{
			s = lines[i];
			len = (int) strlen(s);
			lim = t - 40 - (i * 35);
			if (lim > len)
			{
				lim = len;
			}
			if (lim < 0)
			{
				lim = 0;
			}
			for (x = 0; x < lim; x++)
			{
				fb_set(SW / 2 - len / 2 + x, 12 + i, s[x], 0x0B);
			}
			if (lim > 0 && lim < len && ((t / 4) & 1))
			{
				fb_set(SW / 2 - len / 2 + lim, 12 + i, 0xDB, 0x0F);
			}
		}

		/* Blinking invitation. */
		blink = ((t / 10) & 1) ? 0x70 : 0x07;
		fb_text_centered(22, "PRESS ANY KEY TO START THE SHOW", blink);

		fb_flush();
		k = demo_wait(1);
		if (k != KEY_NONE)
		{
			break;
		}
	}

	if (k == KEY_QUIT)
	{
		return k;
	}
	return demo_wipeout();
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Effect 2: CONIO information report, in a framed window crowned by the CONIOX logo.                                */
/* ----------------------------------------------------------------------------------------------------------------- */

/* Bright per-letter palette for the logo: dark rainbow colors vanish over the blue window */
/* background, and cyan reads poorly next to it, so it becomes light blue. */
static const unsigned char demo_logopal[6] = { 0x0C, 0x0E, 0x0F, 0x09, 0x0A, 0x0D };

/* One report row inside the information window: yellow label at column 3, then the
   caller prints its value in white at the same position (the 4-line pattern the report
   below used to repeat ten times). */
static void demo_row(int y, const char *label)
{
	textcolor(YELLOW);
	gotoxy(3, y);
	cputs(label);
	textcolor(WHITE);
}

static int fx_info(void)
{
	struct text_info ti;
	int i, x, y, k;

	_setcursortype(_NOCURSOR);
	demo_fps = 0;
	gettextinfo(&ti);

	/* Checkered desktop background, blitted in one shot. */
	fb_clear();
	for (y = 0; y < SH; y++)
	{
		for (x = 0; x < SW; x++)
		{
			fb_set(x, y, 0xB0, (((x ^ y) & 1) ? 0x08 : 0x00));
		}
	}
	fb_flush();

	/* Information window over the desktop, client area (7,3)-(73,21): 67x19 cells. */
	demo_window(6, 2, 74, 22, "CONIO INFORMATION");
	window(7, 3, 73, 21);

	/* Shining CONIOX ascii art, one bright color per letter, centered under the title bar. */
	for (y = 0; y < 5; y++)
	{
		gotoxy(16, 1 + y);
		for (i = 0; i < 6; i++)
		{
			textcolor(demo_logopal[i]);
			cputs(demo_logo[i][y]);
		}
	}

	/* Divider under the logo. */
	gotoxy(1, 7);
	textcolor(LIGHTCYAN);
	for (x = 0; x < 67; x++)
	{
		putch(0xC4);
	}

	/* Report: one labeled row per line, everything inside the window. Labels in yellow, values in white: */
	/* light cyan over the blue background read poorly, yellow keeps the contrast instead. */
	demo_row(9, "Version:     ");
	cprintf("%d.%02d (%s)", coniox_version / 100, coniox_version % 100, coniox_build);
	demo_row(10, "Window:      ");
	cprintf("%d,%d - %d,%d", ti.winleft, ti.wintop, ti.winright, ti.winbottom);
	demo_row(11, "Attribute:   ");
	cprintf("%d (normattr %d)", ti.attribute, ti.normattr);
	demo_row(12, "Mode:        ");
	cprintf("%d", ti.currmode);
	demo_row(13, "Screen:      ");
	cprintf("%dx%d", ti.screenwidth, ti.screenheight);
	demo_row(14, "Cursor:      ");
	cprintf("%d,%d", ti.curx, ti.cury);
	demo_row(15, "Video:       ");
	cprintf("directvideo %d, _wscroll %d", directvideo, _wscroll);
	demo_row(16, "Platforms:   ");
	cputs("DOS16 / DOS32 / WIN32 / WIN64");
	demo_row(17, "Compilers:   ");
	cputs("Watcom, OpenWatcom, Borland, DJGPP, MSVC, MinGW");
	demo_row(18, "             ");
	cputs("Clang, Pelles C, TinyCC, Digital Mars, Embarcadero");

	textcolor(YELLOW + BLINK);
	gotoxy(22, 19);
	cputs("Press any key to continue");
	do
	{
		k = demo_wait(1);
	} while (k == KEY_NONE);
	window(1, 1, SW, SH);
	if (k == KEY_QUIT)
	{
		return k;
	}
	return demo_wipeout();
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Effect 3: 3D starfield warp. Fixed point projection, speed and brightness by depth.                               */
/* ----------------------------------------------------------------------------------------------------------------- */
static int fx_stars(void)
{
	static int sx[140], sy[140], sz[140];
	int i, f, k, px, py, z;

	_setcursortype(_NOCURSOR);
	demo_fps = 1;
	fb_clear();
	fb_flush();

	for (i = 0; i < 140; i++)
	{
		sx[i] = demo_rand(1000) - 500;
		sy[i] = demo_rand(500) - 250;
		sz[i] = 4 + demo_rand(124);
	}

	k = KEY_NONE;
	for (f = 0; f < 600; f++)
	{
		fb_clear();
		for (i = 0; i < 140; i++)
		{
			z = sz[i];
			px = SW / 2 + ((sx[i] * 10) / z);
			py = SH / 2 + (((sy[i] * 10) / z) / 2);
			if (px >= 0 && px < SW && py >= 0 && py < SH)
			{
				if (z > 100)
				{
					fb_set_fast(px, py, '.', 0x08);
				}
				else if (z > 60)
				{
					fb_set_fast(px, py, '.', 0x07);
				}
				else if (z > 25)
				{
					fb_set_fast(px, py, '+', 0x0F);
				}
				else
				{
					fb_set_fast(px, py, '*', 0x0B);
				}
			}
			z -= (1 + (i & 3));
			if (z <= 2)
			{
				sx[i] = demo_rand(1000) - 500;
				sy[i] = demo_rand(500) - 250;
				z = 128;
			}
			sz[i] = z;
		}
		fb_flush();
		k = demo_wait(1);
		if (k != KEY_NONE)
		{
			break;
		}
	}

	if (k == KEY_QUIT)
	{
		return k;
	}
	return demo_wipeout();
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Effect 4: double sine scroller with a bouncing module box.                                                        */
/* ----------------------------------------------------------------------------------------------------------------- */
static const char demo_msg[] =
	"CONIOX V5.0 *** THE ULTIMATE TEXTMODE CONIO LIBRARY *** DIRECT VIDEO AT FULL BLAST *** 100 PERCENT BORLAND STYLE *** GREETINGS TO ALL DOS CODERS AND DEMOSCENERS AROUND THE WORLD *** KEEP THE SCENE ALIVE!!! ***   ";

static int fx_scroller(void)
{
	int f, x, y, i, k, len, bx, by, dx, dy, edge, r;

	_setcursortype(_NOCURSOR);
	demo_fps = 1;
	fb_clear();
	fb_flush();
	len = (int) strlen(demo_msg);
	bx = 4;
	by = 17;
	dx = 1;
	dy = 1;

	k = KEY_NONE;
	for (f = 0; f < 900; f++)
	{
		fb_clear();
		for (x = 0; x < SW; x++)
		{
			fb_set_fast(x, 0, 0xCD, 0x09);
			fb_set_fast(x, 24, 0xCD, 0x09);
		}

		/* Main sine scroller with per-column rainbow color and drop shadow. The message and
		   rainbow indices walk with a wrap compare instead of an IDIV per column (an 8086
		   division costs ~25 cycles: the two loops used to spend ~160 of them per frame),
		   and the cells sit in a guaranteed range (y in 6..17, x < SW), so the unchecked
		   fb_set_fast replaces the bounded fb_set in the 480 stores of the frame. */
		i = f % len;
		r = f % 14;
		for (x = 0; x < SW; x++)
		{
			y = 11 + ((demo_sin[((f + x) * 3) & 255] * 6) / 128);
			fb_set_fast(x, y, demo_msg[i], demo_rainbow[r]);
			fb_set_fast(x, y + 1, demo_msg[i], 0x08);
			if (++i == len)
			{
				i = 0;
			}
			if (++r == 14)
			{
				r = 0;
			}
		}

		/* Counter-scrolling dim echo near the bottom: same compare-based wrap, walking
		   the message backwards from ((2f + 77) mod len). */
		i = ((f * 2) + 77 + (len * 4)) % len;
		for (x = 0; x < SW; x++)
		{
			y = 21 + ((demo_sin[((f + x) * 2 + 64) & 255] * 2) / 128);
			fb_set_fast(x, y, demo_msg[i], 0x08);
			if (i == 0)
			{
				i = len;
			}
			i--;
		}

		/* Bouncing module box drawn on top of the scroller. */
		if (f & 1)
		{
			bx += dx;
			by += dy;
			if (bx <= 1 || bx >= SW - 10)
			{
				dx = -dx;
			}
			if (by <= 2 || by >= SH - 5)
			{
				dy = -dy;
			}
		}
		for (y = 0; y < 4; y++)
		{
			for (x = 0; x < 9; x++)
			{
				edge = (y == 0 || y == 3 || x == 0 || x == 8);
				fb_set_fast(bx + x, by + y, edge ? 0xDB : ' ', 0x2F);
			}
		}
		fb_text(bx + 1, by + 1, "CONIOX", 0x2F);
		fb_text(bx + 1, by + 2, "V5.0", 0x2F);

		fb_flush();
		k = demo_wait(1);
		if (k != KEY_NONE)
		{
			break;
		}
	}

	if (k == KEY_QUIT)
	{
		return k;
	}
	return demo_wipeout();
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Effect 5: TUI desktop. Showcases window(), clrscr(), textattr(), putch(), cprintf(),                             */
/* ungetch()/getch(), wherex()/wherey(), delline()/insline(), the cursor types and                                   */
/* gettext()/puttext() save & restore.                                                                               */
/* ----------------------------------------------------------------------------------------------------------------- */
static void demo_window(int l, int t, int r, int b, const char *title)
{
	int x, y;

	/* Drop shadow: black cells with dark gray attribute. */
	textattr(0x08);
	window(l + 1, b + 1, r + 1, b + 1);
	clrscr();
	window(r + 1, t + 1, r + 1, b + 1);
	clrscr();

	/* White on blue frame. */
	textattr(0x1F);
	window(l, t, r, b);
	clrscr();
	gotoxy(1, 1);
	putch(0xC9);
	for (x = 0; x < r - l - 1; x++)
	{
		putch(0xCD);
	}
	putch(0xBB);
	for (y = 2; y < b - t + 1; y++)
	{
		gotoxy(1, y);
		putch(0xBA);
		gotoxy(r - l + 1, y);
		putch(0xBA);
	}
	gotoxy(1, b - t + 1);
	putch(0xC8);
	for (x = 0; x < r - l - 1; x++)
	{
		putch(0xCD);
	}
	putch(0xBC);

	/* Light gray on blue client area, via textbackground()/textcolor(). */
	textbackground(BLUE);
	textcolor(LIGHTGRAY);
	window(l + 1, t + 1, r - 1, b - 1);
	clrscr();

	/* The title sits on the top border: restore the full screen window first, as gotoxy() takes window relative coordinates. */
	window(1, 1, SW, SH);
	if (title != NULL && title[0] != 0)
	{
		gotoxy(l + 2, t);
		textattr(0x1E);
		cprintf(" %s ", title);
	}
}

/* Types a string cell by cell at window relative coordinates. Fast-forwards on SKIP, aborts on ESC. */
static int demo_type(int x, int y, const char *s, int attr)
{
	int i, k, fast;

	fast = 0;
	textattr(attr);
	for (i = 0; s[i] != 0; i++)
	{
		gotoxy(x + i, y);
		putch(s[i]);
		if ((!fast) && ((i & 1) == 1))
		{
			k = demo_wait(1);
			if (k == KEY_QUIT)
			{
				return KEY_QUIT;
			}
			if (k == KEY_SKIP)
			{
				fast = 1;
			}
		}
	}
	return KEY_NONE;
}

static int fx_desktop(void)
{
	static unsigned short ballbuf[8 * 3];
	static const char *about[6] =
	{
		"CONIOX V5.0 - TEXT MODE CONIO",
		"DOS16 / DOS32 / WIN32 / WIN64",
		"WATCOM OPENWATCOM BORLAND DJGPP",
		"PUBLIC DOMAIN (C) 1995-2026",
		"JAVIER GUTIERREZ CHAMORRO",
		"NIKKHOKKHO.SOURCEFORGE.IO"
	};
	int x, y, i, k, bx, by, dx, dy, ch;

	_setcursortype(_NORMALCURSOR);
	demo_fps = 1;

	/* Checkered desktop background, blitted in one shot. */
	fb_clear();
	for (y = 0; y < SH; y++)
	{
		for (x = 0; x < SW; x++)
		{
			fb_set(x, y, 0xB0, (((x ^ y) & 1) ? 0x08 : 0x00));
		}
	}
	fb_flush();

	/* About window with typewriter text. clreol() must stay inside the About window, */
	/* so all its drawing happens in window relative coordinates. */
	demo_window(4, 3, 38, 11, "ABOUT CONIOX");
	window(5, 4, 37, 10);
	for (i = 0; i < 6; i++)
	{
		k = demo_type(2, 2 + i, about[i], (i == 0) ? 0x1F : 0x1B);
		if (k == KEY_QUIT)
		{
			window(1, 1, SW, SH);
			return k;
		}
		gotoxy(2 + (int) strlen(about[i]), 2 + i);
		textattr(0x17);
		clreol();                       /* wipe the rest of the line, inside the window */
		k = demo_wait(8);
		if (k == KEY_QUIT)
		{
			window(1, 1, SW, SH);
			return k;
		}
	}
	window(1, 1, SW, SH);
	k = demo_wait(40);
	if (k == KEY_QUIT)
	{
		return k;
	}

	/* Live API test window. */
	demo_window(43, 13, 76, 23, "LIVE API TEST");

	textattr(0x1A);
	gotoxy(45, 15);
	cprintf("UNGETCH+GETCH: ");
	ungetch('X');
	ch = getch();
	textattr(0x1F);
	cprintf("%c", ch);

	k = demo_wait(24);
	if (k == KEY_QUIT)
	{
		return k;
	}

	textattr(0x1E);
	gotoxy(45, 16);
	cprintf("WHEREX/Y: X=%d Y=%d", wherex(), wherey());

	k = demo_wait(24);
	if (k == KEY_QUIT)
	{
		return k;
	}

	/* lowvideo()/highvideo()/normvideo() intensity cycling. */
	textcolor(LIGHTCYAN);
	textbackground(BLUE);
	gotoxy(45, 17);
	cprintf("INTENSITY: ");
	lowvideo();
	cprintf("LOW ");
	highvideo();
	cprintf("HIGH");
	normvideo();

	k = demo_wait(24);
	if (k == KEY_QUIT)
	{
		return k;
	}

	/* delline()/insline() scrolling inside the panel window only. */
	window(44, 14, 75, 22);
	textattr(0x1B);
	for (i = 0; i < 3; i++)
	{
		gotoxy(2, 5 + i);
		cprintf("ROW %d ALIVE", i + 1);
	}
	k = demo_wait(24);
	if (k == KEY_QUIT)
	{
		window(1, 1, SW, SH);
		return k;
	}
	gotoxy(2, 6);
	delline();                      /* ROW 2 removed, ROW 3 slides up */
	k = demo_wait(30);
	if (k == KEY_QUIT)
	{
		window(1, 1, SW, SH);
		return k;
	}
	gotoxy(2, 6);
	insline();                      /* blank line re-inserted */
	k = demo_wait(30);
	if (k == KEY_QUIT)
	{
		window(1, 1, SW, SH);
		return k;
	}

	/* Cursor shapes. */
	window(1, 1, SW, SH);
	gotoxy(45, 22);
	textattr(0x1F);
	cprintf("CURSOR: ");
	_setcursortype(_SOLIDCURSOR);
	cprintf("SOLID");
	k = demo_wait(20);
	if (k == KEY_QUIT)
	{
		return k;
	}
	_setcursortype(_NORMALCURSOR);
	cprintf(" NORM");
	k = demo_wait(20);
	if (k == KEY_QUIT)
	{
		return k;
	}
	_setcursortype(_NOCURSOR);

	/* Bouncing ball: gettext()/puttext() save & restore over any background. */
	bx = 3;
	by = 15;
	dx = 1;
	dy = 1;
	for (i = 0; i < 240; i++)
	{
		gettext(bx, by, bx + 7, by + 2, ballbuf);
		textattr(0x2F);
		window(bx, by, bx + 7, by + 2);
		clrscr();
		gotoxy(3, 2);
		cprintf("<O>");
		k = demo_wait(2);
		puttext(bx, by, bx + 7, by + 2, ballbuf);
		if (k == KEY_QUIT)
		{
			window(1, 1, SW, SH);
			return k;
		}
		if (k == KEY_SKIP)
		{
			break;
		}
		bx += dx;
		by += dy;
		if (bx <= 2 || bx >= SW - 10)
		{
			dx = -dx;
			bx += dx * 2;
		}
		if (by <= 13 || by >= SH - 4)
		{
			dy = -dy;
			by += dy * 2;
		}
	}
	window(1, 1, SW, SH);

	/* Slide the About window across the desktop with movetext(), repainting the track. */
	for (i = 0; i < 41; i++)
	{
		movetext(4, 3, 39, 12, 5 + i, 3);
		for (y = 3; y <= 12; y++)
		{
			gotoxy(4 + i, y);
			textattr(((((4 + i) ^ y) & 1) ? 0x08 : 0x00));
			putch(0xB0);
		}
		k = demo_wait(1);
		if (k == KEY_QUIT)
		{
			return k;
		}
		if (k == KEY_SKIP)
		{
			break;
		}
	}

	k = demo_wait(60);
	if (k == KEY_QUIT)
	{
		return k;
	}
	return demo_wipeout();
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Effect 6: CONIO speed benchmark, integrated from the classic coniodemo. Every test keeps the exact workload of the  */
/* original (50000 putch, 1000 cputs, 1000 cprintf, ...) but it is repeated until it has run for DEMO_BENCH_CLOCKS,    */
/* because clock() only advances every 55 ms on DOS: a run of a few ticks is mostly rounding error. Each test starts   */
/* on a clock edge and reports clocks, milliseconds and operations per second. The window and the colors are set up    */
/* outside the timed region, the gotoxy test walks the screen with additions instead of a division based random        */
/* generator, and the FPS overlay is disabled: its own writes would pollute the measurements.                          */
/* ----------------------------------------------------------------------------------------------------------------- */
#define DEMO_BENCH_CLOCKS   ((clock_t) CLOCKS_PER_SEC)

static int fx_benchmark(void)
{
	static const struct { const char *what; const char *unit; unsigned int ops; } bench[] =
	{
		{ "50000 254 (\xFE) chars using putch",                "putch",        50000U },
		{ "1000 cputs with automatic wrapping and scrolling",  "cputs",        1000U },
		{ "1000 cputs",                                        "cputs",        1000U },
		{ "1000 cprintf",                                      "cprintf",      1000U },
		{ "100 puttext of the whole screen",                   "puttext",      100U },
		{ "100 gettext of the whole screen",                   "gettext",      100U },
		{ "100 movetext of the whole screen",                  "movetext",     100U },
		{ "10000 gotoxy + putch",                              "gotoxy+putch", 10000U },
		{ "250 clrscr",                                        "clrscr",       250U }
	};
	clock_t start, stop, now;
	unsigned long loops, ms;
	unsigned int i, test;
	int k, x, y;

	demo_fps = 0;
	_wscroll = 1;
	_setcursortype(_NOCURSOR);
	k = KEY_NONE;

	for (test = 0; test < sizeof(bench) / sizeof(bench[0]); test++)
	{
		/* Setup, outside the timed region. */
		switch (test)
		{
			case 0:
				window(1, 2, SW, SH - 1);
				textbackground(BLUE);
				clrscr();
				textcolor(WHITE);
				clrscr();
				break;
			case 1:
				window(1, 2, SW, SH - 1);
				textbackground(BLUE);
				clrscr();
				window(5, 5, SW - 5, SH - 5);
				textcolor(WHITE);
				textbackground(MAGENTA);
				clrscr();
				break;
			case 2:
				window(6, 6, SW - 6, SH - 6);
				textcolor(WHITE);
				textbackground(GREEN);
				clrscr();
				break;
			case 3:
				window(7, 7, SW - 7, SH - 7);
				textcolor(WHITE);
				textbackground(RED);
				clrscr();
				break;
			case 4:
				window(1, 2, SW, SH - 1);
				textbackground(BLUE);
				clrscr();
				for (i = 0; i < (unsigned int) (SW * SH); i++)
				{
					demo_fb[i] = (unsigned short) (0x2000 | ((i * 7) & 0xFF));
				}
				break;
			case 7:
				window(1, 1, SW, SH);
				textattr(0x07);
				clrscr();
				_wscroll = 0;	/* a putch() on the last cell must not scroll in the middle of the measure */
				break;
			case 8:
				window(1, 2, SW, SH - 1);
				textbackground(BLUE);
				textcolor(YELLOW);
				break;
		}

		/* Start on a clock edge, then repeat the original workload until it has run long enough. */
		now = clock();
		do
		{
			start = clock();
		} while (start == now);
		loops = 0;
		do
		{
			switch (test)
			{
				case 0:
					for (i = 0; i < 50000U; i++)
					{
						putch(254);
					}
					break;
				case 1:
					for (i = 0; i < 1000; i++)
					{
						cputs("All functions support automatic scrolling on screen or window ");
					}
					break;
				case 2:
					for (i = 0; i < 1000; i++)
					{
						cputs("Some cputs here and there\r\n");
					}
					break;
				case 3:
					for (i = 0; i < 1000; i++)
					{
						cprintf("Line %u with cprintf writing here\r\n", i);
					}
					break;
				case 4:
					for (i = 0; i < 100; i++)
					{
						puttext(1, 1, SW, SH, demo_fb);
					}
					break;
				case 5:
					for (i = 0; i < 100; i++)
					{
						gettext(1, 1, SW, SH, demo_fb);
					}
					break;
				case 6:
					for (i = 0; i < 100; i++)
					{
						movetext(1, 1, SW, SH - 1, 1, 2);
					}
					break;
				case 7:
					x = 0;
					y = 0;
					for (i = 0; i < 10000; i++)
					{
						x += 37;
						if (x >= SW)
						{
							x -= SW;
						}
						y += 11;
						if (y >= SH)
						{
							y -= SH;
						}
						gotoxy(x + 1, y + 1);
						putch(254);
					}
					break;
				case 8:
					for (i = 0; i < 250; i++)
					{
						clrscr();
					}
					break;
			}
			loops++;
			stop = clock();
		} while (stop - start < DEMO_BENCH_CLOCKS);

		ms = ((unsigned long) (stop - start) * 1000UL) / (unsigned long) CLOCKS_PER_SEC;
		_wscroll = 1;
		textcolor(YELLOW);
		if (test == 7)
		{
			gotoxy(1, 1);
		}
		cprintf("\r\nThat was %lu x %s\r\n", loops, bench[test].what);
		cprintf("It took %ld clocks (%d clocks are a second), %lu ms\r\n", (long) (stop - start), (int) CLOCKS_PER_SEC, ms);
		if (ms != 0)
		{
			cprintf("%lu %s per second\r\n", (loops * bench[test].ops * 1000UL) / ms, bench[test].unit);
		}
		textcolor(YELLOW + BLINK);
		cputs("---- Press any key to continue ----");
		do
		{
			k = demo_wait(1);
		} while (k == KEY_NONE);
		if (k == KEY_QUIT)
		{
			break;
		}
	}

	_wscroll = 0;
	window(1, 1, SW, SH);
	if (k == KEY_QUIT)
	{
		return k;
	}
	return demo_wipeout();
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Effect 7: closing credits.                                                                                       */
/* ----------------------------------------------------------------------------------------------------------------- */
static int fx_credits(void)
{
	static const char *cred_fx[4] =
	{
		"3D STARFIELD WARP",
		"DOUBLE SINE SCROLLER",
		"TUI DESKTOP SHOWCASE",
		"SPEED BENCHMARK"
	};
	static const char *cred_api[6] =
	{
		"CLRSCR GOTOXY PUTCH CPRINTF CPUTS",
		"GETTEXT PUTTEXT MOVETEXT WINDOW",
		"TEXTMODE TEXTCOLOR TEXTBACKGROUND",
		"TEXTATTR HIGHVIDEO LOWVIDEO NORMVIDEO",
		"GETCH KBHIT UNGETCH DELAY",
		"DELLINE INSLINE CLREOL CURSOR"
	};
	int i, t, k, blink;

	_setcursortype(_NOCURSOR);
	demo_fps = 1;
	fb_clear();
	fb_flush();

	k = KEY_NONE;
	for (t = 0; ; t++)
	{
		fb_clear();
		for (i = 0; i < SW; i++)
		{
			fb_set_fast(i, 0, 0xCD, 0x08);
			fb_set_fast(i, 24, 0xCD, 0x08);
		}

		if (t > 8)
		{
			fb_text_centered(2, "C O N I O X   D E M O", 0x0F);
			fb_text_centered(3, "DOS16 / DOS32 / WIN32 / WIN64", 0x08);
		}
		for (i = 0; i < 4; i++)
		{
			if (t > 20 + (i * 11))
			{
				fb_text_centered(5 + i, cred_fx[i], demo_rainbow[i % 14]);
			}
		}
		if (t > 70)
		{
			fb_text_centered(10, "CONIO.H API EXERCISED", 0x0B);
		}
		for (i = 0; i < 6; i++)
		{
			if (t > 85 + (i * 12))
			{
				fb_text_centered(11 + i, cred_api[i], 0x07);
			}
		}
		if (t > 160)
		{
			fb_text_centered(18, "WATCOM - BORLAND - DJGPP - MSVC - MINGW - CLANG - PELLES", 0x08);
		}
		if (t > 180)
		{
			blink = ((t / 10) & 1) ? 0x70 : 0x07;
			fb_text_centered(20, "PRESS ANY KEY TO EXIT - THANK YOU", blink);
		}

		fb_flush();
		k = demo_wait(1);
		if (k != KEY_NONE)
		{
			break;
		}
	}

	if (k == KEY_QUIT)
	{
		return k;
	}
	return KEY_SKIP;    /* credits are the last stop: fall through to the goodbye screen */
}

/* ----------------------------------------------------------------------------------------------------------------- */
/* Main: mode setup, effect chain, clean shutdown.                                                                   */
/* ----------------------------------------------------------------------------------------------------------------- */
int main(void)
{
	static int (*const fxlist[])(void) = {
		fx_intro, fx_info, fx_stars, fx_scroller,
		fx_desktop, fx_benchmark, fx_credits
	};
	int i, r;

	/* directvideo = 0; */
	textmode(C80);
	gettextinfo(&demo_ti);
	SW = (int) demo_ti.screenwidth;
	SH = (int) demo_ti.screenheight;
	if (SW > DEMO_COLS)
	{
		SW = DEMO_COLS;
	}
	if (SH > DEMO_ROWS)
	{
		SH = DEMO_ROWS;
	}
	inittextinfo();
	_wscroll = 0;
	_setcursortype(_NOCURSOR);

	r = KEY_NONE;
	for (i = 0; i < (int) (sizeof(fxlist) / sizeof(fxlist[0])); i++)
	{
		/* FPS overlay is opt-in per effect: reset it (and the counter state) before every
		   effect so a timed test like fx_benchmark can never inherit the previous effect's
		   live counter. The benchmark measures putch/cputs/cprintf/... throughput, and any
		   overlay write inside the timed region would pollute the numbers. */
		demo_fps = 0;
		demo_fpsframes = 0;
		demo_fpsrate = 0;
		demo_fpsclock = clock();
		r = fxlist[i]();
		if (r == KEY_QUIT)
		{
			break;
		}
	}

	/* Clean shutdown: restore the standard text screen. */
	textmode(C80);
	normvideo();
	clrscr();
	_setcursortype(_NORMALCURSOR);
	gotoxy(1, 1);
	textcolor(LIGHTGREEN);
	cprintf("CONIOX demo finished - thanks for watching!\r\n");
	textcolor(LIGHTGRAY);
	cprintf("conio.h engine: CONIOX v%d.%02d by Javier Gutierrez Chamorro\r\n", coniox_version / 100, coniox_version % 100);
	cprintf("Demo build date: %s\r\n", coniox_build);
	return 0;
}
