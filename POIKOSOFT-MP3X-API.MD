# LAME-X 4.1.3 — MP3X API

Public C API: `include/lame.h`. Link LAME-X with `LAME_ENABLE_MP3X=1`.
MP3X (MP3 eXtended) combines a standard native-sample-rate MPEG-1 Layer III
core with spectral-band reconstruction information carried in MXJ ancillary
packets. Ordinary MP3 decoders reproduce the retained core; a compatible
decoder additionally reconstructs the extended bandwidth. These are two
decoding paths for the same file, not two encoded audio streams.

Internal Float32/Float64 precision is selected at build time with
`LAME_USE_FLOAT32` (1/0); it is not an output-format setting.

## Extension function

```c
int lame_set_mp3x_profile(lame_global_flags *gfp, int profile);
```

- `lame_set_mp3x_profile(gfp, 5)`: enable MP3X.
- `lame_set_mp3x_profile(gfp, 0)`: disable MP3X (default).
- Returns 0 on success; -1 for an invalid encoder handle, an already
  initialized encoder, any value other than 0 or 5, or enabling MP3X
  in a build compiled without it.

The numeric value 5 is the stable public API identifier for the single
MP3X encoding method. It is not a quality preset or metadata version.
Call the setter after `lame_init()` and before `lame_init_params()`.
Existing applications that do not request either extension continue to
encode ordinary MP3.

Both feature switches default to compiled in via `include/lame_config.h`:

```c
#define LAME_ENABLE_MP3PRO 1
#define LAME_ENABLE_MP3X   1
```

Set either to 0 and clean-rebuild all library and frontend objects to
exclude it. Consistent compiler definitions may override header defaults.
The setter remains exported when MP3X is excluded; enabling it then fails
rather than silently encoding plain MP3. The features are independent
at build time but mutually exclusive on an encoding instance.

## Supported formats and rate controls

| Setting | MP3X |
|---|---|
| Input and MPEG core sample rates | Native 32,000 / 44,100 / 48,000 Hz |
| Channels | Mono or two-channel stereo/joint stereo |
| CBR total bitrate (kbps) | 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 |
| ABR target (kbps) | Integer 64–320, within any explicit frame bounds |
| VBR quality | Fractional V0–V9.999 (0 highest quality) |
| ABR/VBR carrier bounds | Legal indexed MPEG-1 rates from 64 to 320; 0 means unset |
| Bit reservoir | Native MPEG-1 reservoir, unless explicitly disabled |
| Tag | Standard Info (CBR) or Xing (ABR/VBR) and LAME metadata with optional MP3X identifier |

Carrier bitrates include the core and MXJ payload. ABR targets the mean
rate; VBR is quality-driven and its actual mean depends on content.
A requested minimum/maximum frame bound must be a legal MPEG-1 rate.
The minimum must not exceed the maximum. Negative bounds are invalid.
Setting both bounds to the same legal rate constrains ABR/VBR physical
audio frames to that rate without changing the rate-control algorithm
to CBR. Metadata adds file-level overhead.

Initialization rejects resampling (an output rate differing from the input),
free format, mp3PRO, compression-ratio rate selection and highpass filtering.
Supply PCM at the intended native output rate. The default adaptive core
cutoff and reconstruction crossover are selected by the joint optimizer,
not a bitrate-specific profile table.

## Encoder setup example

128 kbit/s CBR, native 44.1 kHz, stereo IEEE Float32 PCM:

```c
#include <stddef.h>
#include "lame.h"

static lame_t open_mp3x(void)
{
    lame_t g = lame_init();
    if (!g) return NULL;

    if (lame_set_mp3x_profile(g, 5) != 0 ||
        lame_set_in_samplerate(g, 44100) != 0 ||
        lame_set_num_channels(g, 2) != 0 ||
        lame_set_mode(g, JOINT_STEREO) != 0 ||
        lame_set_out_samplerate(g, 0) != 0 ||
        lame_set_VBR(g, vbr_off) != 0 ||
        lame_set_brate(g, 128) != 0 ||
        lame_set_bWriteVbrTag(g, 1) != 0 ||
        lame_set_vector_routines(g, "auto") != 0 ||
        lame_init_params(g) < 0) {
        lame_close(g);
        return NULL;
    }
    return g;
}
```

