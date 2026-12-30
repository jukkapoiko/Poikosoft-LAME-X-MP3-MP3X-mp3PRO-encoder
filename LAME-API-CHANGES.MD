# LAME-X 4.1.3: Public API changes relative to LAME 4.1

This document describes the native C API and Windows DLL exports in LAME-X
4.1.3 Release, compared with the original LAME 4.1 source. Ordinary MP3
remains the default. The existing public function signatures and Windows
export ordinals are preserved, but applications must account for the longer
lookahead and potentially multi-call finalization described below.

## 1. New native C API functions

Declared in `include/lame.h` and exported by `include/lame.def`:

| Function | Windows export ordinal | Purpose |
| --- | ---: | --- |
| `lame_enable_mp3pro` | 2052 | Enable or disable mp3PRO mode |
| `lame_enable_mp3pro_lc_stereo` | 2053 | Explicitly select or disable mp3PRO low-complexity stereo |
| `lame_set_mp3x_profile` | 2054 | Enable or disable MP3X |

```c
int CDECL lame_enable_mp3pro(lame_global_flags *gfp, int enable);
int CDECL lame_enable_mp3pro_lc_stereo(lame_global_flags *gfp, int enable);
int CDECL lame_set_mp3x_profile(lame_global_flags *gfp, int profile);
```

These are the only new native public functions compared with LAME 4.1.
There are 250 native public declarations versus 247 in the original
(counting the conditional and legacy declarations) and 249 versus 246
exports in the main DLL definition. No original declarations or export
ordinals were removed.

Call the new setters after `lame_init()` and before `lame_init_params()`.
They return 0 on success and -1 for an invalid handle, an already
initialized encoder, an unsupported value or enabling a feature excluded
at build time. Always check the setters and `lame_init_params()` for
errors. mp3PRO and MP3X cannot be combined in one encode.

### mp3PRO

- `lame_enable_mp3pro(gfp, 1)` enables the mp3PRO encoding policy;
  `lame_enable_mp3pro(gfp, 0)` disables it and restores automatic LC
  stereo selection for future mp3PRO configuration.
- `lame_enable_mp3pro_lc_stereo(gfp, 1)` explicitly selects LC stereo
  (mono MP3 core with stereo reconstruction); mp3PRO must already be
  enabled. Passing 0 explicitly disables LC stereo, including its
  automatic selection at low bitrates. Leaving this setter unused
  permits automatic selection.
- mp3PRO uses a half-samplerate MPEG-2 core when SBR is active, with
  native-rate ordinary MP3 fallback at supported higher bitrates.
  For active half-rate mp3PRO, the encoder's output samplerate, delay
  and padding getters describe the core.
- Continue to use the normal bitrate, quality, mode and encode APIs.
  See [POIKOSOFT-MP3PRO-API.MD](POIKOSOFT-MP3PRO-API.MD) and
  [POIKOSOFT-MP3PRO-FORMATS.MD](POIKOSOFT-MP3PRO-FORMATS.MD) for
  supported CBR, ABR and VBR settings and detailed constraints.

### MP3X

- `lame_set_mp3x_profile(gfp, 5)` enables MP3X. Passing 0 disables it.
  Other profile values are invalid. The integer 5 is retained as the
  stable public API selector; there are no other MP3X profiles.
- MP3X uses a full-samplerate MPEG-1 Layer III core at 32, 44.1 or 48 kHz,
  with the MXJ enhancement data included within the same total bitrate.
  An ordinary MP3 decoder plays the compatible core.
- Configure CBR, ABR or VBR using the existing LAME bitrate and quality
  setters. Supported CBR rates and ABR targets are in the 64–320 kbps
  range; CBR and explicit VBR frame bounds must use legal MPEG-1
  bitrate values in that range. MP3X supports fractional VBR quality.
  Zero is an unset VBR bitrate bound; invalid negative MP3X bounds
  are rejected during initialization.
- MP3X does not support free-format, resampling, no-gap encoding,
  simultaneous mp3PRO, or an explicit highpass filter. Check the
  full initialization restrictions in
  [POIKOSOFT-MP3X-API.MD](POIKOSOFT-MP3X-API.MD).

For example, after configuring the input and ordinary CBR parameters,
enable MP3X with `lame_set_mp3x_profile(gfp, 5)`, then call
`lame_init_params(gfp)`. PCM encoding and finalization continue through
the standard LAME functions; no MP3X-specific PCM encode function or
separate output stream is required.

### Compile-time feature selection

