/*
 * gsrt - runs the REAL shader files of the add-on, read from disk, through the REAL pipeline
 * the add-on runs, on a real GL context (EGL surfaceless, software renderer), and compares the
 * result against cpu_flame_update() of src/cpu.cpp, verbatim, stage by stage and pixel by pixel.
 *
 * built twice from the same source, with the real headers so there is no hand written ABI:
 *   cc -DUSE_GLES ... -lEGL -lGLESv2   -> uses resources/shaders/GLES/   (GLSL 100)
 *   cc -DUSE_GL   ... -lEGL -lOpenGL   -> uses resources/shaders/GL/      (GLSL 150)
 *   (this host needs -I/usr/local/include -L/usr/local/lib, its cc does not search there)
 *
 *   usage: gsrt <ticks> [shadersDirOverride] [noScissor] [noReadback]
 *   reference arithmetic variants: -DREFDIV_DOUBLE, -DREFDIV_RECIP, -DQUICK, -DNOCACHE
 *
 * RESULTS on Mesa 26.2.2 (llvmpipe), 3 ticks:
 *   desktop GL  + the GL/ shaders  : 0 diffs at every stage, bitwise identical to cpu.cpp,
 *                                    both with the scissor and drawing unclipped on the gate
 *   GLES        + the GLES/ shaders: 400 field diffs on tick 1, growing as the field evolves,
 *                                    and EVERY one of them is exactly -1 in the field value,
 *                                    i.e. only the sums that are a multiple of 297, where the
 *                                    ES front end does not reproduce the float division of the
 *                                    CPU code. Not a pipeline bug: the same shaders with the
 *                                    lookups on texelFetch, with the index taken by plain
 *                                    truncation and with the constant spelled 2.97f all give
 *                                    exactly the same 400, and forcing mediump moves it to 347.
 *   the GL/ shaders against a double reference give 225, which is what pins the GL path as
 *   the float one; the GLES path matches neither float, nor double, nor reciprocal-multiply.
 *
 * -DQUICK shrinks the viewport and the pbuffer to 128x128 and the noReadback argument skips
 * the readbacks. That is the only way to see the CPU side of the pipeline here, llvmpipe's
 * rasterization of the full field swamps everything else. 10 ticks, three runs each, the
 * uniform cache against no cache (nocache sends every uniform on every pass, the cache is
 * what the add-on does): GL 1030.4 / 1033.0 / 1022.0 against 1026.9 / 1032.8 / 1031.7 ms per
 * tick, GLES 1041.0 / 1032.7 / 1038.3 against 1041.5 / 1030.5 / 1034.9. The cache cuts the
 * uniform calls 6x (122820 -> 20572 per 10 ticks) with output identical in every bit and it
 * does not move the wall time, the per draw cost of the 2047 draws dominates here. Full
 * field with no readbacks, 20 ticks: 1089.6 cached against 1089.1 nocache on GL, 1099.0
 * against 1097.8 on GLES, so the 64x bigger raster is only ~6% of the tick.
 */
#define GL_GLEXT_PROTOTYPES 1
#define GLCOREARB_PROTOTYPES 1
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#ifdef USE_GLES
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#ifndef GL_RGBA8
#define GL_RGBA8 GL_RGBA8_OES
#endif
#define API_NAME "GLES2, the GLES/ shaders"
#define DEFDIR "GLES"
#else
#include <GL/glcorearb.h>
#define API_NAME "desktop GL, the GL/ shaders"
#define DEFDIR "GL"
#endif

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif
#define N 1024

/* the CPU reference, cpu.cpp verbatim */
static uint32_t rs;
static uint8_t palit[256][3], seedBytes[128];
static uint8_t rnd(void){ rs^=rs<<13; rs^=rs>>17; rs^=rs<<5; return (uint8_t)(rs>>16); }
static uint8_t step(int s){
#if defined(REFDIV_DOUBLE)
	uint8_t t=(uint8_t)((double)s/2.97f);
#elif defined(REFDIV_RECIP)
	uint8_t t=(uint8_t)((float)s*0.33670034416724822f);
#else
	uint8_t t=(uint8_t)((float)s/2.97f);
#endif
	return (t>1)?(t-1):0; }