Output rate 0 retains the native input rate for MP3X; explicitly setting
it to 44100 here is also valid. For mono input set one channel and
`MONO`, and use the mono/planar PCM API. Set `lame_set_num_samples`
before initialization if the source sample count is known and representable.

## ABR and VBR selection

Replace the CBR rate-mode and bitrate calls with one of these groups
before calling `lame_init_params()`:

```c
/* ABR: target average 112 kbit/s. */
if (lame_set_VBR(g, vbr_abr) != 0 ||
    lame_set_VBR_mean_bitrate_kbps(g, 112) != 0) {
    /* Configuration error: close the handle and report failure. */
}

/* Or VBR: fractional quality with optional carrier bounds. */
if (lame_set_VBR(g, vbr_mtrh) != 0 ||
    lame_set_VBR_quality(g, 4.25f) != 0 ||
    lame_set_VBR_min_bitrate_kbps(g, 80) != 0 ||
    lame_set_VBR_max_bitrate_kbps(g, 192) != 0) {
    /* Configuration error: close the handle and report failure. */
}
```

Use one mode only. If bounds are omitted or explicitly set to 0, the
default 64–320 kbit/s carrier range applies. Check every setter's return
value and initialization result; cross-setting restrictions may be
evaluated on initialization. CBR, ABR and VBR use the same joint adaptive
core/SBR optimization with different carrier-rate selection. The frame
budget includes the exact MXJ payload length.

## PCM, streaming and finalization

Use normalized IEEE Float32 or Float64 interleaved stereo PCM functions:
`lame_encode_buffer_interleaved_ieee_float` and
`lame_encode_buffer_interleaved_ieee_double`. Full scale is nominally
-1.0 to +1.0. Planar and traditional integer PCM APIs are also
available. Sample count is per channel, not the interleaved scalar
count. Check every negative return, including bad-input and allocation
errors. Internal PCM validation is not a limiter or normalization
processor.

Example writing blocks of up to 4096 stereo sample frames and
draining an initialized encoder completely to a seekable output file:

```c
#include <stdio.h>
#include "lame.h"

static int write_block(lame_t g, FILE *out, const float *pcm, int frames)
{
    unsigned char bytes[16384];
    int n;
    if (frames < 0 || frames > 4096) return -1;

    n = lame_encode_buffer_interleaved_ieee_float(
        g, pcm, frames, bytes, (int)sizeof(bytes));
    if (n < 0) return n;
    return fwrite(bytes, 1, (size_t)n, out) == (size_t)n ? 0 : -1;
}

static int finish_mp3x(lame_t g, FILE *out)
{
    unsigned char bytes[16384];
    for (;;) {
        int n = lame_encode_flush(g, bytes, (int)sizeof(bytes));
        if (n < 0) return n;
        if (n == 0) break;
        if (fwrite(bytes, 1, (size_t)n, out) != (size_t)n) return -1;
    }

    /* Only after the last audio bytes have been written. */
    lame_mp3_tags_fid(g, out);
    return ferror(out) ? -1 : 0;
}
```

The caller checks encoding and finalization results, closes the encoder
exactly once with `lame_close(g)`, and closes the file, including error
paths. A normal flush is end-of-stream; do not feed more PCM after
beginning it. **Keep calling flush until it returns zero**, writing each
positive result in order. Chunked drain support includes stereo MP3X
in CBR, ABR and VBR. Mono and other complete-flush paths retain their
buffer requirements; the example supplies more than the standard
7200-byte minimum. This is safe even if only one nonempty flush chunk
is generated. Do not use the CLI `--nogap` mode for MP3X.
See [LAME-API-CHANGES.MD](LAME-API-CHANGES.MD) for the detailed contract.

For direct tag writing, `lame_get_lametag_frame` can be used after the
complete flush. Check its returned size against allocated capacity,
then replace the reserved initial frame, accounting for any leading
ID3v2 tag. Do not append the final metadata frame to the audio.
`lame_mp3_tags_fid` returns void; check the underlying file state
and use the direct tag API if explicit status is required.

