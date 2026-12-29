/*
 * gridc: P2I-style "CELS SHEARED" (grid C) draw-timing sweep for the MiSTer core.
 *
 * Draws one 64x64 cel per case, right after a VBL, cycling the vertical shear
 * (VDX) 0 -> 3 px across the three formats (16-bit, 8-bit coded, 6-bit coded).
 * The core's debug overlay (status[53]) latches the SE phase counters at the end
 * of each DrawCels and shows them as raw CE_R hex (1 us = 25 CE_R), so each
 * captured frame reads out one case's SRC/INIT/CALC/WAIT/TOTAL split.
 *
 * VDX is 16.16: 65536 = 1 px of shear per row. The sweep mirrors the Verilator
 * tb_smem grid C cases so the hardware numbers can be compared case by case.
 */

#include "celutils.h"
#include "controlpad.h"
#include "debug.h"
#include "displayutils.h"
#include "event.h"
#include "graphics.h"
#include "hardware.h"
#include "io.h"
#include "mem.h"
#include "stdio.h"

#define NFORMAT 3
#define NVDX    10

/* 16.16 shear per row: 0, 1/16, 1/8, 1/4, 1/2, 3/4, 1, 1.5, 2, 3 px */
static const s32 vdx_tab[NVDX] =
{
	0, 4096, 8192, 16384, 32768, 49152, 65536, 98304, 131072, 196608
};

/* per-format cel geometry / PRE words, matching the tb_smem grid C setup */
static const s32 fmt_bpp[NFORMAT]  = { 16, 8, 6 };
static const s32 fmt_coded[NFORMAT]= { 0,  1,  1   };  /* 16-bit uncoded (LINEAR), 8/6 coded */

static ScreenContext *sc;
static Item vram_ioreq, vbl_ioreq;
static CCB  *cel_list;
static int   ncase;

static
void
build_cels(void)
{
	CCB *head = NULL, *prev = NULL;
	int f, v;

	for (f = 0; f < NFORMAT; f++)
	{
		for (v = 0; v < NVDX; v++)
		{
			CCB *c = CreateCel(64, 64, fmt_bpp[f],
			                   fmt_coded[f] ? CREATECEL_CODED : CREATECEL_UNCODED,
			                   NULL);
			if (c == NULL)
			{
				kprintf("gridc: CreateCel fmt=%d failed\r\n", f);
				continue;
			}
			c->ccb_XPos = (128 << 16) - (vdx_tab[v] << 5);
			c->ccb_YPos = 88 << 16;
			c->ccb_HDX  = 1 << 20;   /* 1.0 (12.20): one source px = one screen px */
			c->ccb_HDY  = 0;
			c->ccb_VDX  = vdx_tab[v];
			c->ccb_VDY  = 1 << 16;   /* 1.0 (16.16) */
			c->ccb_HDDX = 0;
			c->ccb_HDDY = 0;
			c->ccb_PIXC = 0x1F001F00;
			c->ccb_Flags = CCB_NPABS | CCB_SPABS | CCB_CCBPRE | CCB_LDSIZE |
			               CCB_LDPRS | CCB_LDPPMP | CCB_YOXY | CCB_ACW | CCB_ACCW;
			c->ccb_Width  = 64;
			c->ccb_Height = 64;

			if (head == NULL) head = c; else prev->ccb_NextPtr = c;
			prev = c;
			ncase++;
		}
	}
	if (prev != NULL) prev->ccb_NextPtr = NULL;   /* last cel: no next */
	cel_list = head;
	kprintf("gridc: built %d cels\r\n", ncase);
}

static
void
draw_label(int f, int v)
{
	GrafCon gcon;
	char s[24];
	int i, sh;

	gcon.gc_PenX = 8;
	gcon.gc_PenY = 8;
	gcon.gc_Flags = 0;

	i = 0;
	s[i++] = 'F'; s[i++] = (char)('0' + f); s[i++] = ' ';
	sh = vdx_tab[v] >> 12;   /* sixteenths of a pixel */
	s[i++] = 'V'; s[i++] = '=';
	if (sh >= 10) { s[i++] = (char)('0' + sh / 10); s[i++] = (char)('0' + sh % 10); }
	else          { s[i++] = (char)('0' + sh); }
	s[i++] = '/'; s[i++] = '1'; s[i++] = '6';
	s[i++] = 0;
	DrawText8(&gcon, sc->sc_BitmapItems[0], (const u8 *)s);
}

int
main(void)
{
	Err err;
	u32 buttons;
	int case_i = 0, f = 0, v = 0;

	err = OpenMathFolio();
	if (err < 0) { kprintf("gridc: OpenMathFolio %d\r\n", err); }

	err = InitControlPad(1);
	if (err < 0) { kprintf("gridc: InitControlPad %d\r\n", err); }

	sc = (ScreenContext *)AllocMem(sizeof(ScreenContext), MEMTYPE_ANY);
	if (sc == NULL) { kprintf("gridc: no mem\r\n"); return -1; }

	err = CreateBasicDisplay(sc, DI_TYPE_DEFAULT, 1);
	if (err < 0) { kprintf("gridc: CreateBasicDisplay %d\r\n", err); return -1; }
	DisableHAVG(sc->sc_ScreenItems[0]);
	DisableVAVG(sc->sc_ScreenItems[0]);

	vram_ioreq = CreateVRAMIOReq();
	vbl_ioreq  = CreateVBLIOReq();

	build_cels();
	if (cel_list == NULL) { kprintf("gridc: no cels\r\n"); return -1; }

	/* clear once */
	SetVRAMPages(vram_ioreq, sc->sc_Bitmaps[0]->bm_Buffer, 0, 75, 0xFFFFFFFF);
	DisplayScreen(sc->sc_ScreenItems[0], 0);

	while (1)
	{
		buttons = 0;
		DoControlPad(1, &buttons, 0);
		if (buttons & ControlX) break;

		f = case_i / NVDX;
		v = case_i % NVDX;

		/* draw right after the VBL so the draw starts at a known point */
		WaitVBL(vbl_ioreq, 1);
		DrawCels(sc->sc_BitmapItems[0], cel_list);
		draw_label(f, v);
		DisplayScreen(sc->sc_ScreenItems[0], 0);
		WaitVBL(vbl_ioreq, 1);

		case_i++;
		if (case_i >= ncase) case_i = 0;
	}

	KillControlPad();
	return 0;
}
