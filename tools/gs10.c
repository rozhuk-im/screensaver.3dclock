/*
 * gs10 - the verification, written from src/cpu.cpp directly, with explicit index arithmetic
 * everywhere so that no transpose macro can hide in it. gs8 and gs9 are not proof of this:
 * gs8 is orientation proof only (its full flag bug made both chains run full copies, so the
 * strip fill itself was never exercised) and gs9's reference is transposed.
 *
 * THE MAPPING the add-on really uses: the CPU buffer is linear, the CPU writes the element
 * [row i][col j] at index i*1024+j and the buffer is uploaded row major, so that element
 * becomes the texel/pixel (x = j, y = i). So REF(a,i,j) and PX(a,j,i) are the SAME cell.
 * The reference is cpu_flame_update() written with REF(), the pipeline is what the shipped
 * shaders do, written with PX().
 *
 * cpu_flame_update() verbatim (src/cpu.cpp):
 *   seed:     for i = 0..1023 step 8: c = rand; for j = 0..7: REF(pal, i+j, 0) = c
 *   forward:  for i = 1..1022, for j = 1..1022:
 *             REF(pal,i,j) = f(REF(pal,i-1,j-1), REF(pal,i,j-1), REF(pal,i+1,j-1))
 *   backward: for i = 1022..2, for j = 1..1022:
 *             t = f(the same three); REF(pal,i,j) = t; REF3(col,i,j) = palit[t]
 *   the rows 0, 1023 and the columns 0, 1023 are never written, they keep last tick's values
 *
 * THE PIPELINE the shaders implement (pixel space, x = col, y = row):
 *   the seed column x = 0 comes from the seed texture, one byte per 8 pixels block;
 *   each chain runs one column per pass and a pass writes only its column, inside the rows of
 *   its window; a tap of its stencil reads the texture the previous pass wrote, except the
 *   taps it is told to lag and the taps landing outside the rows its chain wrote, both of
 *   which read the field as the chain started it;
 *   forward: rows 1..1022 with the y+1 tap lagged; backward: rows 2..1022 with the y-1 tap
 *   lagged; the resolves assemble the field from the two slots by the parity of the column,
 *   the seed column from the seed texture, the rest from the field as the chain started it;
 *   the colorize is the palette of the resolved field on x 1..1022, y 2..1022, black at the
 *   rest. That is 2047 draws per tick, 3 of them fullscreen.
 *
 * SENSITIVITY - every knob is perturbed once and the result must move. The two lag masks,
 * the resolve parity, the two row windows, the source of the seed column and the direction
 * the columns are walked in all move it. The window boundary does NOT move it on its own
 * (the rows outside a chain's window are permanently zero in both buffers, so the two tap
 * sources coincide there and the resolve never looks at them) - only writing those rows and
 * reading them back at once, the full fill, moves it, and it must. A knob whose perturbation
 * comes out at 0 on its own is marked no-op, and that is exactly the hole gs8 fell into.
 *
 * RESULTS: DESIGN at 0 and every knob breaking, at TICKS 1, 3, 20, 40 and 100. The two no-op
 * rows stay no-ops at every one of them and the full fill row grows with the ticks (70, 497,
 * 28107, 109731, 435569), which is the point: the design is not an accident of the first
 * tick. The real shaders on a real context are in gsrt.c / gsrt3.c.
 * build: cc -O2 gs10.c -o gs10, run ./gs10 (-DTICKS=N to change the tick count, 40 here).
 * The earlier steps this header names (gs4, gs6, gs8, gs9) were scratch and are gone, see
 * tools/README.md.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#define W 1024
#define H 1024
#define N 1024
#ifndef TICKS
#define TICKS 40
#endif
#define nitems_local(a) ((int)(sizeof(a)/sizeof((a)[0])))
#define REF(a,i,j)   ((a)[(size_t)(i)*N+(j)])	/* a CPU element [row i][col j] */
#define PX(a,x,y)    ((a)[(size_t)(y)*N+(x)])	/* a texel / pixel (x, y) */
#define REF3_SET(a,i,j,t) do{ size_t _o=((size_t)(i)*N+(j))*3; memcpy(&a[_o], &palit[(int)(t)][0], 3);}while(0)
#define PX3_SET(a,x,y,t)  do{ size_t _o=((size_t)(y)*N+(x))*3; memcpy(&a[_o], &palit[(int)(t)][0], 3);}while(0)

