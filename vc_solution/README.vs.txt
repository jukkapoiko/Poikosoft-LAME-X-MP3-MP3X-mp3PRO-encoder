# README for compiling LAME-X v4.1.3 with Visual Studio

This document describes how to compile the LAME projects using Visual Studio.
Any edition will do, even the free Community edition. Be sure to install the
"Desktop development with C++" workload. The solutions use the .slnx format,
which Visual Studio 2022 17.14 (or the 17.13 Build Tools) and later understand;
the project files still open in older Visual Studio, which retargets them to an
installed toolset if prompted.

## Projects

Use `vs_lame_encoder.slnx` for the encoder project set on Win32 or x64.
The full solution `vs_lame.slnx` also contains the optional RTP and GTK
frame analyzer tools:

- lame: The lame.exe command line executable
- lame_enc: The Blade-compatible encoder DLL lame_enc.dll
- libmp3lamex: The dynamic library libmp3lamex.dll
- libmp3lamex-static: The static library variant of the above
- mp3rtp: command line tool to stream mp3 via RTP protocol
- mp3x: historical MP3 frame analyzer using GTK 4, unrelated to the MP3X audio codec (see below)

The solution "vs_lame_clients.slnx" contains several more projects:

- ACM, ADbg, tinyxml: Ancient Windows "Audio Codec Manager"
- lame_DirectShow: DirectShow filter
- lame_test: Test program
- lame_acm_test, lame_dshow_test, lame_blade_test: component tests

The component tests are console programs that report one line per check
and exit non-zero if any of them failed, so a build step can read their
status. Run them from the output directory with no arguments; each finds the
component it tests beside itself.

lame_acm_test checks the codec's sample rate selection and its stored
configuration, then hands the built lameACM.acm to the Audio Compression
Manager and has it convert a second of audio. lame_dshow_test builds a filter
graph around the built lame.ax and streams a WAV file through it.
lame_blade_test drives the built lame_enc.dll through the Blade calls a
host makes - encode, drain, tag rewrite - and walks the frames that come
out; lame_enc.dll is built by the vs_lame.slnx solution, so this test
skips when there is none beside it, or fails under --require. None of
them registers anything: the ACM accepts a driver for one process given its entry
point, and the filter comes from its own class factory rather than by CLSID,
so no registry entry and no administrator are involved. What that leaves
uncovered is the machine-wide registration itself.

The DirectShow filter builds only where the base class sources are (see
below), so lame_dshow_test reports that it skipped when there is no lame.ax
to load. Pass --require to turn that into a failure instead.

In the two solutions there are several configurations that can be used to
compile different flavors of LAME libraries and executables:

- Debug: Builds without optimization, but debugging support
- Release: Optimization build

The vector routines are built into every configuration and selected at run
time from the CPU's own feature bits, so no separate configuration is needed
to get them, and a binary built with them still runs on a machine without
SSE2. "lame --verbose" reports what the machine it is running on actually got.
No assembler is needed to build any configuration.

The vs_lame.slnx solution has both Win32 and x64 platforms configured, in
order to compile lame.exe and the libmp3lamex.dll for 32-bit or 64-bit target
platforms. The output folder also has separate folders for the two platforms.
mp3rtp is built for Win32 only. The optional GTK frame analyzer (mp3x)
uses x64 and is not built by default.

## External libraries and tools

For some projects, external libraries or tools are necessary for successful
compilation. These can be configured using .props files or the Property Manager
window of Visual Studio (View > Other Windows > Property Manager). The props
files have a "User Macros" page where the variable values can be changed.

### libsndfile

LAME can be compiled with the libsndfile library for audio input. The Windows
builds are available here:
https://libsndfile.github.io/libsndfile/

Download the win32 or win64 zip archive and extract it into any folder.

Open the file "lame/vc_solution/vs_libsndfile_config.props" and edit the
following  two user macro parameters:

- The value of `HaveLibsndfile` can be set to false or true, and specifies if
  the libsndfile library is available and used in lame.exe
- `LibsndfilePath` specifies the path to the root folder of libsndfile, ending
  the path with a backslash. The folder should contain the `include`, `lib`
  and `bin` folders.

As described above, you can also use the Property Manager view to change the
values.