For nonseekable output configure the tag policy before initialization.
Disable the reserved metadata frame with `lame_set_bWriteVbrTag(g, 0)`
if it cannot be finalized. Tagless MP3X remains decodable; optional
identification, exact gapless length and seeking metadata may be absent.

## Metadata and output interpretation

MP3X retains the original native MPEG-1 sample rate on both decoding
paths. `lame_get_out_samplerate(g)`, encoder delay and padding refer to
that same rate. Unlike half-rate mp3PRO, no factor-of-two sample-rate
or sample-count conversion is needed. A decoder which has already
applied gapless metadata must not be trimmed again.

The optional eight-byte MP3X identification marker follows the standard
Info/Xing/LAME metadata. It has its own version and CRC and leaves
the established LAME encoder ID, delay, padding and tag-CRC fields
unchanged. See [MP3X-INFO-TAG.TXT](MP3X-INFO-TAG.TXT) for the exact
layout. It identifies metadata, not necessarily successfully decoded
enhancement data. Valid MXJ packets independently control rendering;
an absent or invalid optional marker is not an audio decoding error.

Ordinary MP3 decoders ignore ancillary extension data and decode the
ordinary full-rate MPEG-1 core. Core/extension bit allocation is a
tradeoff at the same physical bitrate, so legacy quality and bandwidth
are not guaranteed identical to an unextended MP3.

## SIMD and independent instances

```c
lame_set_vector_routines(g, "auto"); /* default */
```

Explicit names: `none` (scalar), `sse2`, `avx`, `avx2`.
Check return values; AVX selection requires CPU and OS support, and
the AVX2/FMA3 tier checks the required CPU capabilities.
`lame_get_vector_routines(g)` reports the selected dispatch tier.
Individual kernels can intentionally use a faster lower-ISA
implementation. Create a separate `lame_t` for each simultaneous
encoding job; do not make concurrent calls on one handle.

## Frontend examples

```sh
lame --mp3x --cbr -b128 input.wav output.mp3
lame --mp3x --abr 112 input.wav output.mp3
lame --mp3x -V4.25 -b80 -B192 input.wav output.mp3
lame --mp3x -b128 -t input.wav tagless.mp3
lame --decode output.mp3 output.wav
```

The decoder-enabled frontend must be linked to the matching
libmpg123-Poikosoft library for enhanced MP3X Float32 WAV decoding.
The upstream graphical analyzer tool called `mp3x` is unrelated
to the MP3X codec.

## Windows DLLs and decoder API

The direct LAME API is available from `libmp3lamex.dll`, including
`lame_set_mp3x_profile` and standard rate/PCM/flush/tag functions.
The Blade-compatible `lame_enc.dll` also exports the MP3X setter
and a subset of direct LAME functions by name; the traditional
`beInitStream` remains ordinary MP3. There is no separate Blade MP3X
initializer. Use the complete direct LAME API for optional frame
bounds and the examples above. Existing exports and ordinals
remain unchanged.

libmpg123-Poikosoft enables MP3X enhancement by default when compiled
in. Applications can query support with `mpg123_mp3x_supported()`,
disable enhancement with `mpg123_mp3x_enable(mh, 0)` before opening
the input, inspect the optional identifier with
`mpg123_mp3x_info_tag(mh)` once the opening frame has been parsed,
and inspect enhancement status/counters with `mpg123_mp3x_profile`,
`mpg123_mp3x_version` and `mpg123_mp3x_stats`. Negotiate native
Float32 output for enhanced decoding. Consult the corresponding
decoder release's `POIKOSOFT-LIBMPG123-MP3X-API.MD` for the
complete decoding interface and configuration.

Related: [MP3X.md](MP3X.md), [FEATURE-SWITCHES.md](FEATURE-SWITCHES.md),
[LAME-API-CHANGES.MD](LAME-API-CHANGES.MD), and
[MP3X-INFO-TAG.TXT](MP3X-INFO-TAG.TXT).