`include/lame_config.h` defines `LAME_ENABLE_MP3PRO` and
`LAME_ENABLE_MP3X`, both enabled by default. These macro values control
which enhancements are compiled. The new function declarations and
exports remain available in all four feature configurations. Enabling
a compiled-out feature returns -1; passing the disable value is still
supported. See [FEATURE-SWITCHES.md](FEATURE-SWITCHES.md).

## 2. Important change: drain FLUSH until it returns zero

The original LAME 4.1 use pattern for standard MP3 was a single
`lame_encode_flush()` call with a sufficiently large output buffer
(at least 7200 bytes for standard bitrate encoding).

LAME-X may retain more queued audio due to its lookahead. For supported
stereo, non-free-format ordinary MP3 CBR/ABR and MP3X CBR/ABR/VBR
encoding paths, finalization stages pending frames and last-stream
metadata internally, then drains the resulting bytes into the caller's
buffer. A single call need not return the entire final output.

The signatures have **not** changed:

```c
int CDECL lame_encode_flush(lame_global_flags *gfp,
                            unsigned char *mp3buf, int size);
int CDECL lame_encode_flush_nogap(lame_global_flags *gfp,
                                  unsigned char *mp3buf, int size);
```

For final stream completion, use the following rule:

1. Finish feeding PCM and save all bytes returned by the encode calls.
2. Call `lame_encode_flush()` with a positive output buffer size.
3. Write exactly the returned number of bytes if the result is positive.
   Repeat the same FLUSH call even if the result was smaller than the
   buffer capacity.
4. A return value of zero means the stream is fully drained. A negative
   value is an error, not end of stream.
5. Update the seekable Info/Xing/LAME tag (or the applicable mp3PRO
   VBRI/VBRX metadata), if requested, after completion and before
   closing the encoder.

Example C helper for finalization:

```c
#include <stdio.h>
#include "lame.h"

static int drain_encoder(lame_t gfp, FILE *out,
                         unsigned char *buf, int capacity)
{
    if (!gfp || !out || !buf || capacity <= 0)
        return -1;

    for (;;) {
        int bytes = lame_encode_flush(gfp, buf, capacity);
        if (bytes <= 0)
            return bytes; /* zero = fully drained; negative = error */

        if (fwrite(buf, 1, (size_t)bytes, out) != (size_t)bytes)
            return -1; /* output I/O error */
    }
}
```

For standard bitrate finalization a separate `unsigned char buf[7200]`
is sufficient for the helper. Although the staged paths accept smaller
positive buffers, the ordinary VBR, mono, free-format and active
half-rate mp3PRO paths still use non-staged finalization and require a
sufficient buffer on the first call. For free-format, follow the
larger buffer-size guidance in `include/lame.h`. Do not pass size 0:
the historical unbounded-buffer behavior is not a safe allocation
strategy. For PCM encode calls, continue using the normal encode buffer
size rules rather than assuming a FLUSH buffer is large enough.

The loop is also valid for the non-staged final stream paths: after a
successful finalization, the next FLUSH call returns zero. This permits
one finalization helper for ordinary MP3, mp3PRO and MP3X.

While a staged FLUSH has undrained bytes:

- Do not feed more PCM, call `lame_init_bitstream()`, or switch to
  `lame_encode_flush_nogap()`.
- Do not call `lame_close()` unless abandoning the output.
- `lame_get_size_mp3buffer()` reports the number of pending staged bytes;
  this is not a replacement for checking the return values from FLUSH.

For ordinary gapless MP3 segments, the staged `lame_encode_flush_nogap()`
path must similarly be drained until zero. It finalizes segment frames
and resets the bit reservoir without discarding the retained PCM and
encoder state. After fully draining a segment, call
`lame_init_bitstream()` for the next file when resetting stream metadata
and counters. Do not mix the two FLUSH functions within a pending drain.
No-gap encoding is not supported for MP3X or mp3PRO.

Use `lame_get_lametag_frame()` or `lame_mp3_tags_fid()` as appropriate
after successful drain if tag writing is enabled; the latter requires
a seekable file opened for both reading and writing (for example,
`wb+`). Check output I/O status. Close the encoder
with `lame_close()` after successful finalization or after abandoning
an unsuccessful encode. The old combined `lame_encode_finish()` API
is obsolete and cannot be used to drain multiple chunks: it closes
the encoder and reports failure if the staged output cannot fit in
its one supplied buffer.

## 3. Windows DLL and Blade-compatible API

The main native DLL is named `libmp3lamex.dll`; applications loading
the original `libmp3lame.dll` by name must select the new DLL explicitly.
The separate Blade-compatible DLL is `lame_enc.dll`.