static uint8_t *RP,*RCol;
/* the reference, cpu.cpp verbatim, but split so the GPU can be compared per stage */
static void ref_seed(void){
	for(int i=0;i<N;i+=8){ uint8_t c=seedBytes[i/8]; for(int j=0;j<8;j++) RP[(size_t)(i+j)*N+0]=c; }
}
static void ref_forward(void){
	for(int i=1;i<=1022;i++) for(int j=1;j<=1022;j++)
		RP[(size_t)i*N+j]=step(RP[(size_t)(i-1)*N+j-1]+RP[(size_t)i*N+j-1]+RP[(size_t)(i+1)*N+j-1]);
}
static void ref_backward(void){
	for(int i=1022;i>=2;i--) for(int j=1;j<=1022;j++){
		uint8_t t=step(RP[(size_t)(i-1)*N+j-1]+RP[(size_t)i*N+j-1]+RP[(size_t)(i+1)*N+j-1]);
		RP[(size_t)i*N+j]=t;
		size_t o=((size_t)(i)*N+(j))*3; memcpy(&RCol[o],&palit[(int)t][0],3);
	}
}
static void ref_tick(void){ ref_seed(); ref_forward(); ref_backward(); }
#define I_STATE 0
#define I_FWD0 1
#define I_FWD1 2
#define I_BWDIN 3
#define I_BWD0 4
#define I_BWD1 5
#define I_COLOR 6
static GLuint texOf[8], fboOf[8];
static GLuint seedTex, prog, vbo;
static GLint u_mode,u_column,u_window,u_lag_lo,u_lag_mid,u_lag_hi,u_field,u_slot1,u_before,u_seed;
static GLint aPos,aTex;
static int useScissor=1, sizedFmt=1, doReadback=1;
static const char *shDir=DEFDIR;
static long totalDiffs=0, worstTick=0, glCalls=0, calls=0;
static double cpuSec=0, drawSec=0;
static double now(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); return ts.tv_sec+ts.tv_nsec/1e9; }
static int wantES2 =
#ifdef USE_GLES
	1
#else
	0
#endif
;
#define CK() do{ GLenum e=glGetError(); if(e) printf("  GL ERROR %#x at line %d\n",(unsigned)e,__LINE__); }while(0)

static char* slurp(const char*dir,const char*name){
	char path[512]; snprintf(path,sizeof path,"%s/%s.glsl",dir,name);
	FILE*f=fopen(path,"rb"); if(!f){ printf("cannot open %s\n",path); exit(1);}
	static char buf[8192]; size_t n=fread(buf,1,sizeof buf-1,f); buf[n]=0; fclose(f);
	return buf;
}
static GLuint compile(const char*src, GLenum type){
	GLuint s=glCreateShader(type); glShaderSource(s,1,&src,0); glCompileShader(s);
	GLint ok=0; glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
	if(!ok){ char log[2048]; glGetShaderInfoLog(s,sizeof log,0,log); printf("COMPILE FAILED:\n%s\n",log); exit(1);}
	return s;
}
static const uint8_t zeros[(size_t)N*N*4];
static void mkTex(int idx,int filter){
	glGenTextures(1,&texOf[idx]); glBindTexture(GL_TEXTURE_2D,texOf[idx]); CK();
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,filter); CK();
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,filter); CK();
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); CK();
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE); CK();
	glTexImage2D(GL_TEXTURE_2D,0,(sizedFmt?GL_RGBA8:GL_RGBA),N,N,0,GL_RGBA,GL_UNSIGNED_BYTE,zeros); CK();
	glGenFramebuffers(1,&fboOf[idx]); glBindFramebuffer(GL_FRAMEBUFFER,fboOf[idx]); CK();
	glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texOf[idx],0); CK();
	if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){ printf("fbo %d not complete\n",idx); exit(1);}
}
static void draw(GLuint fbo,GLuint t0,GLuint t1,GLuint t2,int mode,int column,int winLo,int winHi,int lagLo,int lagMid,int lagHi){
	static int lastMode=-2,lastColumn=-2,lastW[2]={-2,-2},lastL[3]={-2,-2};
	glBindFramebuffer(GL_FRAMEBUFFER,fbo);
	glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,t0);
	glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,t1);
	glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D,t2);
	glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D,seedTex);
#ifdef NOCACHE
	glUniform1i(u_mode,mode); calls++;
	glUniform1i(u_column,column); calls++;
	glUniform2f(u_window,(GLfloat)winLo,(GLfloat)winHi); calls++;
	glUniform1i(u_lag_lo,lagLo); calls++;
	glUniform1i(u_lag_mid,lagMid); calls++;
	glUniform1i(u_lag_hi,lagHi); calls++;
