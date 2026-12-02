# tools

Debug and verification tools of the add-on. Nothing here is built by cmake and
nothing here is shipped with the add-on: every tool is standalone and is built by
hand with the command given below. The CPU code of the add-on - `cpu_flame_update()`
of src/cpu.cpp - is the reference the three checkers below compare against, and the
renderer make_preview.cpp draws with; gs10.c, gsrt.c and gsrt3.c write that reference
out verbatim in their own source, so that nothing is shared with the add-on.

The flame background (the `flame` setting, it can be switched off) has two
implementations behind the `flame_backend` setting: the CPU one and the shaders in
resources/shaders/GL and resources/shaders/GLES. Both must give the same
1024 x 1024 texture, byte for byte, for the same seed bytes, and gs10.c, gsrt.c and
gsrt3.c are what checks it. They were built and run on a Mesa host with the software
renderer: EGL, GLESv2 and the desktop OpenGL library are needed, and the `cc` there
does not search /usr/local by itself, so `-I/usr/local/include -L/usr/local/lib` is
what the build lines below assume. The headers of the sources carry the results they
were written to keep, this file only says what each tool is and how to run it.

## gs10.c - the pipeline model and its sensitivity table

The pipeline of the shaders, written as CPU code with explicit index arithmetic
everywhere so that no transpose macro can hide in it, compared with the reference
pixel by pixel: once for the design and once for every perturbed knob. The design
must come out at 0 diffs and every knob - the two lag masks, the resolve parity, the
two row windows, the source of the seed column, the direction the columns are walked
in - must move the result. Two knobs are no-ops on their own and are expected to stay
at 0; only writing the rows outside a chain's window and reading them back at once,
the full fill, must move the result, and it must grow with the ticks - that is what
keeps the 0 of the design from being an accident of the first tick.

	build: cc -O2 gs10.c -o gs10
	run:   ./gs10						(-DTICKS=N, 40 ticks here, some 15 s)

## gsrt.c - the real shaders on a real context

Reads the real shader files from disk, runs them through the pipeline the add-on
really runs - 1022 chained column passes per chain, the two resolves, the colorize,
2047 draws per tick - on a real GL context (EGL surfaceless, software renderer), and
compares the result with the reference stage by stage and pixel by pixel. Built twice
from the same source, with the real headers so that there is no hand written ABI:

	cc -DUSE_GLES gsrt.c -o gsrt_gles -lEGL -lGLESv2	-> uses resources/shaders/GLES/ (GLSL 100)
	cc -DUSE_GL   gsrt.c -o gsrt_gl   -lEGL -lOpenGL	-> uses resources/shaders/GL/   (GLSL 150)

	usage: ./gsrt <ticks> [shadersDirOverride] [noScissor]

The default shader directory is a relative path, so run it from resources/shaders or
give the path. `noScissor` draws every pass unclipped and leaves only the column gate
of the shader: the add-on clips with the scissor, and the result must not depend on
it. The reference arithmetic can be spelled differently for a run, -DREFDIV_DOUBLE
and -DREFDIV_RECIP. The exit code is 0 when everything matches, which is the case for
both shader pairs now, at 3, 20 and 100 ticks, with the scissor and on the gate
alone.

## gsrt3.c - gsrt.c with the clock and the counters

The same harness with the instrumentation added: the wall time of the loop and per
tick, the gl call and the uniform call counters, -DQUICK shrinking the viewport and
the pbuffer to 128 x 128, the `noReadback` argument skipping the readbacks, and
-DNOCACHE sending every uniform on every pass instead of the cache the add-on does.
QUICK is for the timings only and is meant to be used with `noReadback`, nothing is
compared then - it is the only way to see anything but llvmpipe rasterizing the full
field. Run to run noise here is about 1% and the tick is spent on the 2047 draws, not
on the uniforms: the cache cuts the uniform calls 6x with output identical in every
bit and does not move the wall time.

	usage: ./gsrt3 <ticks> [shadersDirOverride] [noScissor] [noReadback]

## sh_eps/ sh_fix/ sh_recip/ sh_roundsum/ sh_roundtap/ sh_sum/

Shader variants for the `shadersDirOverride` argument of gsrt. Every directory is a
complete pair, flame_frag.glsl + flame_vert.glsl, the GLES one, and each differs from
its neighbours in one thing only: how the lookups give the byte and how the division
of step_field() is spelled. They are the measurements behind the header of the shipped
GLES shader - a sampled texel is not the byte (34 comes back as 34.000003 and 23 as
22.999999), so the sum of the stencil arrives a hair off the integer the CPU adds and
the floor is one field value lower exactly where the sum is a multiple of 297. Nothing
in the spelling of the division changes that; rounding the lookups, or the sum, does,
which is what both shipped shaders do now: they round the lookups and do the division
in integers, as sum * 100 / 297. Run them with the GLES build. Field diffs below are
measured on this host with the current files, they are deterministic:

	dir			the lookups		the division			tick 1		3 ticks
	sh_eps			raw			+ an epsilon at the floor	794		10440
	sh_fix			raw			* (1.0 / 2.97)			805		10639
	sh_recip		raw			* 0.33670034416724822		794		10440
	sh_sum			raw			/ 3.0				9334		48806
	sh_roundsum		raw			/ 2.97, the sum rounded first	0		0
	sh_roundtap		rounded			/ 2.97				0		0

	./gsrt_gles 3							# the shaders it ships with
	./gsrt_gles 3 ../../../tools/sh_roundtap

## make_preview.cpp - the add-on metadata images

Software renderer, no GL and no Kodi: it renders the same scene as the add-on - the
flame field, the three time cubes and the spheres - with the CPU part of the add-on,
and writes icon.png, fanart.png and screenshot-01.png into the output directory. It
lets the flame grow for 256 ticks first, so the images show a settled field.

	build: c++ -O2 make_preview.cpp ../src/cpu.cpp $(pkg-config --cflags --libs freetype2 zlib) -o make_preview
	usage: ./make_preview <font.ttf> <output-dir>

	./make_preview ../screensaver.3dclock/resources/fonts/Roboto-Bold.ttf ../screensaver.3dclock/resources

## Scratch steps that are gone

gs4, gs6, gs8 and gs9 lived in tools/_scratch and are not in the tree any more. gs8
was an orientation proof only - its full flag bug made both chains run full copies,
so the strip fill itself was never exercised - and gs9's reference is transposed,
which is why gs10 was written from scratch. The numbers quoted in the headers of
gs10.c, gsrt.c, gsrt3.c and of the shaders were measured there, on the host described
above.