The Blade-compatible header `Dll/BladeMP3EncDLL.h` and export definition
`Dll/BladeMP3EncDLL.def` expose one new Blade-style function:

```c
BE_ERR beInitStreamMP3PRO(PBE_CONFIG pbeConfig, DWORD mode,
                        PDWORD dwSamples, PDWORD dwBufferSize,
                        PHBE_STREAM phbeStream);
```

Export ordinal: 10. Supply a `BE_CONFIG_LAME` configuration, with one
of the following mp3PRO mode values:

| Value | Mode constant | Meaning |
| ---: | --- | --- |
| 1 | `BE_MP3PRO_AUTO` | Automatic selection (or mono as configured) |
| 2 | `BE_MP3PRO_STEREO` | Disable LC stereo |
| 3 | `BE_MP3PRO_LC_STEREO` | Explicitly select LC stereo |

Zero and other values are invalid. The configuration structure is
unchanged. Allocate at least the returned `dwBufferSize` bytes for
output; do not assume that a fixed-size 7200-byte buffer is enough for
the Blade wrapper. `dwSamples` is the input sample count across all
channels and reflects the required input at the original rate.

Continue to use the existing `beEncodeChunk()` or
`beEncodeChunkFloatS16NI()`, `beDeinitStream()` and `beCloseStream()`
functions and applicable metadata writers. Unlike direct calls to the
native FLUSH APIs, the Blade wrapper uses the buffer size returned at
initialization for the single-call finalization contract. No-gap
finalization is not supported for mp3PRO. There is no separate Blade
`beInitStreamMP3X()` function; MP3X is available through the native API.

The Blade DLL also newly exports the three native extension functions
listed in Section 1 and the following 27 functions already present in
the original native LAME 4.1 API:

| Export group | Existing native functions newly exported through `lame_enc.dll` |
| --- | --- |
| Tag configuration and retrieval | `lame_set_bWriteVbrTag` (18), `lame_get_bWriteVbrTag` (19), `lame_get_lametag_frame` (165), `lame_set_write_id3tag_automatic` (2018) |
| Encoding settings | `lame_set_quality` (22), `lame_set_mode` (24), `lame_get_mode` (25), `lame_set_brate` (41), `lame_get_brate` (42) |
| VBR configuration | `lame_set_VBR` (75), `lame_get_VBR` (76), `lame_set_VBR_q` (77), `lame_set_VBR_mean_bitrate_kbps` (79), `lame_set_VBR_quality` (167), `lame_get_VBR_quality` (168) |
| Core metadata | `lame_get_encoder_delay` (127), `lame_get_encoder_padding` (128), `lame_get_framesize` (129) |
| PCM encoding | `lame_encode_buffer` (148), `lame_encode_buffer_ieee_float` (169), `lame_encode_buffer_interleaved_ieee_float` (170), `lame_encode_buffer_ieee_double` (171), `lame_encode_buffer_interleaved_ieee_double` (172) |
| SIMD selection | `lame_get_num_vector_routines` (2048), `lame_get_vector_routines_name` (2049), `lame_set_vector_routines` (2050), `lame_get_vector_routines` (2051) |

All original Blade DLL export ordinals are retained (60 exports versus
29 in the original). The SIMD APIs were already in native LAME 4.1;
they are not new native functions.

## 4. Other compatibility notes

- The retained legacy `lame_set_quality()` is a no-op on a valid
  handle, and `lame_get_quality()` returns 0. Use the existing
  `lame_set_VBR_quality()` for fractional VBR quality selection.
  The legacy VBR mode values `vbr_mt` and `vbr_rh` are retained as
  aliases for the current VBR mode `vbr_mtrh`.
- Ordinary MP3 remains the default. Compatibility of the API and
  bitstream format does not imply bit-identical output to the original
  LAME encoder. With an extension explicitly enabled, make sure the
  corresponding feature constraints are satisfied.
- The package version is LAME-X 4.1.3. The native LAME core version
  remains 4.1, with LAME eXtended branding and the `LAMEX4.1` encoder
  identifier in the regular tag.
- See [MP3X.md](MP3X.md), [MP3X-INFO-TAG.TXT](MP3X-INFO-TAG.TXT),
  [POIKOSOFT-MP3X-API.MD](POIKOSOFT-MP3X-API.MD), and
  [POIKOSOFT-MP3PRO-API.MD](POIKOSOFT-MP3PRO-API.MD) for format and
  integration details.

The comparison is based on the original LAME 4.1 source archive and
the headers, implementations and Windows export definition files
actually present in this release.