#else
	if(mode!=lastMode){ glUniform1i(u_mode,mode); lastMode=mode; calls++; }
	if(column!=lastColumn){ glUniform1i(u_column,column); lastColumn=column; calls++; }
	if(winLo!=lastW[0] || winHi!=lastW[1]){ glUniform2f(u_window,(GLfloat)winLo,(GLfloat)winHi); lastW[0]=winLo; lastW[1]=winHi; calls++; }
	if(lagLo!=lastL[0]){ glUniform1i(u_lag_lo,lagLo); lastL[0]=lagLo; calls++; }
	if(lagMid!=lastL[1]){ glUniform1i(u_lag_mid,lagMid); lastL[1]=lagMid; calls++; }
	if(lagHi!=lastL[2]){ glUniform1i(u_lag_hi,lagHi); lastL[2]=lagHi; calls++; }
#endif
	glUniform1i(u_field,0); glUniform1i(u_slot1,1); glUniform1i(u_before,2); glUniform1i(u_seed,3);
#ifdef QUICK
	glViewport(0,0,128,128);
#else
	glViewport(0,0,N,N);
#endif
	if(useScissor && column>=0) glScissor(column,0,1,N); else glScissor(0,0,N,N);
	glBindBuffer(GL_ARRAY_BUFFER,vbo);
	glEnableVertexAttribArray((GLuint)aPos); glVertexAttribPointer((GLuint)aPos,3,GL_FLOAT,0,20,(const void*)0);
	glEnableVertexAttribArray((GLuint)aTex); glVertexAttribPointer((GLuint)aTex,2,GL_FLOAT,0,20,(const void*)(uintptr_t)12);
	glDrawArrays(GL_TRIANGLES,0,6); glCalls++; CK();
}
static uint8_t *readback;
static long hist[512];static long histp[256];static long histn[256];
static void stageCmp(const char *name,int fboIdx){
	glFinish(); glPixelStorei(GL_PACK_ALIGNMENT,1);
	glBindFramebuffer(GL_FRAMEBUFFER,fboOf[fboIdx]);
	glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,texOf[fboIdx]);
	glReadPixels(0,0,N,N,GL_RGBA,GL_UNSIGNED_BYTE,readback);
	long d=0; int n=0;
	for(int y=0;y<N;y++) for(int x=0;x<N;x++){
		size_t g=((size_t)y*N+x), r=((size_t)y*N+x)*4;
		if(RP[g]!=readback[r]){ int dv=(int)readback[r]-(int)RP[g]; hist[(dv+256)]++;
			if(dv<0)histn[-dv]++; else histp[dv]++;
			d++;
			if(n<6){ n++; printf("      %-16s pixel (x=%d,y=%d): gpu=%u cpu=%u\n",name,x,y,readback[r],RP[g]); }
		}
	}
	printf("    %-22s %9ld field diffs  delta: -1=%ld +1=%ld other=%ld\n",name,d,histn[1],histp[1],d-histn[1]-histp[1]);
}
static void compare(int tick){
	glFinish(); glPixelStorei(GL_PACK_ALIGNMENT,1);
	glBindFramebuffer(GL_FRAMEBUFFER,fboOf[I_COLOR]);
	glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,texOf[I_COLOR]);
	glReadPixels(0,0,N,N,GL_RGBA,GL_UNSIGNED_BYTE,readback); CK();
	long d=0; static int shown=0;
	for(int y=0;y<N;y++) for(int x=0;x<N;x++){
		size_t g=((size_t)y*N+x)*3, r=((size_t)y*N+x)*4;
		if(memcmp(&RCol[g],&readback[r],3)){
			d++;
			if(!shown){ shown=1;
				printf("    first diff at pixel (x=%d,y=%d): gpu=(%u,%u,%u) cpu=(%u,%u,%u)\n",x,y,
					readback[r],readback[r+1],readback[r+2],RCol[g],RCol[g+1],RCol[g+2]);
			}
		}
	}
	totalDiffs+=d; if(d>worstTick) worstTick=d;
	if(d) printf("  tick %2d: %ld diffs\n",tick,d);
}

int main(int argc,char**argv){
	int ticks=(argc>1)?atoi(argv[1]):3;
	if(argc>2) shDir=argv[2];
	for(int i=3;i<argc;i++){ /* noScissor / noReadback, the readback switch is what QUICK needs */
		if(!strcmp(argv[i],"noScissor")) useScissor=0;
		else if(!strcmp(argv[i],"noReadback")) doReadback=0;
	}

	EGLDisplay dpy=eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,0);
	if(dpy==EGL_NO_DISPLAY) dpy=eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if(dpy==EGL_NO_DISPLAY || !eglInitialize(dpy,0,0)){ printf("no EGL display\n"); return 1;}