Note that when compiling for the x64 platform, you have to use the 64-bit
version of libsndfile. Alternatively you can use the `LibsndfilePath` as is
(the default value is `.\libsndfile\$(Platform)\`) and extract the zip
archives for 32-bit and 64-bit into the "vc_solution\libsndfile\Win32\" and
"vc_solution\libsndfile\x64\" folders.

### mpg123

LAME-X supports external mpg123 in two link modes. For native mp3PRO and
MP3X decoding, use matching Poikosoft headers and decoder binaries for the
correct Windows architecture. The matching public headers are in the
source tree's `mpg123-headers` folder.

Edit the User Macros in `vc_solution/vs_libmpg123_config.props`, use the
Visual Studio Property Manager, or pass properties to MSBuild:

- `HaveMpg123=false` (default): encoder-only build, no mpg123 dependency.
  Set it to `true` to enable MPEG decoding and accurate ReplayGain.
- `Mpg123LinkMode=DLL` (default): the existing DLL integration. Stage
  `mpg123.h`, `fmt123.h`, `libmpg123-0.def` and `libmpg123-0.dll` in
  `Mpg123Path` (default `.\mpg123\$(Platform)`). The build generates the
  import library in each project's intermediate directory and copies the
  matching runtime DLL into the output directory.
- `Mpg123LinkMode=Static`: use a native `libmpg123.lib` instead of the DLL.
  By default `Mpg123StaticLibrary` is
  `$(Mpg123Path)\$(Configuration)\libmpg123.lib`. Stage separate Release
  and Debug libraries for each platform, or set this property to the
  exact path of your already-built library. No mpg123 DLL or DEF is needed,
  and no mpg123 import library or runtime DLL is generated or copied.
- `Mpg123HeaderPath`: directory containing the matching public headers.
  It defaults to `Mpg123Path` in DLL mode and to the bundled
  `mpg123-headers` directory in Static mode.
- `Mpg123StaticRuntime=DLL` (default for Static mode): use /MD in Release
  and /MDd in Debug for libmp3lamex-static and its decoder-capable
  consumers. This matches the supplied Poikosoft decoder Visual Studio
  project's default CRT. If you rebuilt libmpg123.lib with /MT and /MTd,
  select `Mpg123StaticRuntime=Static` instead. Decoder-free projects keep
  their original /MT or /MTd settings.
- `Mpg123StaticDependencies`: optional additional linker dependencies for
  the particular static library/toolchain (semicolon-separated).
  Shlwapi.lib is linked automatically. Use a decoder archive that is
  compatible with the selected compiler/linker and CRT; Intel x64 builds
  may require the matching Intel runtime libraries and a compatible
  linker, or a separately built non-IPO decoder archive.
- `Mpg123RequirePoikosoft=true` (default): require the matching Poikosoft
  extension API markers. For an intentional stock mpg123 build, set this
  to `false` and use the matching stock header and binary. For Static mode,
  override `Mpg123HeaderPath` to the stock header directory rather than the
  bundled Poikosoft headers. Stock mpg123 provides ordinary MP3 decoding only.

For example, after staging a matching Release x64 libmpg123.lib at
`vc_solution\mpg123\x64\Release\libmpg123.lib`, run from vc_solution:

    msbuild vs_lame_encoder.slnx /m /t:Rebuild /p:Configuration=Release /p:Platform=x64 /p:HaveMpg123=true /p:Mpg123LinkMode=Static

To select a library in another directory, add e.g.
`/p:Mpg123StaticLibrary="C:\LIB\Release\x64\libmpg123.lib"`.
Do not end quoted directory values with a backslash. Clean and rebuild
when switching the decoder link mode or CRT; use a clean output directory
to avoid retaining a DLL from a previous DLL-mode build.

The decoder-enabled static LAME archive still has an external mpg123
dependency: when using libmp3lamex-static.lib in another program, link the
matching libmpg123.lib and Shlwapi.lib in Static mode, any extra libraries
required by that decoder toolchain, and use a compatible CRT.

The Blade encoder DLL (lame_enc.dll), ACM codec and DirectShow filter never
contain the decoder, regardless of `HaveMpg123`. They link
libmp3lamex-static-nodec.lib and do not require mpg123.

### GTK 4

The mp3x graphical frame analyzer uses GTK 4 for the user interface, and needs
version 4.10 or later. GTK 4 is not distributed as a ready-made MSVC SDK; the
practical way to get one is gvsbuild, which builds GTK and its dependencies
with MSVC and installs them under a single prefix:
https://github.com/wingtk/gvsbuild

Its releases page also publishes the finished build as an archive, whose root
already is such a prefix - `include`, `lib` and `bin` directly inside - so
unpacking it is the whole setup and no source build is needed.

Extract it into the "vc_solution\gtk4\x64\" folder, the same way as mpg123 and
libsndfile above. Then open the file "lame/vc_solution/vs_gtk_config.props" and
edit the following two user macro parameters:

- The value of `HaveGtk` can be set to false or true, and specifies whether
  GTK 4 is available and mp3x can be built. mp3x is not selected for building
  in the solution by default, since it needs this build.
- `Gtk4Path` specifies the install prefix (the default value is
  `.\gtk4\$(Platform)`) if you keep GTK 4 elsewhere. Do not end it with a
  backslash: the paths built from it supply their own separator, so that the
  value can be quoted against spaces.

The build copies the DLLs from the prefix's `bin` folder next to mp3x.exe, so
the analyzer runs without a separate PATH setting.

mp3x is built for x64 only. gvsbuild publishes GTK 4 for x64 and for no other
architecture, so a 32-bit mp3x would have nothing to link against. For the
same reason Makefile.MSVC, which targets 32-bit x86, does not build mp3x at
all; use this solution or the autotools build for the analyzer.

As described above, you can also use the Property Manager view to change the
values.

### DirectShow base classes

The lame_DirectShow filter derives from the DirectShow base classes. Microsoft
publishes those as source rather than as part of the Windows SDK, in the
Windows classic samples repository:
https://github.com/microsoft/Windows-classic-samples

Take the folder "Samples\Win7Samples\multimedia\directshow\baseclasses" from it
and extract that into the "vc_solution\baseclasses" folder, the same way as
mpg123 and libsndfile above. Nothing needs to be built there: the sources are
compiled into the filter.

Open the file "lame/vc_solution/vs_dshow_config.props" and edit the following
two user macro parameters:

- The value of `HaveDShowBaseClasses` can be set to false or true, and
  specifies whether the base class sources are available and lame_DirectShow
  can be built. The filter is not selected for building in the solution by
  default, since it needs them.
- `DShowBaseClassesPath` specifies the folder that holds the base class
  sources (the default value is `.\baseclasses`). Do not end it with a
  backslash: the paths built from it supply their own separator, so that the
  value can be quoted against spaces.

As described above, you can also use the Property Manager view to change the
values.

The filter is built for the Win32 platform.

## LAME-X precision, mp3PRO and MP3X

The solution builds both optional mp3PRO and MP3X encoders by default.
Use the independent switches in `include/lame_config.h` to compile either
codec out, and clean-rebuild every affected object. The shared library property sheet
includes all three separate MSVC SIMD translation units and the Huffman
SSE2/AVX2 implementation files. ISA-specific compiler options are local to
those files; the encoder selects supported implementations at run time.

Float32 is the default (`LameUseFloat32=1`). Select Float64 with
`/p:LameUseFloat32=0` when invoking MSBuild, or set the property in
vs_lame_config.props. Float64's output and intermediate files are placed
under a separate Float64 subdirectory to avoid mixing objects or binaries.
For example (run in vc_solution from the VS developer command prompt):

    msbuild vs_lame_encoder.slnx /m /p:Configuration=Release /p:Platform=x64 /p:LameUseFloat32=1
    msbuild vs_lame_encoder.slnx /m /p:Configuration=Release /p:Platform=x64 /p:LameUseFloat32=0

Use vs_lame_encoder.slnx for the four encoder deliverables (plus the internal
nodec static library required by Blade). The existing vs_lame.slnx also
contains optional non-encoder projects.

lame_enc.dll exports beInitStreamMP3PRO and the direct LAME-X mp3PRO
functions. Both lame_enc.dll and libmp3lamex.dll expose the direct MP3X
selector lame_set_mp3x_profile(gfp, 5) before lame_init_params(); the
legacy Blade beInitStream entry point continues to encode ordinary MP3. The Blade test in vs_lame_clients.slnx now exercises the new
entry point and tagged mp3PRO output. The original beInitStream and all
existing Blade export ordinals remain unchanged.

### Decoder-enabled frontend with Poikosoft codecs

Enable `HaveMpg123=true` and select the DLL or Static mode described above.
For DLL mode, the DEF must export the same API as the DLL, including the
Poikosoft mp3PRO and MP3X functions. In Static mode, link the matching
native libmpg123.lib; the bundled headers are selected by default.

The matching Poikosoft header advertises MPG123_POIKOSOFT_MP3PRO_API and
MPG123_POIKOSOFT_MP3X_API. These flags advertise API availability, not
whether the decoder was compiled with the feature enabled. The native
runtime supported() calls still decide availability. Disable optional
codecs in the decoder config header; do not remove the frontend API
markers or force obsolete header declarations.

Check `lame --version` for the actual linked mp3PRO and MP3X availability.
Use `lame --verbose --decode input.mp3 output.wav` for the native probe
result and negotiated format. Native Release Win32/x64 DLL/component
checks and static-link checks are required before distributing Windows
binaries.