static uint32_t rs;
static uint8_t seedTex[128], palit[256][3];
static uint8_t rnd(void){ rs^=rs<<13; rs^=rs>>17; rs^=rs<<5; return (uint8_t)(rs>>16); }
static uint8_t step(int s){ uint8_t t=(uint8_t)((float)s/2.97f); return (t>1)?(t-1):0; }
static uint8_t* buf(size_t n){ void*p=calloc((size_t)H*W*n,1); if(!p)exit(1); return p; }

/* the knobs. mask: bit0 = the y-1 tap, bit1 = the y tap, bit2 = the y+1 tap read 'before'.
 * seedFromBefore: the column 0 taps read 'before' instead of the seed texture.
 * colsDesc: the chain walks its columns backwards. tapsOutFromPrev: a tap landing outside the
 * window reads the previous pass's texture. writeAllRows: a pass writes the whole column. */
typedef struct cfg_s {
	int fwdMask, fwdLo, bwdMask, bwdLo, paritySwap;
	int seedFromBefore, colsDesc, tapsOutFromPrev, writeAllRows;
	const char *name;
	int expect;					/* 0 = must stay 0 diffs, 1 = must break */
} cfg_t;

/* the reference, cpu.cpp verbatim */
static uint8_t *RP, *RCol;
static void ref_tick(void){
	for(int i=0;i<W;i+=8){ uint8_t c=seedTex[i/8]; for(int j=0;j<8;j++) REF(RP,i+j,0)=c; }
	for(int i=1;i<=1022;i++) for(int j=1;j<=1022;j++)
		REF(RP,i,j)=step(REF(RP,i-1,j-1)+REF(RP,i,j-1)+REF(RP,i+1,j-1));
	for(int i=1022;i>=2;i--) for(int j=1;j<=1022;j++){
		uint8_t t=step(REF(RP,i-1,j-1)+REF(RP,i,j-1)+REF(RP,i+1,j-1));
		REF(RP,i,j)=t; REF3_SET(RCol,i,j,t);
	}
}

/* one chain pass: writes ONLY column k (the driver clips the quad to it), rows of the window;
 * 'slotPrev' is the texture the previous pass wrote, 'before' the field as the chain started */
static void chain_pass(uint8_t *dst,const uint8_t *slotPrev,const uint8_t *before,int k,
    int winLo,int winHi,int mask,const cfg_t *K){
	int tap[3];
	int wLo = K->writeAllRows ? 0   : winLo;	/* the rows this pass writes */
	int wHi = K->writeAllRows ? H-1 : winHi;
	for(int y=wLo;y<=wHi;y++){
		for(int d=-1;d<=1;d++){			/* the three taps of the stencil, x = k-1 */
			int tx=k-1, ty=y+d, bit=(d==-1)?0:((d==0)?1:2);
			int out=(ty<winLo || ty>winHi);	/* outside what an earlier pass of this chain wrote */
			if(tx==0) tap[d+1]=K->seedFromBefore?PX(before,tx,ty):seedTex[ty/8];
			else if(((mask>>bit)&1) || (out && !K->tapsOutFromPrev)) tap[d+1]=PX(before,tx,ty);
			else tap[d+1]=PX(slotPrev,tx,ty);
		}
		PX(dst,k,y)=step(tap[0]+tap[1]+tap[2]);
	}
}
/* assemble the field: the two slots by the parity of the column, the seed column from the
 * seed texture, everything the chain never wrote from the field as the chain started it */
static void resolve(uint8_t *dst,uint8_t *slot[2],const uint8_t *before,int winLo,int winHi,int paritySwap){
	for(int y=0;y<H;y++) for(int x=0;x<W;x++){
		int odd = x - 2*(x/2);
		int pick = paritySwap ? (1-odd) : odd;
		if(x>=1 && x<=1022 && y>=winLo && y<=winHi) PX(dst,x,y)=PX(slot[pick],x,y);
		else if(x==0) PX(dst,x,y)=seedTex[y/8];
		else PX(dst,x,y)=PX(before,x,y);
	}
}
static void colorize(uint8_t *o,const uint8_t *f){
	memset(o,0,(size_t)H*W*3);
	for(int y=2;y<=1022;y++) for(int x=1;x<=1022;x++) PX3_SET(o,x,y,PX(f,x,y));
}