#ifdef USE_GLES
	eglBindAPI(EGL_OPENGL_ES_API);
	const EGLint rt=EGL_OPENGL_ES2_BIT;
#else
	eglBindAPI(EGL_OPENGL_API);
	const EGLint rt=EGL_OPENGL_BIT;
#endif
	EGLint ca[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,rt,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,
		EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
	EGLConfig cfg; EGLint nc=0;
	if(!eglChooseConfig(dpy,ca,&cfg,1,&nc)||!nc){ printf("no config (%#x)\n",(unsigned)eglGetError()); return 1;}
	EGLint cv[]={EGL_CONTEXT_CLIENT_VERSION,
#ifdef FORCE_ES3
		3,
#else
		wantES2?2:3,
#endif
		EGL_NONE};
	EGLContext ctx=eglCreateContext(dpy,cfg,EGL_NO_CONTEXT,cv);
	if(ctx==EGL_NO_CONTEXT){ printf("no context (%#x)\n",(unsigned)eglGetError()); return 1;}
#ifdef QUICK
	EGLint pa[]={EGL_WIDTH,128,EGL_HEIGHT,128,EGL_NONE};
#else
	EGLint pa[]={EGL_WIDTH,N,EGL_HEIGHT,N,EGL_NONE};
#endif
	EGLSurface surf=eglCreatePbufferSurface(dpy,cfg,pa);
	if(!eglMakeCurrent(dpy,surf,surf,ctx)){ printf("makeCurrent failed (%#x)\n",(unsigned)eglGetError()); return 1;}
	printf("== %s ==\n   GL: %s\n", API_NAME, (const char*)glGetString(GL_VERSION));
	printf("   GLSL: %s\n", (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION));
#ifdef FORCE_ES3
	sizedFmt = 1;
#else
	sizedFmt = !wantES2;
#endif

	GLuint v=compile(slurp(shDir,"flame_vert"),GL_VERTEX_SHADER), f=compile(slurp(shDir,"flame_frag"),GL_FRAGMENT_SHADER);
	prog=glCreateProgram(); glAttachShader(prog,v); glAttachShader(prog,f);
	glBindAttribLocation(prog,0,"a_position"); glBindAttribLocation(prog,1,"a_texcoord");
	glLinkProgram(prog); glGetProgramiv(prog,GL_LINK_STATUS,&nc);
	if(!nc){ char log[2048]; glGetProgramInfoLog(prog,sizeof log,0,log); printf("LINK FAILED:\n%s\n",log); return 1;}
	glUseProgram(prog); CK();
	u_mode=glGetUniformLocation(prog,"u_mode"); u_column=glGetUniformLocation(prog,"u_column");
	u_window=glGetUniformLocation(prog,"u_window"); u_lag_lo=glGetUniformLocation(prog,"u_lag_lo");
	u_lag_mid=glGetUniformLocation(prog,"u_lag_mid"); u_lag_hi=glGetUniformLocation(prog,"u_lag_hi");
	u_field=glGetUniformLocation(prog,"u_field"); u_slot1=glGetUniformLocation(prog,"u_slot1");
	u_before=glGetUniformLocation(prog,"u_before"); u_seed=glGetUniformLocation(prog,"u_seed");
	aPos=glGetAttribLocation(prog,"a_position"); aTex=glGetAttribLocation(prog,"a_texcoord");
	if(u_mode<0||u_column<0||u_window<0||u_lag_lo<0||u_lag_mid<0||u_lag_hi<0||u_field<0||u_slot1<0||u_before<0||u_seed<0)
		printf("  WARNING: a uniform is missing\n");
	printf("   attribs %d/%d  uniforms mode=%d col=%d win=%d lag=%d/%d/%d fld=%d s1=%d b4=%d seed=%d\n",
		aPos,aTex,u_mode,u_column,u_window,u_lag_lo,u_lag_mid,u_lag_hi,u_field,u_slot1,u_before,u_seed);

	static const float quad[6][5]={{-1,-1,0,0},{1,-1,1,0},{1,1,1,1},{-1,-1,0,0},{1,1,1,1},{-1,1,0,1}};
	glGenBuffers(1,&vbo); glBindBuffer(GL_ARRAY_BUFFER,vbo); CK();
	glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)sizeof quad,quad,GL_STATIC_DRAW); CK();
	glEnable(GL_SCISSOR_TEST); glClearColor(0,0,0,1);

	static const int filt[7]={GL_NEAREST,GL_NEAREST,GL_NEAREST,GL_NEAREST,GL_NEAREST,GL_NEAREST,GL_LINEAR};
	const int order[7]={I_STATE,I_FWD0,I_FWD1,I_BWDIN,I_BWD0,I_BWD1,I_COLOR};
	for(int i=0;i<7;i++) mkTex(order[i],filt[i]);
	glGenTextures(1,&seedTex); glBindTexture(GL_TEXTURE_2D,seedTex); CK();
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST); CK();
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST); CK();
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); CK();
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE); CK();
	static const uint8_t sz[(N/8)*4];
	glTexImage2D(GL_TEXTURE_2D,0,(sizedFmt?GL_RGBA8:GL_RGBA),N/8,1,0,GL_RGBA,GL_UNSIGNED_BYTE,sz); CK();

	RP=(uint8_t*)calloc((size_t)N*N,1); RCol=(uint8_t*)calloc((size_t)N*N*3,1);
	readback=(uint8_t*)calloc((size_t)N*N*4,1);
	for(int i=0;i<64;i++){
		palit[i][0]=(uint8_t)(i*4);
		palit[i+64][0]=0xff; palit[i+64][1]=(uint8_t)(i*4);
		palit[i+128][0]=0xff; palit[i+128][1]=0xff; palit[i+128][2]=(uint8_t)(i*4);
		palit[i+192][0]=0xff; palit[i+192][1]=0xff; palit[i+192][2]=0xff;
	}
	rs=(20260601u|1u)^0x5f3759dfu; for(int i=0;i<8;i++) rnd();

	printf("   scissor=%s  internal format=%s  ticks=%d  shaders=%s\n\n",
		useScissor?"on":"OFF (the shader gate alone)", sizedFmt?"RGBA8":"RGBA", ticks, shDir);

	for(int tick=1;tick<=ticks;tick++){
		double t0=now();
		static uint8_t sb[(N/8)*4];
		for(int b=0;b<N/8;b++){ seedBytes[b]=rnd(); sb[b*4]=seedBytes[b]; sb[b*4+1]=0; sb[b*4+2]=0; sb[b*4+3]=0; }
		glBindTexture(GL_TEXTURE_2D,seedTex);
		glTexSubImage2D(GL_TEXTURE_2D,0,0,0,N/8,1,GL_RGBA,GL_UNSIGNED_BYTE,sb); CK();
		(void)0;

		for(int k=1;k<=1022;k++){
		ref_seed();
			int dst=k&1, src=(k==1)?I_STATE:((k-1)&1);
			draw(fboOf[dst?I_FWD1:I_FWD0],texOf[src?I_FWD1:I_FWD0],texOf[I_STATE],texOf[I_STATE],0,k,1,1022,0,0,1);
		}
	draw(fboOf[I_BWDIN],texOf[I_FWD0],texOf[I_FWD1],texOf[I_STATE],1,-1,1,1022,0,0,0);
		ref_forward(); if(doReadback) stageCmp("FORWARD chain",I_BWDIN);
		for(int k=1;k<=1022;k++){
			int dst=k&1, src=(k==1)?I_BWDIN:((k-1)&1);
			draw(fboOf[dst?I_BWD1:I_BWD0],texOf[src?I_BWD1:I_BWD0],texOf[I_BWDIN],texOf[I_BWDIN],0,k,2,1022,1,0,0);
		}
	draw(fboOf[I_STATE],texOf[I_BWD0],texOf[I_BWD1],texOf[I_BWDIN],1,-1,2,1022,0,0,0);
		ref_backward(); if(doReadback) stageCmp("BACKWARD chain",I_STATE);
		draw(fboOf[I_COLOR],texOf[I_STATE],texOf[I_STATE],texOf[I_STATE],2,-1,2,1022,0,0,0);
		if(doReadback) compare(tick);
		drawSec += now()-t0;
	}
	printf("\n  gl calls %ld   uniform calls %ld   total diffs over %d ticks: %ld (worst tick %ld)\n",glCalls,calls,ticks,totalDiffs,worstTick);
	printf("  time in the loop %.3f s  (%.1f ms per tick)\n",drawSec, drawSec*1000.0/ticks);
	printf("  %s\n", totalDiffs?"THE GPU PIPELINE DOES NOT MATCH cpu.cpp":"the GPU pipeline matches cpu.cpp");
	return totalDiffs?1:0;
}