int main(void){
	/* the design first, then one perturbation per knob */
	static const cfg_t cfg[] = {
		{ 4,1,1,2,0, 0,0,0,0, "DESIGN  fwd y+1 lagged, bwd y-1 lagged",   0 },
		{ 0,1,0,2,0, 0,0,0,0, "no lag at all (the naive chain)",          1 },
		{ 1,1,4,2,0, 0,0,0,0, "the masks swapped",                        1 },
		{ 4,1,0,2,0, 0,0,0,0, "the backward chain without its lag",       1 },
		{ 0,1,1,2,0, 0,0,0,0, "the forward chain without its lag",        1 },
		{ 6,1,1,2,0, 0,0,0,0, "forward also lags its y tap",              1 },
		{ 4,1,3,2,0, 0,0,0,0, "backward also lags its y tap",             1 },
		{ 4,1,1,2,1, 0,0,0,0, "the resolve parity swapped",               1 },
		{ 4,2,1,1,0, 0,0,0,0, "the windows swapped",                      1 },
		{ 4,1,1,2,0, 1,0,0,0, "the seed column read from before",         1 },
		{ 4,1,1,2,0, 0,1,0,0, "the chains walk their columns backwards",  1 },
		{ 4,1,1,2,0, 0,0,0,1, "writes the whole column (no-op alone)",    0 },
		{ 4,1,1,2,0, 0,0,1,0, "the taps out of the window read the slot (no-op alone)", 0 },
		{ 4,1,1,2,0, 0,0,1,1, "BOTH at once: the full fill",              1 },
	};
	static uint8_t *state,*slotF[2],*beforeB,*slotB[2],*col;
	uint8_t *cA[2], *cB[2];
	int bad=0;

	for(size_t i=0;i<64;i++){
		palit[i+0][0]=(uint8_t)(i*4);
		palit[i+64][0]=0xff; palit[i+64][1]=(uint8_t)(i*4);
		palit[i+128][0]=0xff; palit[i+128][1]=0xff; palit[i+128][2]=(uint8_t)(i*4);
		palit[i+192][0]=0xff; palit[i+192][1]=0xff; palit[i+192][2]=0xff;
	}

	for(int c=0;c<nitems_local(cfg);c++){
		const cfg_t *K=&cfg[c];
		long diffs=0;
		RP=buf(1); RCol=buf(3);
		state=buf(1); slotF[0]=buf(1); slotF[1]=buf(1); beforeB=buf(1);
		slotB[0]=buf(1); slotB[1]=buf(1); col=buf(3);
		cA[0]=slotF[0]; cA[1]=slotF[1]; cB[0]=slotB[0]; cB[1]=slotB[1];
		rs=(20260601u|1u)^0x5f3759dfu; for(int i=0;i<8;i++) rnd();

		for(int tick=0;tick<TICKS;tick++){
			for(int b=0;b<128;b++) seedTex[b]=rnd();
			ref_tick();
			for(int kk=1;kk<=1022;kk++){
				int c1 = K->colsDesc ? (1023-kk) : kk;		/* the column of this pass */
				int p1 = K->colsDesc ? (c1+1) : (c1-1);	/* the column the previous pass wrote */
				chain_pass(cA[c1%2], cA[p1%2], state, c1, K->fwdLo, 1022, K->fwdMask, K);
			}
			resolve(beforeB, cA, state, K->fwdLo, 1022, K->paritySwap);
			for(int kk=1;kk<=1022;kk++){
				int c1 = K->colsDesc ? (1023-kk) : kk;
				int p1 = K->colsDesc ? (c1+1) : (c1-1);
				chain_pass(cB[c1%2], cB[p1%2], beforeB, c1, K->bwdLo, 1022, K->bwdMask, K);
			}
			resolve(state, cB, beforeB, K->bwdLo, 1022, K->paritySwap);
			colorize(col, state);
			for(int y=0;y<H;y++) for(int x=0;x<W;x++){
				size_t _o=((size_t)y*N+x)*3;
				if(memcmp(&RCol[_o],&col[_o],3)) diffs++;
			}
		}
		printf("  %-54s %9ld diffs   %s\n", K->name, diffs,
			(K->expect==0)?((diffs==0)?"OK  <- must be 0":"FAIL"):((diffs!=0)?"OK  <- must break":"FAIL"));
		if((K->expect==0)?(diffs!=0):(diffs==0)) bad=1;
	}
	printf("\n%s\n", bad?"THE CHECK DID NOT PASS":"all good");
	return bad?1:0;
}
